/*
** StarveJIT Linux x86-64 DST Dedicated Server C++ Engine Optimizations
** (Build 765779 — PIE ELF64)
**
** Verified optimizations implemented here:
**   1. Dead headless server render-culling QuadTree bypass
**   2. Matrix4x4::Multiply unaligned SSE2 vectorization (aliasing-safe)
**   3. ContactProcessedCallback 2-instruction collision-flag fast path
**   4. PostUpdateComponents noop-first + O(1) filter hash-set lookup
**   5. Bullet btHashedOverlappingPairCache O(degree) per-proxy adjacency
**      index + btDbvtBroadphase::m_deferedcollide = 1
**   6. SpatialHash::UpdatePosition same-cell O(1) cache (with lifecycle
**      invalidation on FlushPendingEntities and ~cEntityManager)
**   7. GetEntityByGUID profiler-free safeguarded interpolation search
**   8. Server 64-slot UpdateReplicaVisibilityMask lazy connected-slots fix
**   9. Server ReplicaManager3 per-tick AutoConstructByQuery pacing (OFF by
**      default; enable explicitly via STARVEJIT_DST_SERVER_REPLICA_BUDGET=<N>)
**  10. cEntity NetVar dirty bitset + fix forced 0x1a9=0x02 +
**      ComponentWallUpdate O(1) dedup
**  11. cNetworkTileChunk::Serialize unchanged chunk fast-path
**  12. Safe headless AnimState micro-nops (UpdateHaunt,
**      CheckClientSideBuildOverride)
**  13. Direct-to-Native C++ JIT Intrinsics (51 verified DST methods)
**  14. cSimulation::FixedUpdate 1-sim-tick/60Hz-frame backlog pacing
**  15. RakNet::ReplicaManager3::ReferenceInternal O(1) new-entity fast-path
**  16. cEntityManager::SetEntitySleeping & FlushPendingEntities O(1)
**      mAwakeEntities hash index
**  17. Zero-copy SpatialHash cell iteration in FindEntities & CheckSleepers
**      + Sim::FindEntities lua_rawgeti/lua_rawseti table fill
**  18. cPhysicsComponent deferred broadphase registration & coalesced
**      SetCollisionMask / SetMass / SetCollisionGroup re-insert
**  19. Sidecar RAM shrink (SpatialHash 6MB->1.5MB, NetVar 256-bit & bounded
**      freelist) + expanded Direct-Bridge intrinsics (36 -> 51)
**  20. C-level OnPhysicsWake fast-skip + Sim::FindEntities bulk table gather
**      + Lua-only OnEntityWake FIFO burst pacing (64/60Hz frame)
**  21. Bullet physics overhaul: analytical 1-child Capsule/Sphere vs
**      Capsule/Sphere & StaticPlane, SSE2 btDbvtBroadphase::collideTT with
**      inline filter check, SSE2 Capsule/TriMesh getAabb, fat-AABB skip
**  22. cTransform::UpdateMatrices closed-form T*S*R_y & inverse + SSE2
**      Matrix4x4::Inverse
**  23. SSE2 cTagSet::HasTag + 64-bit RakNet::BitStream::WriteBits
**  24. cEntity mComponents pre-reserve (cap=8 on first attach)
**  25. Fast inline ASCII StringHash + single-pass RegisterNetVar + fast cNetVar ctor
**  26. C-level no-op PushEvent/OnEntityWake skip + wake budget 24 +
**      cSimulation::Update per-frame JIT budget reset
**  27. Direct-Bridge expansion round 2 (51 -> 93 verified leaf intrinsics)
**  28. Bullet SetShape skip btDbvt (with lazy fallback guard) + solver
**      m_numIterations=6 + cSimulation::SpawnPrefabFromSim cached closure
**  29. O(1) cNode::AddChild / RemoveChild hash index + ~cNode cleanup
**      (eliminates O(N^2) std::find scan 0x9a8b0 during SpawnPrefab)
**  30. O(1) RakNet::NetworkIDManager open-addressing hash map + zero-vcall
**      GetNewNetworkID / GET_BASE_OBJECT_FROM_ID / Track / StopTrack
**  31. Incremental dirty-event list eliminating O(V^2) sj_ent_cache_rebuild +
**      early no-listener skip & hoisted batch verification in PushDirtyEvents/
**      WallUpdate + tuned default wake budget (40)
**  32. Fast cEntity::CreateSceneNode inline "ENT_%u" SDBM hash (zero snprintf)
**  33. Heavy-frame adaptive OnEntityWake deferral (frame elapsed >= 12ms) &
**      20ms frame-cap in WallUpdate wake drain (guaranteed >= 1/tick)
**  34. Fast Entity:AddNetwork (O(1) ReplicaManager pending staging + O(N) bulk
**      QueryReplicaList compaction + memmove OL::RemoveAtIndex + inlined
**      cNetworkComponent ctor + fast AddNetwork) & dense net_ushortarray:set
**  35. Direct-Bridge expansion round 3 (93 -> 130 verified leaf intrinsics) +
**      AnimState:SetAddColour / SetMultColour identical-colour early-exit hooks
**  36. Fast Sim::SpawnPrefab (0x1d20d0 zero-interning arg1 + luaL_ref cached
**      SpawnPrefabFromSim closure)
**
** Every hook verifies exact Build-765779 prologue bytes or vtable slots
** before patching. Zero network protocol changes. Zero Lua edits.
*/

#define _GNU_SOURCE
#include <ctype.h>
#include <emmintrin.h>
#include <float.h>
#include <limits.h>
#include <linux/futex.h>
#include <math.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#include <xmmintrin.h>

#include "sj_dst_opt_linux.h"
#ifndef STARVEJIT_OPT_UNIT_TEST
#include "luajit.h"
#include "lauxlib.h"
#include "lj_tab.h"
#endif

#ifdef STARVEJIT_OPT_UNIT_TEST
#define SJ_OPT_API
#else
#define SJ_OPT_API static
#endif

/* =========================================================================
** Build 765779 PIE RVAs (verified against ELF64 Build-ID f8a0fb2c...78b76e)
** ========================================================================= */

/* Opt 1: Headless server render-culling QuadTree */
#define DST_OFF_QT_MARK_DIRTY       0x090810UL
#define DST_OFF_QT_QUERY            0x090990UL
#define DST_OFF_QT_GENERATE         0x0909e0UL
#define DST_OFF_QT_ADD_CHILD        0x090b50UL
#define DST_OFF_QT_REM_CHILD        0x090bb0UL
#define DST_OFF_SCENE_ADD_BASE      0x09a970UL
#define DST_OFF_SCENE_REM_BASE      0x09aaa0UL
#define DST_OFF_SCENE_ADD_COUNTER   0x57fe08UL

/* Opt 2: Matrix4x4::Multiply */
#define DST_OFF_MAT4_MUL            0x05a270UL

/* Opt 3: Bullet ContactProcessedCallback -> cSimulation::OnPhysicsCollision */
#define DST_OFF_CONTACT_CB          0x1bf080UL
#define DST_OFF_ON_PHYS_COLL        0x1a2790UL

/* Opt 4: cEntityManager::PostUpdateComponents & Component::PostUpdate noop */
#define DST_OFF_POSTUPDATE          0x1b5e10UL
#define DST_OFF_COMP_NOOP_PU        0x06e990UL

/* Opt 5: Bullet btHashedOverlappingPairCache & btDbvtBroadphase */
#define DST_OFF_BT_PAIRCACHE_VTBL   0x51c730UL
#define DST_OFF_BT_DTOR             0x396d90UL
#define DST_OFF_BT_DEL_DTOR         0x396e20UL
#define DST_OFF_BT_ADD_PAIR         0x397500UL
#define DST_OFF_BT_REM_PAIR         0x396a70UL
#define DST_OFF_BT_REM_PROXY        0x396970UL
#define DST_OFF_BT_CLEAN_PROXY      0x3968f0UL
#define DST_OFF_BT_FIND_PAIR        0x3969c0UL
#define DST_OFF_BT_CLEAN_PAIR       0x3968a0UL
#define DST_OFF_BT_G_OVERLAP_CNT    0x5e6978UL
#define DST_OFF_BT_DBVT_CTOR_IMM    0x39473dUL
#define DST_OFF_BT_DBVT_CTOR_MOV    0x394750UL
#define DST_OFF_BT_DBVT_RSET_IMM    0x3923d6UL
#define DST_OFF_BT_DBVT_RSET_MOV    0x3923e6UL

/* Opt 6: SpatialHash::UpdatePosition & entity lifecycle */
#define DST_OFF_SH_UPDATE_POS       0x1b9380UL
#define DST_OFF_EM_FLUSH_PENDING    0x1b9790UL
#define DST_OFF_EM_VTBL             0x51a070UL
#define DST_OFF_EM_DTOR             0x1b4450UL
#define DST_OFF_EM_DEL_DTOR         0x1b47d0UL

/* Opt 7: cEntityManager::GetEntityByGUID */
#define DST_OFF_GET_ENT_BY_GUID     0x1b2310UL

/* Opt 8: ReplicaManager 64-slot visibility & slot maps */
#define DST_OFF_RM_REM_ALL          0x27dc10UL
#define DST_OFF_RM_UPDATE_VIS       0x27dc80UL
#define DST_OFF_RM_RESET_SLOTS      0x27e680UL
#define DST_OFF_RM_VTBL             0x520568UL
#define DST_OFF_RM_DTOR             0x27e530UL
#define DST_OFF_RM_DEL_DTOR         0x27e5d0UL
#define DST_OFF_OL_INSERT           0x26f190UL
#define DST_OFF_OL_REMOVE_KEY       0x27db60UL
#define DST_OFF_OL_CLEAR            0x27e480UL
#define DST_OFF_OP_NEW_ARR          0x3240f0UL
#define DST_OFF_NM_GLOBAL_PTR       0x57dda8UL
#define DST_OFF_NM_FIND_CLIENT      0x202ea0UL

/* Opt 9: Server ReplicaManager3 AutoConstructByQuery pacing */
#define DST_OFF_QUERY_REP_LIST         0x26f4c0UL
#define DST_OFF_NETENT_QCONSTR         0x24b460UL

/* Opt 10: cEntity NetVar Dirty Bitset + ComponentWallUpdate Dedup */
#define DST_OFF_NV_VTBL_FLOAT          0x519980UL
#define DST_OFF_NV_SL_FLOAT            0x1914e0UL
#define DST_OFF_NV_SET_FLOAT           0x196ed0UL

#define DST_OFF_NV_VTBL_BYTE           0x5199e0UL
#define DST_OFF_NV_SL_BYTE             0x191680UL
#define DST_OFF_NV_SET_BYTE            0x197370UL

#define DST_OFF_NV_VTBL_SHORTINT       0x519a40UL
#define DST_OFF_NV_SL_SHORTINT         0x191740UL
#define DST_OFF_NV_SET_SHORTINT        0x1972c0UL

#define DST_OFF_NV_VTBL_USHORTINT      0x519aa0UL
#define DST_OFF_NV_SL_USHORTINT        0x1916e0UL
#define DST_OFF_NV_SET_USHORTINT       0x197160UL

#define DST_OFF_NV_VTBL_INT            0x519b00UL
#define DST_OFF_NV_SL_INT              0x191860UL
#define DST_OFF_NV_SET_INT             0x1970b0UL

#define DST_OFF_NV_VTBL_UINT           0x519b60UL
#define DST_OFF_NV_SL_UINT             0x1917a0UL
#define DST_OFF_NV_SET_UINT            0x197210UL

#define DST_OFF_NV_VTBL_BOOL           0x519800UL
#define DST_OFF_NV_SL_BOOL             0x191800UL
#define DST_OFF_NV_SET_BOOL            0x197000UL

#define DST_OFF_NV_VTBL_HASH           0x519860UL
#define DST_OFF_NV_SL_HASH             0x18e7a0UL
#define DST_OFF_NV_SET_HASH            0x1975a0UL

#define DST_OFF_NV_VTBL_STRING         0x5198c0UL
#define DST_OFF_NV_SL_STRING           0x18f420UL
#define DST_OFF_NV_SET_STRING          0x196df0UL

#define DST_OFF_NV_VTBL_ENTITY         0x519920UL
#define DST_OFF_NV_SL_ENTITY           0x18e810UL
#define DST_OFF_NV_SET_ENTITY          0x196f80UL

#define DST_OFF_NV_VTBL_TINYBYTE       0x519c20UL
#define DST_OFF_NV_SL_TINYBYTE         0x18e840UL
#define DST_OFF_NV_SET_TINYBYTE        0x1974e0UL

#define DST_OFF_NV_VTBL_SMALLBYTE      0x519c80UL
#define DST_OFF_NV_SL_SMALLBYTE        0x18e8b0UL
#define DST_OFF_NV_SET_SMALLBYTE       0x197420UL

#define DST_OFF_NV_VTBL_BYTEARRAY      0x519bc0UL
#define DST_OFF_NV_SL_BYTEARRAY        0x197940UL
#define DST_OFF_NV_SET_BYTEARRAY       0x1978e0UL

#define DST_OFF_NV_VTBL_USHORTARRAY    0x519da0UL
#define DST_OFF_NV_SL_USHORTARRAY      0x198170UL
#define DST_OFF_NV_SET_USHORTARRAY     0x198110UL

#define DST_OFF_NV_VTBL_SMALLBYTEARRAY 0x519d40UL
#define DST_OFF_NV_SL_SMALLBYTEARRAY   0x197d30UL
#define DST_OFF_NV_SET_SMALLBYTEARRAY  0x197cd0UL

#define DST_OFF_DIRTY_NV_VEC_BEGIN     0x580c90UL
#define DST_OFF_DIRTY_NV_VEC_END       0x580c98UL
#define DST_OFF_DIRTY_NV_VEC_CAP       0x580ca0UL

#define DST_OFF_BS_ADD_BITS_REALLOC    0x2ed030UL
#define DST_OFF_BS_WRITE1              0x2ed3d0UL
#define DST_OFF_BS_WRITE_BITS          0x2ed420UL
#define DST_OFF_BS_SET_WRITE_OFFSET    0x2ed8e0UL

#define DST_OFF_SIM_PUSH_EVENT         0x1a2680UL
#define DST_OFF_ENT_SERIALIZE          0x1ab610UL
#define DST_OFF_ENT_SERIALIZE_LUA      0x1ab4a0UL
#define DST_OFF_ENT_POST_SERIALIZE     0x1ac480UL
#define DST_OFF_ENT_SET_PRISTINE       0x1ab910UL
#define DST_OFF_ENT_MARK_ALL_DIRTY     0x1ac6c0UL
#define DST_OFF_ENT_REGISTER_NV        0x1ae9b0UL
#define DST_OFF_ENT_PUSH_DIRTY_EV      0x1ae2e0UL
#define DST_OFF_NET_COMP_WALL_UPDATE   0x0e5b30UL
#define DST_OFF_ENT_DTOR               0x1ad0f0UL
#define DST_OFF_ENT_CLEAR_NV_OWNERS    0x1a99b0UL
#define DST_OFF_NV_CLEAR_DIRTY_QUEUE   0x196db0UL

/* Opt 11: cNetworkTileChunk::Serialize Unchanged Fast-Path */
#define DST_OFF_TC_SERIALIZE_SLOT      0x520438UL
#define DST_OFF_TC_SERIALIZE_FN        0x275160UL

/* Opt 12: Safe Headless AnimState Micro-Nops */
#define DST_OFF_ANIM_UPDATE_HAUNT      0x0b3490UL
#define DST_OFF_ANIM_CHECK_CS_BUILD    0x0b7b40UL

/* Opt 13: Direct-to-Native C++ JIT Intrinsics (Build 765779 LuaLunar RVAs) */
#define DST_OFF_DIRTY_NV_VEC_REALLOC   0x0e5620UL

#define DST_OFF_DB_TRANSFORM_THUNK     0x0acba0UL
#define DST_OFF_DB_TRANSFORM_CN        0x5256a0UL
#define DST_OFF_DB_TRANSFORM_SETPOS    0x5252e0UL
#define DST_OFF_DB_TRANSFORM_GETWPOS   0x525320UL
#define DST_OFF_DB_TRANSFORM_GETROT    0x5253a0UL
#define DST_OFF_DB_TRANSFORM_SETROT    0x5253c0UL
#define DST_OFF_DB_TRANSFORM_SETPOS_M  0x0aca30UL
#define DST_OFF_DB_TRANSFORM_GETWPOS_M 0x0ae840UL
#define DST_OFF_DB_TRANSFORM_GETROT_M  0x0ac800UL
#define DST_OFF_DB_TRANSFORM_SETROT_M  0x0ac920UL
#define DST_OFF_DB_TRANSFORM_WPOS_VFN  0x0ac7c0UL
#define DST_OFF_DB_TRANSFORM_SETPOS_FN 0x150cb0UL
#define DST_OFF_DB_TRANSFORM_SETROT_FN 0x150e80UL
#define DST_OFF_DB_PHYS_SETPOS_FN      0x1296b0UL
#define DST_OFF_DB_DEG2RAD_F32         0x4400bcUL

#define DST_OFF_DB_ENTITY_THUNK        0x1b0a60UL
#define DST_OFF_DB_ENTITY_CN           0x52bb20UL
#define DST_OFF_DB_ENTITY_GETGUID      0x52b5a0UL
#define DST_OFF_DB_ENTITY_ISVALID      0x52b680UL
#define DST_OFF_DB_ENTITY_ADDTAG       0x52b6a0UL
#define DST_OFF_DB_ENTITY_REMOVETAG    0x52b6c0UL
#define DST_OFF_DB_ENTITY_ISAWAKE      0x52b6e0UL
#define DST_OFF_DB_ENTITY_HASTAG       0x52b700UL
#define DST_OFF_DB_ENTITY_ISVISIBLE    0x52b880UL
#define DST_OFF_DB_ENTITY_GETGUID_M    0x1af5d0UL
#define DST_OFF_DB_ENTITY_ISVALID_M    0x1af2b0UL
#define DST_OFF_DB_ENTITY_ADDTAG_M     0x1aecd0UL
#define DST_OFF_DB_ENTITY_REMOVETAG_M  0x1aedd0UL
#define DST_OFF_DB_ENTITY_ISAWAKE_M    0x1af350UL
#define DST_OFF_DB_ENTITY_HASTAG_M     0x1af770UL
#define DST_OFF_DB_ENTITY_ISVISIBLE_M  0x1af230UL
#define DST_OFF_DB_EMPTY_STR_PTR       0x531be0UL
#define DST_OFF_DB_HASHSTR_CTOR_REG    0x3577a0UL
#define DST_OFF_DB_TAGSET_ADD          0x3463f0UL
#define DST_OFF_DB_TAGSET_REMOVE       0x346230UL

#define DST_OFF_DB_SIM_THUNK           0x1ca590UL
#define DST_OFF_DB_SIM_CN              0x52d6c0UL
#define DST_OFF_DB_SIM_GETTICK         0x52bbe0UL
#define DST_OFF_DB_SIM_GETSTEP         0x52bc20UL
#define DST_OFF_DB_SIM_GETTICKTIME     0x52bc40UL
#define DST_OFF_DB_SIM_GETTICK_M       0x1c9420UL
#define DST_OFF_DB_SIM_GETSTEP_M       0x1c93f0UL
#define DST_OFF_DB_SIM_GETTICKTIME_M   0x1c9390UL
#define DST_OFF_DB_TICK_TIME_F64       0x448df0UL

#define DST_OFF_DB_PHYSICS_THUNK       0x12c0b0UL
#define DST_OFF_DB_PHYSICS_CN          0x529900UL
#define DST_OFF_DB_PHYSICS_SETMVEL     0x529320UL
#define DST_OFF_DB_PHYSICS_SETMVELOVR  0x529360UL
#define DST_OFF_DB_PHYSICS_CLRMVELOVR  0x529380UL
#define DST_OFF_DB_PHYSICS_GETMSPD     0x5293c0UL
#define DST_OFF_DB_PHYSICS_STOP        0x529400UL
#define DST_OFF_DB_PHYSICS_TELEPORT    0x529580UL
#define DST_OFF_DB_PHYSICS_SETCMASK    0x5296a0UL
#define DST_OFF_DB_PHYSICS_COLLWITH    0x529740UL
#define DST_OFF_DB_PHYSICS_CLRCOLLWITH 0x529760UL
#define DST_OFF_DB_PHYSICS_CLRCMASK    0x529780UL
#define DST_OFF_DB_PHYSICS_SETMVEL_M   0x12d0e0UL
#define DST_OFF_DB_PHYSICS_SETMVELOVR_M 0x12f0d0UL
#define DST_OFF_DB_PHYSICS_CLRMVELOVR_M 0x12f290UL
#define DST_OFF_DB_PHYSICS_GETMSPD_M   0x130390UL
#define DST_OFF_DB_PHYSICS_STOP_M      0x12d2a0UL
#define DST_OFF_DB_PHYSICS_TELEPORT_M  0x12e4a0UL
#define DST_OFF_DB_PHYSICS_SETCMASK_M  0x12ef50UL
#define DST_OFF_DB_PHYSICS_COLLWITH_M  0x12ec90UL
#define DST_OFF_DB_PHYSICS_CLRCOLLWITH_M 0x12edf0UL
#define DST_OFF_DB_PHYSICS_CLRCMASK_M  0x12f9f0UL
#define DST_OFF_DB_PHYSICS_SETMVEL_FN  0x128d20UL
#define DST_OFF_DB_PHYSICS_GETMSPD_FN  0x12ada0UL
#define DST_OFF_DB_PHYSICS_STOP_FN     0x128ab0UL
#define DST_OFF_DB_PHYSICS_SETMVELOVR_FN 0x128da0UL
#define DST_OFF_DB_PHYSICS_CLRMVELOVR_FN 0x128dd0UL
#define DST_OFF_DB_PHYSICS_TELEPOST_FN 0x128740UL
#define DST_OFF_DB_PHYSICS_SETCMASK_FN 0x129340UL

#define DST_OFF_DB_ENTITY_SHOW         0x52b840UL
#define DST_OFF_DB_ENTITY_HIDE         0x52b860UL
#define DST_OFF_DB_ENTITY_SETPRISTINE  0x52ba00UL
#define DST_OFF_DB_ENTITY_SHOW_M       0x1af150UL
#define DST_OFF_DB_ENTITY_HIDE_M       0x1af1c0UL
#define DST_OFF_DB_ENTITY_SETPRISTINE_M 0x1afc80UL
#define DST_OFF_DB_ENTITY_SETVIS_FN    0x1aa0e0UL

#define DST_OFF_DB_ANIM_THUNK          0x0cd990UL
#define DST_OFF_DB_ANIM_CN             0x526ba0UL
#define DST_OFF_DB_ANIM_ANIMDONE       0x525f20UL
#define DST_OFF_DB_ANIM_ISCURANIM      0x526760UL
#define DST_OFF_DB_ANIM_ANIMDONE_M     0x0d3d10UL
#define DST_OFF_DB_ANIM_ISCURANIM_M    0x0d42a0UL
#define DST_OFF_DB_ANIM_ANIMDONE_FN    0x0b3560UL

#define DST_OFF_DB_MAP_THUNK           0x10eb00UL
#define DST_OFF_DB_MAP_CN              0x5291a0UL
#define DST_OFF_DB_MAP_GETTILEATPT     0x528620UL
#define DST_OFF_DB_MAP_ISVISGNDATPT    0x528c00UL
#define DST_OFF_DB_MAP_GETTILEATPT_M   0x10e9e0UL
#define DST_OFF_DB_MAP_ISVISGNDATPT_M  0x113870UL
#define DST_OFF_DB_MAP_GETTILEATPT_FN  0x0e6f30UL
#define DST_OFF_DB_MAP_ISVISGNDATPT_FN 0x0e7550UL

/* Opt 14: cSimulation::FixedUpdate backlog pacing */
#define DST_OFF_SIM_FIXED_UPDATE       0x1a2b50UL
#define DST_OFF_SIM_CALL_LUA           0x1a03a0UL

/* Opt 15: RakNet::ReplicaManager3::ReferenceInternal O(1) fast-path */
#define DST_OFF_RM3_REF_INTERNAL       0x30d8f0UL
#define DST_OFF_RM3_REF_SCAN           0x30d910UL
#define DST_OFF_RM3_REF_SCAN_CONT      0x30d917UL
#define DST_OFF_RM3_REF_NOT_FOUND      0x30d950UL

/* Opt 16: cEntityManager mAwakeEntities O(1) index */
#define DST_OFF_EM_CLEAR               0x1b1ee0UL
#define DST_OFF_EM_SET_SLEEPING        0x1bb1a0UL
#define DST_OFF_EM_SLEEP_SCAN          0x1bb1f4UL
#define DST_OFF_EM_SLEEP_REMOVED       0x1bb24dUL
#define DST_OFF_EM_WAKE_SCAN           0x1bb3f0UL
#define DST_OFF_EM_WAKE_ADDED          0x1bb440UL
#define DST_OFF_EM_SLEEP_DONE          0x1bb50aUL
#define DST_OFF_EM_FLUSH_AWAKE_SCAN    0x1b9ad5UL
#define DST_OFF_EM_FLUSH_AWAKE_DONE    0x1b9b54UL

/* Opt 17: Zero-copy SpatialHash iteration & Sim::FindEntities rawgeti/gather */
#define DST_OFF_EM_FIND_ENT_COPY       0x1be95cUL
#define DST_OFF_EM_FIND_ENT_POST_DEL   0x1beba7UL
#define DST_OFF_EM_SLEEP_CHECK_COPY    0x1b6f52UL
#define DST_OFF_SIM_FIND_ENT_CREATE    0x1ce89eUL
#define DST_OFF_SIM_FIND_ENT_FILL      0x1ce8b9UL
#define DST_OFF_SIM_FIND_ENT_AFTER     0x1ce932UL

/* Opt 18: cPhysicsComponent deferred broadphase registration */
#define DST_OFF_PHYS_ADD_TO_WORLD      0x128f40UL
#define DST_OFF_PHYS_REM_FROM_WORLD    0x128fc0UL
#define DST_OFF_PHYS_UPDATE_ACTIVE     0x1294e0UL
#define DST_OFF_PHYS_VTBL              0x518408UL
#define DST_OFF_PHYS_DTOR              0x129ad0UL
#define DST_OFF_PHYS_DEL_DTOR          0x129c80UL
#define DST_OFF_PHYS_WORLD_UPDATE      0x1bfa00UL

/* Opt 20A: cPhysicsComponent::UpdateActiveState OnPhysicsWake fast-skip */
#define DST_OFF_PHYS_WAKE_SITE         0x1295c8UL
#define DST_OFF_PHYS_WAKE_SKIP_RET     0x12953fUL
#define DST_OFF_PHYS_WAKE_CONT         0x129569UL
#define DST_OFF_STR_ON_PHYSICS_WAKE    0x4454b4UL

/* Opt 20C: Lua-only OnEntityWake FIFO burst pacing (cEntity::SetSleeping + WallUpdate) */
#define DST_OFF_ENT_SETSLEEP_RET       0x1aa6e9UL
#define DST_OFF_ENT_SLEEP_BRANCH       0x1aa750UL
#define DST_OFF_ENT_WAKE_BRANCH        0x1aa787UL
#define DST_OFF_ENT_LUA_CALL_TAIL      0x1aa78eUL
#define DST_OFF_STR_ON_ENTITY_SLEEP    0x448e50UL
#define DST_OFF_STR_ON_ENTITY_WAKE     0x448e5eUL
#define DST_OFF_EM_WALL_UPDATE         0x1b7300UL

/* Opt 21: Bullet physics narrowphase, broadphase SSE2, getAabb SSE2, fat-AABB skip */
#define DST_OFF_BT_CC_VTBL             0x51cb00UL
#define DST_OFF_BT_CC_DTOR             0x3c7cf0UL
#define DST_OFF_BT_CC_DEL_DTOR         0x3c7d50UL
#define DST_OFF_BT_CC_PROCESS          0x3c7d70UL
#define DST_OFF_BT_CC_GET_MANIFOLDS    0x3c71c0UL

#define DST_OFF_BT_COMP_VTBL           0x51c9b0UL
#define DST_OFF_BT_COMP_DTOR           0x3c4010UL
#define DST_OFF_BT_COMP_DEL_DTOR       0x3c4050UL
#define DST_OFF_BT_COMP_PROCESS        0x3c4620UL
#define DST_OFF_BT_COMP_GET_MANIFOLDS  0x3c3780UL

#define DST_OFF_BT_ALIGNED_ALLOC       0x362de0UL
#define DST_OFF_BT_ALIGNED_FREE        0x362e00UL
#define DST_OFF_BT_MANIFOLD_REFRESH    0x380970UL
#define DST_OFF_BT_CONVEX_GET_MARGIN   0x383a10UL
#define DST_OFF_BT_CONCAVE_GET_MARGIN  0x383a30UL

#define DST_OFF_BT_DBVT_VTBL           0x51c6b0UL
#define DST_OFF_BT_DBVT_COLLIDE_SITE   0x394b18UL
#define DST_OFF_BT_DBVT_COLLIDE_DONE   0x39496dUL

#define DST_OFF_BT_CAPSULE_GET_AABB_SL 0x522400UL
#define DST_OFF_BT_CAPSULE_GET_AABB_FN 0x39da00UL
#define DST_OFF_BT_TRIMESH_GET_AABB_S1 0x522740UL
#define DST_OFF_BT_TRIMESH_GET_AABB_S2 0x5230a0UL
#define DST_OFF_BT_TRIMESH_GET_AABB_FN 0x3d9450UL

#define DST_OFF_BT_UPD_SINGLE_AABB     0x388200UL
#define DST_OFF_BT_CONTACT_THRESH_F32  0x531c88UL
#define DST_OFF_BT_MAX_DIAG_SQ_F32     0x46e638UL

/* Opt 22: cTransform::UpdateMatrices & Matrix4x4::Inverse */
#define DST_OFF_TRANSFORM_UPD_MAT      0x150420UL
#define DST_OFF_ENT_GET_WORLD_MAT      0x1aa470UL
#define DST_OFF_ENT_GET_WORLD_INV_MAT  0x1aa4a0UL
#define DST_OFF_ENT_UPD_CACHED_POS     0x1aa4d0UL
#define DST_OFF_EM_MARK_SLEEP_DIRTY    0x1b2ab0UL
#define DST_OFF_SCENENODE_SET_MAT      0x0998e0UL
#define DST_OFF_MAT4_MUL_VEC3          0x0827b0UL
#define DST_OFF_VEC3_ZERO              0x5db170UL
#define DST_OFF_MAT4_INV               0x0b5ba0UL

/* Opt 23: cTagSet::HasTag & RakNet::BitStream::WriteBits */
#define DST_OFF_TAGSET_HAS_TAG         0x345fb0UL

/* Opt 24: cEntityManager::AttachComponent & operator new */
#define DST_OFF_EM_ATTACH_COMP         0x1b40f0UL
#define DST_OFF_OP_NEW                 0x324080UL

#define DST_OFF_DB_NV_FLOAT_THUNK      0x18f610UL
#define DST_OFF_DB_NV_FLOAT_CN         0x52b480UL
#define DST_OFF_DB_NV_FLOAT_SET_REG    0x52b420UL
#define DST_OFF_DB_NV_FLOAT_VAL_REG    0x52b440UL

#define DST_OFF_DB_NV_BYTE_THUNK       0x18f720UL
#define DST_OFF_DB_NV_BYTE_CN          0x52b3e0UL
#define DST_OFF_DB_NV_BYTE_SET_REG     0x52b380UL
#define DST_OFF_DB_NV_BYTE_VAL_REG     0x52b3a0UL

#define DST_OFF_DB_NV_SHORT_THUNK      0x18f830UL
#define DST_OFF_DB_NV_SHORT_CN         0x52b340UL
#define DST_OFF_DB_NV_SHORT_SET_REG    0x52b2e0UL
#define DST_OFF_DB_NV_SHORT_VAL_REG    0x52b300UL

#define DST_OFF_DB_NV_USHORT_THUNK     0x18f940UL
#define DST_OFF_DB_NV_USHORT_CN        0x52b2a0UL
#define DST_OFF_DB_NV_USHORT_SET_REG   0x52b240UL
#define DST_OFF_DB_NV_USHORT_VAL_REG   0x52b260UL

#define DST_OFF_DB_NV_INT_THUNK        0x18fa50UL
#define DST_OFF_DB_NV_INT_CN           0x52b200UL
#define DST_OFF_DB_NV_INT_SET_REG      0x52b1a0UL
#define DST_OFF_DB_NV_INT_VAL_REG      0x52b1c0UL

#define DST_OFF_DB_NV_UINT_THUNK       0x18fb60UL
#define DST_OFF_DB_NV_UINT_CN          0x52b160UL
#define DST_OFF_DB_NV_UINT_SET_REG     0x52b100UL
#define DST_OFF_DB_NV_UINT_VAL_REG     0x52b120UL

#define DST_OFF_DB_NV_BOOL_THUNK       0x18fc70UL
#define DST_OFF_DB_NV_BOOL_CN          0x52b0c0UL
#define DST_OFF_DB_NV_BOOL_SET_REG     0x52b060UL
#define DST_OFF_DB_NV_BOOL_VAL_REG     0x52b080UL

#define DST_OFF_DB_NV_HASH_THUNK       0x18fd80UL
#define DST_OFF_DB_NV_HASH_CN          0x52b020UL
#define DST_OFF_DB_NV_HASH_SET_REG     0x52afc0UL
#define DST_OFF_DB_NV_HASH_VAL_REG     0x52afe0UL

#define DST_OFF_DB_NV_TINYBYTE_THUNK   0x1901c0UL
#define DST_OFF_DB_NV_TINYBYTE_CN      0x52ada0UL
#define DST_OFF_DB_NV_TINYBYTE_SET_REG 0x52ad40UL
#define DST_OFF_DB_NV_TINYBYTE_VAL_REG 0x52ad60UL

#define DST_OFF_DB_NV_SMBYTE_THUNK     0x1902d0UL
#define DST_OFF_DB_NV_SMBYTE_CN        0x52ad00UL
#define DST_OFF_DB_NV_SMBYTE_SET_REG   0x52aca0UL
#define DST_OFF_DB_NV_SMBYTE_VAL_REG   0x52acc0UL

/* Opt 25: Fast StringHash, single-pass RegisterNetVar, fast cNetVar ctor */
#define DST_OFF_STRING_HASH            0x34bbf0UL
#define DST_OFF_NETVAR_CTOR            0x195e10UL
#define DST_OFF_NETVAR_BASE_VTBL       0x51fe28UL
#define DST_OFF_RBTREE_INS_REBAL       0x040ad0UL
#define DST_OFF_STR_M_REPLACE          0x03ff90UL

/* Opt 26: cSimulation::Update per-frame JIT budget reset */
#define DST_OFF_SIM_UPDATE             0x1a3100UL

/* Opt 27: Direct-Bridge Expansion Round 2 (Build 765779 LuaLunar RVAs) */
#define DST_OFF_DB_TRANSFORM_SETSCALE    0x525420UL
#define DST_OFF_DB_TRANSFORM_SETNOFACED  0x525480UL
#define DST_OFF_DB_TRANSFORM_SET2FACED   0x5254a0UL
#define DST_OFF_DB_TRANSFORM_SET4FACED   0x5254c0UL
#define DST_OFF_DB_TRANSFORM_SET6FACED   0x5254e0UL
#define DST_OFF_DB_TRANSFORM_SET8FACED   0x525500UL
#define DST_OFF_DB_TRANSFORM_SETSCALE_M  0x0ac840UL
#define DST_OFF_DB_TRANSFORM_SETNOF_M    0x0ad0f0UL
#define DST_OFF_DB_TRANSFORM_SET2F_M     0x0ad390UL
#define DST_OFF_DB_TRANSFORM_SET4F_M     0x0ad4d0UL
#define DST_OFF_DB_TRANSFORM_SET6F_M     0x0ad240UL
#define DST_OFF_DB_TRANSFORM_SET8F_M     0x0ad8c0UL
#define DST_OFF_DB_TRANSFORM_SETSCALE_FN 0x150de0UL
#define DST_OFF_DB_TRANSFORM_SETFACED_FN 0x151250UL

#define DST_OFF_DB_PHYSICS_GETRADIUS     0x5294a0UL
#define DST_OFF_DB_PHYSICS_SETMASS       0x529500UL
#define DST_OFF_DB_PHYSICS_SETCGROUP     0x529720UL
#define DST_OFF_DB_PHYSICS_SETFRIC       0x5297a0UL
#define DST_OFF_DB_PHYSICS_SETREST       0x5297c0UL
#define DST_OFF_DB_PHYSICS_SETDAMP       0x5297e0UL
#define DST_OFF_DB_PHYSICS_GETRADIUS_M   0x12fc90UL
#define DST_OFF_DB_PHYSICS_SETMASS_M     0x12d680UL
#define DST_OFF_DB_PHYSICS_SETCGROUP_M   0x12d530UL
#define DST_OFF_DB_PHYSICS_SETFRIC_M     0x12e660UL
#define DST_OFF_DB_PHYSICS_SETREST_M     0x12e1e0UL
#define DST_OFF_DB_PHYSICS_SETDAMP_M     0x12d7d0UL
#define DST_OFF_DB_PHYSICS_SETMASS_FN    0x129020UL
#define DST_OFF_DB_PHYSICS_SETCGROUP_FN  0x129450UL
#define DST_OFF_DB_PHYSICS_SETFRIC_FN    0x128f00UL
#define DST_OFF_DB_PHYSICS_SETREST_FN    0x128eb0UL
#define DST_OFF_DB_PHYSICS_SETDAMP_FN    0x12ad90UL

#define DST_OFF_DB_ANIM_PLAYANIM         0x525da0UL
#define DST_OFF_DB_ANIM_SETBUILD         0x525dc0UL
#define DST_OFF_DB_ANIM_SETBANK          0x525e20UL
#define DST_OFF_DB_ANIM_SETLAYER         0x525e60UL
#define DST_OFF_DB_ANIM_PUSHANIM         0x525f40UL
#define DST_OFF_DB_ANIM_PAUSE            0x525fe0UL
#define DST_OFF_DB_ANIM_RESUME           0x526000UL
#define DST_OFF_DB_ANIM_SETPERCENT       0x526020UL
#define DST_OFF_DB_ANIM_SETTIME          0x526100UL
#define DST_OFF_DB_ANIM_SETDTMUL         0x526140UL
#define DST_OFF_DB_ANIM_OVRSYM           0x5261a0UL
#define DST_OFF_DB_ANIM_CLROVRSYM        0x526260UL
#define DST_OFF_DB_ANIM_SETFINOFS        0x5262e0UL
#define DST_OFF_DB_ANIM_SETSORTORD       0x526300UL
#define DST_OFF_DB_ANIM_SETORIENT        0x5263a0UL
#define DST_OFF_DB_ANIM_CLRBLOOM         0x5266a0UL
#define DST_OFF_DB_ANIM_SETBLOOM         0x5266c0UL
#define DST_OFF_DB_ANIM_SETHAUNT         0x526720UL
#define DST_OFF_DB_ANIM_PLAYANIM_M       0x0d6e90UL
#define DST_OFF_DB_ANIM_SETBUILD_M       0x0cfa40UL
#define DST_OFF_DB_ANIM_SETBANK_M        0x0d02f0UL
#define DST_OFF_DB_ANIM_SETLAYER_M       0x0d1910UL
#define DST_OFF_DB_ANIM_PUSHANIM_M       0x0d6c90UL
#define DST_OFF_DB_ANIM_PAUSE_M          0x0d4990UL
#define DST_OFF_DB_ANIM_RESUME_M         0x0d4160UL
#define DST_OFF_DB_ANIM_SETPERCENT_M     0x0d1a60UL
#define DST_OFF_DB_ANIM_SETTIME_M        0x0d0040UL
#define DST_OFF_DB_ANIM_SETDTMUL_M       0x0d2d50UL
#define DST_OFF_DB_ANIM_OVRSYM_M         0x0d7810UL
#define DST_OFF_DB_ANIM_CLROVRSYM_M      0x0cfd60UL
#define DST_OFF_DB_ANIM_SETFINOFS_M      0x0d2360UL
#define DST_OFF_DB_ANIM_SETSORTORD_M     0x0d2090UL
#define DST_OFF_DB_ANIM_SETORIENT_M      0x0cea50UL
#define DST_OFF_DB_ANIM_CLRBLOOM_M       0x0cd950UL
#define DST_OFF_DB_ANIM_SETBLOOM_M       0x0cf4f0UL
#define DST_OFF_DB_ANIM_SETHAUNT_M       0x0cf640UL
#define DST_OFF_DB_ANIM_PLAYANIM_FN      0x0b31f0UL
#define DST_OFF_DB_ANIM_SETBUILD_FN      0x0b2da0UL
#define DST_OFF_DB_ANIM_SETBANK_FN       0x0b3260UL
#define DST_OFF_DB_ANIM_SETLAYER_FN      0x0b2a40UL
#define DST_OFF_DB_ANIM_PUSHANIM_FN      0x0b7570UL
#define DST_OFF_DB_ANIM_PAUSERES_FN      0x0b4590UL
#define DST_OFF_DB_ANIM_SETPERCENT_FN    0x0b3890UL
#define DST_OFF_DB_ANIM_SETTIME_FN       0x0b37b0UL
#define DST_OFF_DB_ANIM_SETDTMUL_FN      0x0b5280UL
#define DST_OFF_DB_ANIM_OVRSYM_FN        0x0b1560UL
#define DST_OFF_DB_ANIM_CLROVRSYM_FN     0x0b2720UL
#define DST_OFF_DB_ANIM_SETFINOFS_FN     0x0b38e0UL
#define DST_OFF_DB_ANIM_SETSORTORD_FN    0x0b4670UL
#define DST_OFF_DB_ANIM_SETORIENT_FN     0x0b4a00UL
#define DST_OFF_DB_ANIM_SETBLOOM_FN      0x0b4840UL
#define DST_OFF_DB_ANIM_SETHAUNT_FN      0x0b4730UL

#define DST_OFF_DB_SOUND_THUNK           0x0fa950UL
#define DST_OFF_DB_SOUND_CN              0x527ce0UL
#define DST_OFF_DB_SOUND_KILL            0x527b80UL
#define DST_OFF_DB_SOUND_KILLALL         0x527ba0UL
#define DST_OFF_DB_SOUND_PLAY            0x527bc0UL
#define DST_OFF_DB_SOUND_KILL_M          0x0fabc0UL
#define DST_OFF_DB_SOUND_KILLALL_M       0x0fb020UL
#define DST_OFF_DB_SOUND_PLAY_M          0x0fb790UL
#define DST_OFF_DB_SOUND_KILL_FN         0x0ef2e0UL
#define DST_OFF_DB_SOUND_KILLALL_FN      0x0efb60UL
#define DST_OFF_DB_SOUND_PLAY1_FN        0x0ee630UL

#define DST_OFF_DB_DYNSHAD_THUNK         0x154fd0UL
#define DST_OFF_DB_DYNSHAD_CN            0x52a380UL
#define DST_OFF_DB_DYNSHAD_SETSIZE       0x52a320UL
#define DST_OFF_DB_DYNSHAD_ENABLE        0x52a340UL
#define DST_OFF_DB_DYNSHAD_SETSIZE_M     0x155140UL
#define DST_OFF_DB_DYNSHAD_ENABLE_M      0x1551a0UL
#define DST_OFF_DB_DYNSHAD_SETSIZE_FN    0x147f60UL

#define DST_OFF_DB_LIGHT_THUNK           0x0fec20UL
#define DST_OFF_DB_LIGHT_CN              0x527ee0UL
#define DST_OFF_DB_LIGHT_ENABLE          0x527d00UL
#define DST_OFF_DB_LIGHT_SETRADIUS       0x527d40UL
#define DST_OFF_DB_LIGHT_SETFALLOFF      0x527da0UL
#define DST_OFF_DB_LIGHT_SETINTENS       0x527de0UL
#define DST_OFF_DB_LIGHT_SETCOLOUR       0x527e20UL
#define DST_OFF_DB_LIGHT_ENABLE_M        0x0ff3e0UL
#define DST_OFF_DB_LIGHT_SETRADIUS_M     0x0feff0UL
#define DST_OFF_DB_LIGHT_SETFALLOFF_M    0x0ff140UL
#define DST_OFF_DB_LIGHT_SETINTENS_M     0x0ff290UL
#define DST_OFF_DB_LIGHT_SETCOLOUR_M     0x0ff7d0UL
#define DST_OFF_DB_LIGHT_ENABLE_FN       0x13fcd0UL
#define DST_OFF_DB_LIGHT_SETRADIUS_FN    0x13fee0UL
#define DST_OFF_DB_LIGHT_SETFALLOFF_FN   0x13ff10UL
#define DST_OFF_DB_LIGHT_SETINTENS_FN    0x13ff40UL
#define DST_OFF_DB_LIGHT_SETCOLOUR_FN    0x13fe00UL

#define DST_OFF_DB_MINIMAP_THUNK         0x0da290UL
#define DST_OFF_DB_MINIMAP_CN            0x526d60UL
#define DST_OFF_DB_MINIMAP_SETICON       0x526c20UL
#define DST_OFF_DB_MINIMAP_SETPRIO       0x526c60UL
#define DST_OFF_DB_MINIMAP_SETICON_M     0x0db2e0UL
#define DST_OFF_DB_MINIMAP_SETPRIO_M     0x0d9de0UL
#define DST_OFF_DB_MINIMAP_SETICON_FN    0x0dcf40UL

/* Opt 28: SetShape skip btDbvt + Bullet solver m_numIterations + SpawnPrefabFromSim */
#define DST_OFF_SETSHAPE_DBVT_SITE       0x12a420UL
#define DST_OFF_BT_DBVT_CTOR             0x3962b0UL
#define DST_OFF_BT_DBVT_INSERT           0x3963c0UL
#define DST_OFF_BT_SOLVER_ITERS_SITE     0x366cc3UL
#define DST_OFF_SIM_SPAWN_PREFAB         0x1a1eb0UL
#define DST_OFF_ENT_POST_SPAWN_FN        0x1a9d00UL
#define DST_OFF_LUAL_CHECKINTEGER        0x42ea00UL

/* Opt 29: O(1) cNode::AddChild / RemoveChild / ~cNode */
#define DST_OFF_CNODE_DTOR               0x099700UL
#define DST_OFF_CNODE_MARK_DIRTY         0x099850UL
#define DST_OFF_CNODE_INIT               0x0998b0UL
#define DST_OFF_CNODE_CTOR               0x099990UL
#define DST_OFF_CNODE_VEC_REALLOC        0x099df0UL
#define DST_OFF_CNODE_ADD_CHILD          0x09a970UL
#define DST_OFF_CNODE_REMOVE_CHILD       0x09aaa0UL
#define DST_OFF_CNODE_VTBL               0x5166e0UL
#define DST_OFF_OP_DELETE                0x324110UL

/* Opt 30: O(1) RakNet::NetworkIDManager */
#define DST_OFF_NETIDOBJ_GET_ID          0x2e6780UL
#define DST_OFF_NETIDMGR_DTOR            0x2e8a80UL
#define DST_OFF_NETIDMGR_DEL_DTOR        0x2e8a90UL
#define DST_OFF_NETIDMGR_CTOR            0x2e8aa0UL
#define DST_OFF_NETIDMGR_GET_OBJ         0x2e8b00UL
#define DST_OFF_NETIDMGR_GET_NEW_ID      0x2e8b60UL
#define DST_OFF_NETIDMGR_TRACK           0x2e8c70UL
#define DST_OFF_NETIDMGR_STOP_TRACK      0x2e8cd0UL
#define DST_OFF_NETIDMGR_VTBL            0x51b0f0UL

/* Opt 32: Fast cEntity::CreateSceneNode */
#define DST_OFF_ENT_CREATE_SCENENODE     0x1aa110UL

/* Opt 34: Fast Entity:AddNetwork, ReplicaManager bulk QueryReplicaList,
   cNetworkComponent ctor, and dense net_ushortarray:set */
#define DST_OFF_OL_REMOVE_AT_INDEX       0x26ee00UL
#define DST_OFF_QRL_PUSH_OUT             0x26f400UL
#define DST_OFF_QRL_SKIP_DEFAULT_VFN     0x24b300UL
#define DST_OFF_QRL_QDEST_DEFAULT_VFN    0x0e3460UL
#define DST_OFF_QRL_FILE_STR             0x45a648UL
#define DST_OFF_OP_DEL_ARR               0x324140UL
#define DST_OFF_NETCOMP_CTOR             0x0e48a0UL
#define DST_OFF_NETCOMP_VTBL             0x51edf0UL
#define DST_OFF_NETCOMP_TYPEID           0x64d5c3eeU
#define DST_OFF_NETCOMP_GUID_DEFAULT     0x5e4690UL
#define DST_OFF_NETCOMP_ADDR_DEFAULT     0x580280UL
#define DST_OFF_ENT_ADD_NETWORK          0x0f5620UL
#define DST_OFF_ENT_COMP_PROXY_VTBL      0x517998UL
#define DST_OFF_ENT_ATTACH_COMP          0x1b40f0UL
#define DST_OFF_ENT_COMPLIST_PUSH        0x0a5980UL
#define DST_OFF_MUTEX_LOCK               0x32cb00UL
#define DST_OFF_MUTEX_UNLOCK             0x32cb10UL
#define DST_OFF_NET_PROXY_COUNTER        0x580344UL
#define DST_OFF_LUA_PUSH_UDATA           0x4215c0UL

/* Opt 35: Direct-Bridge Round 3 (+37 Verified Leaf Intrinsics: 93 -> 130) +
   AnimState SetAddColour / SetMultColour fast-path hooks */
#define DST_OFF_DB_ENTITY_SETCANSLEEP    0x52b900UL
#define DST_OFF_DB_ENTITY_SETINLIMBO     0x52b8a0UL
#define DST_OFF_DB_ENTITY_SETCLICKABLE   0x52b940UL
#define DST_OFF_DB_ENTITY_SETPREFAB      0x52b640UL
#define DST_OFF_DB_ENTITY_SETAABB        0x52b620UL
#define DST_OFF_DB_ENTITY_SETCANSLEEP_M  0x1aef40UL
#define DST_OFF_DB_ENTITY_SETINLIMBO_M   0x1aefd0UL
#define DST_OFF_DB_ENTITY_SETCLICKABLE_M 0x1af050UL
#define DST_OFF_DB_ENTITY_SETPREFAB_M    0x1b00b0UL
#define DST_OFF_DB_ENTITY_SETAABB_M      0x1b01e0UL
#define DST_OFF_DB_ENTITY_SETPREFAB_FN   0x1a9c30UL
#define DST_OFF_DB_ENTITY_SETAABB_FN     0x1aa040UL

#define DST_OFF_DB_TRANSFORM_GETFACING   0x525440UL
#define DST_OFF_DB_TRANSFORM_GETFROT     0x525460UL
#define DST_OFF_DB_TRANSFORM_GETSCALE    0x525400UL
#define DST_OFF_DB_TRANSFORM_UPDATE      0x525380UL
#define DST_OFF_DB_TRANSFORM_CLRHIST     0x5255e0UL
#define DST_OFF_DB_TRANSFORM_GETFACING_M 0x0aeb90UL
#define DST_OFF_DB_TRANSFORM_GETFROT_M   0x0aecf0UL
#define DST_OFF_DB_TRANSFORM_GETSCALE_M  0x0ae4c0UL
#define DST_OFF_DB_TRANSFORM_UPDATE_M    0x0ae380UL
#define DST_OFF_DB_TRANSFORM_CLRHIST_M   0x0adf90UL
#define DST_OFF_DB_TRANSFORM_GETFROT_FN  0x14f320UL
#define DST_OFF_DB_TRANSFORM_UPDATE_FN   0x150420UL
#define DST_OFF_DB_TRANSFORM_CLRHIST_FN  0x14f5d0UL

#define DST_OFF_DB_PHYSICS_ISACTIVE      0x529600UL
#define DST_OFF_DB_PHYSICS_GETMASS       0x5294e0UL
#define DST_OFF_DB_PHYSICS_GETHEIGHT     0x5294c0UL
#define DST_OFF_DB_PHYSICS_GETCMASK      0x529680UL
#define DST_OFF_DB_PHYSICS_GETCGROUP     0x529700UL
#define DST_OFF_DB_PHYSICS_GETVEL        0x529420UL
#define DST_OFF_DB_PHYSICS_GETMVEL       0x529340UL
#define DST_OFF_DB_PHYSICS_SETCOLL       0x529540UL
#define DST_OFF_DB_PHYSICS_SETTEMPM0     0x529520UL
#define DST_OFF_DB_PHYSICS_CLRHIST       0x529840UL
#define DST_OFF_DB_PHYSICS_ISACTIVE_M    0x130230UL
#define DST_OFF_DB_PHYSICS_GETMASS_M     0x12fdf0UL
#define DST_OFF_DB_PHYSICS_GETHEIGHT_M   0x12fb30UL
#define DST_OFF_DB_PHYSICS_GETCMASK_M    0x12ff50UL
#define DST_OFF_DB_PHYSICS_GETCGROUP_M   0x1300c0UL
#define DST_OFF_DB_PHYSICS_GETVEL_M      0x12f710UL
#define DST_OFF_DB_PHYSICS_GETMVEL_M     0x12f590UL
#define DST_OFF_DB_PHYSICS_SETCOLL_M     0x12e330UL
#define DST_OFF_DB_PHYSICS_SETTEMPM0_M   0x12d3e0UL
#define DST_OFF_DB_PHYSICS_CLRHIST_M     0x12dee0UL
#define DST_OFF_DB_PHYSICS_GETVEL_FN     0x12ad40UL
#define DST_OFF_DB_PHYSICS_SETCOLL_FN    0x12ac80UL
#define DST_OFF_DB_PHYSICS_SETTEMPM0_FN  0x129160UL
#define DST_OFF_DB_PHYSICS_CLRHIST_FN    0x128740UL

#define DST_OFF_DB_ANIM_HIDE             0x525f60UL
#define DST_OFF_DB_ANIM_SHOW             0x525f80UL
#define DST_OFF_DB_ANIM_HIDESYM          0x525fa0UL
#define DST_OFF_DB_ANIM_SHOWSYM          0x525fc0UL
#define DST_OFF_DB_ANIM_SETHUE           0x526080UL
#define DST_OFF_DB_ANIM_SETSAT           0x5260a0UL
#define DST_OFF_DB_ANIM_SETBRIGHT        0x5260c0UL
#define DST_OFF_DB_ANIM_SETFRAME         0x526120UL
#define DST_OFF_DB_ANIM_GETLAYER         0x525e80UL
#define DST_OFF_DB_ANIM_CLRALLOVR        0x526240UL
#define DST_OFF_DB_ANIM_HIDE_M           0x0d27a0UL
#define DST_OFF_DB_ANIM_SHOW_M           0x0d21f0UL
#define DST_OFF_DB_ANIM_HIDESYM_M        0x0d2630UL
#define DST_OFF_DB_ANIM_SHOWSYM_M        0x0d24c0UL
#define DST_OFF_DB_ANIM_SETHUE_M         0x0d12c0UL
#define DST_OFF_DB_ANIM_SETSAT_M         0x0d0bd0UL
#define DST_OFF_DB_ANIM_SETBRIGHT_M      0x0d0d20UL
#define DST_OFF_DB_ANIM_SETFRAME_M       0x0d2ea0UL
#define DST_OFF_DB_ANIM_GETLAYER_M       0x0d5700UL
#define DST_OFF_DB_ANIM_CLRALLOVR_M      0x0cfc20UL
#define DST_OFF_DB_ANIM_HIDE_FN          0x0b7610UL
#define DST_OFF_DB_ANIM_SHOW_FN          0x0b3590UL
#define DST_OFF_DB_ANIM_HIDESYM_FN       0x0b3660UL
#define DST_OFF_DB_ANIM_SHOWSYM_FN       0x0b36c0UL
#define DST_OFF_DB_ANIM_SETHUE_FN        0x0b3940UL
#define DST_OFF_DB_ANIM_SETSAT_FN        0x0b39f0UL
#define DST_OFF_DB_ANIM_SETBRIGHT_FN     0x0b3a80UL
#define DST_OFF_DB_ANIM_SETFRAME_FN      0x0b37e0UL
#define DST_OFF_DB_ANIM_CLRALLOVR_FN     0x0b2790UL
#define DST_OFF_ANIM_SETADDCOL_M         0x0d8ae0UL
#define DST_OFF_ANIM_SETMULTCOL_M        0x0d8840UL
#define DST_OFF_ANIM_SETADDCOL_FN        0x0b3e50UL
#define DST_OFF_ANIM_SETMULTCOL_FN       0x0b4050UL

#define DST_OFF_DB_LIGHT_ISENABLED       0x527d20UL
#define DST_OFF_DB_LIGHT_GETRADIUS       0x527d60UL
#define DST_OFF_DB_LIGHT_GETFALLOFF      0x527dc0UL
#define DST_OFF_DB_LIGHT_GETINTENS       0x527e00UL
#define DST_OFF_DB_LIGHT_ENCLIMOD        0x527ea0UL
#define DST_OFF_DB_LIGHT_ISENABLED_M     0x100160UL
#define DST_OFF_DB_LIGHT_GETRADIUS_M     0x100000UL
#define DST_OFF_DB_LIGHT_GETFALLOFF_M    0x0ffd40UL
#define DST_OFF_DB_LIGHT_GETINTENS_M     0x0ffbe0UL
#define DST_OFF_DB_LIGHT_ENCLIMOD_M      0x0ff530UL
#define DST_OFF_DB_LIGHT_ENCLIMOD_FN     0x13fdd0UL

#define DST_OFF_DB_SOUND_PLAYING         0x527c60UL
#define DST_OFF_DB_SOUND_PLAYING_M       0x0fb600UL
#define DST_OFF_DB_SOUND_PLAYING_FN      0x0ec2f0UL

#define DST_OFF_DB_NETWORK_THUNK         0x0f3430UL
#define DST_OFF_DB_NETWORK_CN            0x527680UL
#define DST_OFF_DB_NETWORK_GETNETID      0x527640UL
#define DST_OFF_DB_NETWORK_GETNETID_M    0x0f4300UL

/* Opt 36: Fast SimProxy::SpawnPrefab */
#define DST_OFF_SIM_PROXY_SPAWN_PREFAB   0x1d20d0UL
#define DST_OFF_RM3_REFERENCE            0x30eb20UL

/* Opt 38: Headless cEntityManager::PostUpdateComponents & SoundEmitter::PostUpdate */
#define DST_OFF_SOUND_POSTUPDATE         0x0eee60UL
#define DST_OFF_FOLLOWER_POSTUPDATE      0x0c92e0UL
#define DST_OFF_FMOD_EV_GETSTATE_PLT     0x040860UL
#define DST_OFF_FMOD_EV_RELEASE_PLT      0x03f700UL

/* Opt 39: NetVar / RB-tree Slab Pools, SetPristine Fast, QueryConstruction IsVis */
#define DST_OFF_RBTREE_MNETVARS_ERASE    0x1accc0UL
#define DST_OFF_COMP_ASNET_NULL1         0x0a4270UL
#define DST_OFF_COMP_ASNET_NULL2         0x06ea50UL
#define DST_OFF_COMP_ASNET_THIS          0x06ea40UL
#define DST_OFF_SET_PRISTINE_TAGCOPY     0x346890UL
#define DST_OFF_NETCOMP_IS_VIS_CLI       0x0e51f0UL
#define DST_OFF_NETCOMP_IS_VIS_INNER     0x0e5010UL
#define DST_OFF_RAKSTR_CTOR              0x2e6e10UL
#define DST_OFF_RAKSTR_DTOR              0x2e75d0UL

/* 15 net_* Lua constructors (0x195f30..0x196ca0) & deleting dtors (vtable[1]) */
#define DST_OFF_NV_CTOR_FLOAT            0x195f30UL
#define DST_OFF_NV_CTOR_BYTE             0x196020UL
#define DST_OFF_NV_CTOR_SHORTINT         0x196110UL
#define DST_OFF_NV_CTOR_USHORTINT        0x196200UL
#define DST_OFF_NV_CTOR_INT              0x1962f0UL
#define DST_OFF_NV_CTOR_UINT             0x1963e0UL
#define DST_OFF_NV_CTOR_BOOL             0x1964d0UL
#define DST_OFF_NV_CTOR_HASH             0x1965c0UL
#define DST_OFF_NV_CTOR_STRING           0x1966c0UL
#define DST_OFF_NV_CTOR_ENTITY           0x1967b0UL
#define DST_OFF_NV_CTOR_TINYBYTE         0x1968a0UL
#define DST_OFF_NV_CTOR_SMALLBYTE        0x196990UL
#define DST_OFF_NV_CTOR_BYTEARRAY        0x196a80UL
#define DST_OFF_NV_CTOR_USHORTARRAY      0x196b90UL
#define DST_OFF_NV_CTOR_SMALLBYTEARRAY   0x196ca0UL

#define DST_OFF_NV_DTOR1_FLOAT           0x18eb30UL
#define DST_OFF_NV_DTOR1_BYTE            0x18eb90UL
#define DST_OFF_NV_DTOR1_SHORTINT        0x18ebf0UL
#define DST_OFF_NV_DTOR1_USHORTINT       0x18ec50UL
#define DST_OFF_NV_DTOR1_INT             0x18ecb0UL
#define DST_OFF_NV_DTOR1_UINT            0x18ed10UL
#define DST_OFF_NV_DTOR1_BOOL            0x18ea10UL
#define DST_OFF_NV_DTOR1_HASH            0x18ea70UL
#define DST_OFF_NV_DTOR1_STRING          0x192180UL
#define DST_OFF_NV_DTOR1_ENTITY          0x18ead0UL
#define DST_OFF_NV_DTOR1_TINYBYTE        0x18ed70UL
#define DST_OFF_NV_DTOR1_SMALLBYTE       0x18edd0UL
#define DST_OFF_NV_DTOR1_BYTEARRAY       0x192220UL
#define DST_OFF_NV_DTOR1_USHORTARRAY     0x1921d0UL
#define DST_OFF_NV_DTOR1_SMALLBYTEARRAY  0x192380UL

#define DST_OFF_NV_CN_STRING             0x52af80UL
#define DST_OFF_NV_CN_ENTITY             0x52aee0UL
#define DST_OFF_NV_CN_BYTEARRAY          0x52ae40UL
#define DST_OFF_NV_CN_USHORTARRAY        0x52abc0UL
#define DST_OFF_NV_CN_SMALLBYTEARRAY     0x52ac60UL

#define DST_OFF_NV_CNT_FLOAT             0x580c8cUL
#define DST_OFF_NV_CNT_BYTE              0x580c88UL
#define DST_OFF_NV_CNT_SHORTINT          0x580c84UL
#define DST_OFF_NV_CNT_USHORTINT         0x580c80UL
#define DST_OFF_NV_CNT_INT               0x580c7cUL
#define DST_OFF_NV_CNT_UINT              0x580c78UL
#define DST_OFF_NV_CNT_BOOL              0x580c74UL
#define DST_OFF_NV_CNT_HASH              0x580c70UL
#define DST_OFF_NV_CNT_STRING            0x580c6cUL
#define DST_OFF_NV_CNT_ENTITY            0x580c68UL
#define DST_OFF_NV_CNT_TINYBYTE          0x580c60UL
#define DST_OFF_NV_CNT_SMALLBYTE         0x580c5cUL
#define DST_OFF_NV_CNT_BYTEARRAY         0x580c64UL
#define DST_OFF_NV_CNT_USHORTARRAY       0x580c54UL
#define DST_OFF_NV_CNT_SMALLBYTEARRAY    0x580c58UL

/* Opt 39B: Scalar net_* set_local Luna reg entries (SET_REG - 0x20, mfunc=0x39) */
#define DST_OFF_DB_NV_FLOAT_SL_REG       0x52b400UL
#define DST_OFF_DB_NV_BYTE_SL_REG        0x52b360UL
#define DST_OFF_DB_NV_SHORT_SL_REG       0x52b2c0UL
#define DST_OFF_DB_NV_USHORT_SL_REG      0x52b220UL
#define DST_OFF_DB_NV_INT_SL_REG         0x52b180UL
#define DST_OFF_DB_NV_UINT_SL_REG        0x52b0e0UL
#define DST_OFF_DB_NV_BOOL_SL_REG        0x52b040UL
#define DST_OFF_DB_NV_HASH_SL_REG        0x52afa0UL
#define DST_OFF_DB_NV_TINYBYTE_SL_REG    0x52ad20UL
#define DST_OFF_DB_NV_SMBYTE_SL_REG      0x52ac80UL

/* Opt 40: Direct-Bridge AnimState SetAddColour/SetMultColour + Fast Entity:Add* */
#define DST_OFF_DB_ANIM_SETADDCOL        0x526040UL
#define DST_OFF_DB_ANIM_SETMULTCOL       0x526060UL
#define DST_OFF_ENT_GETCOMP_BY_ID        0x1b3f10UL
#define DST_OFF_ENT_ADD_TRANSFORM        0x0af090UL
#define DST_OFF_ENT_ADD_ANIMSTATE        0x0d92a0UL
#define DST_OFF_ENT_ADD_SOUND            0x0fc270UL
#define DST_OFF_ENT_ADD_PHYSICS          0x130f50UL
#define DST_OFF_COMP_PROXY_VTBL_TR       0x516a78UL
#define DST_OFF_COMP_PROXY_VTBL_ANIM     0x5172c0UL
#define DST_OFF_COMP_PROXY_VTBL_SND      0x517a58UL
#define DST_OFF_COMP_PROXY_VTBL_PHYS     0x518508UL
#define DST_OFF_PROXY_CNT_TR             0x57ff54UL
#define DST_OFF_PROXY_CNT_ANIM           0x580174UL
#define DST_OFF_PROXY_CNT_SND            0x5803b4UL
#define DST_OFF_PROXY_CNT_PHYS           0x5806b4UL
#define DST_COMP_TYPEID_TRANSFORM        0x36e2166cu
#define DST_COMP_TYPEID_ANIMSTATE        0x1f59da00u
#define DST_COMP_TYPEID_NETWORK          0xe3406024u
#define DST_COMP_TYPEID_SOUND            0xeea70effu
#define DST_COMP_TYPEID_PHYSICS          0xea2ffc07u

/* Opt 41: Traceable SpawnPrefab wrapper + fast cEntity::PostSpawn */
#define DST_OFF_DB_SIM_SPAWNPREFAB       0x52c200UL
#define DST_OFF_COMP_POSTSPAWN_NOOP      0x06e9b0UL

/* Opt 42: Multi-Threaded Bullet Physics (narrowphase + island solver) */
#define DST_OFF_BT_DISPATCH_ALL_PAIRS    0x38d830UL
#define DST_OFF_BT_DEFAULT_NEAR_CB       0x38d440UL
#define DST_OFF_BT_NEEDS_COLLISION       0x38d930UL
#define DST_OFF_BT_MANIFOLD_RES_CTOR     0x3839e0UL
#define DST_OFF_BT_MANIFOLD_ADD_CP       0x383920UL
#define DST_OFF_BT_CONTACT_PROC_CB_PTR   0x5e6558UL
#define DST_OFF_BT_CONTACT_DEST_CB_PTR   0x5e6560UL
#define DST_OFF_BT_CONTACT_ADD_CB_PTR    0x5e6960UL
#define DST_OFF_BT_BUILD_PROC_ISLANDS    0x3829b0UL
#define DST_OFF_BT_BUILD_ISLANDS         0x382390UL
#define DST_OFF_BT_INPLACE_ISLAND_VTBL   0x51bea0UL
#define DST_OFF_BT_SOLVER_CTOR           0x374560UL
#define DST_OFF_BT_SOLVER_DTOR           0x373320UL
#define DST_OFF_BT_SOLVER_SOLVE_GROUP    0x373280UL

/* Opt 44: Zero-copy SpatialHash::QueryTwoCircles + CheckSleepers */
#define DST_OFF_SH_QUERY_TWO_CIRCLES     0x203a60UL
#define DST_OFF_CHECKSLEEPERS_COPY_SITE  0x211923UL
#define DST_OFF_SERVER_SLEEP_CB          0x274ba0UL
#define DST_OFF_NETCOMP_SET_CLIENT_BIT   0x0e4f40UL
#define DST_OFF_NETCOMP_SET_ALL_BITS     0x0e4f90UL
#define DST_OFF_SLEEP_DIST_SQ_SLEEPING   0x44980cUL
#define DST_OFF_SLEEP_DIST_SQ_AWAKE      0x449810UL
#define DST_OFF_VEC_ENT_PUSH_SLOW        0x0e5620UL

/* Opt 45: Fast AutoConstructByQuery (bulk OnLocalReference + adaptive pacing) */
#define DST_OFF_RM3_AUTOCONSTRUCT_QUERY  0x3103b0UL
#define DST_OFF_RM3_ON_LOCAL_REF         0x30f100UL
#define DST_OFF_RM3_OL_REMOVE_AT         0x30af20UL
#define DST_OFF_RM3_OL_GET_IDX           0x30c5a0UL
#define DST_OFF_RM3_CMP_REF_IDX          0x30ab50UL
#define DST_OFF_RM3_QCM_DEFAULT          0x30ab30UL
#define DST_OFF_RM3_QRL_DEFAULT          0x30ab40UL
#define DST_OFF_OP_NEW                   0x324080UL
#define DST_OFF_OP_DEL_ARR               0x324140UL

/* Round 11 (Opts 46-50) verified Build 765779 offsets */
/* Opt 46: Fast FlushPendingEntities (PostFlush, RemoveFromAwakeList, Phase D) */
#define DST_OFF_ENT_POSTFLUSH            0x1a9d90UL
#define DST_OFF_COMP_NOOP_POSTFLUSH      0x06e9c0UL
#define DST_OFF_COMP_REMOVE_AWAKE        0x1b3340UL
#define DST_OFF_COMP_ADD_AWAKE           0x1b5870UL
#define DST_OFF_EM_FLUSH_PHASE_D_SITE    0x1b9a93UL
#define DST_OFF_EM_FLUSH_PHASE_D_CONT    0x1b9a98UL
#define DST_OFF_EM_FLUSH_PHASE_D_LOOP2   0x1b9dadUL
#define DST_OFF_SH_FIND_CELL_ENT         0x1b5000UL
#define DST_OFF_SH_FIND_CELL_NODE        0x1b5cb0UL
#define DST_OFF_VEC_ERASE_ENT            0x1acec0UL
#define DST_OFF_VEC_ERASE_NODE           0x1b5d10UL
#define DST_OFF_SIM_ON_REMOVE_ENT        0x1a0950UL
#define DST_OFF_RBTREE_ERASE_REBAL       0x0406b0UL

/* Opt 48: Bullet MT v2 (btCC::removeChildAlgorithms + substep cap constants) */
#define DST_OFF_BT_CC_REMOVE_CHILDREN    0x3c7c70UL
#define DST_OFF_FLOAT_ZERO               0x442054UL
#define DST_OFF_FLOAT_DT_30HZ            0x43f4c4UL
#define DST_OFF_FLOAT_DT_60HZ            0x43d4bcUL

/* Opt 50: Direct-Bridge AnimState:SetRayTestOnBB */
#define DST_OFF_DB_ANIM_SETRAYTEST       0x526160UL
#define DST_OFF_DB_ANIM_SETRAYTEST_M     0x0d04d0UL
#define DST_OFF_DB_ANIM_SETRAYTEST_FN    0x0b5260UL

/* Round 12 (Opts 51-55) verified Build 765779 offsets */
/* Opt 51B: RM3::Dereference + Connection_RM3::DereferenceFromConstructedList */
#define DST_OFF_RM3_DEREFERENCE          0x30c7f0UL
#define DST_OFF_RM3_DEREF_CONSTRUCTED    0x30c670UL
#define DST_OFF_NETCOMP_VTBL             0x51edf0UL

/* Opt 53D: net_ushortarray Luna thunk, set/set_local regs, dtor0 & Deserialize */
#define DST_OFF_DB_NV_USHORTARR_THUNK    0x1904f0UL
#define DST_OFF_DB_NV_USHORTARR_SL_REG   0x52ab40UL
#define DST_OFF_DB_NV_USHORTARR_SET_REG  0x52ab60UL
#define DST_OFF_NV_DTOR0_USHORTARRAY     0x18eea0UL
#define DST_OFF_NV_DESER_USHORTARRAY     0x198190UL

/* Opt 54B/C: SimProxy::CreateEntity + EntityProxy + 5 cComponentProxy del_dtors */
#define DST_OFF_SIM_PROXY_CREATE_ENTITY  0x1ca160UL
#define DST_OFF_EM_CREATE_ENTITY         0x1b3bf0UL
#define DST_OFF_ENTITY_PROXY_COUNTER     0x580de4UL
#define DST_OFF_COMP_PROXY_DTOR1_NET     0x0f32b0UL
#define DST_OFF_COMP_PROXY_DTOR1_TR      0x0aca10UL
#define DST_OFF_COMP_PROXY_DTOR1_ANIM    0x0cd970UL
#define DST_OFF_COMP_PROXY_DTOR1_SND     0x0fa930UL
#define DST_OFF_COMP_PROXY_DTOR1_PHYS    0x12c090UL

/* Opt 55C: btCollisionWorld::updateAabbs (vtable-only in Build 765779) */
#define DST_OFF_BT_UPDATE_AABBS_FN       0x3884d0UL
#define DST_OFF_BT_CW_UPDATE_AABBS_SL1   0x51c1a0UL
#define DST_OFF_BT_CW_UPDATE_AABBS_SL2   0x521ce0UL
#define DST_OFF_BT_CW_UPDATE_AABBS_SL3   0x521e08UL

/* Round 13 (Opts 56, 57, 58, 55D) verified Build 765779 offsets */
/* Opt 57C: Batched RM3 BroadcastDestructionList & LastSerializationResult dtor */
#define DST_OFF_RM3_BCAST_DESTRUCT_LIST  0x30db40UL
#define DST_OFF_RM3_BCAST_DESTRUCT       0x30deb0UL
#define DST_OFF_RM3_LSR_DELETE           0x30aeb0UL
#define DST_OFF_NM_GET_SERVER_ADDR       0x1fe230UL
#define DST_OFF_SYSADDR_NE               0x2ec990UL
#define DST_OFF_UNASSIGNED_SYSADDR       0x580280UL

/* Opt 55D: btSequentialImpulseConstraintSolver giant-island parallel solver */
#define DST_OFF_BT_SOLVER_VTBL           0x51bfa8UL
#define DST_OFF_BT_SOLVER_SETUP          0x376fb0UL
#define DST_OFF_BT_SOLVER_ITERS          0x3731c0UL
#define DST_OFF_BT_SOLVER_FINISH         0x3735c0UL
#define DST_OFF_BT_SOLVER_ROW_GENERIC    0x374660UL
#define DST_OFF_BT_SOLVER_ROW_LOWER      0x374900UL
#define DST_OFF_BT_SOLVER_SPLIT_IMPULSE  0x374b90UL

/* Track 16B: Env-gated C++ engine sub-zone profiler offsets (STARVEJIT_DST_OPT_PROFILE_CPP=1) */
#define DST_OFF_EM_POST_UPDATE           0x1ba390UL
#define DST_OFF_EM_CHECK_SLEEPERS        0x1b6ba0UL
#define DST_OFF_BT_DBVT_CALC_PAIRS       0x394800UL
#define DST_OFF_BT_PRED_CONTACTS         0x366f60UL
#define DST_OFF_BT_CALC_ISLANDS          0x365e00UL
#define DST_OFF_BT_INTEG_TRANSFORMS      0x3662f0UL
#define DST_OFF_BT_SYNC_MOTION           0x364c90UL
#define DST_OFF_BT_SYNC_SINGLE_MOTION    0x364430UL
#define DST_OFF_PHYS_MOTION_VTBL         0x5183d8UL
#define DST_OFF_PHYS_THREADED_FLAG       0x57de40UL
#define DST_OFF_TRANSFORM_SETPOS_FN      0x150bb0UL
#define DST_OFF_BT_TRIMESH_VTBL          0x522730UL
#define DST_OFF_BT_CONVEX_CONCAVE_VTBL   0x51cce8UL

#ifndef STARVEJIT_OPT_UNIT_TEST
#define SJ_WAKE_BUDGET_DEFAULT           40
#define SJ_WAKE_HEAVY_MS_DEFAULT         12
#define SJ_WAKE_DRAIN_CAP_MS_DEFAULT     20
#endif

/* =========================================================================
** Shared state & detour / patch infrastructure
** ========================================================================= */

static uintptr_t g_opt_pie = 0;
static uint8_t *g_opt_tramp = NULL;
static size_t g_opt_tramp_used = 0;
static size_t g_opt_tramp_cap = 0;

static inline uint64_t sj_mono_ns(void)
{
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static int env_enabled_default_on(const char *name)
{
  const char *v = getenv(name);
  if (!v || !v[0]) return 1;
  return strcmp(v, "0") != 0;
}

static int env_opt_enabled(const char *opt_var, const char *no_var)
{
  const char *no = getenv(no_var);
  if (no && no[0] && strcmp(no, "0") != 0)
    return 0;
  return env_enabled_default_on(opt_var);
}

static int env_int_default(const char *name, int def_val)
{
  const char *v = getenv(name);
  char *endp = NULL;
  long parsed;
  if (!v || !v[0]) return def_val;
  parsed = strtol(v, &endp, 10);
  if (endp == v || parsed < 0) return def_val;
  if (parsed > 1000000L) parsed = 1000000L;
  return (int)parsed;
}

static uint8_t *opt_alloc_near_trampoline(uintptr_t near_addr, size_t sz)
{
  long pagesz = sysconf(_SC_PAGESIZE);
  uintptr_t step = 0x200000UL;
  uintptr_t max_off = 0x60000000UL;
  uintptr_t off;
  size_t map_sz = (sz + (size_t)pagesz - 1) & ~((size_t)pagesz - 1);

  for (off = step; off <= max_off; off += step) {
    uintptr_t candidates[2];
    int n = 0, k;
    candidates[n++] = (near_addr + off) & ~((uintptr_t)pagesz - 1);
    if (near_addr > off + 0x100000UL)
      candidates[n++] = (near_addr - off) & ~((uintptr_t)pagesz - 1);

    for (k = 0; k < n; k++) {
      void *mem = mmap((void *)candidates[k], map_sz,
                       PROT_READ | PROT_WRITE | PROT_EXEC,
                       MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
      if (mem == MAP_FAILED) continue;
      intptr_t diff = (intptr_t)((uintptr_t)mem - near_addr);
      if (diff >= -0x70000000L && diff <= 0x70000000L) {
        g_opt_tramp_cap = map_sz;
        g_opt_tramp_used = 0;
        return (uint8_t *)mem;
      }
      munmap(mem, map_sz);
    }
  }
  return NULL;
}

static uint8_t *opt_tramp_alloc(size_t n)
{
  size_t aligned = (n + 15u) & ~(size_t)15u;
  if (!g_opt_tramp || g_opt_tramp_used + aligned > g_opt_tramp_cap)
    return NULL;
  uint8_t *p = g_opt_tramp + g_opt_tramp_used;
  g_opt_tramp_used += aligned;
  return p;
}

static int opt_verify_bytes(uintptr_t rva, const uint8_t *expected, size_t len,
                            const char *name)
{
  const uint8_t *site = (const uint8_t *)(g_opt_pie + rva);
  if (memcmp(site, expected, len) != 0) {
    fprintf(stderr,
            "[StarveJIT] Engine opt skipped (%s @ 0x%lx): prologue mismatch\n",
            name, (unsigned long)rva);
    return 0;
  }
  return 1;
}

static int opt_install_dropin(uintptr_t rva, const uint8_t *expected,
                              size_t expected_len, void *hook_fn,
                              const char *name)
{
  long pagesz = sysconf(_SC_PAGESIZE);
  uint8_t *site = (uint8_t *)(g_opt_pie + rva);
  uintptr_t pstart, pend;
  uint8_t *stub;
  uintptr_t target = (uintptr_t)hook_fn;
  intptr_t rel;
  int32_t rel32;

  if (expected_len < 9 ||
      expected[0] != 0xf3 || expected[1] != 0x0f ||
      expected[2] != 0x1e || expected[3] != 0xfa)
    return 0;
  if (!opt_verify_bytes(rva, expected, expected_len, name))
    return 0;

  stub = opt_tramp_alloc(16);
  if (!stub) return 0;

  rel = (intptr_t)(stub - (site + 9));
  if (rel < INT32_MIN || rel > INT32_MAX) return 0;
  rel32 = (int32_t)rel;

  /* Trampoline stub: jmp qword ptr [rip+0]; <uint64_t target>; nop; nop */
  stub[0] = 0xff;
  stub[1] = 0x25;
  stub[2] = 0x00;
  stub[3] = 0x00;
  stub[4] = 0x00;
  stub[5] = 0x00;
  memcpy(stub + 6, &target, sizeof(target));
  stub[14] = 0x90;
  stub[15] = 0x90;

  pstart = ((uintptr_t)site) & ~((uintptr_t)pagesz - 1);
  pend = (((uintptr_t)site + 16) + (uintptr_t)pagesz - 1) & ~((uintptr_t)pagesz - 1);
  if (mprotect((void *)pstart, pend - pstart,
               PROT_READ | PROT_WRITE | PROT_EXEC) != 0)
    return 0;

  /* Preserve endbr64 at site[0..3]; patch jmp rel32 at site[4..8]. */
  site[4] = 0xe9;
  memcpy(site + 5, &rel32, sizeof(rel32));

  __builtin___clear_cache((char *)site, (char *)(site + 16));
  mprotect((void *)pstart, pend - pstart, PROT_READ | PROT_EXEC);
  return 1;
}

static int opt_install_callorig(uintptr_t rva, const uint8_t *expected,
                                size_t stolen_len, void *hook_fn,
                                void **out_orig_fn, const char *name)
{
  long pagesz = sysconf(_SC_PAGESIZE);
  uint8_t *site = (uint8_t *)(g_opt_pie + rva);
  uintptr_t pstart, pend;
  uint8_t *hook_stub, *orig_stub;
  uintptr_t target = (uintptr_t)hook_fn;
  intptr_t rel_hook, rel_back;
  int32_t rel32_hook, rel32_back;
  size_t k;

  if (stolen_len < 5 || stolen_len > 16) return 0;
  if (expected[0] != 0xf3 || expected[1] != 0x0f ||
      expected[2] != 0x1e || expected[3] != 0xfa)
    return 0;
  if (!opt_verify_bytes(rva, expected, 4 + stolen_len, name))
    return 0;

  hook_stub = opt_tramp_alloc(16);
  orig_stub = opt_tramp_alloc(32);
  if (!hook_stub || !orig_stub) return 0;

  rel_hook = (intptr_t)(hook_stub - (site + 9));
  /* orig_stub layout: [0..3] endbr64, [4..4+stolen_len-1] stolen bytes,
     [4+stolen_len..8+stolen_len] jmp rel32 back to site + 4 + stolen_len */
  rel_back = (intptr_t)((site + 4 + stolen_len) - (orig_stub + 4 + stolen_len + 5));
  if (rel_hook < INT32_MIN || rel_hook > INT32_MAX ||
      rel_back < INT32_MIN || rel_back > INT32_MAX)
    return 0;

  rel32_hook = (int32_t)rel_hook;
  rel32_back = (int32_t)rel_back;

  /* Indirect jump stub to C hook */
  hook_stub[0] = 0xff;
  hook_stub[1] = 0x25;
  hook_stub[2] = 0x00;
  hook_stub[3] = 0x00;
  hook_stub[4] = 0x00;
  hook_stub[5] = 0x00;
  memcpy(hook_stub + 6, &target, sizeof(target));
  hook_stub[14] = 0x90;
  hook_stub[15] = 0x90;

  /* Call-original stub (IBT-safe with leading endbr64) */
  memset(orig_stub, 0x90, 32);
  orig_stub[0] = 0xf3;
  orig_stub[1] = 0x0f;
  orig_stub[2] = 0x1e;
  orig_stub[3] = 0xfa;
  memcpy(orig_stub + 4, expected + 4, stolen_len);
  orig_stub[4 + stolen_len] = 0xe9;
  memcpy(orig_stub + 4 + stolen_len + 1, &rel32_back, sizeof(rel32_back));

  *out_orig_fn = (void *)orig_stub;

  pstart = ((uintptr_t)site) & ~((uintptr_t)pagesz - 1);
  pend = (((uintptr_t)site + 4 + stolen_len) + (uintptr_t)pagesz - 1) & ~((uintptr_t)pagesz - 1);
  if (mprotect((void *)pstart, pend - pstart,
               PROT_READ | PROT_WRITE | PROT_EXEC) != 0)
    return 0;

  site[4] = 0xe9;
  memcpy(site + 5, &rel32_hook, sizeof(rel32_hook));
  for (k = 9; k < 4 + stolen_len; k++)
    site[k] = 0x90;

  __builtin___clear_cache((char *)site, (char *)(site + 4 + stolen_len));
  mprotect((void *)pstart, pend - pstart, PROT_READ | PROT_EXEC);
  return 1;
}

static int opt_verify_vtable_slot(uintptr_t slot_rva, uintptr_t expected_fn_rva,
                                  const char *name)
{
  void *const *slot = (void *const *)(g_opt_pie + slot_rva);
  void *expected = (void *)(g_opt_pie + expected_fn_rva);
  if (*slot != expected) {
    fprintf(stderr,
            "[StarveJIT] Engine opt skipped (%s vtable @ 0x%lx): slot mismatch\n",
            name, (unsigned long)slot_rva);
    return 0;
  }
  return 1;
}

static int opt_patch_vtable_slot(uintptr_t slot_rva, uintptr_t expected_fn_rva,
                                 void *new_fn, void **out_old_fn,
                                 const char *name)
{
  long pagesz = sysconf(_SC_PAGESIZE);
  void **slot = (void **)(g_opt_pie + slot_rva);
  uintptr_t pstart, pend;

  if (!opt_verify_vtable_slot(slot_rva, expected_fn_rva, name))
    return 0;

  pstart = ((uintptr_t)slot) & ~((uintptr_t)pagesz - 1);
  pend = (((uintptr_t)slot + sizeof(void *)) + (uintptr_t)pagesz - 1) & ~((uintptr_t)pagesz - 1);
  if (mprotect((void *)pstart, pend - pstart, PROT_READ | PROT_WRITE) != 0)
    return 0;

  if (out_old_fn) *out_old_fn = *slot;
  *slot = new_fn;

  mprotect((void *)pstart, pend - pstart, PROT_READ);
  return 1;
}

static int opt_patch_code_byte(uintptr_t rva, uint8_t expected_old,
                               uint8_t new_byte)
{
  long pagesz = sysconf(_SC_PAGESIZE);
  uint8_t *site = (uint8_t *)(g_opt_pie + rva);
  uintptr_t pstart, pend;

  if (*site != expected_old) return 0;

  pstart = ((uintptr_t)site) & ~((uintptr_t)pagesz - 1);
  pend = (((uintptr_t)site + 1) + (uintptr_t)pagesz - 1) & ~((uintptr_t)pagesz - 1);
  if (mprotect((void *)pstart, pend - pstart,
               PROT_READ | PROT_WRITE | PROT_EXEC) != 0)
    return 0;

  *site = new_byte;
  __builtin___clear_cache((char *)site, (char *)(site + 1));
  mprotect((void *)pstart, pend - pstart, PROT_READ | PROT_EXEC);
  return 1;
}

static int opt_patch_code_bytes(uintptr_t rva, const uint8_t *expected,
                                size_t expected_len, const uint8_t *patch,
                                size_t patch_len, const char *name)
{
  long pagesz = sysconf(_SC_PAGESIZE);
  uint8_t *site = (uint8_t *)(g_opt_pie + rva);
  uintptr_t pstart, pend;

  if (patch_len == 0 || patch_len > expected_len) return 0;
  if (!opt_verify_bytes(rva, expected, expected_len, name))
    return 0;

  pstart = ((uintptr_t)site) & ~((uintptr_t)pagesz - 1);
  pend = (((uintptr_t)site + patch_len) + (uintptr_t)pagesz - 1) & ~((uintptr_t)pagesz - 1);
  if (mprotect((void *)pstart, pend - pstart,
               PROT_READ | PROT_WRITE | PROT_EXEC) != 0)
    return 0;

  memcpy(site, patch, patch_len);
  __builtin___clear_cache((char *)site, (char *)(site + patch_len));
  mprotect((void *)pstart, pend - pstart, PROT_READ | PROT_EXEC);
  return 1;
}

/* =========================================================================
** Opt 1: Dead Headless Server Render-Culling QuadTree Bypass
** ========================================================================= */

static void sj_qt_noop(void)
{
}

static uint8_t sj_qt_add_child(void *scene, void *child, uint8_t arg3)
{
  typedef uint8_t (*scene_add_base_fn)(void *, void *, uint8_t);
  uint8_t ok;
  *(uint32_t *)(g_opt_pie + DST_OFF_SCENE_ADD_COUNTER) += 1u;
  ok = ((scene_add_base_fn)(g_opt_pie + DST_OFF_SCENE_ADD_BASE))(scene, child, arg3);
  if (ok) {
    /* Preserve GetWorldMatrix (0x99bd0) fast-path invariant:
       child->qt_node (+0x90) != NULL and child->dirty (+0xc0) = 1. */
    *(void **)((uint8_t *)child + 0x90) = *(void **)((uint8_t *)scene + 0xc8);
    *((uint8_t *)child + 0xc0) = 1;
  }
  return ok;
}

static uint8_t sj_qt_remove_child(void *scene, void *child)
{
  typedef uint8_t (*scene_rem_base_fn)(void *, void *);
  uint8_t ok = ((scene_rem_base_fn)(g_opt_pie + DST_OFF_SCENE_REM_BASE))(scene, child);
  if (ok) {
    *(void **)((uint8_t *)child + 0x90) = NULL;
  }
  return ok;
}

static int install_opt_quadtree(void)
{
  static const uint8_t p_dirty[12]  = { 0xf3,0x0f,0x1e,0xfa, 0x48,0x83,0xec,0x18, 0x48,0x83,0xbe,0x90 };
  static const uint8_t p_query[12]  = { 0xf3,0x0f,0x1e,0xfa, 0x41,0x56,0x4d,0x89, 0xc6,0x41,0x55,0x49 };
  static const uint8_t p_gen[12]    = { 0xf3,0x0f,0x1e,0xfa, 0x41,0x56,0xb9,0x08, 0x00,0x00,0x00,0x41 };
  static const uint8_t p_add[12]    = { 0xf3,0x0f,0x1e,0xfa, 0x55,0x0f,0xb6,0xd2, 0x48,0x89,0xf5,0x53 };
  static const uint8_t p_rem[12]    = { 0xf3,0x0f,0x1e,0xfa, 0x41,0x54,0x55,0x48, 0x89,0xfd,0x53,0x48 };

  /* Atomic verification of all 5 entrypoints before patching any. */
  if (!opt_verify_bytes(DST_OFF_QT_MARK_DIRTY, p_dirty, sizeof(p_dirty), "qt_mark_dirty") ||
      !opt_verify_bytes(DST_OFF_QT_QUERY, p_query, sizeof(p_query), "qt_query") ||
      !opt_verify_bytes(DST_OFF_QT_GENERATE, p_gen, sizeof(p_gen), "qt_generate") ||
      !opt_verify_bytes(DST_OFF_QT_ADD_CHILD, p_add, sizeof(p_add), "qt_add_child") ||
      !opt_verify_bytes(DST_OFF_QT_REM_CHILD, p_rem, sizeof(p_rem), "qt_rem_child"))
    return 0;

  return opt_install_dropin(DST_OFF_QT_MARK_DIRTY, p_dirty, sizeof(p_dirty), (void *)sj_qt_noop, "qt_mark_dirty") &&
         opt_install_dropin(DST_OFF_QT_QUERY, p_query, sizeof(p_query), (void *)sj_qt_noop, "qt_query") &&
         opt_install_dropin(DST_OFF_QT_GENERATE, p_gen, sizeof(p_gen), (void *)sj_qt_noop, "qt_generate") &&
         opt_install_dropin(DST_OFF_QT_ADD_CHILD, p_add, sizeof(p_add), (void *)sj_qt_add_child, "qt_add_child") &&
         opt_install_dropin(DST_OFF_QT_REM_CHILD, p_rem, sizeof(p_rem), (void *)sj_qt_remove_child, "qt_rem_child");
}

/* =========================================================================
** Opt 2: Matrix4x4::Multiply Unaligned SSE2 Vectorization
** ========================================================================= */

SJ_OPT_API float *sj_mat4_mul(float *out, const float *a, const float *b)
{
  /* Row-major 4x4 multiply: out[i][j] = sum_k a[i][k] * b[k][j].
     All inputs are loaded with unaligned SSE2 loads and all 4 output rows
     are computed in registers before storing, guaranteeing 100% safety for
     out == a, out == b, out == a == b, and 4-byte-aligned callers. */
  __m128 b0 = _mm_loadu_ps(b + 0);
  __m128 b1 = _mm_loadu_ps(b + 4);
  __m128 b2 = _mm_loadu_ps(b + 8);
  __m128 b3 = _mm_loadu_ps(b + 12);

  __m128 a0 = _mm_loadu_ps(a + 0);
  __m128 a1 = _mm_loadu_ps(a + 4);
  __m128 a2 = _mm_loadu_ps(a + 8);
  __m128 a3 = _mm_loadu_ps(a + 12);

  __m128 r0 = _mm_add_ps(
      _mm_add_ps(
          _mm_add_ps(_mm_mul_ps(_mm_shuffle_ps(a0, a0, _MM_SHUFFLE(0,0,0,0)), b0),
                     _mm_mul_ps(_mm_shuffle_ps(a0, a0, _MM_SHUFFLE(1,1,1,1)), b1)),
          _mm_mul_ps(_mm_shuffle_ps(a0, a0, _MM_SHUFFLE(2,2,2,2)), b2)),
      _mm_mul_ps(_mm_shuffle_ps(a0, a0, _MM_SHUFFLE(3,3,3,3)), b3));

  __m128 r1 = _mm_add_ps(
      _mm_add_ps(
          _mm_add_ps(_mm_mul_ps(_mm_shuffle_ps(a1, a1, _MM_SHUFFLE(0,0,0,0)), b0),
                     _mm_mul_ps(_mm_shuffle_ps(a1, a1, _MM_SHUFFLE(1,1,1,1)), b1)),
          _mm_mul_ps(_mm_shuffle_ps(a1, a1, _MM_SHUFFLE(2,2,2,2)), b2)),
      _mm_mul_ps(_mm_shuffle_ps(a1, a1, _MM_SHUFFLE(3,3,3,3)), b3));

  __m128 r2 = _mm_add_ps(
      _mm_add_ps(
          _mm_add_ps(_mm_mul_ps(_mm_shuffle_ps(a2, a2, _MM_SHUFFLE(0,0,0,0)), b0),
                     _mm_mul_ps(_mm_shuffle_ps(a2, a2, _MM_SHUFFLE(1,1,1,1)), b1)),
          _mm_mul_ps(_mm_shuffle_ps(a2, a2, _MM_SHUFFLE(2,2,2,2)), b2)),
      _mm_mul_ps(_mm_shuffle_ps(a2, a2, _MM_SHUFFLE(3,3,3,3)), b3));

  __m128 r3 = _mm_add_ps(
      _mm_add_ps(
          _mm_add_ps(_mm_mul_ps(_mm_shuffle_ps(a3, a3, _MM_SHUFFLE(0,0,0,0)), b0),
                     _mm_mul_ps(_mm_shuffle_ps(a3, a3, _MM_SHUFFLE(1,1,1,1)), b1)),
          _mm_mul_ps(_mm_shuffle_ps(a3, a3, _MM_SHUFFLE(2,2,2,2)), b2)),
      _mm_mul_ps(_mm_shuffle_ps(a3, a3, _MM_SHUFFLE(3,3,3,3)), b3));

  _mm_storeu_ps(out + 0, r0);
  _mm_storeu_ps(out + 4, r1);
  _mm_storeu_ps(out + 8, r2);
  _mm_storeu_ps(out + 12, r3);
  return out;
}

static int install_opt_mat4(void)
{
  static const uint8_t p_mat4[12] = { 0xf3,0x0f,0x1e,0xfa, 0xf3,0x0f,0x10,0x66, 0x30,0xf3,0x44,0x0f };
  return opt_install_dropin(DST_OFF_MAT4_MUL, p_mat4, sizeof(p_mat4),
                            (void *)sj_mat4_mul, "mat4_mul");
}

/* =========================================================================
** Opt 3: ContactProcessedCallback Bit-Flag Fast Path
** ========================================================================= */

static uint8_t sj_contact_processed_cb(uint8_t *cp, uint8_t *body0, uint8_t *body1)
{
  typedef void (*on_phys_coll_fn)(void *sim, void *e0, void *e1,
                                  const float *posB, const float *posA,
                                  const float *normB, int32_t lifeTime);
  uint8_t *e0 = *(uint8_t **)(body0 + 0x108);
  uint8_t *e1 = *(uint8_t **)(body1 + 0x108);
  uint32_t f0, f1;
  void *sim;
  float posB[3], posA[3], normB[3];
  int32_t lifeTime;

  if (!e0 || !e1) return 0;

  /* PhysicsComponent::SetCollisionCallback (0x128e70) keeps bit 0x8
     (CF_CUSTOM_MATERIAL_CALLBACK) at btCollisionObject+0xe0 in exact sync
     with PhysicsComponent::m_hasCollisionCallback (+0xb6). */
  f0 = *(const uint32_t *)(body0 + 0xe0);
  f1 = *(const uint32_t *)(body1 + 0xe0);
  if (!((f0 | f1) & 0x8u)) return 0;

  sim = (f0 & 0x8u) ? *(void **)(e0 + 0xc8) : *(void **)(e1 + 0xc8);
  if (!sim) return 0;

  memcpy(posB, cp + 0x30, sizeof(posB));
  memcpy(posA, cp + 0x20, sizeof(posA));
  memcpy(normB, cp + 0x40, sizeof(normB));
  lifeTime = *(const int32_t *)(cp + 0x98);

  ((on_phys_coll_fn)(g_opt_pie + DST_OFF_ON_PHYS_COLL))(
      sim, e0, e1, posB, posA, normB, lifeTime);
  return 0;
}

static int install_opt_contact(void)
{
  static const uint8_t p_cb[12] = { 0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x41,0x56, 0x41,0x55,0x41,0x54 };
  return opt_install_dropin(DST_OFF_CONTACT_CB, p_cb, sizeof(p_cb),
                            (void *)sj_contact_processed_cb, "contact_cb");
}

static int g_opt_profile_cpp = 0;

static inline uint64_t sj_prof_now_ns(void)
{
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

typedef struct SjCppProfEmwu {
  uint32_t raw_n;
  uint32_t count;
  uint32_t skip_notinq;
  uint32_t skip_nopend;
  uint32_t n_inc1;
  uint32_t n_incN;
  uint32_t n_mask;
  uint32_t n_rbtree;
  uint32_t n_early_skip;
  uint32_t n_filter_calls;
  uint32_t n_filter_rc1;
  uint32_t n_filter_rc0;
  uint32_t n_filter_rcm1;
  uint32_t n_gctab_hit;
  uint32_t n_gctab_fb;
  uint32_t n_batch_fast;
  uint32_t ev_cache_cnt;
  uint32_t n_to_fire_ents;
  uint32_t n_push_ev;
  char     sample_ev[48];
  uint32_t sample_ev_cnt;
  uint64_t ns_scan;
  uint64_t ns_collect;
  uint64_t ns_filter;
  uint64_t ns_fire;
} SjCppProfEmwu;

typedef struct SjCppProfEmpu {
  int active;
  uint32_t flush_calls;
  uint32_t n_add;
  uint32_t n_rem;
  uint32_t n_postflush;
  uint32_t n_add_awake;
  uint32_t n_add_awake_fast;
  uint32_t ew_calls;
  uint32_t ew_predefer;
  uint32_t ew_skip;
  uint32_t ew_defer;
  uint32_t ew_lua;
  uint32_t pw_calls;
  uint32_t pw_skip;
  uint32_t pw_lua;
  uint32_t pd_calls;
  uint32_t pd_k;
  uint32_t pd_reps;
  uint32_t pd_top_free_tid;
  uint64_t pd_top_free_ns;
  uint32_t pu_calls;
  uint32_t pu_filter_cnt;
  uint32_t pu_top_tid[2];
  uint64_t pu_top_ns[2];
  uint64_t ns_flush;
  uint64_t ns_postflush;
  uint64_t ns_add_awake;
  uint64_t ns_pd_total;
  uint64_t ns_pd_p1;
  uint64_t ns_pd_p2;
  uint64_t ns_pd_p3;
  uint64_t ns_pd_bcast;
  uint64_t ns_pd_lsr;
  uint64_t ns_pd_free;
  uint64_t ns_pu_comps;
  uint64_t ns_check_sleep;
  uint64_t ns_ew_skip;
  uint64_t ns_pw_skip;
} SjCppProfEmpu;

typedef struct SjCppProfPhys {
  int active;
  uint32_t defer_cnt;
  uint32_t defer_added;
  uint32_t aabb_calls;
  uint32_t aabb_active;
  uint32_t aabb_escaped;
  uint32_t aabb_esc_null;
  uint32_t aabb_esc_st2;
  uint32_t aabb_esc_diag;
  uint32_t aabb_esc_oob;
  uint32_t aabb_mt_fired;
  uint32_t bp_calc_calls;
  uint32_t bp_collide_calls;
  uint32_t bp_mt_fired;
  uint32_t bp_work;
  uint32_t bp_new_pairs;
  uint32_t disp_calls;
  uint32_t disp_total;
  uint32_t disp_par;
  uint32_t disp_ser;
  uint32_t disp_ser_cf;
  uint32_t disp_ser_nsh;
  uint32_t disp_ser_av;
  uint32_t disp_ser_cc;
  uint32_t disp_ser_cmp;
  uint32_t disp_ser_s0t;
  uint32_t disp_ser_s1t;
  uint64_t disp_ser_vt;
  uint32_t disp_null_par;
  uint32_t disp_null_staged;
  uint32_t disp_bvh_par;
  uint32_t disp_bvh_hit;
  uint32_t sync_total;
  uint32_t sync_skipped;
  uint32_t bpi_calls;
  uint32_t bpi_n_isl;
  uint32_t bpi_max_mans;
  uint32_t bpi_total_mans;
  uint32_t bpi_giant_fired;
  uint32_t bpi_giant_fallback;
  uint32_t bpi_giant_nc;
  uint32_t bpi_small_mt;
  uint32_t bpi_kin_isl;
  uint64_t ns_defer;
  uint64_t ns_step;
  uint64_t ns_aabb;
  uint64_t ns_bp_calc;
  uint64_t ns_bp_collide;
  uint64_t ns_disp_total;
  uint64_t ns_disp_p1;
  uint64_t ns_disp_p2;
  uint64_t ns_disp_p3;
  uint64_t ns_bpi_total;
  uint64_t ns_bpi_build;
  uint64_t ns_bpi_sort;
  uint64_t ns_giant_setup;
  uint64_t ns_giant_color;
  uint64_t ns_giant_iters;
  uint64_t ns_giant_finish;
  uint64_t ns_small_isl;
  uint64_t ns_kin_isl;
  uint64_t ns_pred_c;
  uint64_t ns_calc_isl;
  uint64_t ns_integ;
  uint64_t ns_sync_m;
} SjCppProfPhys;

static SjCppProfEmwu g_prof_emwu;
static SjCppProfEmpu g_prof_empu;
static SjCppProfPhys g_prof_phys;

static int g_opt_emwu_v2   = 1;
static int g_opt_empu_v4   = 1;
static int g_opt_bullet_v4 = 1;

#ifndef STARVEJIT_OPT_UNIT_TEST
/* Round 16 (Opts 59A + 59B-2): Zero-interning direct GCtab* read/clear helpers
   matching StarveJIT's exact LJ_GC64 + sj_str_bloom + hashnum ABI. */
static inline cTValue *sj_lj_tab_getstr_fast(const GCtab *t, const GCstr *key)
{
  const Node *n;
  uint64_t ktv;
  if (!t || !key) return NULL;
#if defined(STARVEJIT) && LJ_GC64
  if (!(t->sj_str_bloom & (1u << (key->sid & 31u))))
    return NULL;
#endif
  n = hashstr(t, key);
  ktv = ((uint64_t)LJ_TSTR << 47) | (uint64_t)(uintptr_t)key;
  do {
    if (n->key.u64 == ktv)
      return &n->val;
  } while ((n = nextnode(n)));
  return NULL;
}

static inline cTValue *sj_lj_tab_getu32_fast(const GCtab *t, uint32_t k)
{
  TValue kv;
  const Node *n;
  if (!t) return NULL;
  if (k < t->asize)
    return arrayslot(t, k);
  kv.n = (lua_Number)k;
  n = hashnum(t, &kv);
  do {
    if (tvisnum(&n->key) && n->key.n == kv.n)
      return &n->val;
  } while ((n = nextnode(n)));
  return NULL;
}

static inline void sj_lj_tab_prefetch_u32(const GCtab *t, uint32_t k)
{
  if (!t) return;
  if (k < t->asize) {
    __builtin_prefetch(arrayslot(t, k), 0, 1);
  } else {
    TValue kv;
    kv.n = (lua_Number)k;
    __builtin_prefetch(hashnum(t, &kv), 0, 1);
  }
}

static inline int sj_lj_tab_is_empty_fast(const GCtab *t)
{
  uint32_t i, asz = t->asize, hm = t->hmask;
  if (asz > 0) {
    const TValue *arr = tvref(t->array);
    for (i = 0; i < asz; i++) {
      if (!tvisnil(&arr[i])) return 0;
    }
  }
  if (hm > 0) {
    const Node *nd = noderef(t->node);
    for (i = 0; i <= hm; i++) {
      if (!tvisnil(&nd[i].val)) return 0;
    }
  } else {
    const Node *nd = noderef(t->node);
    if (!tvisnil(&nd[0].val)) return 0;
  }
  return 1;
}
#endif

/* =========================================================================
** Opt 4: PostUpdateComponents O(WorldComponents * NewlySpawned) -> O(Active)
** ========================================================================= */

typedef struct SjPtrVec {
  void **begin;
  void **end;
} SjPtrVec;

static inline size_t sj_ptr_hash_idx(uintptr_t ptr, size_t mask)
{
  uint64_t h = (uint64_t)ptr * 11400714819323198485ULL;
  h ^= h >> 32;
  return (size_t)h & mask;
}

static void sj_postupdate_build_filter(const SjPtrVec *filter,
                                       uintptr_t *stack_buf, size_t stack_cap,
                                       uintptr_t **out_ht, size_t *out_mask,
                                       int *out_heap, int *out_has_null,
                                       void ***out_fbegin, void ***out_fend,
                                       size_t *out_cnt)
{
  void **fb = filter->begin;
  void **fe = filter->end;
  size_t n = (fe > fb) ? (size_t)(fe - fb) : 0;
  *out_fbegin = fb;
  *out_fend = fe;
  *out_cnt = n;
  *out_has_null = 0;

  if (n <= 4) {
    if (*out_heap) {
      free(*out_ht);
      *out_heap = 0;
    }
    *out_ht = NULL;
    *out_mask = 0;
    return;
  }

  size_t cap = 16;
  while (cap < n * 2) cap <<= 1;

  uintptr_t *ht;
  if (cap <= stack_cap) {
    if (*out_heap) {
      free(*out_ht);
      *out_heap = 0;
    }
    ht = stack_buf;
    memset(ht, 0, cap * sizeof(uintptr_t));
  } else {
    if (*out_heap) free(*out_ht);
    ht = (uintptr_t *)calloc(cap, sizeof(uintptr_t));
    if (!ht) {
      *out_ht = NULL;
      *out_mask = 0;
      *out_heap = 0;
      return;
    }
    *out_heap = 1;
  }

  size_t mask = cap - 1;
  size_t i;
  for (i = 0; i < n; i++) {
    uintptr_t k = (uintptr_t)fb[i];
    if (k == 0) {
      *out_has_null = 1;
      continue;
    }
    size_t idx = sj_ptr_hash_idx(k, mask);
    while (ht[idx] != 0 && ht[idx] != k)
      idx = (idx + 1) & mask;
    ht[idx] = k;
  }

  *out_ht = ht;
  *out_mask = mask;
}

/* Opt 38: Headless PostUpdateComponents O(1) noop-pool skip + empty SoundEmitter fast-path */
static int g_opt_empu_headless = 0;
typedef void (*sound_pu_fn_t)(void *comp);
static sound_pu_fn_t g_orig_sound_post_update = NULL;

SJ_OPT_API int sj_postupdate_pool_is_noop(void *const *begin, void *const *end,
                                          void *noop_fn)
{
  if (!begin || begin >= end)
    return 1;
  {
    void *comp0 = *begin;
    void *const *vtbl0;
    if (!comp0)
      return 0;
    vtbl0 = *(void *const *const *)comp0;
    return (vtbl0 && vtbl0[5] == noop_fn) ? 1 : 0;
  }
}

SJ_OPT_API int sj_sound_emitter_is_empty(const uint8_t *comp)
{
  if (!comp)
    return 1;
  if (*(const uintptr_t *)(comp + 0x38) != *(const uintptr_t *)(comp + 0x40))
    return 0; /* mKillQueue non-empty */
  if (comp[0x80] == 0)
    return 1; /* emitter disabled */
  if (*(const uintptr_t *)(comp + 0x20) != *(const uintptr_t *)(comp + 0x28))
    return 0; /* mActiveEvents non-empty */
  if (*(const uint64_t *)(comp + 0x78) != 0)
    return 0; /* mNamedSounds non-empty */
  return 1;
}

static inline uint8_t *sj_rb_base_next(uint8_t *x)
{
  uint8_t *r = *(uint8_t **)(x + 0x18);
  if (r != NULL) {
    x = r;
    while (*(uint8_t **)(x + 0x10) != NULL)
      x = *(uint8_t **)(x + 0x10);
    return x;
  }
  {
    uint8_t *y = *(uint8_t **)(x + 0x08);
    while (x == *(uint8_t **)(y + 0x18)) {
      x = y;
      y = *(uint8_t **)(y + 0x08);
    }
    if (*(uint8_t **)(x + 0x18) != y)
      x = y;
    return x;
  }
}

static void sj_sound_post_update_headless(void *comp_ptr)
{
  typedef void (*op_del_fn)(void *p);
  typedef int (*fmod_getstate_fn)(void *ev, uint32_t *state);
  typedef int (*fmod_release_fn)(void *ev, uint8_t free_data, uint8_t wait);
  uint8_t *c = (uint8_t *)comp_ptr;
  uint8_t *kq_beg, *kq_end;
  void **it, **end;

  if (sj_sound_emitter_is_empty(c))
    return;

  /* 1. Clear mKillQueue ([c+0x38..+0x40], std::vector<std::string> stride 0x20). */
  kq_beg = *(uint8_t **)(c + 0x38);
  kq_end = *(uint8_t **)(c + 0x40);
  if (kq_beg != kq_end) {
    op_del_fn op_del = (op_del_fn)(g_opt_pie + DST_OFF_OP_DELETE);
    uint8_t *p;
    for (p = kq_beg; p != kq_end; p += 0x20) {
      uint8_t *sptr = *(uint8_t **)p;
      if (sptr != p + 0x10)
        op_del(sptr);
    }
    *(uint8_t **)(c + 0x40) = kq_beg;
  }

  if (c[0x80] == 0)
    return;

  /* 2. mActiveEvents ([c+0x20..+0x28]): preserve getState + release + erase;
        skip headless FMOD::Event::set3DAttributes@plt (0x40140). */
  it = *(void ***)(c + 0x20);
  end = *(void ***)(c + 0x28);
  if (it != end) {
    fmod_getstate_fn get_state = (fmod_getstate_fn)(g_opt_pie + DST_OFF_FMOD_EV_GETSTATE_PLT);
    fmod_release_fn rel_ev = (fmod_release_fn)(g_opt_pie + DST_OFF_FMOD_EV_RELEASE_PLT);
    while (it != end) {
      uint32_t st = 0;
      int rc = get_state(*it, &st);
      if (rc != 0 || (st & 0x10u) == 0) {
        rel_ev(*it, 0, 1);
        end = *(void ***)(c + 0x28);
        if (it + 1 != end)
          memmove(it, it + 1, (size_t)((uint8_t *)end - (uint8_t *)(it + 1)));
        end--;
        *(void ***)(c + 0x28) = end;
      } else {
        it++;
        end = *(void ***)(c + 0x28);
      }
    }
  }

  /* 3. mNamedSounds RB-tree ([c+0x58] header, [c+0x68] leftmost, [c+0x78] count):
        if all playing (rc == 0 && (st & 0x08)), skip set3DAttributes; if any
        stopped, delegate exact map + aux-vector cleanup to stock 0xeee60. */
  if (*(const uint64_t *)(c + 0x78) != 0) {
    fmod_getstate_fn get_state = (fmod_getstate_fn)(g_opt_pie + DST_OFF_FMOD_EV_GETSTATE_PLT);
    uint8_t *hdr = c + 0x58;
    uint8_t *node = *(uint8_t **)(c + 0x68);
    uint64_t limit = *(const uint64_t *)(c + 0x78);
    uint64_t visited = 0;
    while (node && node != hdr && visited < limit) {
      uint32_t st = 0;
      void *ev = *(void **)(node + 0x30);
      int rc = get_state(ev, &st);
      if (rc != 0 || (st & 0x08u) == 0) {
        if (g_orig_sound_post_update)
          g_orig_sound_post_update(comp_ptr);
        return;
      }
      node = sj_rb_base_next(node);
      visited++;
    }
  }
}

static inline int sj_postupdate_filter_match(uintptr_t ent,
                                             void *const *fbegin,
                                             void *const *fend,
                                             size_t fcnt,
                                             const uintptr_t *ht,
                                             size_t ht_mask,
                                             int has_null)
{
  if (fcnt <= 4) {
    size_t k;
    for (k = 0; k < fcnt; k++) {
      if ((uintptr_t)fbegin[k] == ent)
        return 1;
    }
    return 0;
  }
  if (ht) {
    if (ent == 0)
      return has_null;
    {
      size_t idx = sj_ptr_hash_idx(ent, ht_mask);
      while (ht[idx] != 0) {
        if (ht[idx] == ent)
          return 1;
        idx = (idx + 1) & ht_mask;
      }
    }
    return 0;
  }
  {
    void *const *p;
    for (p = fbegin; p != fend; p++) {
      if ((uintptr_t)(*p) == ent)
        return 1;
    }
  }
  return 0;
}

static void sj_post_update_components(void *mgr, const SjPtrVec *filter)
{
  typedef void (*post_update_fn)(void *comp);
  uint8_t *m = (uint8_t *)mgr;
  void *noop_fn = (void *)(g_opt_pie + DST_OFF_COMP_NOOP_PU);
  void *sound_pu_fn = (void *)(g_opt_pie + DST_OFF_SOUND_POSTUPDATE);
  void *follower_pu_fn = (void *)(g_opt_pie + DST_OFF_FOLLOWER_POSTUPDATE);
  void **pool_it;

  m[0x220] = 0;

  pool_it = *(void ***)(m + 0x78);
  if (pool_it == *(void ***)(m + 0x80)) {
    m[0x220] = 1;
    return;
  }

  uintptr_t stack_ht[4096];
  uintptr_t *ht = NULL;
  size_t ht_mask = 0;
  int ht_heap = 0;
  int has_null = 0;
  void **fbegin = NULL;
  void **fend = NULL;
  size_t fcnt = 0;

  if (filter) {
    sj_postupdate_build_filter(filter, stack_ht, 4096,
                               &ht, &ht_mask, &ht_heap, &has_null,
                               &fbegin, &fend, &fcnt);
    if (fcnt == 0) {
      m[0x220] = 1;
      return;
    }
  }

  if (g_opt_profile_cpp && g_prof_empu.active) {
    g_prof_empu.pu_calls++;
    g_prof_empu.pu_filter_cnt += (uint32_t)fcnt;
  }
  {
  uint64_t pu_t0 = __builtin_expect(g_opt_profile_cpp && g_prof_empu.active, 0) ? sj_prof_now_ns() : 0;
  for (; pool_it != *(void ***)(m + 0x80); pool_it++) {
    uint8_t *pool = (uint8_t *)(*pool_it);
    void **it, **end;
    uint64_t pool_t0 = __builtin_expect(g_opt_profile_cpp && g_prof_empu.active, 0) ? sj_prof_now_ns() : 0;
    if (pool[0x40] != 0) {
      it = *(void ***)(pool + 0x20);
      end = *(void ***)(pool + 0x28);
    } else {
      it = *(void ***)(pool + 0x08);
      end = *(void ***)(pool + 0x10);
    }
    if (it == end)
      continue;

    /* Opt 38A: Every cComponentList pool holds components of a single concrete
       component_type_id ([pool+0x00]). Skip entire noop pools in O(1). */
    if (g_opt_empu_headless && sj_postupdate_pool_is_noop(it, end, noop_fn))
      continue;

    /* Opt 38B: Fast tight-loop specializations for SoundEmitter & Follower pools:
       skip empty SoundEmitters and unattached Followers BEFORE filter lookup. */
    if (g_opt_empu_headless && *it) {
      void *fn0 = (*(void *const *const *)(*it))[5];
      if (fn0 == sound_pu_fn) {
        for (; it != end; it++) {
          uint8_t *comp = (uint8_t *)(*it);
          if (sj_sound_emitter_is_empty(comp))
            continue;
          if (filter && !sj_postupdate_filter_match(
                            *(const uintptr_t *)(comp + 0x18),
                            fbegin, fend, fcnt, ht, ht_mask, has_null))
            continue;
          sj_sound_post_update_headless(comp);
          if (filter && (filter->begin != fbegin || filter->end != fend)) {
            sj_postupdate_build_filter(filter, stack_ht, 4096,
                                       &ht, &ht_mask, &ht_heap, &has_null,
                                       &fbegin, &fend, &fcnt);
            if (fcnt == 0) break;
          }
        }
        if (__builtin_expect(pool_t0 != 0, 0)) {
          uint64_t pd = sj_prof_now_ns() - pool_t0;
          uint32_t ptid = *(const uint32_t *)pool;
          if (pd > g_prof_empu.pu_top_ns[0]) {
            g_prof_empu.pu_top_ns[1] = g_prof_empu.pu_top_ns[0];
            g_prof_empu.pu_top_tid[1] = g_prof_empu.pu_top_tid[0];
            g_prof_empu.pu_top_ns[0] = pd;
            g_prof_empu.pu_top_tid[0] = ptid;
          } else if (pd > g_prof_empu.pu_top_ns[1]) {
            g_prof_empu.pu_top_ns[1] = pd;
            g_prof_empu.pu_top_tid[1] = ptid;
          }
        }
        continue;
      }
      if (fn0 == follower_pu_fn) {
        for (; it != end; it++) {
          uint8_t *comp = (uint8_t *)(*it);
          if (*(void *const *)(comp + 0x60) == NULL)
            continue;
          if (filter && !sj_postupdate_filter_match(
                            *(const uintptr_t *)(comp + 0x18),
                            fbegin, fend, fcnt, ht, ht_mask, has_null))
            continue;
          ((post_update_fn)follower_pu_fn)(comp);
          if (filter && (filter->begin != fbegin || filter->end != fend)) {
            sj_postupdate_build_filter(filter, stack_ht, 4096,
                                       &ht, &ht_mask, &ht_heap, &has_null,
                                       &fbegin, &fend, &fcnt);
            if (fcnt == 0) break;
          }
        }
        if (__builtin_expect(pool_t0 != 0, 0)) {
          uint64_t pd = sj_prof_now_ns() - pool_t0;
          uint32_t ptid = *(const uint32_t *)pool;
          if (pd > g_prof_empu.pu_top_ns[0]) {
            g_prof_empu.pu_top_ns[1] = g_prof_empu.pu_top_ns[0];
            g_prof_empu.pu_top_tid[1] = g_prof_empu.pu_top_tid[0];
            g_prof_empu.pu_top_ns[0] = pd;
            g_prof_empu.pu_top_tid[0] = ptid;
          } else if (pd > g_prof_empu.pu_top_ns[1]) {
            g_prof_empu.pu_top_ns[1] = pd;
            g_prof_empu.pu_top_tid[1] = ptid;
          }
        }
        continue;
      }
    }

    for (; it != end; it++) {
      uint8_t *comp = (uint8_t *)(*it);
      void *const *vtbl = *(void *const *const *)comp;
      void *fn = vtbl[5]; /* +0x28: Component::PostUpdate */

      /* Check noop Component::PostUpdate FIRST: skips 80%+ of components
         without touching the filter hash table at all. */
      if (fn == noop_fn) continue;

      if (filter && !sj_postupdate_filter_match(
                        *(const uintptr_t *)(comp + 0x18),
                        fbegin, fend, fcnt, ht, ht_mask, has_null))
        continue;

      ((post_update_fn)fn)(comp);

      /* Guard against hypothetical filter vector mutation inside PostUpdate. */
      if (filter && (filter->begin != fbegin || filter->end != fend)) {
        sj_postupdate_build_filter(filter, stack_ht, 4096,
                                   &ht, &ht_mask, &ht_heap, &has_null,
                                   &fbegin, &fend, &fcnt);
        if (fcnt == 0) break;
      }
    }
    if (__builtin_expect(pool_t0 != 0, 0)) {
      uint64_t pd = sj_prof_now_ns() - pool_t0;
      uint32_t ptid = *(const uint32_t *)pool;
      if (pd > g_prof_empu.pu_top_ns[0]) {
        g_prof_empu.pu_top_ns[1] = g_prof_empu.pu_top_ns[0];
        g_prof_empu.pu_top_tid[1] = g_prof_empu.pu_top_tid[0];
        g_prof_empu.pu_top_ns[0] = pd;
        g_prof_empu.pu_top_tid[0] = ptid;
      } else if (pd > g_prof_empu.pu_top_ns[1]) {
        g_prof_empu.pu_top_ns[1] = pd;
        g_prof_empu.pu_top_tid[1] = ptid;
      }
    }
  }
  if (__builtin_expect(pu_t0 != 0, 0))
    g_prof_empu.ns_pu_comps += sj_prof_now_ns() - pu_t0;
  }

  if (ht_heap) free(ht);
  m[0x220] = 1;
}

static int install_opt_postupdate(void)
{
  static const uint8_t p_pu[12]   = { 0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x41,0x56, 0x41,0x55,0x41,0x54 };
  static const uint8_t p_noop[5]  = { 0xf3,0x0f,0x1e,0xfa, 0xc3 };
  if (!opt_verify_bytes(DST_OFF_COMP_NOOP_PU, p_noop, sizeof(p_noop), "comp_noop_postupdate"))
    return 0;
  return opt_install_dropin(DST_OFF_POSTUPDATE, p_pu, sizeof(p_pu),
                            (void *)sj_post_update_components, "postupdate_components");
}

static int install_opt_empu_headless(int ok_pu)
{
  /* 0xeee60: endbr64; push r15 (2B); push r14 (2B); push r13 (2B) -> 6B stolen */
  static const uint8_t p_snd_pu[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x55,0x53,0x48,0x89
  };
  static const uint8_t p_foll_pu[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x55,0x41,0x54,0x55,0x53,0x48,0x83,0xec,0x78,0x64,0x48
  };
  static const uint8_t p_getst[11] = {
    0xf3,0x0f,0x1e,0xfa, 0xf2,0xff,0x25,0x9d,0x34,0x4e,0x00
  };
  static const uint8_t p_rel[11] = {
    0xf3,0x0f,0x1e,0xfa, 0xf2,0xff,0x25,0x4d,0x3d,0x4e,0x00
  };
  void *o_snd = NULL;

  if (!opt_verify_bytes(DST_OFF_FOLLOWER_POSTUPDATE, p_foll_pu, sizeof(p_foll_pu), "follower_pu") ||
      !opt_verify_bytes(DST_OFF_FMOD_EV_GETSTATE_PLT, p_getst, sizeof(p_getst), "fmod_getstate") ||
      !opt_verify_bytes(DST_OFF_FMOD_EV_RELEASE_PLT, p_rel, sizeof(p_rel), "fmod_release"))
    return 0;

  if (opt_install_callorig(DST_OFF_SOUND_POSTUPDATE, p_snd_pu, 6,
                           (void *)sj_sound_post_update_headless, &o_snd,
                           "sound_postupdate_headless")) {
    g_orig_sound_post_update = (sound_pu_fn_t)o_snd;
    g_opt_empu_headless = ok_pu ? 1 : 0;
    return 1;
  }
  return 0;
}

/* =========================================================================
** Opt 5: Bullet btHashedOverlappingPairCache O(degree) Adjacency Index
**        + btDbvtBroadphase::m_deferedcollide = 1
** ========================================================================= */

#ifndef STARVEJIT_OPT_UNIT_TEST
typedef struct SjBtPairLinks {
  void *p0;
  void *p1;
  int32_t prev0;
  int32_t next0;
  int32_t prev1;
  int32_t next1;
} SjBtPairLinks;

typedef struct SjBtProxySlot {
  uintptr_t key;  /* 0 = empty, 1 = tombstone, else proxy pointer */
  int32_t head;
  int32_t pad;
} SjBtProxySlot;

typedef struct SjBtAdjIndex {
  void *cache;
  SjBtPairLinks *links;
  int32_t links_cap;
  int32_t tracked_count;
  SjBtProxySlot *pmap;
  uint32_t pmap_cap;
  uint32_t pmap_size;
  uint32_t pmap_used;
} SjBtAdjIndex;
#endif

typedef struct BtBroadphasePair {
  void *pProxy0;
  void *pProxy1;
  void *algorithm;
  void *internalInfo1;
} BtBroadphasePair;

static inline uint32_t sj_bt_pmap_hash(uintptr_t key, uint32_t mask)
{
  uint64_t h = (uint64_t)key * 11400714819323198485ULL;
  h ^= h >> 32;
  return (uint32_t)h & mask;
}

static void sj_bt_pmap_rehash(SjBtAdjIndex *adj, uint32_t min_cap)
{
  uint32_t cap = 64;
  while (cap < min_cap) cap <<= 1;

  SjBtProxySlot *n = (SjBtProxySlot *)calloc(cap, sizeof(SjBtProxySlot));
  if (!n) return;

  uint32_t mask = cap - 1;
  if (adj->pmap) {
    uint32_t i;
    for (i = 0; i < adj->pmap_cap; i++) {
      uintptr_t k = adj->pmap[i].key;
      if (k > 1u) {
        uint32_t idx = sj_bt_pmap_hash(k, mask);
        while (n[idx].key != 0) idx = (idx + 1) & mask;
        n[idx].key = k;
        n[idx].head = adj->pmap[i].head;
      }
    }
    free(adj->pmap);
  }
  adj->pmap = n;
  adj->pmap_cap = cap;
  adj->pmap_used = adj->pmap_size;
}

SJ_OPT_API int32_t sj_bt_adj_head(const SjBtAdjIndex *adj, void *proxy)
{
  uintptr_t k = (uintptr_t)proxy;
  uint32_t mask, idx;
  if (!adj->pmap || adj->pmap_size == 0 || k <= 1u) return -1;
  mask = adj->pmap_cap - 1;
  idx = sj_bt_pmap_hash(k, mask);
  for (;;) {
    uintptr_t slot_k = adj->pmap[idx].key;
    if (slot_k == k) return adj->pmap[idx].head;
    if (slot_k == 0) return -1;
    idx = (idx + 1) & mask;
  }
}

SJ_OPT_API int32_t sj_bt_adj_next(const SjBtAdjIndex *adj, int32_t idx,
                                  void *proxy)
{
  const SjBtPairLinks *ln = &adj->links[idx];
  return (ln->p0 == proxy) ? ln->next0 : ln->next1;
}

static void sj_bt_pmap_set(SjBtAdjIndex *adj, void *proxy, int32_t head)
{
  uintptr_t k = (uintptr_t)proxy;
  uint32_t mask, idx;
  SjBtProxySlot *first_tomb = NULL;

  if (k <= 1u) return;
  if (!adj->pmap || (adj->pmap_used + 1u) * 10u >= adj->pmap_cap * 7u) {
    uint32_t want = adj->pmap_size * 2u + 64u;
    sj_bt_pmap_rehash(adj, want);
    if (!adj->pmap) return;
  }

  mask = adj->pmap_cap - 1;
  idx = sj_bt_pmap_hash(k, mask);
  for (;;) {
    SjBtProxySlot *slot = &adj->pmap[idx];
    if (slot->key == k) {
      slot->head = head;
      return;
    }
    if (slot->key == 1u) {
      if (!first_tomb) first_tomb = slot;
    } else if (slot->key == 0) {
      if (first_tomb) {
        first_tomb->key = k;
        first_tomb->head = head;
        adj->pmap_size++;
      } else {
        slot->key = k;
        slot->head = head;
        adj->pmap_size++;
        adj->pmap_used++;
      }
      return;
    }
    idx = (idx + 1) & mask;
  }
}

static void sj_bt_pmap_del(SjBtAdjIndex *adj, void *proxy)
{
  uintptr_t k = (uintptr_t)proxy;
  uint32_t mask, idx;
  if (!adj->pmap || adj->pmap_size == 0 || k <= 1u) return;
  mask = adj->pmap_cap - 1;
  idx = sj_bt_pmap_hash(k, mask);
  for (;;) {
    SjBtProxySlot *slot = &adj->pmap[idx];
    if (slot->key == k) {
      slot->key = 1u;
      slot->head = -1;
      adj->pmap_size--;
      return;
    }
    if (slot->key == 0) return;
    idx = (idx + 1) & mask;
  }
}

SJ_OPT_API void sj_bt_adj_init(SjBtAdjIndex *adj, void *cache)
{
  memset(adj, 0, sizeof(*adj));
  adj->cache = cache;
}

SJ_OPT_API void sj_bt_adj_free(SjBtAdjIndex *adj)
{
  free(adj->links);
  free(adj->pmap);
  memset(adj, 0, sizeof(*adj));
}

static void sj_bt_adj_ensure_cap(SjBtAdjIndex *adj, int32_t need)
{
  if (need <= adj->links_cap) return;
  int32_t cap = adj->links_cap ? adj->links_cap : 256;
  while (cap < need) cap *= 2;
  SjBtPairLinks *nl = (SjBtPairLinks *)realloc(
      adj->links, (size_t)cap * sizeof(SjBtPairLinks));
  if (!nl) return;
  adj->links = nl;
  adj->links_cap = cap;
}

static inline void sj_bt_set_prev(SjBtAdjIndex *adj, int32_t node, void *p,
                                  int32_t val)
{
  if (adj->links[node].p0 == p) adj->links[node].prev0 = val;
  else adj->links[node].prev1 = val;
}

static inline void sj_bt_set_next(SjBtAdjIndex *adj, int32_t node, void *p,
                                  int32_t val)
{
  if (adj->links[node].p0 == p) adj->links[node].next0 = val;
  else adj->links[node].next1 = val;
}

static void sj_bt_link_side(SjBtAdjIndex *adj, int32_t idx, void *p, int side)
{
  int32_t old_head = sj_bt_adj_head(adj, p);
  if (side == 0) {
    adj->links[idx].prev0 = -1;
    adj->links[idx].next0 = old_head;
  } else {
    adj->links[idx].prev1 = -1;
    adj->links[idx].next1 = old_head;
  }
  if (old_head != -1)
    sj_bt_set_prev(adj, old_head, p, idx);
  sj_bt_pmap_set(adj, p, idx);
}

static void sj_bt_unlink_side(SjBtAdjIndex *adj, int32_t idx, void *p, int side)
{
  int32_t prev = (side == 0) ? adj->links[idx].prev0 : adj->links[idx].prev1;
  int32_t next = (side == 0) ? adj->links[idx].next0 : adj->links[idx].next1;
  if (prev != -1) {
    sj_bt_set_next(adj, prev, p, next);
  } else {
    if (next != -1) sj_bt_pmap_set(adj, p, next);
    else sj_bt_pmap_del(adj, p);
  }
  if (next != -1)
    sj_bt_set_prev(adj, next, p, prev);
}

SJ_OPT_API void sj_bt_adj_on_add(SjBtAdjIndex *adj, int32_t idx,
                                 void *p0, void *p1)
{
  sj_bt_adj_ensure_cap(adj, idx + 1);
  if (idx >= adj->links_cap) return;
  adj->links[idx].p0 = p0;
  adj->links[idx].p1 = p1;
  adj->links[idx].prev0 = -1;
  adj->links[idx].next0 = -1;
  adj->links[idx].prev1 = -1;
  adj->links[idx].next1 = -1;
  sj_bt_link_side(adj, idx, p0, 0);
  if (p1 != p0)
    sj_bt_link_side(adj, idx, p1, 1);
  adj->tracked_count = idx + 1;
}

SJ_OPT_API void sj_bt_adj_on_remove(SjBtAdjIndex *adj, int32_t idx,
                                    int32_t last_idx)
{
  void *p0 = adj->links[idx].p0;
  void *p1 = adj->links[idx].p1;

  /* Step 1: unlink removed slot idx from both proxies' lists. */
  sj_bt_unlink_side(adj, idx, p0, 0);
  if (p1 != p0)
    sj_bt_unlink_side(adj, idx, p1, 1);

  /* Step 2: Bullet swap-with-last relocated last_idx -> idx. */
  if (idx != last_idx) {
    SjBtPairLinks moved = adj->links[last_idx];
    adj->links[idx] = moved;

    if (moved.prev0 != -1) sj_bt_set_next(adj, moved.prev0, moved.p0, idx);
    else sj_bt_pmap_set(adj, moved.p0, idx);
    if (moved.next0 != -1) sj_bt_set_prev(adj, moved.next0, moved.p0, idx);

    if (moved.p1 != moved.p0) {
      if (moved.prev1 != -1) sj_bt_set_next(adj, moved.prev1, moved.p1, idx);
      else sj_bt_pmap_set(adj, moved.p1, idx);
      if (moved.next1 != -1) sj_bt_set_prev(adj, moved.next1, moved.p1, idx);
    }
  }

  adj->tracked_count = last_idx;
}

/* Registry of live btHashedOverlappingPairCache instances (DST typically has 1-2). */
#define SJ_BT_MAX_CACHES 8
static SjBtAdjIndex g_bt_adjs[SJ_BT_MAX_CACHES];

typedef void (*bt_dtor_fn)(void *self);
typedef BtBroadphasePair *(*bt_add_pair_fn)(void *self, void *p0, void *p1);
typedef void *(*bt_rem_pair_fn)(void *self, void *p0, void *p1, void *disp);
typedef void (*bt_rem_proxy_fn)(void *self, void *proxy, void *disp);
typedef void (*bt_clean_proxy_fn)(void *self, void *proxy, void *disp);
typedef BtBroadphasePair *(*bt_find_pair_fn)(void *self, void *p0, void *p1);
typedef void (*bt_clean_pair_fn)(void *self, BtBroadphasePair *pair, void *disp);

static bt_dtor_fn        g_orig_bt_dtor        = NULL;
static bt_dtor_fn        g_orig_bt_del_dtor    = NULL;
static bt_add_pair_fn    g_orig_bt_add_pair    = NULL;
static bt_rem_pair_fn    g_orig_bt_rem_pair    = NULL;
static bt_rem_proxy_fn   g_orig_bt_rem_proxy   = NULL;
static bt_clean_proxy_fn g_orig_bt_clean_proxy = NULL;

static void sj_bt_adj_rebuild(SjBtAdjIndex *adj, void *cache)
{
  int32_t sz = *(const int32_t *)((const uint8_t *)cache + 0x0c);
  const BtBroadphasePair *pairs = *(const BtBroadphasePair *const *)((const uint8_t *)cache + 0x18);
  int32_t i;

  if (adj->pmap) {
    memset(adj->pmap, 0, adj->pmap_cap * sizeof(SjBtProxySlot));
    adj->pmap_size = 0;
    adj->pmap_used = 0;
  }
  adj->tracked_count = 0;
  if (sz > 0) sj_bt_adj_ensure_cap(adj, sz);
  for (i = 0; i < sz; i++) {
    sj_bt_adj_on_add(adj, i, pairs[i].pProxy0, pairs[i].pProxy1);
  }
}

static SjBtAdjIndex *sj_bt_get_adj(void *cache, int create)
{
  int i, free_slot = -1;
  for (i = 0; i < SJ_BT_MAX_CACHES; i++) {
    if (g_bt_adjs[i].cache == cache) return &g_bt_adjs[i];
    if (g_bt_adjs[i].cache == NULL && free_slot < 0) free_slot = i;
  }
  if (!create || free_slot < 0) return NULL;
  sj_bt_adj_init(&g_bt_adjs[free_slot], cache);
  return &g_bt_adjs[free_slot];
}

static void sj_bt_destroy_adj(void *cache)
{
  SjBtAdjIndex *adj = sj_bt_get_adj(cache, 0);
  if (adj) sj_bt_adj_free(adj);
}

static void sj_bt_dtor_hook(void *cache)
{
  sj_bt_destroy_adj(cache);
  g_orig_bt_dtor(cache);
}

static void sj_bt_del_dtor_hook(void *cache)
{
  sj_bt_destroy_adj(cache);
  g_orig_bt_del_dtor(cache);
}

static BtBroadphasePair *sj_bt_add_pair_hook(void *cache, void *p0, void *p1)
{
  int32_t old_sz = *(const int32_t *)((const uint8_t *)cache + 0x0c);
  BtBroadphasePair *pair = g_orig_bt_add_pair(cache, p0, p1);
  int32_t new_sz = *(const int32_t *)((const uint8_t *)cache + 0x0c);

  if (new_sz != old_sz) {
    SjBtAdjIndex *adj = sj_bt_get_adj(cache, 1);
    if (adj) {
      if (adj->tracked_count == old_sz && new_sz == old_sz + 1 && pair) {
        sj_bt_adj_on_add(adj, old_sz, pair->pProxy0, pair->pProxy1);
      } else {
        sj_bt_adj_rebuild(adj, cache);
      }
    }
  }
  return pair;
}

static void *sj_bt_rem_pair_hook(void *cache, void *p0, void *p1, void *disp)
{
  int32_t old_sz = *(const int32_t *)((const uint8_t *)cache + 0x0c);
  SjBtAdjIndex *adj = sj_bt_get_adj(cache, 0);
  int32_t idx = -1;

  if (old_sz == 0)
    return g_orig_bt_rem_pair(cache, p0, p1, disp);

  if (adj && adj->tracked_count == old_sz) {
    bt_find_pair_fn find_fn = (bt_find_pair_fn)(g_opt_pie + DST_OFF_BT_FIND_PAIR);
    BtBroadphasePair *found = find_fn(cache, p0, p1);
    if (!found)
      return NULL;
    BtBroadphasePair *base = *(BtBroadphasePair **)((uint8_t *)cache + 0x18);
    idx = (int32_t)(found - base);
  }

  void *ret = g_orig_bt_rem_pair(cache, p0, p1, disp);
  int32_t new_sz = *(const int32_t *)((const uint8_t *)cache + 0x0c);

  if (adj && new_sz != old_sz) {
    if (idx >= 0 && adj->tracked_count == old_sz && new_sz == old_sz - 1) {
      sj_bt_adj_on_remove(adj, idx, old_sz - 1);
    } else {
      sj_bt_adj_rebuild(adj, cache);
    }
  }
  return ret;
}

static void sj_bt_rem_proxy_hook(void *cache, void *proxy, void *disp)
{
  int32_t sz = *(const int32_t *)((const uint8_t *)cache + 0x0c);
  if (sz <= 0) return;

  SjBtAdjIndex *adj = sj_bt_get_adj(cache, 1);
  if (!adj) {
    g_orig_bt_rem_proxy(cache, proxy, disp);
    return;
  }
  if (adj->tracked_count != sz)
    sj_bt_adj_rebuild(adj, cache);

  int32_t *g_overlap = (int32_t *)(g_opt_pie + DST_OFF_BT_G_OVERLAP_CNT);
  int32_t idx;
  while ((idx = sj_bt_adj_head(adj, proxy)) != -1) {
    BtBroadphasePair *pairs = *(BtBroadphasePair **)((uint8_t *)cache + 0x18);
    void *p0 = pairs[idx].pProxy0;
    void *p1 = pairs[idx].pProxy1;
    int32_t prev_sz = *(const int32_t *)((const uint8_t *)cache + 0x0c);

    sj_bt_rem_pair_hook(cache, p0, p1, disp);
    *g_overlap -= 1;

    if (*(const int32_t *)((const uint8_t *)cache + 0x0c) >= prev_sz) {
      /* Defensive fallback: never spin if pair cache was mutated unexpectedly. */
      sj_bt_adj_rebuild(adj, cache);
      g_orig_bt_rem_proxy(cache, proxy, disp);
      sj_bt_adj_rebuild(adj, cache);
      return;
    }
  }
}

static void sj_bt_clean_proxy_hook(void *cache, void *proxy, void *disp)
{
  int32_t sz = *(const int32_t *)((const uint8_t *)cache + 0x0c);
  if (sz <= 0) return;

  SjBtAdjIndex *adj = sj_bt_get_adj(cache, 1);
  if (!adj) {
    g_orig_bt_clean_proxy(cache, proxy, disp);
    return;
  }
  if (adj->tracked_count != sz)
    sj_bt_adj_rebuild(adj, cache);

  bt_clean_pair_fn clean_fn = (bt_clean_pair_fn)(g_opt_pie + DST_OFF_BT_CLEAN_PAIR);
  BtBroadphasePair *pairs = *(BtBroadphasePair **)((uint8_t *)cache + 0x18);
  int32_t idx = sj_bt_adj_head(adj, proxy);
  while (idx != -1) {
    int32_t next = sj_bt_adj_next(adj, idx, proxy);
    clean_fn(cache, &pairs[idx], disp);
    idx = next;
  }
}

static int install_opt_bullet(int *out_deferred_on)
{
  static const uint8_t p_ctor_imm[16] = {
    0xb8,0x00,0x01,0x00,0x00, 0x48,0x85,0xed, 0x48,0xc7,0x83,0xe8,0x00,0x00,0x00,0x00
  };
  static const uint8_t p_rset_imm[16] = {
    0xb8,0x00,0x01,0x00,0x00, 0x48,0xc7,0x83,0xfc,0x00,0x00,0x00, 0x01,0x00,0x00,0x00
  };
  static const uint8_t p_mov_11d[7] = {
    0x66,0x89,0x83,0x1d,0x01,0x00,0x00
  };

  *out_deferred_on = 0;

  /* Verify all 6 vtable slots atomically before patching any. */
  if (!opt_verify_vtable_slot(DST_OFF_BT_PAIRCACHE_VTBL + 0x00, DST_OFF_BT_DTOR, "bt_dtor") ||
      !opt_verify_vtable_slot(DST_OFF_BT_PAIRCACHE_VTBL + 0x08, DST_OFF_BT_DEL_DTOR, "bt_del_dtor") ||
      !opt_verify_vtable_slot(DST_OFF_BT_PAIRCACHE_VTBL + 0x10, DST_OFF_BT_ADD_PAIR, "bt_add_pair") ||
      !opt_verify_vtable_slot(DST_OFF_BT_PAIRCACHE_VTBL + 0x18, DST_OFF_BT_REM_PAIR, "bt_rem_pair") ||
      !opt_verify_vtable_slot(DST_OFF_BT_PAIRCACHE_VTBL + 0x20, DST_OFF_BT_REM_PROXY, "bt_rem_proxy") ||
      !opt_verify_vtable_slot(DST_OFF_BT_PAIRCACHE_VTBL + 0x50, DST_OFF_BT_CLEAN_PROXY, "bt_clean_proxy"))
    return 0;

  void *old0 = NULL, *old1 = NULL, *old2 = NULL, *old3 = NULL, *old4 = NULL, *old5 = NULL;
  if (!opt_patch_vtable_slot(DST_OFF_BT_PAIRCACHE_VTBL + 0x00, DST_OFF_BT_DTOR, (void *)sj_bt_dtor_hook, &old0, "bt_dtor") ||
      !opt_patch_vtable_slot(DST_OFF_BT_PAIRCACHE_VTBL + 0x08, DST_OFF_BT_DEL_DTOR, (void *)sj_bt_del_dtor_hook, &old1, "bt_del_dtor") ||
      !opt_patch_vtable_slot(DST_OFF_BT_PAIRCACHE_VTBL + 0x10, DST_OFF_BT_ADD_PAIR, (void *)sj_bt_add_pair_hook, &old2, "bt_add_pair") ||
      !opt_patch_vtable_slot(DST_OFF_BT_PAIRCACHE_VTBL + 0x18, DST_OFF_BT_REM_PAIR, (void *)sj_bt_rem_pair_hook, &old3, "bt_rem_pair") ||
      !opt_patch_vtable_slot(DST_OFF_BT_PAIRCACHE_VTBL + 0x20, DST_OFF_BT_REM_PROXY, (void *)sj_bt_rem_proxy_hook, &old4, "bt_rem_proxy") ||
      !opt_patch_vtable_slot(DST_OFF_BT_PAIRCACHE_VTBL + 0x50, DST_OFF_BT_CLEAN_PROXY, (void *)sj_bt_clean_proxy_hook, &old5, "bt_clean_proxy"))
    return 0;

  g_orig_bt_dtor        = (bt_dtor_fn)old0;
  g_orig_bt_del_dtor    = (bt_dtor_fn)old1;
  g_orig_bt_add_pair    = (bt_add_pair_fn)old2;
  g_orig_bt_rem_pair    = (bt_rem_pair_fn)old3;
  g_orig_bt_rem_proxy   = (bt_rem_proxy_fn)old4;
  g_orig_bt_clean_proxy = (bt_clean_proxy_fn)old5;

  /* Enable btDbvtBroadphase::m_deferedcollide = 1 (0x0100 -> 0x0101) in both
     ctor (0x39473d) and resetPool (0x3923d6). Safe because rayTest/aabbTest
     traverse btDbvt directly and never consult pairCache. */
  if (opt_verify_bytes(DST_OFF_BT_DBVT_CTOR_IMM, p_ctor_imm, sizeof(p_ctor_imm), "bt_dbvt_ctor") &&
      opt_verify_bytes(DST_OFF_BT_DBVT_CTOR_MOV, p_mov_11d, sizeof(p_mov_11d), "bt_dbvt_ctor_mov") &&
      opt_verify_bytes(DST_OFF_BT_DBVT_RSET_IMM, p_rset_imm, sizeof(p_rset_imm), "bt_dbvt_reset") &&
      opt_verify_bytes(DST_OFF_BT_DBVT_RSET_MOV, p_mov_11d, sizeof(p_mov_11d), "bt_dbvt_reset_mov")) {
    if (opt_patch_code_byte(DST_OFF_BT_DBVT_CTOR_IMM + 1, 0x00, 0x01) &&
        opt_patch_code_byte(DST_OFF_BT_DBVT_RSET_IMM + 1, 0x00, 0x01)) {
      *out_deferred_on = 1;
    }
  }
  return 1;
}

/* =========================================================================
** Opt 6: SpatialHash::UpdatePosition Same-Cell O(1) Cache
** ========================================================================= */

#define SJ_SH_CACHE_SIZE (1u << 16)  /* 65,536 direct-mapped slots (~1.5 MB bounded) */
#define SJ_SH_CACHE_MASK (SJ_SH_CACHE_SIZE - 1u)

typedef struct SjShCacheEntry {
  void *sh;
  void *ent;
  int32_t cx;
  int32_t cz;
} SjShCacheEntry;

typedef void (*sh_update_pos_fn)(void *sh, void *ent, const float *pos);
typedef void (*em_flush_fn)(void *mgr, void *out_spawned);
typedef void (*em_dtor_fn)(void *mgr);
typedef void (*em_clear_fn)(void *mgr);

static SjShCacheEntry *g_sh_cache = NULL;
static sh_update_pos_fn g_orig_sh_update_pos = NULL;
static em_flush_fn      g_orig_em_flush      = NULL;
static em_dtor_fn       g_orig_em_dtor       = NULL;
static em_dtor_fn       g_orig_em_del_dtor   = NULL;
static em_clear_fn      g_orig_em_clear      = NULL;
static int              g_em_dtor_hooked     = 0;
static int              g_em_flush_hooked    = 0;
static int              g_em_clear_hooked    = 0;

static void sj_awake_on_em_destroy(void *mgr);
static void sj_awake_on_em_clear(void *mgr);
static void sj_wake_on_em_clear(void *mgr);
static void sj_wake_on_em_destroy(void *mgr);

static void sj_sh_update_pos_hook(void *sh, void *ent, const float *pos)
{
  uint32_t guid = *(const uint32_t *)((const uint8_t *)ent + 0x8);
  SjShCacheEntry *slot = &g_sh_cache[guid & SJ_SH_CACHE_MASK];
  float cell_sz = *(const float *)((const uint8_t *)sh + 0x48);
  float fx = pos[0] / cell_sz;
  float fz = pos[1] / cell_sz;

  /* Mirror original 0x1b939f..0x1b9445 exact 2^23 finite floor bounds;
     delegate NaN / Inf / huge floats directly to original & invalidate. */
  if (!(fx >= -8388608.0f && fx < 8388608.0f &&
        fz >= -8388608.0f && fz < 8388608.0f)) {
    g_orig_sh_update_pos(sh, ent, pos);
    if (slot->ent == ent) slot->ent = NULL;
    return;
  }

  int32_t cx = (int32_t)fx;
  if ((float)cx > fx) cx--;
  int32_t cz = (int32_t)fz;
  if ((float)cz > fz) cz--;

  if (slot->sh == sh && slot->ent == ent && slot->cx == cx && slot->cz == cz)
    return;

  g_orig_sh_update_pos(sh, ent, pos);
  slot->sh = sh;
  slot->ent = ent;
  slot->cx = cx;
  slot->cz = cz;
}

static void sj_addnet_on_em_reset(void *mgr);
static void sj_guid_mru_clear(void);
static void sj_comp_awake_clear_all(void);
static void sj_cli_cmask_cache_reset_global(void);

/* Round 11 feature flags (set in sj_dst_opt_linux_init; default 1 for unit tests). */
static int g_opt_flush_fast     = 1;
static int g_opt_addtag_fast    = 1;
static int g_opt_spawn_c_direct = 1;

/* Round 12 feature flags (set in sj_dst_opt_linux_init; default 1 for unit tests). */
static int g_opt_empu_v2         = 1;
static int g_opt_emwu_fast       = 1;
static int g_opt_nv_direct_v2    = 1;
static int g_opt_spawn_entity_v2 = 1;
static int g_opt_bullet_mt_v3    = 1;

/* Round 13 feature flags (set in sj_dst_opt_linux_init; default 1 for unit tests). */
static int g_opt_net_wall_fast   = 1;
static int g_opt_empu_v3         = 1;
static int g_opt_anim_rgba_dedup = 1;
static int g_opt_bullet_solver_mt = 1;

/* Opt 46A + Opt 51A: Per-FlushPendingEntities wake verification & Ents batch context. */
typedef struct SjFlushWakeBatch {
  void *L;
  int ew_verified;
  int pw_verified;
  int es_verified;
  int ents_verified;
  int ew_recheck;
  int pw_recheck;
  int es_recheck;
  int heavy_frame_hit;
} SjFlushWakeBatch;

static SjFlushWakeBatch *g_flush_wake_batch = NULL;
static void sj_pw_mt_cache_invalidate_global(void);

static void sj_em_flush_pending_hook(void *mgr, void *out_spawned)
{
  SjFlushWakeBatch batch;
  SjFlushWakeBatch *prev_batch = g_flush_wake_batch;

  sj_guid_mru_clear();
  /* Invalidate cached cells for all pending-removal entities in [mgr+0xc0..0xc8]
     before FlushPendingEntities removes them from SpatialHash and deletes them. */
  if (g_sh_cache) {
    uint8_t *m = (uint8_t *)mgr;
    void *const *it  = *(void *const *const *)(m + 0xc0);
    void *const *end = *(void *const *const *)(m + 0xc8);
    for (; it < end; it++) {
      const uint8_t *ent = (const uint8_t *)(*it);
      if (!ent) continue;
      uint32_t guid = *(const uint32_t *)(ent + 0x8);
      SjShCacheEntry *slot = &g_sh_cache[guid & SJ_SH_CACHE_MASK];
      if (slot->ent == ent) slot->ent = NULL;
    }
  }

  if (g_opt_flush_fast) {
    memset(&batch, 0, sizeof(batch));
    g_flush_wake_batch = &batch;
    sj_pw_mt_cache_invalidate_global();
  }
  {
    uint64_t fl_t0 = 0;
    if (__builtin_expect(g_opt_profile_cpp && g_prof_empu.active, 0)) {
      uint8_t *m = (uint8_t *)mgr;
      void **ab = *(void ***)(m + 0xd8), **ae = *(void ***)(m + 0xe0);
      void **rb = *(void ***)(m + 0xc0), **re = *(void ***)(m + 0xc8);
      g_prof_empu.flush_calls++;
      if (ae > ab) g_prof_empu.n_add += (uint32_t)(ae - ab);
      if (re > rb) g_prof_empu.n_rem += (uint32_t)(re - rb);
      fl_t0 = sj_prof_now_ns();
    }
    g_orig_em_flush(mgr, out_spawned);
    if (__builtin_expect(fl_t0 != 0, 0))
      g_prof_empu.ns_flush += sj_prof_now_ns() - fl_t0;
  }
  if (g_opt_flush_fast) {
    g_flush_wake_batch = prev_batch;
  }
}

static void sj_addnet_on_em_reset(void *mgr);

static void sj_em_dtor_hook(void *mgr)
{
  sj_guid_mru_clear();
  if (g_sh_cache)
    memset(g_sh_cache, 0, SJ_SH_CACHE_SIZE * sizeof(SjShCacheEntry));
  sj_awake_on_em_destroy(mgr);
  sj_comp_awake_clear_all();
  sj_wake_on_em_destroy(mgr);
  sj_addnet_on_em_reset(mgr);
  sj_cli_cmask_cache_reset_global();
  g_orig_em_dtor(mgr);
}

static void sj_em_del_dtor_hook(void *mgr)
{
  sj_guid_mru_clear();
  if (g_sh_cache)
    memset(g_sh_cache, 0, SJ_SH_CACHE_SIZE * sizeof(SjShCacheEntry));
  sj_awake_on_em_destroy(mgr);
  sj_comp_awake_clear_all();
  sj_wake_on_em_destroy(mgr);
  sj_addnet_on_em_reset(mgr);
  sj_cli_cmask_cache_reset_global();
  g_orig_em_del_dtor(mgr);
}

static int ensure_em_dtor_hooked(void)
{
  void *orig_d0 = NULL, *orig_d1 = NULL;
  if (g_em_dtor_hooked) return 1;
  if (!opt_verify_vtable_slot(DST_OFF_EM_VTBL + 0x00, DST_OFF_EM_DTOR, "em_dtor") ||
      !opt_verify_vtable_slot(DST_OFF_EM_VTBL + 0x08, DST_OFF_EM_DEL_DTOR, "em_del_dtor"))
    return 0;
  if (!opt_patch_vtable_slot(DST_OFF_EM_VTBL + 0x00, DST_OFF_EM_DTOR, (void *)sj_em_dtor_hook, &orig_d0, "em_dtor") ||
      !opt_patch_vtable_slot(DST_OFF_EM_VTBL + 0x08, DST_OFF_EM_DEL_DTOR, (void *)sj_em_del_dtor_hook, &orig_d1, "em_del_dtor"))
    return 0;
  g_orig_em_dtor     = (em_dtor_fn)orig_d0;
  g_orig_em_del_dtor = (em_dtor_fn)orig_d1;
  g_em_dtor_hooked   = 1;
  return 1;
}

static int ensure_em_flush_hooked(void)
{
  /* 0x1b9790: endbr64; push r15; push r14; mov r14, rdi (7B stolen) */
  static const uint8_t p_flush[11] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x41,0x56,0x49,0x89,0xfe
  };
  void *orig_fl = NULL;
  if (g_em_flush_hooked) return 1;
  if (!opt_verify_bytes(DST_OFF_EM_FLUSH_PENDING, p_flush, sizeof(p_flush), "em_flush_pending"))
    return 0;
  if (!opt_install_callorig(DST_OFF_EM_FLUSH_PENDING, p_flush, 7,
                            (void *)sj_em_flush_pending_hook, &orig_fl,
                            "em_flush_pending"))
    return 0;
  g_orig_em_flush   = (em_flush_fn)orig_fl;
  g_em_flush_hooked = 1;
  return 1;
}

static void sj_em_clear_hook(void *mgr)
{
  sj_guid_mru_clear();
  sj_awake_on_em_clear(mgr);
  sj_comp_awake_clear_all();
  sj_wake_on_em_clear(mgr);
  sj_addnet_on_em_reset(mgr);
  sj_cli_cmask_cache_reset_global();
  g_orig_em_clear(mgr);
}

static int ensure_em_clear_hooked(void)
{
  /* 0x1b1ee0: endbr64; push r15 (6B stolen) */
  static const uint8_t p_clear[12] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54
  };
  void *orig_clr = NULL;
  if (g_em_clear_hooked) return 1;
  if (!opt_verify_bytes(DST_OFF_EM_CLEAR, p_clear, sizeof(p_clear), "em_clear"))
    return 0;
  if (!opt_install_callorig(DST_OFF_EM_CLEAR, p_clear, 6,
                            (void *)sj_em_clear_hook, &orig_clr, "em_clear"))
    return 0;
  g_orig_em_clear   = (em_clear_fn)orig_clr;
  g_em_clear_hooked = 1;
  return 1;
}

static int install_opt_spatialhash(void)
{
  /* 0x1b9380: endbr64; push r13; push r12; push rbp; push rbx (6B stolen) */
  static const uint8_t p_sh[10] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x55,0x41,0x54,0x55,0x53
  };
  static const uint8_t p_flush[11] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x41,0x56,0x49,0x89,0xfe
  };

  if (!opt_verify_bytes(DST_OFF_SH_UPDATE_POS, p_sh, sizeof(p_sh), "sh_update_pos"))
    return 0;
  if (!g_em_flush_hooked &&
      !opt_verify_bytes(DST_OFF_EM_FLUSH_PENDING, p_flush, sizeof(p_flush), "em_flush_pending"))
    return 0;
  if (!g_em_dtor_hooked &&
      (!opt_verify_vtable_slot(DST_OFF_EM_VTBL + 0x00, DST_OFF_EM_DTOR, "em_dtor") ||
       !opt_verify_vtable_slot(DST_OFF_EM_VTBL + 0x08, DST_OFF_EM_DEL_DTOR, "em_del_dtor")))
    return 0;

  g_sh_cache = (SjShCacheEntry *)calloc(SJ_SH_CACHE_SIZE, sizeof(SjShCacheEntry));
  if (!g_sh_cache) return 0;

  void *orig_sh = NULL;
  if (!opt_install_callorig(DST_OFF_SH_UPDATE_POS, p_sh, 6, (void *)sj_sh_update_pos_hook, &orig_sh, "sh_update_pos") ||
      !ensure_em_flush_hooked() ||
      !ensure_em_dtor_hooked())
    return 0;

  g_orig_sh_update_pos = (sh_update_pos_fn)orig_sh;
  return 1;
}

/* =========================================================================
** Opt 7: GetEntityByGUID Fast Profiler-Free Interpolation Search
** ========================================================================= */

SJ_OPT_API void *sj_search_entity_vec(uint8_t *const *begin,
                                      uint8_t *const *end, uint32_t guid)
{
  size_t lo, hi;
  uint32_t lo_g, hi_g;
  int interp_steps;

  if (begin >= end) return NULL;
  lo = 0;
  hi = (size_t)(end - begin) - 1;
  lo_g = *(const uint32_t *)(begin[lo] + 0x8);
  if (guid <= lo_g) return (guid == lo_g) ? (void *)begin[lo] : NULL;
  if (lo == hi) return NULL;
  hi_g = *(const uint32_t *)(begin[hi] + 0x8);
  if (guid >= hi_g) return (guid == hi_g) ? (void *)begin[hi] : NULL;

  /* Safeguarded interpolation search: 1-2 probes for dense/monotonic GUIDs,
     strictly O(log N) worst case via binary midpoint fallback. */
  interp_steps = 3;
  while (lo + 1 < hi) {
    size_t mid;
    if (interp_steps > 0 && hi_g > lo_g && (hi - lo) > 8) {
      uint64_t span = (uint64_t)(hi - lo);
      uint64_t off = ((uint64_t)(guid - lo_g) * span) / (uint64_t)(hi_g - lo_g);
      mid = lo + (size_t)off;
      if (mid <= lo) mid = lo + 1;
      else if (mid >= hi) mid = hi - 1;
      interp_steps--;
    } else {
      mid = lo + ((hi - lo) >> 1);
    }
    uint8_t *ent = begin[mid];
    uint32_t g = *(const uint32_t *)(ent + 0x8);
    if (g == guid) return (void *)ent;
    if (g < guid) {
      lo = mid;
      lo_g = g;
    } else {
      hi = mid;
      hi_g = g;
    }
  }
  return NULL;
}

/* Opt 39A: Main-thread lock-free slab allocator + 1-entry GUID MRU cache. */
#ifndef STARVEJIT_OPT_UNIT_TEST
#define SJ_SLAB_MAX_CHUNKS 64u

typedef struct SjSlabChunk {
  uintptr_t base;
  uintptr_t end;
} SjSlabChunk;

typedef struct SjSlabPool {
  size_t elem_size;
  size_t chunk_elems;
  void *freelist;
  uint8_t *bump;
  uint8_t *bump_end;
  uintptr_t min_addr;
  uintptr_t max_addr;
  uint32_t nchunks;
  SjSlabChunk chunks[SJ_SLAB_MAX_CHUNKS];
} SjSlabPool;
#endif

SJ_OPT_API void sj_slab_init(SjSlabPool *p, size_t elem_size, size_t chunk_elems)
{
  if (!p) return;
  memset(p, 0, sizeof(*p));
  if (elem_size < sizeof(void *))
    elem_size = sizeof(void *);
  elem_size = (elem_size + 7u) & ~(size_t)7u;
  if (chunk_elems == 0)
    chunk_elems = 1024u;
  p->elem_size = elem_size;
  p->chunk_elems = chunk_elems;
}

#ifdef STARVEJIT_OPT_UNIT_TEST
SJ_OPT_API void sj_slab_free_all(SjSlabPool *p)
{
  uint32_t i;
  if (!p) return;
  for (i = 0; i < p->nchunks; i++) {
    free((void *)p->chunks[i].base);
  }
  p->freelist = NULL;
  p->bump = NULL;
  p->bump_end = NULL;
  p->min_addr = 0;
  p->max_addr = 0;
  p->nchunks = 0;
}
#endif

SJ_OPT_API void *sj_slab_alloc(SjSlabPool *p)
{
  void *slot;
  if (!p || p->elem_size == 0)
    return NULL;
  slot = p->freelist;
  if (slot) {
    p->freelist = *(void **)slot;
    return slot;
  }
  if (p->bump < p->bump_end) {
    uint8_t *r = p->bump;
    p->bump += p->elem_size;
    return (void *)r;
  }
  if (p->nchunks >= SJ_SLAB_MAX_CHUNKS)
    return NULL;
  {
    size_t bytes = p->elem_size * p->chunk_elems;
    uint8_t *mem = (uint8_t *)malloc(bytes);
    uintptr_t b, e;
    if (!mem)
      return NULL;
    b = (uintptr_t)mem;
    e = b + bytes;
    p->chunks[p->nchunks].base = b;
    p->chunks[p->nchunks].end = e;
    p->nchunks++;
    if (p->min_addr == 0 || b < p->min_addr) p->min_addr = b;
    if (e > p->max_addr) p->max_addr = e;
    p->bump = mem + p->elem_size;
    p->bump_end = mem + bytes;
    return (void *)mem;
  }
}

SJ_OPT_API int sj_slab_owns(const SjSlabPool *p, const void *ptr)
{
  uintptr_t a;
  uint32_t i;
  if (!p || !ptr || p->nchunks == 0)
    return 0;
  a = (uintptr_t)ptr;
  if (a < p->min_addr || a >= p->max_addr)
    return 0;
  for (i = 0; i < p->nchunks; i++) {
    if (a >= p->chunks[i].base && a < p->chunks[i].end)
      return 1;
  }
  return 0;
}

SJ_OPT_API int sj_slab_free(SjSlabPool *p, void *ptr)
{
  if (!sj_slab_owns(p, ptr))
    return 0;
  *(void **)ptr = p->freelist;
  p->freelist = ptr;
  return 1;
}

static int g_opt_netvar_slab_db = 0;
static int g_opt_ent_dtor_hooked = 0;
static void *g_guid_mru_mgr = NULL;
static uint32_t g_guid_mru_guid = 0;
static void *g_guid_mru_ent = NULL;

static void sj_guid_mru_clear(void)
{
  g_guid_mru_mgr = NULL;
  g_guid_mru_guid = 0;
  g_guid_mru_ent = NULL;
}

static void sj_guid_mru_invalidate(const void *ent)
{
  if (ent && g_guid_mru_ent == ent) {
    g_guid_mru_ent = NULL;
    g_guid_mru_mgr = NULL;
    g_guid_mru_guid = 0;
  }
}

static void *sj_get_entity_by_guid(void *mgr, uint32_t guid)
{
  const uint8_t *m = (const uint8_t *)mgr;
  uint8_t *const *b1, *const *e1, *const *b2, *const *e2;
  void *res;

  if (g_opt_netvar_slab_db && g_opt_ent_dtor_hooked &&
      mgr == g_guid_mru_mgr && guid == g_guid_mru_guid && g_guid_mru_ent) {
    if (*(const uint32_t *)((const uint8_t *)g_guid_mru_ent + 0x8) == guid)
      return g_guid_mru_ent;
    g_guid_mru_ent = NULL;
  }

  b1 = *(uint8_t *const *const *)(m + 0xa8);
  e1 = *(uint8_t *const *const *)(m + 0xb0);
  res = sj_search_entity_vec(b1, e1, guid);
  if (!res) {
    b2 = *(uint8_t *const *const *)(m + 0xd8);
    e2 = *(uint8_t *const *const *)(m + 0xe0);
    res = sj_search_entity_vec(b2, e2, guid);
  }
  if (res && g_opt_netvar_slab_db && g_opt_ent_dtor_hooked) {
    g_guid_mru_mgr = mgr;
    g_guid_mru_guid = guid;
    g_guid_mru_ent = res;
  }
  return res;
}

static int install_opt_guid(void)
{
  static const uint8_t p_guid[12] = { 0xf3,0x0f,0x1e,0xfa, 0x41,0x55,0xb9,0xc4, 0x00,0x00,0x00,0x48 };
  return opt_install_dropin(DST_OFF_GET_ENT_BY_GUID, p_guid, sizeof(p_guid),
                            (void *)sj_get_entity_by_guid, "get_entity_by_guid");
}

/* =========================================================================
** Opt 8: Server 64-Slot UpdateReplicaVisibilityMask Lazy Connected Slots
** Opt 9: Server ReplicaManager3 Per-Tick AutoConstructByQuery Pacing
** ========================================================================= */

#ifndef STARVEJIT_OPT_UNIT_TEST
typedef struct SjOrderedPair {
  void *key;
  void *val;
} SjOrderedPair;
#endif

typedef struct SjRmSet {
  uintptr_t *slots; /* 0 = empty, 1 = tombstone, else Replica3* */
  size_t cap;
  size_t size;
  size_t used;
} SjRmSet;

typedef struct SjRmStagingSlot {
  void **items;
  uint32_t cnt;
  uint32_t cap;
} SjRmStagingSlot;

typedef void (*ol_insert_fn)(void *list, void **key_ptr, void **val_ptr);
typedef uint8_t (*ol_remove_key_fn)(void *list, void **key_ptr);
typedef void (*ol_clear_fn)(void *list, uint8_t do_not_dealloc, const char *file, uint32_t line);
typedef void *(*op_new_arr_fn)(size_t bytes);
typedef void (*op_del_arr_fn)(void *ptr);
typedef void *(*nm_find_client_fn)(void *nm, void *sys_addr);
typedef void (*rm_dtor_fn)(void *rm);
typedef void (*query_rep_list_fn)(void *conn, void *out_construct, void *out_destroy);

static int g_opt_vismask_on = 0;
static int g_opt_fast_addnet = 0;
static int g_opt_replica_budget = 0;
static int g_in_query_replica_list = 0;
static int g_construct_budget = 0;
static int g_opt_autoconstruct_fast = 0;
static uint64_t g_ac_start_ns = 0;

typedef void (*autoconstruct_by_query_fn)(void *conn, void *rm3,
                                          int send_ts, uint64_t cur_time);
static autoconstruct_by_query_fn g_orig_autoconstruct_by_query = NULL;

#ifndef STARVEJIT_OPT_UNIT_TEST
typedef struct SjMockLsr {
  void *replica;
  uint64_t f8;
  uint64_t f10;
} SjMockLsr;
#endif

typedef struct SjLsrSortItem {
  uint32_t key;
  uint32_t ord;
  SjMockLsr *lsr;
} SjLsrSortItem;

static int sj_lsr_sort_cmp(const void *pa, const void *pb)
{
  const SjLsrSortItem *a = (const SjLsrSortItem *)pa;
  const SjLsrSortItem *b = (const SjLsrSortItem *)pb;
  if (a->key < b->key) return -1;
  if (a->key > b->key) return 1;
  if (a->ord < b->ord) return -1;
  if (a->ord > b->ord) return 1;
  return 0;
}

/* Opt 45B: O(N log N + M) bulk sorted merge into Connection_RM3::constructedReplicas
   ([conn+0x30]), exact match to calling 0x30ed70 N times (first-seen wins on dup key,
   existing elements in old_arr always win over new_arr). */
SJ_OPT_API uint32_t sj_conn_ol_bulk_merge(SjMockLsr *const *old_arr,
                                          uint32_t n_old,
                                          SjMockLsr **new_arr,
                                          uint32_t n_new,
                                          SjMockLsr **out_arr,
                                          uint32_t (*get_key)(const void *replica))
{
  SjLsrSortItem stk[512];
  SjLsrSortItem *items = stk;
  uint32_t i, ia = 0, ib = 0, o = 0, uniq_new = 0;

  if (n_new == 0) {
    if (n_old > 0 && out_arr != old_arr)
      memcpy(out_arr, old_arr, (size_t)n_old * sizeof(SjMockLsr *));
    return n_old;
  }

  if (n_new > 512u) {
    items = (SjLsrSortItem *)malloc((size_t)n_new * sizeof(SjLsrSortItem));
    if (!items) {
      /* OOM fallback: copy old_arr only; caller will fall back to stock path. */
      return UINT32_MAX;
    }
  }

  for (i = 0; i < n_new; i++) {
    items[i].key = get_key(new_arr[i]->replica);
    items[i].ord = i;
    items[i].lsr = new_arr[i];
  }
  if (n_new > 1u)
    qsort(items, n_new, sizeof(SjLsrSortItem), sj_lsr_sort_cmp);

  /* Deduplicate new items in-place (first-seen ord wins on equal key). */
  for (i = 0; i < n_new; i++) {
    if (uniq_new == 0 || items[i].key != items[uniq_new - 1u].key)
      items[uniq_new++] = items[i];
  }

  while (ia < n_old && ib < uniq_new) {
    uint32_t ka = get_key(old_arr[ia]->replica);
    uint32_t kb = items[ib].key;
    if (ka < kb) {
      out_arr[o++] = old_arr[ia++];
    } else if (kb < ka) {
      out_arr[o++] = items[ib++].lsr;
    } else {
      /* Duplicate of existing entry in old_arr: existing wins (matches 0x30ed70). */
      out_arr[o++] = old_arr[ia++];
      ib++;
    }
  }
  while (ia < n_old)
    out_arr[o++] = old_arr[ia++];
  while (ib < uniq_new)
    out_arr[o++] = items[ib++].lsr;

  if (items != stk)
    free(items);
  return o;
}

/* Opt 45C: O(1) early-break decision in QueryReplicaList Phase 1. */
SJ_OPT_API int sj_qrl_should_early_break(uint32_t n_cons, uint32_t budget,
                                         int time_guard_on,
                                         uint64_t elapsed_ns,
                                         uint64_t limit_ns)
{
  if (budget > 0u && n_cons >= budget)
    return 1;
  if (time_guard_on && n_cons >= 64u && elapsed_ns >= limit_ns)
    return 1;
  return 0;
}

static void *g_rm_ptr = NULL;
static uint64_t g_rm_active_slots = 0;
static SjRmSet g_rm_set = { NULL, 0, 0, 0 };
static SjRmStagingSlot g_rm_staging[64];

static rm_dtor_fn        g_orig_rm_dtor         = NULL;
static rm_dtor_fn        g_orig_rm_del_dtor     = NULL;
static query_rep_list_fn g_orig_query_rep_list  = NULL;

/* Opt 34A: Pure OrderedList bulk kernels (unit-tested in r8). */
SJ_OPT_API void sj_ol_remove_at_index_raw(SjOrderedPair *arr,
                                          uint32_t *size_ptr,
                                          uint32_t idx)
{
  uint32_t n = *size_ptr;
  if (n == 0)
    return;
  if (idx < n - 1u) {
    memmove(&arr[idx], &arr[idx + 1u],
            (size_t)(n - 1u - idx) * sizeof(SjOrderedPair));
  }
  *size_ptr = n - 1u;
}

SJ_OPT_API uint32_t sj_ol_compact_keep_mask(SjOrderedPair *arr, uint32_t size,
                                            const uint8_t *remove_flags)
{
  uint32_t i, dst = 0;
  for (i = 0; i < size; i++) {
    if (!remove_flags[i]) {
      if (dst != i)
        arr[dst] = arr[i];
      dst++;
    }
  }
  return dst;
}

SJ_OPT_API uint32_t sj_ol_merge_sorted_dedup(const SjOrderedPair *a, uint32_t na,
                                             void *const *b_sorted, uint32_t nb,
                                             SjOrderedPair *out)
{
  uint32_t ia = 0, ib = 0, o = 0;
  uintptr_t last_k = 0;
  int has_last = 0;

  while (ia < na && ib < nb) {
    uintptr_t ka = (uintptr_t)a[ia].key;
    uintptr_t kb = (uintptr_t)b_sorted[ib];
    SjOrderedPair pick;
    uintptr_t k;
    if (ka < kb) {
      pick = a[ia++];
      k = ka;
    } else if (kb < ka) {
      pick.key = b_sorted[ib];
      pick.val = b_sorted[ib];
      ib++;
      k = kb;
    } else {
      pick = a[ia++];
      ib++;
      k = ka;
    }
    if (!has_last || k != last_k) {
      out[o++] = pick;
      last_k = k;
      has_last = 1;
    }
  }
  while (ia < na) {
    uintptr_t k = (uintptr_t)a[ia].key;
    SjOrderedPair pick = a[ia++];
    if (!has_last || k != last_k) {
      out[o++] = pick;
      last_k = k;
      has_last = 1;
    }
  }
  while (ib < nb) {
    uintptr_t k = (uintptr_t)b_sorted[ib];
    void *p = b_sorted[ib++];
    if (!has_last || k != last_k) {
      out[o].key = p;
      out[o].val = p;
      o++;
      last_k = k;
      has_last = 1;
    }
  }
  return o;
}

SJ_OPT_API int sj_ol_find_ptr(const SjOrderedPair *arr, uint32_t n,
                              const void *key)
{
  uintptr_t target = (uintptr_t)key;
  uint32_t lo = 0, hi = n;
  while (lo < hi) {
    uint32_t mid = lo + ((hi - lo) >> 1);
    uintptr_t cur = (uintptr_t)arr[mid].key;
    if (cur == target)
      return 1;
    if (cur < target)
      lo = mid + 1u;
    else
      hi = mid;
  }
  return 0;
}

static int sj_rm_set_contains(const SjRmSet *s, const void *replica)
{
  uintptr_t k = (uintptr_t)replica;
  size_t mask, idx;
  if (!s->slots || s->size == 0 || k <= 1u) return 0;
  mask = s->cap - 1;
  idx = sj_ptr_hash_idx(k, mask);
  for (;;) {
    uintptr_t cur = s->slots[idx];
    if (cur == k) return 1;
    if (cur == 0) return 0;
    idx = (idx + 1) & mask;
  }
}

static void sj_rm_staging_reset_all(void)
{
  int s;
  for (s = 0; s < 64; s++)
    g_rm_staging[s].cnt = 0;
}

static void sj_rm_staging_push(int slot, void *replica)
{
  SjRmStagingSlot *st = &g_rm_staging[slot];
  if (st->cnt >= st->cap) {
    uint32_t ncap = (st->cap == 0) ? 256u : st->cap * 2u;
    void **nbuf = (void **)realloc(st->items, (size_t)ncap * sizeof(void *));
    if (!nbuf) {
      /* OOM fallback: insert directly via Klei's OrderedList::Insert. */
      ol_insert_fn ol_ins = (ol_insert_fn)(g_opt_pie + DST_OFF_OL_INSERT);
      void *pending_list = (uint8_t *)g_rm_ptr + 0x8a8 + (size_t)slot * 0x28;
      ol_ins(pending_list, &replica, &replica);
      return;
    }
    st->items = nbuf;
    st->cap = ncap;
  }
  st->items[st->cnt++] = replica;
}

static void sj_ol_merge_into_list(uint8_t *list, void *const *b_sorted,
                                  uint32_t nb)
{
  SjOrderedPair *old_arr;
  uint32_t na, old_cap;

  if (nb == 0)
    return;

  old_arr = *(SjOrderedPair **)list;
  na = *(const uint32_t *)(list + 0x08);
  old_cap = *(const uint32_t *)(list + 0x0c);

  if (na == 0 && old_arr != NULL && old_cap >= nb) {
    uint32_t out_n = sj_ol_merge_sorted_dedup(NULL, 0, b_sorted, nb, old_arr);
    *(uint32_t *)(list + 0x08) = out_n;
    list[0x20] = 0;
    return;
  }

  {
    uint32_t need = na + nb;
    uint32_t new_cap = (need < 16u) ? 16u : need;
    op_new_arr_fn op_new_arr = (op_new_arr_fn)(g_opt_pie + DST_OFF_OP_NEW_ARR);
    op_del_arr_fn op_del_arr = (op_del_arr_fn)(g_opt_pie + DST_OFF_OP_DEL_ARR);
    SjOrderedPair *new_arr = (SjOrderedPair *)op_new_arr(
        (size_t)new_cap * sizeof(SjOrderedPair));
    uint32_t out_n;
    if (!new_arr) {
      /* OOM fallback: insert individually. */
      ol_insert_fn ol_ins = (ol_insert_fn)(g_opt_pie + DST_OFF_OL_INSERT);
      uint32_t i;
      for (i = 0; i < nb; i++) {
        void *p = b_sorted[i];
        ol_ins(list, &p, &p);
      }
      return;
    }
    out_n = sj_ol_merge_sorted_dedup(old_arr, na, b_sorted, nb, new_arr);
    if (old_arr)
      op_del_arr(old_arr);
    *(SjOrderedPair **)list = new_arr;
    *(uint32_t *)(list + 0x08) = out_n;
    *(uint32_t *)(list + 0x0c) = new_cap;
    list[0x20] = 0;
  }
}

static void sj_ol_remove_at_index_hook(void *list_ptr, uint32_t idx)
{
  uint8_t *l = (uint8_t *)list_ptr;
  SjOrderedPair *arr = *(SjOrderedPair **)l;
  uint32_t *size_ptr = (uint32_t *)(l + 0x08);
  sj_ol_remove_at_index_raw(arr, size_ptr, idx);
}

static void sj_rm_set_rehash(SjRmSet *s, size_t min_cap)
{
  size_t cap = 256;
  while (cap < min_cap) cap <<= 1;
  uintptr_t *ns = (uintptr_t *)calloc(cap, sizeof(uintptr_t));
  if (!ns) return;

  size_t mask = cap - 1;
  if (s->slots) {
    size_t i;
    for (i = 0; i < s->cap; i++) {
      uintptr_t k = s->slots[i];
      if (k > 1u) {
        size_t idx = sj_ptr_hash_idx(k, mask);
        while (ns[idx] != 0) idx = (idx + 1) & mask;
        ns[idx] = k;
      }
    }
    free(s->slots);
  }
  s->slots = ns;
  s->cap = cap;
  s->used = s->size;
}

static void sj_rm_set_clear(SjRmSet *s)
{
  if (s->slots)
    memset(s->slots, 0, s->cap * sizeof(uintptr_t));
  s->size = 0;
  s->used = 0;
}

static void sj_rm_set_add(SjRmSet *s, void *replica)
{
  uintptr_t k = (uintptr_t)replica;
  size_t mask, idx;
  uintptr_t *first_tomb = NULL;

  if (k <= 1u) return;
  if (!s->slots || (s->used + 1u) * 10u >= s->cap * 7u) {
    sj_rm_set_rehash(s, s->size * 2u + 256u);
    if (!s->slots) return;
  }

  mask = s->cap - 1;
  idx = sj_ptr_hash_idx(k, mask);
  for (;;) {
    uintptr_t cur = s->slots[idx];
    if (cur == k) return;
    if (cur == 1u) {
      if (!first_tomb) first_tomb = &s->slots[idx];
    } else if (cur == 0) {
      if (first_tomb) {
        *first_tomb = k;
        s->size++;
      } else {
        s->slots[idx] = k;
        s->size++;
        s->used++;
      }
      return;
    }
    idx = (idx + 1) & mask;
  }
}

static void sj_rm_set_remove(SjRmSet *s, void *replica)
{
  uintptr_t k = (uintptr_t)replica;
  size_t mask, idx;
  if (!s->slots || s->size == 0 || k <= 1u) return;
  mask = s->cap - 1;
  idx = sj_ptr_hash_idx(k, mask);
  for (;;) {
    uintptr_t cur = s->slots[idx];
    if (cur == k) {
      s->slots[idx] = 1u;
      s->size--;
      return;
    }
    if (cur == 0) return;
    idx = (idx + 1) & mask;
  }
}

static int sj_ptr_cmp(const void *a, const void *b)
{
  uintptr_t pa = *(const uintptr_t *)a;
  uintptr_t pb = *(const uintptr_t *)b;
  if (pa < pb) return -1;
  if (pa > pb) return 1;
  return 0;
}

static void sj_rm_materialize_slot(void *rm, int slot)
{
  uint8_t *list = (uint8_t *)rm + 0x8a8 + (size_t)slot * 0x28;
  ol_clear_fn ol_clear = (ol_clear_fn)(g_opt_pie + DST_OFF_OL_CLEAR);
  uint64_t bit = 1ULL << slot;

  /* Reset slot's pending list and staging buffer cleanly before bulk population. */
  g_rm_staging[slot].cnt = 0;
  list[0x20] = 0;
  ol_clear(list, 0, NULL, 0);

  if (g_rm_set.size == 0 || !g_rm_set.slots) {
    g_rm_active_slots |= bit;
    return;
  }

  void **tmp = (void **)malloc(g_rm_set.size * sizeof(void *));
  if (!tmp) {
    /* OOM fallback: populate directly via Klei's OrderedList::Insert. */
    ol_insert_fn ol_ins = (ol_insert_fn)(g_opt_pie + DST_OFF_OL_INSERT);
    size_t i;
    for (i = 0; i < g_rm_set.cap; i++) {
      uintptr_t k = g_rm_set.slots[i];
      if (k > 1u) {
        void *r = (void *)k;
        if ((*(const uint64_t *)((const uint8_t *)r + 0x190) & bit) == 0)
          ol_ins(list, &r, &r);
      }
    }
    g_rm_active_slots |= bit;
    return;
  }

  size_t count = 0;
  size_t i;
  for (i = 0; i < g_rm_set.cap; i++) {
    uintptr_t k = g_rm_set.slots[i];
    if (k > 1u) {
      const uint8_t *r = (const uint8_t *)k;
      /* Bit == 0 in replica+0x190 means visible to this client slot. */
      if ((*(const uint64_t *)(r + 0x190) & bit) == 0)
        tmp[count++] = (void *)k;
    }
  }

  if (count > 1)
    qsort(tmp, count, sizeof(void *), sj_ptr_cmp);

  if (count > 0) {
    uint32_t cap = (count < 16) ? 16u : (uint32_t)count;
    op_new_arr_fn op_new_arr = (op_new_arr_fn)(g_opt_pie + DST_OFF_OP_NEW_ARR);
    SjOrderedPair *arr = (SjOrderedPair *)op_new_arr((size_t)cap * sizeof(SjOrderedPair));
    for (i = 0; i < count; i++) {
      arr[i].key = tmp[i];
      arr[i].val = tmp[i];
    }
    *(SjOrderedPair **)list = arr;
    *(uint32_t *)(list + 0x08) = (uint32_t)count;
    *(uint32_t *)(list + 0x0c) = cap;
  }

  free(tmp);
  g_rm_active_slots |= bit;
}

/* Opt 34A: Flush O(1)-staged visible replicas for a client slot into pending_list
   in one O(K log K + N) pass instead of K individual O(N) OrderedList::Insert shifts. */
static void sj_rm_flush_staging_slot(void *rm, int slot)
{
  SjRmStagingSlot *st = &g_rm_staging[slot];
  uint32_t i, live = 0;
  uint64_t bit = 1ULL << slot;
  uint8_t *pending_list;

  if (st->cnt == 0)
    return;

  for (i = 0; i < st->cnt; i++) {
    void *r = st->items[i];
    if (sj_rm_set_contains(&g_rm_set, r) &&
        (*(const uint64_t *)((const uint8_t *)r + 0x190) & bit) == 0) {
      st->items[live++] = r;
    }
  }
  st->cnt = 0;

  if (live == 0)
    return;
  if (live > 1)
    qsort(st->items, live, sizeof(void *), sj_ptr_cmp);

  pending_list = (uint8_t *)rm + 0x8a8 + (size_t)slot * 0x28;
  sj_ol_merge_into_list(pending_list, st->items, live);
}

static void sj_rm_update_vis_mask(void *rm, void *replica,
                                  uint64_t hidden_mask, uint64_t changed_mask)
{
  ol_insert_fn ol_ins = (ol_insert_fn)(g_opt_pie + DST_OFF_OL_INSERT);
  ol_remove_key_fn ol_rem = (ol_remove_key_fn)(g_opt_pie + DST_OFF_OL_REMOVE_KEY);

  if (rm != g_rm_ptr) {
    g_rm_ptr = rm;
    g_rm_active_slots = 0;
    sj_rm_set_clear(&g_rm_set);
    sj_rm_staging_reset_all();
  }

  /* Always update the replica's authoritative hidden-from-clients bitmask. */
  *(uint64_t *)((uint8_t *)replica + 0x190) = hidden_mask;

  /* Track replica in O(1) flat set so future joining clients materialize it. */
  sj_rm_set_add(&g_rm_set, replica);

  /* Only update OrderedLists for currently connected/materialized slots. */
  uint64_t mask = changed_mask & g_rm_active_slots;
  while (mask != 0) {
    int slot = __builtin_ctzll(mask);
    mask &= mask - 1;
    uint8_t *pending_list = (uint8_t *)rm + 0x8a8 + (size_t)slot * 0x28;
    if ((hidden_mask >> slot) & 1ULL) {
      if (*(const uint32_t *)(pending_list + 0x08) > 0)
        ol_rem(pending_list, &replica);
    } else if (g_opt_fast_addnet) {
      sj_rm_staging_push(slot, replica);
    } else {
      ol_ins(pending_list, &replica, &replica);
    }
  }
}

static void sj_rm_remove_from_all_maps(void *rm, void *replica)
{
  ol_remove_key_fn ol_rem = (ol_remove_key_fn)(g_opt_pie + DST_OFF_OL_REMOVE_KEY);

  if (rm == g_rm_ptr) {
    sj_rm_set_remove(&g_rm_set, replica);
    uint64_t mask = g_rm_active_slots;
    while (mask != 0) {
      int slot = __builtin_ctzll(mask);
      mask &= mask - 1;
      size_t off = (size_t)slot * 0x28;
      uint8_t *l_cons = (uint8_t *)rm + 0x12a8 + off;
      uint8_t *l_pend = (uint8_t *)rm + 0x08a8 + off;
      uint8_t *l_alr  = (uint8_t *)rm + 0x1ca8 + off;
      if (*(const uint32_t *)(l_cons + 0x08) > 0) ol_rem(l_cons, &replica);
      if (*(const uint32_t *)(l_pend + 0x08) > 0) ol_rem(l_pend, &replica);
      if (*(const uint32_t *)(l_alr  + 0x08) > 0) ol_rem(l_alr,  &replica);
    }
    return;
  }

  /* Fallback for unexpected ReplicaManager instance: scan all 64 slots. */
  size_t slot;
  for (slot = 0; slot < 64; slot++) {
    size_t off = slot * 0x28;
    ol_rem((uint8_t *)rm + 0x12a8 + off, &replica);
    ol_rem((uint8_t *)rm + 0x08a8 + off, &replica);
    ol_rem((uint8_t *)rm + 0x1ca8 + off, &replica);
  }
}

static void sj_rm_reset_client_slots(void *rm, uint64_t slot_mask)
{
  ol_clear_fn ol_clear = (ol_clear_fn)(g_opt_pie + DST_OFF_OL_CLEAR);
  uint64_t mask = slot_mask;

  sj_cli_cmask_cache_reset_global();

  /* When a client disconnects from slot k, clear all 3 maps for slot k and
     mark slot k inactive (lazy). The next client to occupy slot k will
     bulk-materialize pending replicas in O(N log N) on its first query. */
  while (mask != 0) {
    int slot = __builtin_ctzll(mask);
    mask &= mask - 1;
    size_t off = (size_t)slot * 0x28;
    uint8_t *l_pend = (uint8_t *)rm + 0x08a8 + off;
    uint8_t *l_cons = (uint8_t *)rm + 0x12a8 + off;
    uint8_t *l_alr  = (uint8_t *)rm + 0x1ca8 + off;

    l_pend[0x20] = 0;
    ol_clear(l_pend, 0, NULL, 0);
    l_cons[0x20] = 0;
    ol_clear(l_cons, 0, NULL, 0);
    l_alr[0x20] = 0;
    ol_clear(l_alr, 0, NULL, 0);

    if (rm == g_rm_ptr) {
      g_rm_active_slots &= ~(1ULL << slot);
      g_rm_staging[slot].cnt = 0;
    }
  }
}

static void sj_rm_dtor_hook(void *rm)
{
  if (rm == g_rm_ptr) {
    g_rm_ptr = NULL;
    g_rm_active_slots = 0;
    sj_rm_set_clear(&g_rm_set);
    sj_rm_staging_reset_all();
  }
  g_orig_rm_dtor(rm);
}

static void sj_rm_del_dtor_hook(void *rm)
{
  if (rm == g_rm_ptr) {
    g_rm_ptr = NULL;
    g_rm_active_slots = 0;
    sj_rm_set_clear(&g_rm_set);
    sj_rm_staging_reset_all();
  }
  g_orig_rm_del_dtor(rm);
}

/* Opt 39D: Active QueryReplicaList client-slot cache for cNetworkComponent::IsVisibleToClient (0xe51f0). */
static int g_qrl_cache_active = 0;
static uint64_t g_qrl_cached_sa_q0 = 0;
static uint16_t g_qrl_cached_sa_w4 = 0;
static uint64_t g_qrl_cached_cmask = 0;

/* Pure kernel (unit-tested in r9): fast client-independent reject matching 0xe5010. */
SJ_OPT_API int sj_netcomp_vis_fast_reject(const uint8_t *net,
                                          uint64_t unassigned_sa)
{
  const uint8_t *ent;
  if (!net) return 1;
  ent = *(const uint8_t *const *)(net + 0x18);
  if (!ent) return 1;
  if (ent[0x1ac] != 0 || ent[0x1f4] != 0)
    return 1; /* asleep or pending removal */
  if (*(const uint64_t *)(net + 0x1d8) == unassigned_sa && ent[0x1b0] != 0)
    return 1; /* unclassified entity in limbo */
  return 0;
}

/* Opt 50D: 8-slot (sa_q0, sa_w4) -> cmask cache for sj_netcomp_is_vis_cli_hook
   eliminating repeated FindClient (0x202ea0) RB-tree lookups during RM3::Reference. */
#ifndef STARVEJIT_OPT_UNIT_TEST
#define SJ_CLI_CMASK_CACHE_SLOTS 8u

typedef struct SjCliCmaskEntry {
  uint64_t sa_q0;
  uint16_t sa_w4;
  uint8_t  valid;
  uint8_t  found;
  uint32_t pad;
  uint64_t cmask;
} SjCliCmaskEntry;

typedef struct SjCliCmaskCache {
  const void *nm;
  const void *session;
  const void *rb_root;
  uint64_t    rb_count;
  uint32_t    next_evict;
  uint32_t    pad;
  SjCliCmaskEntry slots[SJ_CLI_CMASK_CACHE_SLOTS];
} SjCliCmaskCache;
#endif

static SjCliCmaskCache g_cli_cmask_cache;

SJ_OPT_API void sj_cli_cmask_cache_reset(SjCliCmaskCache *cc)
{
  if (!cc) return;
  memset(cc, 0, sizeof(*cc));
}

static void sj_cli_cmask_cache_reset_global(void)
{
  sj_cli_cmask_cache_reset(&g_cli_cmask_cache);
}

SJ_OPT_API int sj_cli_cmask_cache_sync(SjCliCmaskCache *cc, const void *nm,
                                       const void *session, const void *rb_root,
                                       uint64_t rb_count)
{
  if (!cc) return 0;
  if (cc->nm == nm && cc->session == session &&
      cc->rb_root == rb_root && cc->rb_count == rb_count)
    return 0;
  memset(cc->slots, 0, sizeof(cc->slots));
  cc->nm = nm;
  cc->session = session;
  cc->rb_root = rb_root;
  cc->rb_count = rb_count;
  cc->next_evict = 0;
  return 1;
}

SJ_OPT_API int sj_cli_cmask_cache_lookup(const SjCliCmaskCache *cc,
                                         uint64_t sa_q0, uint16_t sa_w4,
                                         uint64_t *out_cmask)
{
  uint32_t i;
  if (!cc) return -1;
  for (i = 0; i < SJ_CLI_CMASK_CACHE_SLOTS; i++) {
    const SjCliCmaskEntry *e = &cc->slots[i];
    if (e->valid && e->sa_q0 == sa_q0 && e->sa_w4 == sa_w4) {
      if (out_cmask) *out_cmask = e->cmask;
      return e->found ? 1 : 0;
    }
  }
  return -1;
}

SJ_OPT_API void sj_cli_cmask_cache_store(SjCliCmaskCache *cc,
                                         uint64_t sa_q0, uint16_t sa_w4,
                                         int found, uint64_t cmask)
{
  uint32_t i, idx;
  if (!cc) return;
  for (i = 0; i < SJ_CLI_CMASK_CACHE_SLOTS; i++) {
    if (!cc->slots[i].valid ||
        (cc->slots[i].sa_q0 == sa_q0 && cc->slots[i].sa_w4 == sa_w4)) {
      idx = i;
      goto fill;
    }
  }
  idx = cc->next_evict & (SJ_CLI_CMASK_CACHE_SLOTS - 1u);
  cc->next_evict = (idx + 1u) & (SJ_CLI_CMASK_CACHE_SLOTS - 1u);
fill:
  cc->slots[idx].sa_q0 = sa_q0;
  cc->slots[idx].sa_w4 = sa_w4;
  cc->slots[idx].valid = 1u;
  cc->slots[idx].found = found ? 1u : 0u;
  cc->slots[idx].cmask = found ? cmask : 0ULL;
}

static uint8_t sj_netcomp_is_vis_cli_hook(void *net_ptr, void *sys_addr)
{
  typedef uint8_t (*is_vis_inner_fn)(void *net, void *sa, uint64_t cmask);
  const uint8_t *net = (const uint8_t *)net_ptr;
  uint64_t unassigned_sa = *(const uint64_t *)(g_opt_pie + DST_OFF_NETCOMP_ADDR_DEFAULT);
  uint64_t cmask = 0;

  /* 1. Client-independent fast reject BEFORE FindClient (0x202ea0). */
  if (sj_netcomp_vis_fast_reject(net, unassigned_sa))
    return 0;

  /* 2. Reuse active QueryReplicaList client cmask (0 FindClient calls!). */
  if (g_qrl_cache_active &&
      *(const uint64_t *)sys_addr == g_qrl_cached_sa_q0 &&
      *(const uint16_t *)((const uint8_t *)sys_addr + 8) == g_qrl_cached_sa_w4) {
    cmask = g_qrl_cached_cmask;
  } else if (g_opt_spawn_c_direct) {
    /* Opt 50D: 8-slot (sa_q0, sa_w4) -> cmask cache synced against the live
       mClients RB-tree root+count at [nm+0x2f0]+0x360 (verified via 0x202e60). */
    uint8_t *nm = *(uint8_t **)(g_opt_pie + DST_OFF_NM_GLOBAL_PTR);
    uint8_t *session = nm ? *(uint8_t **)(nm + 0x2f0) : NULL;
    const void *rb_root = session ? *(void *const *)(session + 0x370) : NULL;
    uint64_t rb_count = session ? *(const uint64_t *)(session + 0x388) : 0ULL;
    uint64_t sa_q0 = *(const uint64_t *)sys_addr;
    uint16_t sa_w4 = *(const uint16_t *)((const uint8_t *)sys_addr + 8);
    int hit;

    if (!nm || !session)
      return 0;
    sj_cli_cmask_cache_sync(&g_cli_cmask_cache, nm, session, rb_root, rb_count);
    hit = sj_cli_cmask_cache_lookup(&g_cli_cmask_cache, sa_q0, sa_w4, &cmask);
    if (hit == 0)
      return 0;
    if (hit < 0) {
      void *client = ((nm_find_client_fn)(g_opt_pie + DST_OFF_NM_FIND_CLIENT))(nm, sys_addr);
      if (!client) {
        sj_cli_cmask_cache_store(&g_cli_cmask_cache, sa_q0, sa_w4, 0, 0ULL);
        return 0;
      }
      cmask = *(const uint64_t *)((const uint8_t *)client + 0x1b0);
      sj_cli_cmask_cache_store(&g_cli_cmask_cache, sa_q0, sa_w4, 1, cmask);
    }
  } else {
    uint8_t *nm = *(uint8_t **)(g_opt_pie + DST_OFF_NM_GLOBAL_PTR);
    void *client = ((nm_find_client_fn)(g_opt_pie + DST_OFF_NM_FIND_CLIENT))(nm, sys_addr);
    if (!client)
      return 0;
    cmask = *(const uint64_t *)((const uint8_t *)client + 0x1b0);
  }

  /* 3. Fast check of mClientHiddenMask (+0x1c0). */
  if ((*(const uint64_t *)(net + 0x1c0) & cmask) != 0)
    return 0;

  return ((is_vis_inner_fn)(g_opt_pie + DST_OFF_NETCOMP_IS_VIS_INNER))(
      net_ptr, sys_addr, cmask);
}

/* Opt 34A: O(N) bulk QueryReplicaList replacing O(N^2) per-item OrderedList
   Insert/RemoveAtIndex (0x26ee00) during spawn bursts. Exact match to 0x26f4c0. */
static void sj_query_replica_list_fast(void *conn, void *out_construct,
                                       void *out_destroy)
{
  typedef void (*qrl_push_out_fn)(void *list, void **elem_ptr,
                                  const char *file, uint32_t line);
  typedef uint8_t (*rep_skip_vfn)(void *rep);
  typedef int (*rep_qcon_vfn)(void *rep, void *conn, void *rm3);
  typedef int (*rep_qdes_vfn)(void *rep, void *conn, void *rm3);

  uint8_t *nm = *(uint8_t **)(g_opt_pie + DST_OFF_NM_GLOBAL_PTR);
  void *rm, *client;
  uint64_t cmask, slot_bit;
  int slot;
  uint8_t *l_pend, *l_cons, *l_alr;
  qrl_push_out_fn push_out;
  const char *file_str;
  void *skip_default_vfn;
  void *qdes_default_vfn;

  if (!nm)
    return;
  rm = *(void **)(nm + 0x250);
  if (!rm)
    return;
  client = ((nm_find_client_fn)(g_opt_pie + DST_OFF_NM_FIND_CLIENT))(
      nm, (uint8_t *)conn + 0x20);
  if (!client)
    return;
  cmask = *(const uint64_t *)((const uint8_t *)client + 0x1b0);
  if (cmask == 0)
    return;
  slot = __builtin_ctzll(cmask);
  slot_bit = 1ULL << slot;

  if (rm != g_rm_ptr) {
    g_rm_ptr = rm;
    g_rm_active_slots = 0;
    sj_rm_set_clear(&g_rm_set);
    sj_rm_staging_reset_all();
  }
  if (!(g_rm_active_slots & slot_bit)) {
    sj_rm_materialize_slot(rm, slot);
  } else {
    sj_rm_flush_staging_slot(rm, slot);
  }

  int outer_qrl_cache = g_qrl_cache_active;
  uint64_t qrl_t0_ns = (g_opt_autoconstruct_fast && g_ac_start_ns != 0)
                           ? g_ac_start_ns
                           : sj_mono_ns();

  if (g_opt_replica_budget > 0) {
    g_in_query_replica_list = 1;
    g_construct_budget = g_opt_replica_budget;
  }
  if (!outer_qrl_cache) {
    g_qrl_cached_sa_q0 = *(const uint64_t *)((const uint8_t *)conn + 0x20);
    g_qrl_cached_sa_w4 = *(const uint16_t *)((const uint8_t *)conn + 0x28);
    g_qrl_cached_cmask = cmask;
    g_qrl_cache_active = 1;
  }

  l_pend = (uint8_t *)rm + 0x08a8 + (size_t)slot * 0x28;
  l_cons = (uint8_t *)rm + 0x12a8 + (size_t)slot * 0x28;
  l_alr  = (uint8_t *)rm + 0x1ca8 + (size_t)slot * 0x28;
  push_out = (qrl_push_out_fn)(g_opt_pie + DST_OFF_QRL_PUSH_OUT);
  file_str = (const char *)(g_opt_pie + DST_OFF_QRL_FILE_STR);
  skip_default_vfn = (void *)(g_opt_pie + DST_OFF_QRL_SKIP_DEFAULT_VFN);
  qdes_default_vfn = (void *)(g_opt_pie + DST_OFF_QRL_QDEST_DEFAULT_VFN);

  /* Phase 1: Pending -> Construct (exact match to 0x26f587..0x26f745). */
  {
    uint32_t n_pend = *(const uint32_t *)(l_pend + 0x08);
    if (n_pend > 0) {
      SjOrderedPair *parr = *(SjOrderedPair **)l_pend;
      uint8_t  stk_rem[512];
      void    *stk_cons[512];
      void    *stk_alr[64];
      uint8_t *rem_flags = stk_rem;
      void   **add_cons  = stk_cons;
      void   **add_alr   = stk_alr;
      int heap_rem = 0, heap_cons = 0, heap_alr = 0;
      uint32_t i, n_rem = 0, n_cons = 0, n_alr = 0;

      if (n_pend > 512u) {
        rem_flags = (uint8_t *)malloc(n_pend);
        add_cons  = (void **)malloc((size_t)n_pend * sizeof(void *));
        if (!rem_flags || !add_cons) {
          free(rem_flags);
          free(add_cons);
          g_orig_query_rep_list(conn, out_construct, out_destroy);
          if (!outer_qrl_cache) g_qrl_cache_active = 0;
          g_in_query_replica_list = 0;
          return;
        }
        heap_rem = 1;
        heap_cons = 1;
      }
      if (n_pend > 64u) {
        add_alr = (void **)malloc((size_t)n_pend * sizeof(void *));
        if (!add_alr) {
          if (heap_rem) free(rem_flags);
          if (heap_cons) free(add_cons);
          g_orig_query_rep_list(conn, out_construct, out_destroy);
          if (!outer_qrl_cache) g_qrl_cache_active = 0;
          g_in_query_replica_list = 0;
          return;
        }
        heap_alr = 1;
      }
      memset(rem_flags, 0, n_pend);

      for (i = 0; i < n_pend; i++) {
        void *r;
        void *const *vt;
        void *skip_vfn;
        int rc;

        /* Opt 45C: O(1) early-break once budget reached, or adaptive 1.8ms guard
           (only checked every 32 constructed entities after >= 64 constructed). */
        if (g_opt_replica_budget > 0 && n_cons >= (uint32_t)g_opt_replica_budget)
          break;
        if (g_opt_autoconstruct_fast && n_cons >= 64u && (n_cons & 31u) == 0u) {
          if (sj_qrl_should_early_break(n_cons, (uint32_t)g_opt_replica_budget,
                                        1, sj_mono_ns() - qrl_t0_ns, 1800000ULL))
            break;
        }

        r = parr[i].val;
        vt = *(void *const *const *)r;
        skip_vfn = vt[0x140 / sizeof(void *)];

        if (skip_vfn != skip_default_vfn) {
          if (((rep_skip_vfn)skip_vfn)(r) != 0) {
            rem_flags[i] = 1;
            n_rem++;
            continue;
          }
          vt = *(void *const *const *)r;
        }

        rc = ((rep_qcon_vfn)vt[0x48 / sizeof(void *)])(r, conn, NULL);
        if (rc == 0) {
          SjOrderedPair *carr = *(SjOrderedPair **)l_cons;
          uint32_t n_c = *(const uint32_t *)(l_cons + 0x08);
          if (!sj_ol_find_ptr(carr, n_c, r)) {
            push_out(out_construct, &r, file_str, 0xe7u);
            add_cons[n_cons++] = r;
          }
          rem_flags[i] = 1;
          n_rem++;
        } else if (rc == 1) {
          SjOrderedPair *aarr = *(SjOrderedPair **)l_alr;
          uint32_t n_a = *(const uint32_t *)(l_alr + 0x08);
          if (!sj_ol_find_ptr(aarr, n_a, r))
            push_out(out_construct, &r, file_str, 0xf2u);
          add_alr[n_alr++] = r;
          rem_flags[i] = 1;
          n_rem++;
        } else if (rc == 2) {
          add_alr[n_alr++] = r;
          rem_flags[i] = 1;
          n_rem++;
        } else if (rc == 3) {
          rem_flags[i] = 1;
          n_rem++;
        }
      }

      if (n_rem > 0) {
        if (*(SjOrderedPair **)l_pend == parr &&
            *(const uint32_t *)(l_pend + 0x08) == n_pend) {
          *(uint32_t *)(l_pend + 0x08) =
              sj_ol_compact_keep_mask(parr, n_pend, rem_flags);
          l_pend[0x20] = 0;
        } else {
          ol_remove_key_fn ol_rem = (ol_remove_key_fn)(g_opt_pie + DST_OFF_OL_REMOVE_KEY);
          for (i = 0; i < n_pend; i++) {
            if (rem_flags[i]) {
              void *r = parr[i].val;
              ol_rem(l_pend, &r);
            }
          }
        }
      }
      if (n_cons > 0)
        sj_ol_merge_into_list(l_cons, add_cons, n_cons);
      if (n_alr > 0)
        sj_ol_merge_into_list(l_alr, add_alr, n_alr);

      if (heap_rem) free(rem_flags);
      if (heap_cons) free(add_cons);
      if (heap_alr) free(add_alr);
    }
  }

  /* Phase 2: Constructed -> Destroy (exact match to 0x26f745..0x26f978). */
  {
    uint32_t n_cons = *(const uint32_t *)(l_cons + 0x08);
    if (n_cons > 0) {
      SjOrderedPair *carr = *(SjOrderedPair **)l_cons;
      uint8_t  stk_rem[512];
      void    *stk_readd[256];
      uint8_t *rem_flags  = stk_rem;
      void   **readd_pend = stk_readd;
      int heap_rem = 0, heap_readd = 0;
      uint32_t i, n_rem = 0, n_readd = 0;

      if (n_cons > 512u) {
        rem_flags = (uint8_t *)malloc(n_cons);
        if (rem_flags) heap_rem = 1;
      }
      if (n_cons > 256u) {
        readd_pend = (void **)malloc((size_t)n_cons * sizeof(void *));
        if (readd_pend) heap_readd = 1;
      }
      if (rem_flags && readd_pend) {
        memset(rem_flags, 0, n_cons);
        for (i = 0; i < n_cons; i++) {
          void *r = carr[i].key;
          void *const *vt;
          void *qdes_vfn;
          if (!r) continue;
          vt = *(void *const *const *)r;
          qdes_vfn = vt[0x50 / sizeof(void *)];
          if (qdes_vfn == qdes_default_vfn)
            continue;
          if (((rep_qdes_vfn)qdes_vfn)(r, conn, NULL) == 0) {
            push_out(out_destroy, &r, file_str, 0x10eu);
            rem_flags[i] = 1;
            n_rem++;
            if ((*(const uint64_t *)((const uint8_t *)r + 0x190) & slot_bit) == 0)
              readd_pend[n_readd++] = r;
          }
        }
        if (n_rem > 0) {
          if (*(SjOrderedPair **)l_cons == carr &&
              *(const uint32_t *)(l_cons + 0x08) == n_cons) {
            *(uint32_t *)(l_cons + 0x08) =
                sj_ol_compact_keep_mask(carr, n_cons, rem_flags);
            l_cons[0x20] = 0;
          } else {
            ol_remove_key_fn ol_rem = (ol_remove_key_fn)(g_opt_pie + DST_OFF_OL_REMOVE_KEY);
            for (i = 0; i < n_cons; i++) {
              if (rem_flags[i]) {
                void *r = carr[i].key;
                ol_rem(l_cons, &r);
              }
            }
          }
          if (n_readd > 0)
            sj_ol_merge_into_list(l_pend, readd_pend, n_readd);
        }
      }
      if (heap_rem) free(rem_flags);
      if (heap_readd) free(readd_pend);
    }
  }

  if (!outer_qrl_cache)
    g_qrl_cache_active = 0;
  g_in_query_replica_list = 0;
}

static uint32_t sj_replica_get_ref_idx(const void *replica)
{
  return *(const uint32_t *)((const uint8_t *)replica + 0x188);
}

/* Opt 45B: Bulk OnLocalReference replacing O(N^2) loop at 0x3104f0.
   Allocates N LastSerializationResult (0x18B) structs via operator new (0x324080),
   bulk-merges into [conn+0x30] sorted by *(uint32_t*)(rep+0x188), and bulk-appends
   into [conn+0x50] in original order. */
static void sj_conn_bulk_on_local_ref(uint8_t *conn, void *const *new_reps,
                                      uint32_t n_new, void *rm3)
{
  typedef void *(*op_new_fn)(size_t bytes);
  typedef void (*on_local_ref_fn)(void *conn, void *rep, void *rm3);
  op_new_fn op_new = (op_new_fn)(g_opt_pie + DST_OFF_OP_NEW);
  op_new_arr_fn op_new_arr = (op_new_arr_fn)(g_opt_pie + DST_OFF_OP_NEW_ARR);
  op_del_arr_fn op_del_arr = (op_del_arr_fn)(g_opt_pie + DST_OFF_OP_DEL_ARR);
  SjMockLsr *stk_lsr[512];
  SjMockLsr **new_lsr = stk_lsr;
  uint32_t i;

  if (n_new == 0) return;
  if (n_new <= 2u) {
    on_local_ref_fn on_lr = (on_local_ref_fn)(g_opt_pie + DST_OFF_RM3_ON_LOCAL_REF);
    for (i = 0; i < n_new; i++)
      on_lr(conn, new_reps[i], rm3);
    return;
  }

  if (n_new > 512u) {
    new_lsr = (SjMockLsr **)malloc((size_t)n_new * sizeof(SjMockLsr *));
    if (!new_lsr) {
      on_local_ref_fn on_lr = (on_local_ref_fn)(g_opt_pie + DST_OFF_RM3_ON_LOCAL_REF);
      for (i = 0; i < n_new; i++)
        on_lr(conn, new_reps[i], rm3);
      return;
    }
  }

  for (i = 0; i < n_new; i++) {
    SjMockLsr *lsr = (SjMockLsr *)op_new(0x18u);
    lsr->replica = new_reps[i];
    lsr->f8 = 0;
    lsr->f10 = 0;
    new_lsr[i] = lsr;
  }

  /* 1. Bulk merge into [conn+0x30] (OrderedList<LastSerializationResult*>). */
  {
    SjMockLsr **old_arr = *(SjMockLsr ***)(conn + 0x30);
    uint32_t n_old = *(const uint32_t *)(conn + 0x38);
    uint32_t cap = *(const uint32_t *)(conn + 0x3c);
    uint32_t need = n_old + n_new;
    uint32_t new_cap = (cap > 0u) ? cap : 16u;
    SjMockLsr **merged;
    uint32_t out_n;

    while (new_cap < need)
      new_cap *= 2u;
    merged = (SjMockLsr **)op_new_arr((size_t)new_cap * sizeof(SjMockLsr *));
    out_n = sj_conn_ol_bulk_merge(old_arr, n_old, new_lsr, n_new,
                                  merged, sj_replica_get_ref_idx);
    if (out_n == UINT32_MAX) {
      /* OOM inside qsort scratch: fall back to exact per-item OrderedList::Insert. */
      typedef uint32_t (*ol_ins_conn_fn)(void *list, void **key, SjMockLsr **val,
                                         uint8_t allow_dup, const char *file,
                                         uint32_t line, void *cmp_fn);
      ol_ins_conn_fn ol_ins = (ol_ins_conn_fn)(g_opt_pie + 0x30ed70UL);
      void *cmp_fn = (void *)(g_opt_pie + DST_OFF_RM3_CMP_REF_IDX);
      op_del_arr(merged);
      for (i = 0; i < n_new; i++) {
        void *k = new_lsr[i]->replica;
        ol_ins(conn + 0x30, &k, &new_lsr[i], 1, "RM3", 0xb4du, cmp_fn);
      }
    } else {
      if (old_arr) op_del_arr(old_arr);
      *(SjMockLsr ***)(conn + 0x30) = merged;
      *(uint32_t *)(conn + 0x38) = out_n;
      *(uint32_t *)(conn + 0x3c) = new_cap;
    }
  }

  /* 2. Bulk append into [conn+0x50] (List<LastSerializationResult*>) in exact order. */
  {
    SjMockLsr **arr50 = *(SjMockLsr ***)(conn + 0x50);
    uint32_t n50 = *(const uint32_t *)(conn + 0x58);
    uint32_t cap50 = *(const uint32_t *)(conn + 0x5c);
    uint32_t need50 = n50 + n_new;
    if (need50 > cap50) {
      uint32_t new_cap50 = (cap50 > 0u) ? cap50 : 16u;
      SjMockLsr **narr;
      while (new_cap50 < need50)
        new_cap50 *= 2u;
      narr = (SjMockLsr **)op_new_arr((size_t)new_cap50 * sizeof(SjMockLsr *));
      if (n50 > 0 && arr50)
        memcpy(narr, arr50, (size_t)n50 * sizeof(SjMockLsr *));
      if (arr50) op_del_arr(arr50);
      arr50 = narr;
      *(SjMockLsr ***)(conn + 0x50) = arr50;
      *(uint32_t *)(conn + 0x5c) = new_cap50;
    }
    memcpy(arr50 + n50, new_lsr, (size_t)n_new * sizeof(SjMockLsr *));
    *(uint32_t *)(conn + 0x58) = need50;
  }

  if (new_lsr != stk_lsr)
    free(new_lsr);
}

/* Opt 45A+45B+45C: Fast Connection_RM3::AutoConstructByQuery (0x3103b0). */
static void sj_autoconstruct_by_query_hook(void *conn_ptr, void *rm3_ptr,
                                           int send_ts, uint64_t cur_time)
{
  typedef int  (*qcm_vfn)(void *conn);
  typedef void (*qrl_vfn)(void *conn, void *out_new, void *out_des);
  typedef uint32_t (*ol_get_idx_fn)(void *list, void **key, uint8_t *exists, void *cmp);
  typedef void (*ol_rem_at_fn)(void *list, uint32_t idx);
  typedef void (*send_constr_vfn)(void *conn, void *new_list, void *des_list,
                                  uint64_t p3, uint64_t p4, uint64_t p5,
                                  uint8_t send_ts_b, void *rm3, uint64_t cur_t);

  uint8_t *conn = (uint8_t *)conn_ptr;
  uint8_t *rm3 = (uint8_t *)rm3_ptr;
  void *const *vtbl = *(void *const *const *)conn;
  void *qcm_fn = vtbl[0x50 / sizeof(void *)];
  int mode = 1;

  if (qcm_fn != (void *)(g_opt_pie + DST_OFF_RM3_QCM_DEFAULT))
    mode = ((qcm_vfn)qcm_fn)(conn);

  /* Only accelerate mode == 2 (QUERY_REPLICA_FOR_CONSTRUCTION_AND_DESTRUCTION). */
  if (mode != 2) {
    g_orig_autoconstruct_by_query(conn_ptr, rm3_ptr, send_ts, cur_time);
    return;
  }

  {
    op_del_arr_fn op_del_arr = (op_del_arr_fn)(g_opt_pie + DST_OFF_OP_DEL_ARR);
    void *qrl_fn = vtbl[0x58 / sizeof(void *)];
    uint8_t *nm = *(uint8_t **)(g_opt_pie + DST_OFF_NM_GLOBAL_PTR);
    int set_cache = 0;

    /* 45A: Hoist FindClient cmask cache across BOTH QueryReplicaList & SendConstruction. */
    if (nm) {
      void *client = ((nm_find_client_fn)(g_opt_pie + DST_OFF_NM_FIND_CLIENT))(
          nm, conn + 0x20);
      if (client) {
        g_qrl_cached_sa_q0 = *(const uint64_t *)(conn + 0x20);
        g_qrl_cached_sa_w4 = *(const uint16_t *)(conn + 0x28);
        g_qrl_cached_cmask = *(const uint64_t *)((const uint8_t *)client + 0x1b0);
        g_qrl_cache_active = 1;
        set_cache = 1;
      }
    }

    g_ac_start_ns = sj_mono_ns();

    /* Clear newReplicas ([conn+0x70]) and destroyReplicas ([conn+0x80]), exact match 0x3103ff..0x310464. */
    if (*(uint32_t *)(conn + 0x7c) != 0) {
      void *p = *(void **)(conn + 0x70);
      if (p) op_del_arr(p);
      *(void **)(conn + 0x70) = NULL;
      *(uint64_t *)(conn + 0x78) = 0;
    }
    if (*(uint32_t *)(conn + 0x8c) != 0) {
      void *p = *(void **)(conn + 0x80);
      if (p) op_del_arr(p);
      *(void **)(conn + 0x80) = NULL;
      *(uint64_t *)(conn + 0x88) = 0;
    }

    if (qrl_fn != (void *)(g_opt_pie + DST_OFF_RM3_QRL_DEFAULT))
      ((qrl_vfn)qrl_fn)(conn, conn + 0x70, conn + 0x80);

    /* 45B: Bulk OnLocalReference into [conn+0x30] and [conn+0x50]. */
    {
      uint32_t n_new = *(const uint32_t *)(conn + 0x78);
      if (n_new > 0)
        sj_conn_bulk_on_local_ref(conn, *(void *const **)(conn + 0x70), n_new, rm3);
    }

    /* Process destroyReplicas removals from [conn+0x30] and [conn+0x50] (exact match 0x31050e..0x3105c9). */
    {
      uint32_t n_des = *(const uint32_t *)(conn + 0x88);
      if (n_des > 0) {
        ol_get_idx_fn get_idx = (ol_get_idx_fn)(g_opt_pie + DST_OFF_RM3_OL_GET_IDX);
        ol_rem_at_fn rem_at = (ol_rem_at_fn)(g_opt_pie + DST_OFF_RM3_OL_REMOVE_AT);
        void *cmp_fn = (void *)(g_opt_pie + DST_OFF_RM3_CMP_REF_IDX);
        uint32_t i;
        for (i = 0; i < *(const uint32_t *)(conn + 0x88); i++) {
          void **des_arr = *(void ***)(conn + 0x80);
          uint8_t exists = 0;
          uint32_t idx = get_idx(conn + 0x30, &des_arr[i], &exists, cmp_fn);
          if (exists) {
            if (idx < *(const uint32_t *)(conn + 0x38))
              rem_at(conn + 0x30, idx);
            {
              uint32_t n50 = *(const uint32_t *)(conn + 0x58);
              if (n50 > 0) {
                void *target = (*(void ***)(conn + 0x80))[i];
                SjMockLsr **arr50 = *(SjMockLsr ***)(conn + 0x50);
                uint32_t j;
                for (j = 0; j < n50; j++) {
                  if (arr50[j]->replica == target) {
                    rem_at(conn + 0x50, j);
                    break;
                  }
                }
              }
            }
          }
        }
      }
    }

    /* Call SendConstruction (vtbl+0x78) while g_qrl_cache_active == 1! */
    vtbl = *(void *const *const *)conn;
    ((send_constr_vfn)vtbl[0x78 / sizeof(void *)])(
        conn, conn + 0x70, conn + 0x80,
        *(const uint64_t *)(rm3 + 0x18),
        *(const uint64_t *)(rm3 + 0x20),
        *(const uint64_t *)(rm3 + 0x08),
        (uint8_t)send_ts, rm3, cur_time);

    g_ac_start_ns = 0;
    if (set_cache)
      g_qrl_cache_active = 0;
  }
}

static int install_opt_autoconstruct(void)
{
  /* 0x3103b0: endbr64; push r15 (6B stolen) */
  static const uint8_t p_ac[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x41,0x56,0x41,0x55,0x49,0x89,0xfd,0x41,0x54,0x55
  };
  static const uint8_t p_olr[8] = {
    0xf3,0x0f,0x1e,0xfa, 0x55,0x53,0x48,0x89
  };
  static const uint8_t p_rem[8] = {
    0x8b,0x47,0x08,0x83,0xe8,0x01,0x39,0xc6
  };
  static const uint8_t p_gidx[8] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x41,0x56
  };
  static const uint8_t p_new[8] = {
    0xf3,0x0f,0x1e,0xfa, 0x48,0x83,0xec,0x10
  };
  static const uint8_t p_del[8] = {
    0xf3,0x0f,0x1e,0xfa, 0xe9,0xc7,0xff,0xff
  };
  void *orig_ac = NULL;

  if (!opt_verify_bytes(DST_OFF_RM3_ON_LOCAL_REF, p_olr, sizeof(p_olr), "rm3_on_local_ref") ||
      !opt_verify_bytes(DST_OFF_RM3_OL_REMOVE_AT, p_rem, sizeof(p_rem), "rm3_ol_remove_at") ||
      !opt_verify_bytes(DST_OFF_RM3_OL_GET_IDX, p_gidx, sizeof(p_gidx), "rm3_ol_get_idx") ||
      !opt_verify_bytes(DST_OFF_OP_NEW, p_new, sizeof(p_new), "op_new_r10") ||
      !opt_verify_bytes(DST_OFF_OP_DEL_ARR, p_del, sizeof(p_del), "op_del_arr_r10"))
    return 0;

  if (opt_install_callorig(DST_OFF_RM3_AUTOCONSTRUCT_QUERY, p_ac, 6,
                           (void *)sj_autoconstruct_by_query_hook, &orig_ac,
                           "rm3_autoconstruct_by_query")) {
    g_orig_autoconstruct_by_query = (autoconstruct_by_query_fn)orig_ac;
    g_opt_autoconstruct_fast = 1;
    return 1;
  }
  return 0;
}

static void sj_query_replica_list_hook(void *conn, void *out_construct,
                                       void *out_destroy)
{
  if (g_opt_vismask_on && g_opt_fast_addnet) {
    sj_query_replica_list_fast(conn, out_construct, out_destroy);
    return;
  }

  if (g_opt_vismask_on) {
    uint8_t *nm = *(uint8_t **)(g_opt_pie + DST_OFF_NM_GLOBAL_PTR);
    if (nm) {
      void *rm = *(void **)(nm + 0x250);
      nm_find_client_fn find_cli = (nm_find_client_fn)(g_opt_pie + DST_OFF_NM_FIND_CLIENT);
      void *client = find_cli(nm, (uint8_t *)conn + 0x20);
      if (client && rm) {
        uint64_t cmask = *(const uint64_t *)((const uint8_t *)client + 0x1b0);
        if (cmask != 0) {
          int slot = __builtin_ctzll(cmask);
          if (rm != g_rm_ptr) {
            g_rm_ptr = rm;
            g_rm_active_slots = 0;
            sj_rm_set_clear(&g_rm_set);
            sj_rm_staging_reset_all();
          }
          if (!(g_rm_active_slots & (1ULL << slot))) {
            sj_rm_materialize_slot(rm, slot);
          } else {
            sj_rm_flush_staging_slot(rm, slot);
          }
        }
      }
    }
  }

  if (g_opt_replica_budget > 0) {
    g_in_query_replica_list = 1;
    g_construct_budget = g_opt_replica_budget;
  }

  g_orig_query_rep_list(conn, out_construct, out_destroy);

  g_in_query_replica_list = 0;
}

static int sj_net_entity_query_construction(void *self, void *dest_conn, void *rm3)
{
  typedef int (*qcs_fn)(void *self, void *dest_conn, int arg3);
  uint8_t *nm;
  void *const *vtbl;
  qcs_fn fn;
  int rc;
  (void)rm3;

  if (g_in_query_replica_list && g_construct_budget <= 0)
    return 4; /* RM3CS_NO_ACTION: defer remaining entities to next tick */

  nm = *(uint8_t **)(g_opt_pie + DST_OFF_NM_GLOBAL_PTR);
  if (!nm || !nm[0x2d1])
    return 3;
  if (((const uint8_t *)self)[0x32a] != 0)
    return 4;

  vtbl = *(void *const *const *)self;
  fn = (qcs_fn)vtbl[0xe0 / sizeof(void *)];
  rc = fn(self, dest_conn, 1);
  if (g_in_query_replica_list && rc == 0)
    g_construct_budget--;
  return rc;
}

static int install_opt_vismask_and_pacing(int want_vismask, int budget,
                                          int *out_vismask_ok,
                                          int *out_pacing_ok)
{
  /* 0x26f4c0: endbr64; push r15; mov ecx, 0xb4 (7B stolen) */
  static const uint8_t p_qrl[11] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0xb9,0xb4,0x00,0x00,0x00
  };
  static const uint8_t p_remall[12] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x54,0x4c,0x8d, 0xa7,0xa8,0x1c,0x00
  };
  static const uint8_t p_vis[12] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x41,0xbf, 0x01,0x00,0x00,0x00
  };
  static const uint8_t p_reset[12] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x31,0xc9, 0xba,0x01,0x00,0x00
  };
  static const uint8_t p_qcon[12] = {
    0xf3,0x0f,0x1e,0xfa, 0x48,0x8b,0x05,0x3d, 0x29,0x33,0x00,0x80
  };

  *out_vismask_ok = 0;
  *out_pacing_ok = 0;
  if (!want_vismask && budget <= 0) return 0;

  /* Both Opt 8 and Opt 9 require the shared QueryReplicaList detour. */
  if (!opt_verify_bytes(DST_OFF_QUERY_REP_LIST, p_qrl, sizeof(p_qrl), "query_replica_list"))
    return 0;

  int can_vismask = 0;
  if (want_vismask) {
    can_vismask =
        opt_verify_bytes(DST_OFF_RM_REM_ALL, p_remall, sizeof(p_remall), "rm_remove_all") &&
        opt_verify_bytes(DST_OFF_RM_UPDATE_VIS, p_vis, sizeof(p_vis), "rm_update_vis") &&
        opt_verify_bytes(DST_OFF_RM_RESET_SLOTS, p_reset, sizeof(p_reset), "rm_reset_slots") &&
        opt_verify_vtable_slot(DST_OFF_RM_VTBL + 0x00, DST_OFF_RM_DTOR, "rm_dtor") &&
        opt_verify_vtable_slot(DST_OFF_RM_VTBL + 0x08, DST_OFF_RM_DEL_DTOR, "rm_del_dtor");
  }

  int can_pacing = 0;
  if (budget > 0) {
    can_pacing = opt_verify_bytes(DST_OFF_NETENT_QCONSTR, p_qcon, sizeof(p_qcon), "netent_qconstr");
  }

  if (!can_vismask && !can_pacing) return 0;

  void *orig_qrl = NULL;
  if (!opt_install_callorig(DST_OFF_QUERY_REP_LIST, p_qrl, 7,
                            (void *)sj_query_replica_list_hook, &orig_qrl,
                            "query_replica_list"))
    return 0;
  g_orig_query_rep_list = (query_rep_list_fn)orig_qrl;

  if (can_vismask) {
    void *old_d0 = NULL, *old_d1 = NULL;
    if (opt_install_dropin(DST_OFF_RM_REM_ALL, p_remall, sizeof(p_remall),
                           (void *)sj_rm_remove_from_all_maps, "rm_remove_all") &&
        opt_install_dropin(DST_OFF_RM_UPDATE_VIS, p_vis, sizeof(p_vis),
                           (void *)sj_rm_update_vis_mask, "rm_update_vis") &&
        opt_install_dropin(DST_OFF_RM_RESET_SLOTS, p_reset, sizeof(p_reset),
                           (void *)sj_rm_reset_client_slots, "rm_reset_slots") &&
        opt_patch_vtable_slot(DST_OFF_RM_VTBL + 0x00, DST_OFF_RM_DTOR,
                              (void *)sj_rm_dtor_hook, &old_d0, "rm_dtor") &&
        opt_patch_vtable_slot(DST_OFF_RM_VTBL + 0x08, DST_OFF_RM_DEL_DTOR,
                              (void *)sj_rm_del_dtor_hook, &old_d1, "rm_del_dtor")) {
      g_orig_rm_dtor = (rm_dtor_fn)old_d0;
      g_orig_rm_del_dtor = (rm_dtor_fn)old_d1;
      g_opt_vismask_on = 1;
      *out_vismask_ok = 1;
    }
  }

  if (can_pacing) {
    if (opt_install_dropin(DST_OFF_NETENT_QCONSTR, p_qcon, sizeof(p_qcon),
                           (void *)sj_net_entity_query_construction,
                           "netent_qconstr")) {
      g_opt_replica_budget = budget;
      *out_pacing_ok = 1;
    }
  }

  return (*out_vismask_ok || *out_pacing_ok);
}

/* =========================================================================
** Opt 10: cEntity NetVar Dirty Bitset + Fix Forced 0x1a9=0x02
**         + ComponentWallUpdate O(1) Dedup
** ========================================================================= */

#ifndef STARVEJIT_OPT_UNIT_TEST
#define SJ_NV_MAX_VARS         256u
#define SJ_NV_MASK_WORDS       (SJ_NV_MAX_VARS / 64u)
#define SJ_NV_EV_DIRTY_MAX     32u
#define SJ_NV_EV_DIRTY_INLINE  4u

typedef struct SjEntNetCache {
  void *ent;
  uint8_t **vars;
  uint64_t dirty_mask[SJ_NV_MASK_WORDS];
  uint64_t nondefault_mask[SJ_NV_MASK_WORDS];
  uint64_t event_mask[SJ_NV_MASK_WORDS];
  uint32_t layout_gen;
  uint16_t count;
  uint16_t vars_cap;
  uint8_t mask_words;
  uint8_t layout_dirty;
  uint8_t has_unknown_dirty;
  uint8_t in_wall_queue;
  uint8_t ev_dirty_cnt;
  uint8_t ev_dirty_overflow;
  uint8_t ev_dirty_pad[2];
  uint8_t *inline_vars[8];
  uint8_t *ev_dirty_inline[SJ_NV_EV_DIRTY_INLINE];
  uint8_t **ev_dirty_list;
} SjEntNetCache;
#endif

typedef struct SjRbNode {
  int32_t color;
  int32_t pad;
  struct SjRbNode *parent;
  struct SjRbNode *left;
  struct SjRbNode *right;
  uint32_t hash;
  uint32_t pad2;
  uint8_t *val;
} SjRbNode;

typedef struct SjEntCacheSlot {
  uintptr_t key; /* 0 = empty, 1 = tombstone, else cEntity* */
  SjEntNetCache *val;
} SjEntCacheSlot;

typedef int (*nv_lua_fn)(void *nv, void *L);
typedef uint8_t (*nv_ser_fn)(void *nv, void *bs);
typedef void (*ent_ser_fn)(void *ent, void *bs, uint8_t fullSync);
typedef uint8_t (*ent_ser_lua_fn)(void *ent, void *bs, uint8_t fullSync);
typedef void (*ent_void_fn)(void *ent);
typedef void (*ent_reg_nv_fn)(void *ent, uint32_t hash, void *nv);
typedef void (*sim_push_ev_fn)(void *sim, const char *name, uint32_t guid);

#define SJ_ENT_CACHE_FREELIST_MAX 2048u
#define SJ_EV_DIRTY_SLAB_FREELIST_MAX 1024u
static SjEntCacheSlot *g_ent_cache_slots = NULL;
static size_t g_ent_cache_cap = 0;
static size_t g_ent_cache_size = 0;
static size_t g_ent_cache_used = 0;
static SjEntNetCache *g_ent_cache_freelist = NULL;
static size_t g_ent_cache_freelist_cnt = 0;
#ifndef STARVEJIT_OPT_UNIT_TEST
static uint8_t **g_ev_dirty_slab_freelist = NULL;
static size_t g_ev_dirty_slab_freelist_cnt = 0;
#endif
static uint32_t g_nv_layout_gen = 1u;
static int g_opt_netvar_evfast = 1;

#define SJ_NV_NUM_TYPES 15
static nv_lua_fn      g_orig_nv_set[SJ_NV_NUM_TYPES];
static nv_lua_fn      g_orig_nv_set_local[SJ_NV_NUM_TYPES];
static ent_ser_fn     g_orig_ent_serialize        = NULL;
static ent_ser_lua_fn g_orig_ent_serialize_lua    = NULL;
static ent_void_fn    g_orig_ent_post_serialize   = NULL;
static ent_void_fn    g_orig_ent_set_pristine     = NULL;
static ent_void_fn    g_orig_ent_mark_all_dirty   = NULL;
static ent_reg_nv_fn  g_orig_ent_register_nv      = NULL;
static ent_void_fn    g_orig_ent_push_dirty_ev    = NULL;
static ent_void_fn    g_orig_ent_dtor             = NULL;

static inline const SjRbNode *sj_rb_next(const SjRbNode *x)
{
  if (x->right != NULL) {
    x = x->right;
    while (x->left != NULL) x = x->left;
    return x;
  }
  const SjRbNode *y = x->parent;
  while (x == y->right) {
    x = y;
    y = y->parent;
  }
  if (x->right != y)
    x = y;
  return x;
}

SJ_OPT_API void sj_bs_write_zero_bits_raw(uint32_t *bits_used, uint8_t *data,
                                          uint32_t count)
{
  uint32_t bit_pos, end_bit, first_byte, last_byte_excl;
  if (count == 0) return;
  bit_pos = *bits_used;
  end_bit = bit_pos + count;
  first_byte = (bit_pos + 7u) >> 3;
  last_byte_excl = (end_bit + 7u) >> 3;
  if (last_byte_excl > first_byte)
    memset(data + first_byte, 0, (size_t)(last_byte_excl - first_byte));
  *bits_used = end_bit;
}

static inline void sj_bs_write_zero_bits(void *bs, uint32_t count)
{
  typedef void (*bs_add_bits_fn)(void *bs, uint32_t nbits);
  uint8_t *b = (uint8_t *)bs;
  if (count == 0) return;
  ((bs_add_bits_fn)(g_opt_pie + DST_OFF_BS_ADD_BITS_REALLOC))(bs, count);
  uint32_t *bits_used = (uint32_t *)b;
  uint32_t bits_alloc = *(const uint32_t *)(b + 0x04);
  uint8_t *data = *(uint8_t **)(b + 0x10);
  if (!data || (uint64_t)(*bits_used) + (uint64_t)count > (uint64_t)bits_alloc)
    return;
  sj_bs_write_zero_bits_raw(bits_used, data, count);
}

static uint8_t **sj_ev_dirty_slab_alloc(void)
{
#ifndef STARVEJIT_OPT_UNIT_TEST
  if (g_ev_dirty_slab_freelist) {
    uint8_t **slab = g_ev_dirty_slab_freelist;
    g_ev_dirty_slab_freelist = (uint8_t **)slab[0];
    if (g_ev_dirty_slab_freelist_cnt > 0) g_ev_dirty_slab_freelist_cnt--;
    return slab;
  }
#endif
  return (uint8_t **)malloc(SJ_NV_EV_DIRTY_MAX * sizeof(uint8_t *));
}

static void sj_ev_dirty_slab_free(uint8_t **slab)
{
  if (!slab) return;
#ifndef STARVEJIT_OPT_UNIT_TEST
  if (g_ev_dirty_slab_freelist_cnt < SJ_EV_DIRTY_SLAB_FREELIST_MAX) {
    slab[0] = (uint8_t *)g_ev_dirty_slab_freelist;
    g_ev_dirty_slab_freelist = slab;
    g_ev_dirty_slab_freelist_cnt++;
    return;
  }
#endif
  free(slab);
}

SJ_OPT_API void sj_ent_cache_clear_ev_dirty(SjEntNetCache *c)
{
  if (c->ev_dirty_list && c->ev_dirty_list != c->ev_dirty_inline) {
    sj_ev_dirty_slab_free(c->ev_dirty_list);
  }
  c->ev_dirty_list = NULL;
  c->ev_dirty_cnt = 0;
  c->ev_dirty_overflow = 0;
}

SJ_OPT_API void sj_ent_cache_free_vars(SjEntNetCache *c)
{
  if (c->vars && c->vars != c->inline_vars)
    free(c->vars);
  c->vars = NULL;
  c->vars_cap = 0;
  sj_ent_cache_clear_ev_dirty(c);
}

static void sj_ent_cache_rehash(size_t min_cap)
{
  size_t cap = 1024;
  while (cap < min_cap) cap <<= 1;
  SjEntCacheSlot *ns = (SjEntCacheSlot *)calloc(cap, sizeof(SjEntCacheSlot));
  if (!ns) return;

  size_t mask = cap - 1;
  if (g_ent_cache_slots) {
    size_t i;
    for (i = 0; i < g_ent_cache_cap; i++) {
      uintptr_t k = g_ent_cache_slots[i].key;
      if (k > 1u) {
        size_t idx = sj_ptr_hash_idx(k, mask);
        while (ns[idx].key != 0) idx = (idx + 1) & mask;
        ns[idx].key = k;
        ns[idx].val = g_ent_cache_slots[i].val;
      }
    }
    free(g_ent_cache_slots);
  }
  g_ent_cache_slots = ns;
  g_ent_cache_cap = cap;
  g_ent_cache_used = g_ent_cache_size;
}

static inline void sj_ent_cache_prefetch(const void *ent)
{
  if (g_ent_cache_slots && (uintptr_t)ent > 1u) {
    size_t idx = sj_ptr_hash_idx((uintptr_t)ent, g_ent_cache_cap - 1u);
    __builtin_prefetch(&g_ent_cache_slots[idx], 0, 1);
  }
}

static inline void sj_ent_cache_prefetch_val(const void *ent)
{
  if (g_ent_cache_slots && (uintptr_t)ent > 1u) {
    size_t idx = sj_ptr_hash_idx((uintptr_t)ent, g_ent_cache_cap - 1u);
    SjEntCacheSlot *slot = &g_ent_cache_slots[idx];
    if (slot->key == (uintptr_t)ent && slot->val)
      __builtin_prefetch(slot->val, 1, 1);
  }
}

static SjEntNetCache *sj_ent_cache_get(void *ent, int create)
{
  uintptr_t k = (uintptr_t)ent;
  size_t mask, idx;
  SjEntCacheSlot *first_tomb = NULL;

  if (k <= 1u) return NULL;
  if (!g_ent_cache_slots) {
    if (!create) return NULL;
    sj_ent_cache_rehash(1024);
    if (!g_ent_cache_slots) return NULL;
  } else if (create && (g_ent_cache_used + 1u) * 10u >= g_ent_cache_cap * 7u) {
    sj_ent_cache_rehash(g_ent_cache_size * 2u + 1024u);
    if (!g_ent_cache_slots) return NULL;
  }

  mask = g_ent_cache_cap - 1;
  idx = sj_ptr_hash_idx(k, mask);
  for (;;) {
    SjEntCacheSlot *slot = &g_ent_cache_slots[idx];
    if (slot->key == k) return slot->val;
    if (slot->key == 1u) {
      if (!first_tomb) first_tomb = slot;
    } else if (slot->key == 0) {
      if (!create) return NULL;
      SjEntNetCache *c;
      if (g_ent_cache_freelist) {
        c = g_ent_cache_freelist;
        g_ent_cache_freelist = (SjEntNetCache *)c->ent;
        if (g_ent_cache_freelist_cnt > 0) g_ent_cache_freelist_cnt--;
        memset(c, 0, sizeof(*c));
      } else {
        c = (SjEntNetCache *)calloc(1, sizeof(SjEntNetCache));
        if (!c) return NULL;
      }
      c->ent = ent;
      c->layout_dirty = 1;
      if (first_tomb) {
        first_tomb->key = k;
        first_tomb->val = c;
        g_ent_cache_size++;
      } else {
        slot->key = k;
        slot->val = c;
        g_ent_cache_size++;
        g_ent_cache_used++;
      }
      return c;
    }
    idx = (idx + 1) & mask;
  }
}

static void sj_ent_cache_remove(void *ent)
{
  uintptr_t k = (uintptr_t)ent;
  size_t mask, idx;
  if (!g_ent_cache_slots || g_ent_cache_size == 0 || k <= 1u) return;
  mask = g_ent_cache_cap - 1;
  idx = sj_ptr_hash_idx(k, mask);
  for (;;) {
    SjEntCacheSlot *slot = &g_ent_cache_slots[idx];
    if (slot->key == k) {
      SjEntNetCache *c = slot->val;
      slot->key = 1u;
      slot->val = NULL;
      g_ent_cache_size--;
      if (c) {
        sj_ent_cache_free_vars(c);
        if (g_ent_cache_freelist_cnt < SJ_ENT_CACHE_FREELIST_MAX) {
          c->ent = (void *)g_ent_cache_freelist;
          g_ent_cache_freelist = c;
          g_ent_cache_freelist_cnt++;
        } else {
          free(c);
        }
      }
      return;
    }
    if (slot->key == 0) return;
    idx = (idx + 1) & mask;
  }
}

SJ_OPT_API int sj_ent_cache_rebuild(uint8_t *ent, SjEntNetCache *c)
{
  uint64_t node_count = *(const uint64_t *)(ent + 0x1a0);
  if (node_count == 0 || node_count > SJ_NV_MAX_VARS)
    return 0;

  if (node_count <= 8u) {
    if (c->vars && c->vars != c->inline_vars)
      free(c->vars);
    c->vars = c->inline_vars;
    c->vars_cap = 8u;
  } else if (c->vars == NULL || c->vars == c->inline_vars ||
             c->vars_cap < (uint16_t)node_count) {
    uint16_t new_cap = (c->vars_cap > 8u) ? c->vars_cap : 16u;
    while (new_cap < (uint16_t)node_count) new_cap = (uint16_t)(new_cap * 2u);
    uint8_t **nv_buf;
    if (c->vars && c->vars != c->inline_vars)
      nv_buf = (uint8_t **)realloc(c->vars, (size_t)new_cap * sizeof(uint8_t *));
    else
      nv_buf = (uint8_t **)malloc((size_t)new_cap * sizeof(uint8_t *));
    if (!nv_buf) return 0;
    c->vars = nv_buf;
    c->vars_cap = new_cap;
  }

  uint32_t nw = (uint32_t)((node_count + 63u) >> 6);
  memset(c->dirty_mask, 0, nw * sizeof(uint64_t));
  memset(c->nondefault_mask, 0, nw * sizeof(uint64_t));
  memset(c->event_mask, 0, nw * sizeof(uint64_t));

  uint32_t gen = ++g_nv_layout_gen;
  if (gen == 0) gen = ++g_nv_layout_gen;
  c->layout_gen = gen;

  const SjRbNode *header = (const SjRbNode *)(ent + 0x180);
  const SjRbNode *node = *(const SjRbNode *const *)(ent + 0x190);
  uint32_t idx = 0;

  while (node && node != header && idx < (uint32_t)node_count) {
    uint8_t *nv = node->val;
    if (!nv) return 0;
    c->vars[idx] = nv;
    uint16_t sidx = (uint16_t)idx;
    memcpy(nv + 0x0a, &sidx, sizeof(sidx));
    memcpy(nv + 0x0c, &gen, sizeof(gen));

    uint8_t f = nv[0x08];
    uint64_t bit = 1ULL << (idx & 63u);
    uint32_t w = idx >> 6;
    if (f & 0x02u) c->dirty_mask[w]      |= bit;
    if (f != 0x00u) c->nondefault_mask[w] |= bit;
    if (f & 0x01u) c->event_mask[w]      |= bit;

    node = sj_rb_next(node);
    idx++;
  }

  if (node != header || idx != (uint32_t)node_count)
    return 0;

  c->count = (uint16_t)idx;
  c->mask_words = (uint8_t)nw;
  c->layout_dirty = 0;
  c->has_unknown_dirty = 0;
  /* Layout is now clean; event_mask holds exact dirty-event set, so drop slab. */
  sj_ent_cache_clear_ev_dirty(c);
  return 1;
}

static void sj_ent_cache_record_ev_dirty_nv(SjEntNetCache *c, uint8_t *nv)
{
  uint8_t i;
  if (c->ev_dirty_overflow)
    return;
  if (!c->ev_dirty_list) {
    /* Opt 56: Use 4-slot inline buffer inside SjEntNetCache (zero slab alloc/free
       for >99% of spawned entities that only dirty actioncomponentsdirty/namedirty!). */
    if (g_opt_net_wall_fast) {
      c->ev_dirty_list = c->ev_dirty_inline;
      c->ev_dirty_inline[0] = nv;
      c->ev_dirty_cnt = 1;
      return;
    }
    c->ev_dirty_list = sj_ev_dirty_slab_alloc();
    if (!c->ev_dirty_list) {
      c->ev_dirty_overflow = 1;
      return;
    }
    c->ev_dirty_list[0] = nv;
    c->ev_dirty_cnt = 1;
    return;
  }
  for (i = 0; i < c->ev_dirty_cnt; i++) {
    if (c->ev_dirty_list[i] == nv)
      return;
  }
  if (c->ev_dirty_list == c->ev_dirty_inline) {
    if (c->ev_dirty_cnt < SJ_NV_EV_DIRTY_INLINE) {
      c->ev_dirty_inline[c->ev_dirty_cnt++] = nv;
      return;
    }
    /* Promote from 4-slot inline buffer to 32-slot slab. */
    {
      uint8_t **slab = sj_ev_dirty_slab_alloc();
      if (!slab) {
        c->ev_dirty_overflow = 1;
        return;
      }
      memcpy(slab, c->ev_dirty_inline, SJ_NV_EV_DIRTY_INLINE * sizeof(uint8_t *));
      c->ev_dirty_list = slab;
      c->ev_dirty_list[c->ev_dirty_cnt++] = nv;
      return;
    }
  }
  if (c->ev_dirty_cnt < SJ_NV_EV_DIRTY_MAX) {
    c->ev_dirty_list[c->ev_dirty_cnt++] = nv;
  } else {
    c->ev_dirty_overflow = 1;
  }
}

SJ_OPT_API void sj_ent_cache_on_register_nv(SjEntNetCache *c)
{
  if (!c) return;
  if (!c->layout_dirty) {
    /* Preserve any pending event_mask bits before marking layout_dirty so
       PushDirtyEvents never misses a previously dirty-event netvar. */
    uint32_t w, nw = c->mask_words;
    if (nw > SJ_NV_MASK_WORDS) nw = SJ_NV_MASK_WORDS;
    for (w = 0; w < nw; w++) {
      uint64_t bits = c->event_mask[w];
      while (bits != 0) {
        uint32_t b = (uint32_t)__builtin_ctzll(bits);
        bits &= bits - 1;
        uint32_t idx = (w << 6) + b;
        if (idx < c->count && c->vars && c->vars[idx])
          sj_ent_cache_record_ev_dirty_nv(c, c->vars[idx]);
        else
          c->ev_dirty_overflow = 1;
      }
    }
    c->layout_dirty = 1;
  }
}

SJ_OPT_API int sj_nv_has_event_name(const uint8_t *nv)
{
  if (!nv) return 0;
  return (*(const uint64_t *)(nv + 0x18) != 0ULL) ? 1 : 0;
}

SJ_OPT_API int sj_ent_cache_has_pending_events(const SjEntNetCache *c,
                                               uint64_t node_count,
                                               int evfast_on)
{
  if (node_count == 0)
    return 0;
  if (!evfast_on || !c || c->ev_dirty_overflow)
    return 1;
  if (!c->layout_dirty && !c->has_unknown_dirty &&
      c->count == (uint16_t)node_count && c->vars) {
    uint32_t w, nw = c->mask_words;
    uint64_t any_ev = 0;
    if (nw > SJ_NV_MASK_WORDS) nw = SJ_NV_MASK_WORDS;
    for (w = 0; w < nw; w++)
      any_ev |= c->event_mask[w];
    return (any_ev != 0 || c->ev_dirty_cnt > 0) ? 1 : 0;
  }
  return (c->ev_dirty_cnt > 0) ? 1 : 0;
}

SJ_OPT_API void sj_ent_cache_on_set(SjEntNetCache *c, uint8_t *nv)
{
  uint16_t idx;
  uint32_t gen;
  int has_ev = sj_nv_has_event_name(nv);
  memcpy(&idx, nv + 0x0a, sizeof(idx));
  memcpy(&gen, nv + 0x0c, sizeof(gen));
  if (!c->layout_dirty && gen == c->layout_gen && gen != 0 &&
      idx < c->count && c->vars[idx] == nv) {
    uint64_t bit = 1ULL << (idx & 63u);
    uint32_t w = idx >> 6;
    c->dirty_mask[w]      |= bit;
    c->nondefault_mask[w] |= bit;
    if (has_ev)
      c->event_mask[w]    |= bit;
  } else {
    c->has_unknown_dirty = 1;
    if (has_ev) {
      if (g_opt_netvar_evfast)
        sj_ent_cache_record_ev_dirty_nv(c, nv);
      else
        c->ev_dirty_overflow = 1;
    }
  }
}

SJ_OPT_API void sj_ent_cache_on_set_local(SjEntNetCache *c, uint8_t *nv)
{
  uint16_t idx;
  uint32_t gen;
  memcpy(&idx, nv + 0x0a, sizeof(idx));
  memcpy(&gen, nv + 0x0c, sizeof(gen));
  if (!c->layout_dirty && gen == c->layout_gen && gen != 0 &&
      idx < c->count && c->vars[idx] == nv) {
    c->nondefault_mask[idx >> 6] |= (1ULL << (idx & 63u));
  } else {
    c->has_unknown_dirty = 1;
  }
}

SJ_OPT_API void sj_ent_cache_on_post_serialize_fast(SjEntNetCache *c,
                                                    uint8_t *ent_dirty,
                                                    uint8_t *ent_ever)
{
  uint8_t dirty = *ent_dirty;
  if (dirty & 0x02u) {
    uint32_t w, nw = c->mask_words;
    dirty &= (uint8_t)~0x02u;
    for (w = 0; w < nw; w++) {
      uint64_t bits = c->dirty_mask[w];
      if (!bits) continue;
      c->dirty_mask[w] = 0;
      while (bits != 0) {
        uint32_t b = (uint32_t)__builtin_ctzll(bits);
        bits &= bits - 1;
        uint8_t *nv = c->vars[(w << 6) + b];
        if (nv[0x08] & 0x02u) {
          dirty |= 0x02u;
          nv[0x08] &= (uint8_t)~0x02u;
        }
      }
    }
  }
  *ent_dirty = 0x00;
  *ent_ever = (uint8_t)((*ent_ever | (dirty & (uint8_t)~0x04u)) ^ (dirty & 0x04u));
}

SJ_OPT_API void sj_ent_cache_on_set_pristine(SjEntNetCache *c)
{
  memset(c->dirty_mask, 0, sizeof(c->dirty_mask));
  memset(c->nondefault_mask, 0, sizeof(c->nondefault_mask));
  memset(c->event_mask, 0, sizeof(c->event_mask));
  c->has_unknown_dirty = 0;
  c->in_wall_queue = 0;
  sj_ent_cache_clear_ev_dirty(c);
}

static int sj_nv_set_common(void *nv, void *L, nv_lua_fn orig_fn)
{
  void ***q_beg = (void ***)(g_opt_pie + DST_OFF_DIRTY_NV_VEC_BEGIN);
  void ***q_end = (void ***)(g_opt_pie + DST_OFF_DIRTY_NV_VEC_END);
  ptrdiff_t old_cnt = *q_end - *q_beg;
  int rc = orig_fn(nv, L);

  if (*q_end - *q_beg > old_cnt) {
    uint8_t *n = (uint8_t *)nv;
    uint8_t *owner = *(uint8_t **)(n + 0x30);
    if (!owner) {
      if (*q_end > *q_beg && *(*q_end - 1) == NULL)
        (*q_end)--;
      return rc;
    }
    owner[0x1a9] |= 0x02u;
    /* Opt 47A: Eventless NetVars (event_name.len == 0) never fire events ->
       clear bit 0x01 (keep 0x02/0x08 replication bits), pop owner from
       dirty_nv_vec, and never lazily allocate SjEntNetCache or ev_dirty_list! */
    if (g_opt_netvar_evfast && !sj_nv_has_event_name(n)) {
      SjEntNetCache *c;
      n[0x08] &= (uint8_t)~0x01u;
      if (*q_end > *q_beg && *(*q_end - 1) == (void *)owner)
        (*q_end)--;
      c = sj_ent_cache_get(owner, 0);
      if (c)
        sj_ent_cache_on_set(c, n);
      return rc;
    }
    {
      SjEntNetCache *c = sj_ent_cache_get(owner, 1);
      if (c) {
        if (c->in_wall_queue) {
          if (*q_end > *q_beg && *(*q_end - 1) == (void *)owner)
            (*q_end)--;
        } else {
          c->in_wall_queue = 1;
        }
        sj_ent_cache_on_set(c, n);
      }
    }
  }
  return rc;
}

static int sj_nv_set_local_common(void *nv, void *L, nv_lua_fn orig_fn)
{
  int rc = orig_fn(nv, L);
  uint8_t *n = (uint8_t *)nv;
  uint8_t *owner = *(uint8_t **)(n + 0x30);
  if (owner) {
    owner[0x1a8] |= 0x02u;
    SjEntNetCache *c = sj_ent_cache_get(owner, 0);
    if (c) sj_ent_cache_on_set_local(c, n);
  }
  return rc;
}

/* Opt 34C: Pure uint16_t array diff kernel (unit-tested in r8). */
SJ_OPT_API int sj_ushort_vec_diff(const uint16_t *old_arr, size_t old_n,
                                  const uint16_t *new_arr, size_t new_n)
{
  if (old_n != new_n)
    return 1;
  if (old_n == 0)
    return 0;
  return (memcmp(old_arr, new_arr, old_n * sizeof(uint16_t)) != 0) ? 1 : 0;
}

/* Opt 53D: Lock-free 32B (<=16 u16) & 64B (<=32 u16) backing-buffer slabs for
   net_ushortarray (eliminating ~10,000 operator new/delete pairs on F#35). */
SJ_OPT_API void *sj_u16vec_slab_alloc(SjSlabPool *s16, SjSlabPool *s32,
                                      size_t need_elems, size_t *out_cap,
                                      void *(*fallback_alloc)(size_t))
{
  if (need_elems <= 16u && s16) {
    void *p = sj_slab_alloc(s16);
    if (p) {
      if (out_cap) *out_cap = 16u;
      return p;
    }
  }
  if (need_elems <= 32u && s32) {
    void *p = sj_slab_alloc(s32);
    if (p) {
      if (out_cap) *out_cap = 32u;
      return p;
    }
  }
  if (fallback_alloc) {
    size_t cap = (need_elems < 8u) ? 8u : need_elems;
    void *p = fallback_alloc(cap * sizeof(uint16_t));
    if (p) {
      if (out_cap) *out_cap = cap;
      return p;
    }
  }
  if (out_cap) *out_cap = 0;
  return NULL;
}

SJ_OPT_API void sj_u16vec_slab_free(SjSlabPool *s16, SjSlabPool *s32, void *ptr,
                                    void (*fallback_free)(void *))
{
  if (!ptr)
    return;
  if (s16 && sj_slab_free(s16, ptr))
    return;
  if (s32 && sj_slab_free(s32, ptr))
    return;
  if (fallback_free)
    fallback_free(ptr);
}

static SjSlabPool g_slab_u16vec16;
static SjSlabPool g_slab_u16vec32;
static int g_slab_u16vec_active = 0;

static void *sj_u16vec_op_new_wrap(size_t sz)
{
  typedef void *(*op_new_fn)(size_t s);
  return ((op_new_fn)(g_opt_pie + DST_OFF_OP_NEW))(sz);
}

static void sj_u16vec_op_del_wrap(void *p)
{
  typedef void (*op_del_fn)(void *ptr);
  ((op_del_fn)(g_opt_pie + DST_OFF_OP_DELETE))(p);
}

static void sj_nv_u16vec_free_buf(void *buf)
{
  if (!buf)
    return;
  if (g_slab_u16vec_active) {
    sj_u16vec_slab_free(&g_slab_u16vec16, &g_slab_u16vec32, buf,
                        sj_u16vec_op_del_wrap);
    return;
  }
  sj_u16vec_op_del_wrap(buf);
}

/* Migrate slab-owned u16vec buffer to operator new before invoking any stock
   fallback (g_orig_nv_set[13], set_local, Deserialize) so operator delete NEVER
   receives a slab pointer. */
static void sj_nv_u16vec_unslab(uint8_t *n)
{
  uint16_t *beg;
  if (!g_slab_u16vec_active || !n)
    return;
  beg = *(uint16_t **)(n + 0x40);
  if (!beg)
    return;
  if (!sj_slab_owns(&g_slab_u16vec16, beg) &&
      !sj_slab_owns(&g_slab_u16vec32, beg))
    return;
  {
    uint16_t *end = *(uint16_t **)(n + 0x48);
    size_t len = (end > beg) ? (size_t)(end - beg) : 0;
    size_t new_cap = (len < 8u) ? 8u : len;
    uint16_t *nbuf = (uint16_t *)sj_u16vec_op_new_wrap(new_cap * sizeof(uint16_t));
    if (!nbuf)
      return;
    if (len > 0)
      memcpy(nbuf, beg, len * sizeof(uint16_t));
    sj_nv_u16vec_free_buf(beg);
    *(uint16_t **)(n + 0x40) = nbuf;
    *(uint16_t **)(n + 0x48) = nbuf + len;
    *(uint16_t **)(n + 0x50) = nbuf + new_cap;
  }
}

typedef void (*nv_dtor0_fn)(void *nv);
typedef void (*nv_deser_fn)(void *nv, void *bs, uint8_t flag);
static nv_dtor0_fn g_orig_nv_dtor0_13 = NULL;
static nv_deser_fn g_orig_nv_deser_13 = NULL;

static void sj_nv_dtor0_13_hook(void *nv)
{
  sj_nv_u16vec_unslab((uint8_t *)nv);
  g_orig_nv_dtor0_13(nv);
}

static void sj_nv_deser_13_hook(void *nv, void *bs, uint8_t flag)
{
  sj_nv_u16vec_unslab((uint8_t *)nv);
  g_orig_nv_deser_13(nv, bs, flag);
}

#ifndef STARVEJIT_OPT_UNIT_TEST
static int sj_nv_ushortarray_apply_u16s(uint8_t *n, const uint16_t *tmp,
                                        size_t len)
{
  uint16_t *beg   = *(uint16_t **)(n + 0x40);
  uint16_t *end   = *(uint16_t **)(n + 0x48);
  uint16_t *cap_p = *(uint16_t **)(n + 0x50);
  size_t old_n = (size_t)(end - beg);
  size_t cap   = (size_t)(cap_p - beg);
  int changed  = sj_ushort_vec_diff(beg, old_n, tmp, len);

  if (changed) {
    if (len > cap) {
      uint16_t *nbuf;
      size_t new_cap = 0;
      if (g_slab_u16vec_active && len <= 32u) {
        nbuf = (uint16_t *)sj_u16vec_slab_alloc(
            &g_slab_u16vec16, &g_slab_u16vec32, len, &new_cap,
            sj_u16vec_op_new_wrap);
      } else {
        new_cap = (cap == 0) ? 8u : cap * 2u;
        if (new_cap < len) new_cap = len;
        nbuf = (uint16_t *)sj_u16vec_op_new_wrap(new_cap * sizeof(uint16_t));
      }
      if (!nbuf)
        return -1;
      if (len > 0)
        memcpy(nbuf, tmp, len * sizeof(uint16_t));
      if (beg)
        sj_nv_u16vec_free_buf(beg);
      *(uint16_t **)(n + 0x40) = nbuf;
      *(uint16_t **)(n + 0x48) = nbuf + len;
      *(uint16_t **)(n + 0x50) = nbuf + new_cap;
    } else {
      if (len > 0)
        memcpy(beg, tmp, len * sizeof(uint16_t));
      *(uint16_t **)(n + 0x48) = beg + len;
    }
  }
  return changed;
}

/* Fast dense-array reader for net_ushortarray:set / set_local (0x197fd0).
   Returns >= 0 (1=changed, 0=unchanged) on fast-path completion, or -1 to
   fall back cleanly to stock 0x198110/0x198170 with zero mutation. */
static int sj_nv_ushortarray_read_dense(uint8_t *n, lua_State *L)
{
  uint16_t tmp[64];
  size_t len, i;
  int top;

  if (!g_opt_fast_addnet || lua_type(L, 1) != LUA_TTABLE)
    return -1;

#ifdef STARVEJIT_HAS_R12_TABLE_HELPERS
  if (g_opt_nv_direct_v2) {
    int rlen = starvejit_read_dense_u16_array(L, 1, tmp, 64);
    if (rlen < 0)
      return -1;
    return sj_nv_ushortarray_apply_u16s(n, tmp, (size_t)rlen);
  }
#endif

  len = lua_objlen(L, 1);
  if (len > 64u)
    return -1;

  top = lua_gettop(L);

  /* Verify key 0 is absent (LuaJIT visits array[0] before array[1] in lua_next). */
  lua_rawgeti(L, 1, 0);
  if (!lua_isnil(L, -1)) {
    lua_settop(L, top);
    return -1;
  }
  lua_settop(L, top);

  /* Gather 1..len in batches of 16 (within LUA_MINSTACK=20) with one settop per batch. */
  for (i = 0; i < len; ) {
    size_t chunk_end = i + 16u;
    size_t j;
    if (chunk_end > len) chunk_end = len;
    for (j = i; j < chunk_end; j++) {
      lua_rawgeti(L, 1, (int)(j + 1u));
      if (lua_type(L, -1) != LUA_TNUMBER) {
        lua_settop(L, top);
        return -1;
      }
      tmp[j] = (uint16_t)(int32_t)lua_tonumber(L, -1);
    }
    lua_settop(L, top);
    i = chunk_end;
  }

  /* Prove no extra keys exist past 1..len (no sparse tail or hash keys). */
  if (len == 0)
    lua_pushnil(L);
  else
    lua_pushinteger(L, (lua_Integer)len);
  if (lua_next(L, 1) != 0) {
    lua_settop(L, top);
    return -1;
  }
  lua_settop(L, top);

  return sj_nv_ushortarray_apply_u16s(n, tmp, len);
}

static void sj_nv_enqueue_dirty_owner(uint8_t *owner, uint8_t *n)
{
  typedef void (*dirty_vec_realloc_fn)(void *vec, void **pos, void **elem);
  void ***q_beg = (void ***)(g_opt_pie + DST_OFF_DIRTY_NV_VEC_BEGIN);
  void ***q_end = (void ***)(g_opt_pie + DST_OFF_DIRTY_NV_VEC_END);
  void ***q_cap = (void ***)(g_opt_pie + DST_OFF_DIRTY_NV_VEC_CAP);
  SjEntNetCache *c;

  if (!owner)
    return;
  owner[0x1a9] |= 0x02u;
  c = sj_ent_cache_get(owner, 1);
  if (c) {
    if (!c->in_wall_queue) {
      void **end = *q_end;
      if (end != *q_cap) {
        *end = owner;
        *q_end = end + 1;
      } else {
        void *elem = owner;
        ((dirty_vec_realloc_fn)(g_opt_pie + DST_OFF_DIRTY_NV_VEC_REALLOC))(
            (void *)q_beg, end, &elem);
      }
      c->in_wall_queue = 1;
    }
    sj_ent_cache_on_set(c, n);
  } else {
    void **end = *q_end;
    if (end != *q_cap) {
      *end = owner;
      *q_end = end + 1;
    } else {
      void *elem = owner;
      ((dirty_vec_realloc_fn)(g_opt_pie + DST_OFF_DIRTY_NV_VEC_REALLOC))(
          (void *)q_beg, end, &elem);
    }
  }
}
#endif /* !STARVEJIT_OPT_UNIT_TEST */

static int sj_nv_set_13(void *nv, void *L)
{
#ifndef STARVEJIT_OPT_UNIT_TEST
  uint8_t *n = (uint8_t *)nv;
  int changed = sj_nv_ushortarray_read_dense(n, (lua_State *)L);
  if (changed >= 0) {
    if (changed || (n[0x08] & 0x04u)) {
      uint8_t *owner = *(uint8_t **)(n + 0x30);
      if (g_opt_netvar_evfast && !sj_nv_has_event_name(n)) {
        n[0x08] = 0x0au;
        if (owner) {
          SjEntNetCache *c;
          owner[0x1a9] |= 0x02u;
          c = sj_ent_cache_get(owner, 0);
          if (c) sj_ent_cache_on_set(c, n);
        }
      } else {
        n[0x08] = 0x0bu;
        sj_nv_enqueue_dirty_owner(owner, n);
      }
    }
    return 0;
  }
  sj_nv_u16vec_unslab(n);
#endif
  return sj_nv_set_common(nv, L, g_orig_nv_set[13]);
}

static int sj_nv_sl_13(void *nv, void *L)
{
#ifndef STARVEJIT_OPT_UNIT_TEST
  uint8_t *n = (uint8_t *)nv;
  int changed = sj_nv_ushortarray_read_dense(n, (lua_State *)L);
  if (changed >= 0) {
    uint8_t *owner;
    if (n[0x08] != 0x0bu)
      n[0x08] |= 0x0cu;
    owner = *(uint8_t **)(n + 0x30);
    if (owner) {
      owner[0x1a8] |= 0x02u;
      SjEntNetCache *c = sj_ent_cache_get(owner, 0);
      if (c) sj_ent_cache_on_set_local(c, n);
    }
    return 0;
  }
  sj_nv_u16vec_unslab(n);
#endif
  return sj_nv_set_local_common(nv, L, g_orig_nv_set_local[13]);
}

#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_R12_TABLE_HELPERS) && defined(STARVEJIT_HAS_DIRECT_CFUNC_R12)
/* Opt 53D: Direct-Bridge net_ushortarray:set & set_local via SJ_DARG_TAB_PTR. */
static int32_t sj_dir_nv_ushortarray_set(void *nv, void *tab_ptr)
{
  uint8_t *n = (uint8_t *)nv;
  uint16_t tmp[64];
  int len, changed;
  if (!n || !tab_ptr || !g_opt_nv_direct_v2)
    return -1;
  len = starvejit_read_dense_u16_table(tab_ptr, tmp, 64);
  if (len < 0)
    return -1;
  changed = sj_nv_ushortarray_apply_u16s(n, tmp, (size_t)len);
  if (changed < 0)
    return -1;
  if (changed || (n[0x08] & 0x04u)) {
    uint8_t *owner = *(uint8_t **)(n + 0x30);
    if (g_opt_netvar_evfast && !sj_nv_has_event_name(n)) {
      n[0x08] = 0x0au;
      if (owner) {
        SjEntNetCache *c;
        owner[0x1a9] |= 0x02u;
        c = sj_ent_cache_get(owner, 0);
        if (c) sj_ent_cache_on_set(c, n);
      }
    } else {
      n[0x08] = 0x0bu;
      sj_nv_enqueue_dirty_owner(owner, n);
    }
  }
  return 0;
}

static int32_t sj_dir_nv_ushortarray_set_local(void *nv, void *tab_ptr)
{
  uint8_t *n = (uint8_t *)nv;
  uint16_t tmp[64];
  int len, changed;
  uint8_t *owner;
  if (!n || !tab_ptr || !g_opt_nv_direct_v2)
    return -1;
  len = starvejit_read_dense_u16_table(tab_ptr, tmp, 64);
  if (len < 0)
    return -1;
  changed = sj_nv_ushortarray_apply_u16s(n, tmp, (size_t)len);
  if (changed < 0)
    return -1;
  if (n[0x08] != 0x0bu)
    n[0x08] |= 0x0cu;
  owner = *(uint8_t **)(n + 0x30);
  if (owner) {
    owner[0x1a8] |= 0x02u;
    SjEntNetCache *c = sj_ent_cache_get(owner, 0);
    if (c) sj_ent_cache_on_set_local(c, n);
  }
  return 0;
}
#endif

#define DEFINE_NV_HOOKS(i) \
  static int sj_nv_set_##i(void *nv, void *L) { \
    return sj_nv_set_common(nv, L, g_orig_nv_set[i]); \
  } \
  static int sj_nv_sl_##i(void *nv, void *L) { \
    return sj_nv_set_local_common(nv, L, g_orig_nv_set_local[i]); \
  }

DEFINE_NV_HOOKS(0)
DEFINE_NV_HOOKS(1)
DEFINE_NV_HOOKS(2)
DEFINE_NV_HOOKS(3)
DEFINE_NV_HOOKS(4)
DEFINE_NV_HOOKS(5)
DEFINE_NV_HOOKS(6)
DEFINE_NV_HOOKS(7)
DEFINE_NV_HOOKS(8)
DEFINE_NV_HOOKS(9)
DEFINE_NV_HOOKS(10)
DEFINE_NV_HOOKS(11)
DEFINE_NV_HOOKS(12)
DEFINE_NV_HOOKS(14)
#undef DEFINE_NV_HOOKS

static void sj_ent_serialize_hook(void *ent, void *bs, uint8_t fullSync)
{
  const uint8_t *e = (const uint8_t *)ent;
  if (!fullSync && e[0x168] == 0 && (e[0x1a9] & 0xfeu) == 0)
    return;
  g_orig_ent_serialize(ent, bs, fullSync);
}

static uint8_t sj_ent_serialize_lua_hook(void *ent, void *bs, uint8_t fullSync)
{
  typedef void (*bs_write1_fn)(void *bs);
  typedef void (*bs_set_off_fn)(void *bs, uint32_t off);
  uint8_t *e = (uint8_t *)ent;
  uint8_t cur = e[0x1a9];
  uint8_t eff = fullSync ? (uint8_t)(cur | e[0x1a8]) : cur;

  if ((eff & 0x02u) == 0)
    return 0;

  e[0x1a9] = (uint8_t)(cur & ~0x02u);

  uint64_t node_count = *(const uint64_t *)(e + 0x1a0);
  if (node_count == 0)
    return 0;

  if (node_count > SJ_NV_MAX_VARS) {
    e[0x1a9] = cur;
    return g_orig_ent_serialize_lua(ent, bs, fullSync);
  }

  SjEntNetCache *c = sj_ent_cache_get(e, 1);
  if (!c) {
    e[0x1a9] = cur;
    return g_orig_ent_serialize_lua(ent, bs, fullSync);
  }

  if (c->layout_dirty || c->has_unknown_dirty ||
      c->count != (uint16_t)node_count) {
    if (!sj_ent_cache_rebuild(e, c)) {
      e[0x1a9] = cur;
      return g_orig_ent_serialize_lua(ent, bs, fullSync);
    }
  }

  uint64_t m[SJ_NV_MASK_WORDS];
  uint64_t any_emit = 0;
  uint64_t any_dirty = 0;
  uint32_t w, nw = c->mask_words;

  for (w = 0; w < nw; w++) {
    uint64_t dm = c->dirty_mask[w];
    uint64_t em = fullSync ? (dm | c->nondefault_mask[w]) : dm;
    m[w] = em;
    any_emit |= em;
    any_dirty |= dm;
  }

  if (any_emit == 0)
    return 0;

  if (any_dirty != 0)
    e[0x1a9] |= 0x02u;

  bs_write1_fn write1 = (bs_write1_fn)(g_opt_pie + DST_OFF_BS_WRITE1);
  bs_set_off_fn set_off = (bs_set_off_fn)(g_opt_pie + DST_OFF_BS_SET_WRITE_OFFSET);
  uint32_t start_pos = *(const uint32_t *)bs;
  uint32_t last_good_pos = start_pos;
  uint32_t cur_idx = 0;

  for (w = 0; w < nw; w++) {
    uint64_t bits = m[w];
    while (bits != 0) {
      uint32_t b = (uint32_t)__builtin_ctzll(bits);
      bits &= bits - 1;
      uint32_t idx = (w << 6) + b;
      uint32_t gap = idx - cur_idx;
      if (gap > 0)
        sj_bs_write_zero_bits(bs, gap);
      cur_idx = idx + 1u;

      write1(bs);
      uint8_t *nv = c->vars[idx];
      void *const *vtbl = *(void *const *const *)nv;
      nv_ser_fn ser_fn = (nv_ser_fn)vtbl[2]; /* +0x10 */
      if (!ser_fn(nv, bs)) {
        set_off(bs, last_good_pos);
        return (uint8_t)(last_good_pos != start_pos);
      }
      last_good_pos = *(const uint32_t *)bs;
    }
  }

  return (uint8_t)(last_good_pos != start_pos);
}

static void sj_ent_post_serialize_hook(void *ent)
{
  uint8_t *e = (uint8_t *)ent;

  if (e[0x168] != 0) {
    g_orig_ent_post_serialize(ent);
    SjEntNetCache *c = sj_ent_cache_get(e, 0);
    if (c)
      memset(c->dirty_mask, 0, sizeof(c->dirty_mask));
    e[0x1a9] = 0x00;
    return;
  }

  uint8_t dirty = e[0x1a9];
  if (dirty == 0)
    return;

  if (dirty & 0x02u) {
    uint64_t node_count = *(const uint64_t *)(e + 0x1a0);
    if (node_count == 0) {
      dirty &= (uint8_t)~0x02u;
      e[0x1a9] = 0x00;
      e[0x1a8] = (uint8_t)((e[0x1a8] | (dirty & (uint8_t)~0x04u)) ^ (dirty & 0x04u));
      return;
    }
    SjEntNetCache *c = sj_ent_cache_get(e, 0);
    if (!c || c->layout_dirty || c->has_unknown_dirty ||
        c->count != (uint16_t)node_count || node_count > SJ_NV_MAX_VARS) {
      g_orig_ent_post_serialize(ent);
      if (c)
        memset(c->dirty_mask, 0, sizeof(c->dirty_mask));
      e[0x1a9] = 0x00;
      return;
    }
    sj_ent_cache_on_post_serialize_fast(c, &e[0x1a9], &e[0x1a8]);
    return;
  }

  e[0x1a9] = 0x00;
  e[0x1a8] = (uint8_t)((e[0x1a8] | (dirty & (uint8_t)~0x04u)) ^ (dirty & 0x04u));
}

/* Opt 39C: Pure RB-tree NetVar flag-clear kernel (inlined sj_rb_next,
   zero _Rb_tree_increment@plt calls). Unit-tested in r9. */
SJ_OPT_API uint64_t sj_set_pristine_clear_rbtree(void *header, void *leftmost,
                                                 uint64_t max_nodes)
{
  const SjRbNode *hdr = (const SjRbNode *)header;
  const SjRbNode *node = (const SjRbNode *)leftmost;
  uint64_t visited = 0;
  while (node && node != hdr && visited < max_nodes) {
    if (node->val)
      node->val[0x08] = 0u;
    node = sj_rb_next(node);
    visited++;
  }
  return visited;
}

static int g_opt_set_pristine_fast = 0;

static void sj_ent_set_pristine_hook(void *ent)
{
  uint8_t *e = (uint8_t *)ent;
  uint8_t *nm = *(uint8_t **)(g_opt_pie + DST_OFF_NM_GLOBAL_PTR);
  if (g_opt_set_pristine_fast && nm && nm[0x2d1] != 0) {
    typedef void *(*comp_asnet_fn)(void *comp);
    typedef void (*comp_void_fn)(void *comp);
    typedef void *(*op_new_fn)(size_t sz);
    typedef void (*tag_copy_fn)(void *tagset, void *vec);
    void *null1 = (void *)(g_opt_pie + DST_OFF_COMP_ASNET_NULL1);
    void *null2 = (void *)(g_opt_pie + DST_OFF_COMP_ASNET_NULL2);
    void *this_fn = (void *)(g_opt_pie + DST_OFF_COMP_ASNET_THIS);
    void **it = *(void ***)(e + 0xd0);
    uint64_t node_count;
    SjEntNetCache *c;

    /* 1. Notify networked components (skipping 32/44 non-networked vtables). */
    while (it < *(void ***)(e + 0xd8)) {
      void *comp = *it;
      void *const *vt = *(void *const *const *)comp;
      void *as_fn = vt[0x88 / sizeof(void *)];
      if (as_fn != null1 && as_fn != null2) {
        void *nc = (as_fn == this_fn) ? comp : ((comp_asnet_fn)as_fn)(comp);
        if (nc) {
          void *const *nvt = *(void *const *const *)nc;
          ((comp_void_fn)nvt[0xb8 / sizeof(void *)])(nc);
        }
      }
      it++;
    }

    /* 2. Tag dirty copy (exact match to 0x1ab972..0x1ab9b9 & 0x1aba40..0x1aba89). */
    if (e[0x168] != 0) {
      uint32_t tag_cnt = *(const uint32_t *)(e + 0x160);
      void **vec = *(void ***)(e + 0x170);
      if (tag_cnt == 0) {
        if (vec && vec[0] != vec[1])
          vec[1] = vec[0];
      } else {
        if (!vec) {
          vec = (void **)((op_new_fn)(g_opt_pie + DST_OFF_OP_NEW))(0x18u);
          if (vec) {
            vec[0] = NULL;
            vec[1] = NULL;
            vec[2] = NULL;
            *(void ***)(e + 0x170) = vec;
          }
        } else if (vec[0] != vec[1]) {
          vec[1] = vec[0];
        }
        if (vec) {
          ((tag_copy_fn)(g_opt_pie + DST_OFF_SET_PRISTINE_TAGCOPY))(e + 0x120, vec);
        }
      }
      e[0x168] = 0;
    }

    /* 3. Clear all cNetVar dirty/event flags via flat cache or inlined sj_rb_next. */
    node_count = *(const uint64_t *)(e + 0x1a0);
    c = sj_ent_cache_get(e, 0);
    if (node_count > 0) {
      if (c && !c->layout_dirty && c->count == (uint16_t)node_count &&
          node_count <= SJ_NV_MAX_VARS) {
        uint16_t i;
        for (i = 0; i < c->count; i++)
          c->vars[i][0x08] = 0u;
      } else {
        sj_set_pristine_clear_rbtree(e + 0x180, *(void **)(e + 0x190), node_count);
      }
    }

    /* 4. Clear entity dirty/ever-dirty bytes (Opt 10 pristine state). */
    e[0x1a8] = 0x00;
    e[0x1a9] = 0x00;
    if (c) sj_ent_cache_on_set_pristine(c);
    return;
  }

  g_orig_ent_set_pristine(ent);
  if (nm && nm[0x2d1] != 0) {
    e[0x1a9] = 0x00;
    SjEntNetCache *c = sj_ent_cache_get(e, 0);
    if (c) sj_ent_cache_on_set_pristine(c);
  }
}

static void sj_ent_mark_all_dirty_hook(void *ent)
{
  uint8_t *e = (uint8_t *)ent;
  void ***q_beg = (void ***)(g_opt_pie + DST_OFF_DIRTY_NV_VEC_BEGIN);
  void ***q_end = (void ***)(g_opt_pie + DST_OFF_DIRTY_NV_VEC_END);
  ptrdiff_t old_cnt = *q_end - *q_beg;

  g_orig_ent_mark_all_dirty(ent);

  if (*(const uint64_t *)(e + 0x1a0) != 0) {
    e[0x1a9] |= 0x02u;
    SjEntNetCache *c = sj_ent_cache_get(e, 1);
    if (c) {
      c->has_unknown_dirty = 1;
      c->ev_dirty_overflow = 1;
      if (*q_end - *q_beg > old_cnt) {
        void *pushed = *(*q_end - 1);
        *q_end = *q_beg + old_cnt;
        if (pushed != NULL && !c->in_wall_queue) {
          *(*q_end) = pushed;
          *q_end += 1;
          c->in_wall_queue = 1;
        }
      }
    }
  }
}

/* Opt 25A/B + Opt 26B state & helpers shared with Opt 10 */
static int g_opt_netvar_fast_reg = 0;
static int g_ent_register_nv_hooked = 0;
static int g_opt_event_wake_skip = 0;

/* Exact match to Klei StringHash (0x34bbf0): lowercase SDBM up to NUL,
   avoiding per-byte tolower@plt overhead for ASCII (99.99%+ of strings). */
SJ_OPT_API uint32_t sj_string_hash_fast(const char *s)
{
  uint32_t h = 0;
  const unsigned char *p = (const unsigned char *)s;
  if (!p) return 0;
  for (;;) {
    unsigned char uc = *p++;
    if (uc == 0) return h;
    if (__builtin_expect(uc >= 0x80u, 0)) {
      int c = tolower((int)(signed char)uc);
      h = (uint32_t)c + h * 65599u;
    } else {
      uint32_t c = (uint32_t)uc;
      c += ((c - (uint32_t)'A') < 26u) ? 32u : 0u;
      h = c + h * 65599u;
    }
  }
}

SJ_OPT_API uint32_t sj_string_hash_fast_len(const char *s, size_t len)
{
  uint32_t h = 0;
  const unsigned char *p = (const unsigned char *)s;
  size_t i;
  if (!p) return 0;
  for (i = 0; i < len; i++) {
    unsigned char uc = p[i];
    if (uc == 0) break;
    if (__builtin_expect(uc >= 0x80u, 0)) {
      int c = tolower((int)(signed char)uc);
      h = (uint32_t)c + h * 65599u;
    } else {
      uint32_t c = (uint32_t)uc;
      c += ((c - (uint32_t)'A') < 26u) ? 32u : 0u;
      h = c + h * 65599u;
    }
  }
  return h;
}

/* Opt 53A: 512-slot GC-safe interned-string SDBM hash cache (single 64B cache
   line per slot; exact byte verification guarantees zero GC-reuse collisions). */
#ifndef STARVEJIT_OPT_UNIT_TEST
#define SJ_NV_HASH_CACHE_SIZE 512u
#define SJ_NV_HASH_CACHE_MASK (SJ_NV_HASH_CACHE_SIZE - 1u)
#define SJ_NV_HASH_KEY_MAX    40u

typedef struct SjNvHashSlot {
  const char *ptr;
  uint32_t len;
  uint32_t hash;
  char key[SJ_NV_HASH_KEY_MAX];
} SjNvHashSlot;
#endif

#ifndef STARVEJIT_OPT_UNIT_TEST
static SjNvHashSlot g_nv_hash_cache[SJ_NV_HASH_CACHE_SIZE];
#endif

SJ_OPT_API uint32_t sj_nv_hash_cached(SjNvHashSlot *cache, const char *s,
                                      size_t len)
{
  uint32_t idx, h;
  SjNvHashSlot *sl;
  if (!s || len == 0)
    return 0u;
  if (!cache || len > SJ_NV_HASH_KEY_MAX)
    return sj_string_hash_fast_len(s, len);
  idx = (uint32_t)((((uintptr_t)s >> 4) ^ ((uintptr_t)s >> 12) ^
                    ((uint32_t)len * 2654435761u)) & SJ_NV_HASH_CACHE_MASK);
  sl = &cache[idx];
  if (sl->ptr == s && sl->len == (uint32_t)len &&
      memcmp(sl->key, s, len) == 0)
    return sl->hash;
  h = sj_string_hash_fast_len(s, len);
  sl->ptr = s;
  sl->len = (uint32_t)len;
  sl->hash = h;
  memcpy(sl->key, s, len);
  return h;
}

/* Opt 53B: Inline GNU libstdc++ std::_Rb_tree_insert_and_rebalance.
   Layout: +0x00 uint32_t color (0=red, 1=black), +0x08 parent, +0x10 left,
           +0x18 right. Header: +0x00 color=0, +0x08 root, +0x10 leftmost,
           +0x18 rightmost. */
typedef struct SjRbNodeBase {
  uint32_t color;
  uint32_t pad;
  struct SjRbNodeBase *parent;
  struct SjRbNodeBase *left;
  struct SjRbNodeBase *right;
} SjRbNodeBase;

static inline void sj_rb_rotate_left(SjRbNodeBase *x, SjRbNodeBase **root_ptr)
{
  SjRbNodeBase *y = x->right;
  x->right = y->left;
  if (y->left != NULL)
    y->left->parent = x;
  y->parent = x->parent;
  if (x == *root_ptr)
    *root_ptr = y;
  else if (x == x->parent->left)
    x->parent->left = y;
  else
    x->parent->right = y;
  y->left = x;
  x->parent = y;
}

static inline void sj_rb_rotate_right(SjRbNodeBase *x, SjRbNodeBase **root_ptr)
{
  SjRbNodeBase *y = x->left;
  x->left = y->right;
  if (y->right != NULL)
    y->right->parent = x;
  y->parent = x->parent;
  if (x == *root_ptr)
    *root_ptr = y;
  else if (x == x->parent->right)
    x->parent->right = y;
  else
    x->parent->left = y;
  y->right = x;
  x->parent = y;
}

SJ_OPT_API void sj_rbtree_insert_and_rebalance(int insert_left, void *x_ptr,
                                               void *p_ptr, void *header_ptr)
{
  SjRbNodeBase *x = (SjRbNodeBase *)x_ptr;
  SjRbNodeBase *p = (SjRbNodeBase *)p_ptr;
  SjRbNodeBase *hdr = (SjRbNodeBase *)header_ptr;
  SjRbNodeBase **root_ptr = &hdr->parent;

  x->parent = p;
  x->left = NULL;
  x->right = NULL;
  x->color = 0u; /* _S_red */

  if (insert_left) {
    p->left = x; /* Also sets hdr->left = x when p == hdr */
    if (p == hdr) {
      hdr->parent = x;
      hdr->right = x;
    } else if (p == hdr->left) {
      hdr->left = x;
    }
  } else {
    p->right = x;
    if (p == hdr->right)
      hdr->right = x;
  }

  while (x != *root_ptr && x->parent->color == 0u) {
    SjRbNodeBase *xpp = x->parent->parent;
    if (x->parent == xpp->left) {
      SjRbNodeBase *y = xpp->right;
      if (y && y->color == 0u) {
        x->parent->color = 1u;
        y->color = 1u;
        xpp->color = 0u;
        x = xpp;
      } else {
        if (x == x->parent->right) {
          x = x->parent;
          sj_rb_rotate_left(x, root_ptr);
        }
        x->parent->color = 1u;
        xpp->color = 0u;
        sj_rb_rotate_right(xpp, root_ptr);
      }
    } else {
      SjRbNodeBase *y = xpp->left;
      if (y && y->color == 0u) {
        x->parent->color = 1u;
        y->color = 1u;
        xpp->color = 0u;
        x = xpp;
      } else {
        if (x == x->parent->left) {
          x = x->parent;
          sj_rb_rotate_right(x, root_ptr);
        }
        x->parent->color = 1u;
        xpp->color = 0u;
        sj_rb_rotate_left(xpp, root_ptr);
      }
    }
  }
  (*root_ptr)->color = 1u; /* _S_black */
}

/* Opt 25B: Single-pass libstdc++ std::_Rb_tree<uint32_t, cNetVar*> lookup.
   header layout: +0x08 _M_parent (root), node +0x10 _M_left, +0x18 _M_right,
   +0x20 uint32_t key, +0x28 void *val. */
SJ_OPT_API void *sj_rbtree_find_insert_pos(void *header, uint32_t key,
                                          int *out_insert_left,
                                          int *out_duplicate)
{
  uint8_t *hdr = (uint8_t *)header;
  uint8_t *parent = hdr;
  uint8_t *cur = *(uint8_t **)(hdr + 0x08);
  int ins_left = 1;

  while (cur != NULL) {
    uint32_t k = *(const uint32_t *)(cur + 0x20);
    if (key == k) {
      if (out_duplicate) *out_duplicate = 1;
      if (out_insert_left) *out_insert_left = 0;
      return cur;
    }
    parent = cur;
    if (key < k) {
      cur = *(uint8_t **)(cur + 0x10);
      ins_left = 1;
    } else {
      cur = *(uint8_t **)(cur + 0x18);
      ins_left = 0;
    }
  }

  if (out_duplicate) *out_duplicate = 0;
  if (out_insert_left) *out_insert_left = (parent == hdr) ? 1 : ins_left;
  return parent;
}

/* Opt 39A: Lock-free main-thread slab pool for cEntity::mNetVars RB-tree nodes (0x30B).
   Activated ONLY after 0x1accc0 (_M_erase, sole caller ~cEntity 0x1ad2d1) is hooked. */
static SjSlabPool g_slab_rbnode;
static int g_slab_rbnode_active = 0;

static void sj_rbtree_mnetvars_erase_hook(void *tree, void *node_ptr)
{
  typedef void (*op_del_fn)(void *p);
  uint8_t *node = (uint8_t *)node_ptr;
  (void)tree;
  while (node != NULL) {
    uint8_t *right = *(uint8_t **)(node + 0x18);
    uint8_t *left = *(uint8_t **)(node + 0x10);
    if (right != NULL)
      sj_rbtree_mnetvars_erase_hook(tree, right);
    if (!sj_slab_free(&g_slab_rbnode, node)) {
      ((op_del_fn)(g_opt_pie + DST_OFF_OP_DELETE))(node);
    }
    node = left;
  }
}

static void sj_ent_register_nv_fast(void *ent, uint32_t hash, void *nv)
{
  typedef void *(*op_new_fn)(size_t sz);
  typedef void (*rb_ins_rebal_fn)(uint8_t ins_left, void *x, void *p, void *hdr);
  uint8_t *e = (uint8_t *)ent;
  void *header = e + 0x180;
  int ins_left = 1, dup = 0;
  void *parent = sj_rbtree_find_insert_pos(header, hash, &ins_left, &dup);

  if (dup) {
    /* Preserve exact Klei duplicate warning log + overwrite path. */
    g_orig_ent_register_nv(ent, hash, nv);
  } else {
    uint8_t *node = g_slab_rbnode_active
        ? (uint8_t *)sj_slab_alloc(&g_slab_rbnode)
        : NULL;
    if (!node)
      node = (uint8_t *)((op_new_fn)(g_opt_pie + DST_OFF_OP_NEW))(0x30u);
    if (!node) {
      g_orig_ent_register_nv(ent, hash, nv);
    } else {
      *(uint32_t *)(node + 0x20) = hash;
      *(void **)(node + 0x28) = nv;
      if (g_opt_nv_direct_v2) {
        sj_rbtree_insert_and_rebalance(ins_left ? 1 : 0, node, parent, header);
      } else {
        ((rb_ins_rebal_fn)(g_opt_pie + DST_OFF_RBTREE_INS_REBAL))(
            (uint8_t)(ins_left ? 1 : 0), node, parent, header);
      }
      *(uint64_t *)(e + 0x1a0) += 1u;
    }
  }
  {
    SjEntNetCache *c = sj_ent_cache_get(ent, 0);
    if (c) sj_ent_cache_on_register_nv(c);
  }
}

#if defined(STARVEJIT_OPT_UNIT_TEST) || defined(STARVEJIT_HAS_ENTITY_SKIP_PROBES)
SJ_OPT_API int sj_push_event_skip_decide(int stock_ok, int has_any_field,
                                         int has_listener_key)
{
  return (stock_ok && has_any_field == 0 && has_listener_key == 0) ? 1 : 0;
}

SJ_OPT_API int sj_push_all_events_skip_decide(int stock_ok, int has_any_field,
                                              int listeners_empty)
{
  return (stock_ok && has_any_field == 0 && listeners_empty == 1) ? 1 : 0;
}

/* Opt 37: SG/Brain-aware per-event skip decision kernel. */
SJ_OPT_API int sj_push_event_skip_decide_ex(int stock_ok,
                                            int has_method_override,
                                            int has_listener,
                                            int sg_listens,
                                            int brain_listens)
{
  return (stock_ok && has_method_override == 0 && has_listener == 0 &&
          sg_listens == 0 && brain_listens == 0) ? 1 : 0;
}

/* Opt 43: Klei Class(Base, ...) shallow-copy metatable verification decision.
   Returns 1 IFF the instance method resolves with zero metamethods to the exact
   verified stock function AND its events table is a plain table without a metatable. */
SJ_OPT_API int sj_ev_verify_class_method_decide(int raw_is_nil,
                                                int raw_matches_stock,
                                                int mt_is_table,
                                                int mt_index_is_self,
                                                int mt_method_matches_stock,
                                                int events_is_plain_table)
{
  if (!events_is_plain_table)
    return 0;
  if (raw_matches_stock)
    return 1;
  if (!raw_is_nil)
    return 0;
  return (mt_is_table && mt_index_is_self && mt_method_matches_stock) ? 1 : 0;
}
#endif

static int g_opt_netvar_evfast_sg = 1;

#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_ENTITY_SKIP_PROBES)
enum {
  SJ_EVK_SG = 0,
  SJ_EVK_BRAIN,
  SJ_EVK_PUSH_EVENT,
  SJ_EVK_PUSH_EVENT_INT,
  SJ_EVK_IS_LISTENING,
  SJ_EVK_CURRENTSTATE,
  SJ_EVK_EVENTS,
  SJ_EVK_EVENT_LISTENERS,
  SJ_EVK_INDEX,
  SJ_EVK_COUNT
};

static lua_State  *g_ev_stock_L = NULL;
static const void *g_ev_stock_push_ent_fn = NULL;
static const void *g_ev_stock_push_ev_fn = NULL;
static const void *g_ev_stock_push_ev_int_fn = NULL;
static const void *g_ev_stock_sg_mt = NULL;
static const void *g_ev_stock_sg_islist_fn = NULL;
static const void *g_ev_stock_brain_mt = NULL;
static const void *g_ev_stock_brain_push_fn = NULL;
static int         g_ev_key_refs[SJ_EVK_COUNT];
static int         g_ev_keys_ready = 0;

/* Opt 47C: 16-entry cached (cstr -> luaL_ref) table for hot event names
   (e.g. "actioncomponentsdirty") eliminating repeated lua_pushstring interning. */
#define SJ_EV_NAME_CACHE_SLOTS 16u
typedef struct SjEvNameRefSlot {
  uint32_t hash;
  int      ref;
  char     name[64];
} SjEvNameRefSlot;

static SjEvNameRefSlot g_ev_name_refs[SJ_EV_NAME_CACHE_SLOTS];
static lua_State      *g_ev_name_refs_L = NULL;

static void sj_ev_name_refs_reset(lua_State *L)
{
  size_t i;
  g_ev_name_refs_L = L;
  for (i = 0; i < SJ_EV_NAME_CACHE_SLOTS; i++) {
    g_ev_name_refs[i].hash = 0;
    g_ev_name_refs[i].ref = LUA_NOREF;
    g_ev_name_refs[i].name[0] = '\0';
  }
}

static void sj_ev_push_event_name(lua_State *L, const char *ev_name)
{
  size_t len = strlen(ev_name);
  uint32_t h;
  SjEvNameRefSlot *sl;

  if (len >= sizeof(sl->name)) {
    lua_pushlstring(L, ev_name, len);
    return;
  }
  if (L != g_ev_name_refs_L)
    sj_ev_name_refs_reset(L);
  h = sj_string_hash_fast_len(ev_name, len);
  sl = &g_ev_name_refs[h & (SJ_EV_NAME_CACHE_SLOTS - 1u)];
  if (sl->ref != LUA_NOREF && sl->hash == h &&
      memcmp(sl->name, ev_name, len + 1u) == 0) {
    lua_rawgeti(L, LUA_REGISTRYINDEX, sl->ref);
    return;
  }
  if (sl->ref != LUA_NOREF)
    luaL_unref(L, LUA_REGISTRYINDEX, sl->ref);
  lua_pushlstring(L, ev_name, len);
  lua_pushvalue(L, -1);
  sl->ref = luaL_ref(L, LUA_REGISTRYINDEX);
  sl->hash = h;
  memcpy(sl->name, ev_name, len + 1u);
}

#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_ENTITY_SKIP_PROBES)
static const GCstr *g_ev_key_gstrs[SJ_EVK_COUNT];
#endif

static void sj_ev_keys_ensure(lua_State *L)
{
  static const char *const k_names[SJ_EVK_COUNT] = {
    "sg", "brain", "PushEvent", "PushEvent_Internal", "IsListeningForEvent",
    "currentstate", "events", "event_listeners", "__index"
  };
  int i;
  if (g_ev_keys_ready)
    return;
  for (i = 0; i < SJ_EVK_COUNT; i++) {
    lua_pushstring(L, k_names[i]);
    g_ev_key_gstrs[i] = tvisstr(L->top - 1) ? strV(L->top - 1) : NULL;
    g_ev_key_refs[i] = luaL_ref(L, LUA_REGISTRYINDEX);
  }
  g_ev_keys_ready = 1;
}

static inline void sj_ev_push_key(lua_State *L, int key_id)
{
  lua_rawgeti(L, LUA_REGISTRYINDEX, g_ev_key_refs[key_id]);
}

static int sj_verify_fn_source(lua_State *L, int fn_idx, const char *substr,
                               const void **cached_ptr)
{
  const void *fn_ptr;
  if (!lua_isfunction(L, fn_idx))
    return 0;
  fn_ptr = lua_topointer(L, fn_idx);
  if (!*cached_ptr) {
#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_DST_CORE_FAST)
    if (starvejit_is_dst_core_fast_fn(L, fn_idx)) {
      *cached_ptr = fn_ptr;
      return 1;
    }
#endif
    lua_Debug ar;
    memset(&ar, 0, sizeof(ar));
    lua_pushvalue(L, fn_idx);
    if (!lua_getinfo(L, ">S", &ar) || !ar.source ||
        strstr(ar.source, substr) == NULL)
      return 0;
    *cached_ptr = fn_ptr;
    return 1;
  }
  if (fn_ptr == *cached_ptr)
    return 1;
#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_DST_CORE_FAST)
  if (starvejit_is_dst_core_fast_fn(L, fn_idx)) {
    *cached_ptr = fn_ptr;
    return 1;
  }
#endif
  return 0;
}

static int sj_verify_stock_push_event(lua_State *L, const uint8_t *sim,
                                      int *out_sg_brain_ok)
{
  int top = lua_gettop(L);
  int push_ref = *(const int *)(sim + 0x200);
  int ok = 0;
  int sg_brain_ok = 0;

  if (out_sg_brain_ok) *out_sg_brain_ok = 0;

  if (L != g_ev_stock_L) {
    int i;
    g_ev_stock_L = L;
    g_ev_stock_push_ent_fn = NULL;
    g_ev_stock_push_ev_fn = NULL;
    g_ev_stock_push_ev_int_fn = NULL;
    g_ev_stock_sg_mt = NULL;
    g_ev_stock_sg_islist_fn = NULL;
    g_ev_stock_brain_mt = NULL;
    g_ev_stock_brain_push_fn = NULL;
    g_ev_keys_ready = 0;
    for (i = 0; i < SJ_EVK_COUNT; i++)
      g_ev_key_refs[i] = LUA_NOREF;
    sj_ev_name_refs_reset(L);
  }

  lua_rawgeti(L, LUA_REGISTRYINDEX, push_ref);
  if (!sj_verify_fn_source(L, -1, "mainfunctions.lua", &g_ev_stock_push_ent_fn))
    goto done;

  lua_getfield(L, LUA_GLOBALSINDEX, "EntityScript");
  if (!lua_istable(L, -1))
    goto done;

  lua_getfield(L, -1, "PushEvent");
  if (!sj_verify_fn_source(L, -1, "entityscript.lua", &g_ev_stock_push_ev_fn))
    goto done;

  lua_getfield(L, -2, "PushEvent_Internal");
  if (!sj_verify_fn_source(L, -1, "entityscript.lua", &g_ev_stock_push_ev_int_fn))
    goto done;

  ok = 1;

  /* Opt 37 + Opt 43: Also verify StateGraphInstance:IsListeningForEvent &
     Brain:PushEvent are stock so entities with .sg / .brain (including all
     Class(Brain, ...) shallow-copy subclasses) safely skip unhandled events. */
  if (g_opt_netvar_evfast_sg) {
    int sg_ok = 0, br_ok = 0;
    sj_ev_keys_ensure(L);

    lua_getfield(L, LUA_GLOBALSINDEX, "StateGraphInstance");
    if (lua_istable(L, -1)) {
      const void *sg_mt = lua_topointer(L, -1);
      sj_ev_push_key(L, SJ_EVK_IS_LISTENING);
      lua_rawget(L, -2);
      if (sj_verify_fn_source(L, -1, "stategraph.lua", &g_ev_stock_sg_islist_fn)) {
        g_ev_stock_sg_mt = sg_mt;
        sg_ok = 1;
      }
      lua_pop(L, 1);
    }
    lua_pop(L, 1);

    lua_getfield(L, LUA_GLOBALSINDEX, "Brain");
    if (lua_istable(L, -1)) {
      const void *br_mt = lua_topointer(L, -1);
      sj_ev_push_key(L, SJ_EVK_PUSH_EVENT);
      lua_rawget(L, -2);
      if (sj_verify_fn_source(L, -1, "brain.lua", &g_ev_stock_brain_push_fn)) {
        g_ev_stock_brain_mt = br_mt;
        br_ok = 1;
      }
      lua_pop(L, 1);
    }
    lua_pop(L, 1);

    if (sg_ok && br_ok)
      sg_brain_ok = 1;
  }

done:
  lua_settop(L, top);
  if (out_sg_brain_ok) *out_sg_brain_ok = sg_brain_ok;
  return ok;
}

/* Opt 37 + Opt 43: Pure rawget/getmetatable check (zero metamethod calls, zero
   allocations, cached luaL_ref keys) that filters dirty events on entities with
   .sg and/or .brain (including Class(Brain, ...) shallow-copy subclasses).
   Marks skip_mask[i] = 1 ONLY when guaranteed zero observable effect on
   event_listeners, sg:IsListeningForEvent, AND brain:PushEvent. */
static void sj_ev_filter_with_sg_brain_inst(lua_State *L, int inst_idx,
                                            int sg_brain_ok,
                                            const char ev_names[][96],
                                            size_t ev_count,
                                            uint8_t *skip_mask)
{
  int top = lua_gettop(L);
  int el_idx = 0;      /* inst.event_listeners table, or 0 if nil/absent */
  int cs_ev_idx = 0;   /* sg.currentstate.events table, or 0 if no sg */
  int sg_ev_idx = 0;   /* sg.sg.events table, or 0 if no sg */
  int br_ev_idx = 0;   /* brain.events table, or 0 if no brain */
  size_t i;

  if (!g_ev_keys_ready)
    sj_ev_keys_ensure(L);

  /* 1. Validate inst.sg (if truthy). Handles StateGraphInstance AND Class(SGI). */
  sj_ev_push_key(L, SJ_EVK_SG);
  lua_rawget(L, inst_idx);
  if (lua_toboolean(L, -1)) {
    int sg_idx = lua_gettop(L);
    int raw_nil, raw_stock, mt_tbl = 0, mt_self = 0, mt_stock = 0;
    if (!sg_brain_ok || !lua_istable(L, sg_idx))
      goto bail;

    /* Ensure no per-instance override of PushEvent. */
    sj_ev_push_key(L, SJ_EVK_PUSH_EVENT);
    lua_rawget(L, sg_idx);
    if (!lua_isnil(L, -1)) goto bail;
    lua_pop(L, 1);

    /* Check raw sg.IsListeningForEvent == nil or == stock. */
    sj_ev_push_key(L, SJ_EVK_IS_LISTENING);
    lua_rawget(L, sg_idx);
    raw_nil = lua_isnil(L, -1);
    raw_stock = (!raw_nil && lua_topointer(L, -1) == g_ev_stock_sg_islist_fn);
    lua_pop(L, 1);

    if (!raw_stock) {
      if (!raw_nil || !lua_getmetatable(L, sg_idx))
        goto bail;
      mt_tbl = lua_istable(L, -1);
      if (mt_tbl) {
        if (lua_topointer(L, -1) == g_ev_stock_sg_mt) {
          mt_self = 1;
          mt_stock = 1;
        } else {
          int mt_idx = lua_gettop(L);
          sj_ev_push_key(L, SJ_EVK_INDEX);
          lua_rawget(L, mt_idx);
          mt_self = lua_rawequal(L, -1, mt_idx);
          lua_pop(L, 1);
          if (mt_self) {
            sj_ev_push_key(L, SJ_EVK_IS_LISTENING);
            lua_rawget(L, mt_idx);
            mt_stock = (lua_topointer(L, -1) == g_ev_stock_sg_islist_fn);
            lua_pop(L, 1);
          }
        }
      }
      lua_pop(L, 1); /* pop mt */
    }
    if (!sj_ev_verify_class_method_decide(raw_nil, raw_stock, mt_tbl, mt_self,
                                          mt_stock, 1))
      goto bail;

    /* Extract sg.currentstate.events (must be a plain table with no metatable). */
    sj_ev_push_key(L, SJ_EVK_CURRENTSTATE);
    lua_rawget(L, sg_idx);
    if (!lua_istable(L, -1)) goto bail;
    sj_ev_push_key(L, SJ_EVK_EVENTS);
    lua_rawget(L, -2);
    if (!lua_istable(L, -1)) goto bail;
    if (lua_getmetatable(L, -1)) goto bail;
    cs_ev_idx = lua_gettop(L);

    /* Extract sg.sg.events (must be a plain table with no metatable). */
    sj_ev_push_key(L, SJ_EVK_SG);
    lua_rawget(L, sg_idx);
    if (!lua_istable(L, -1)) goto bail;
    sj_ev_push_key(L, SJ_EVK_EVENTS);
    lua_rawget(L, -2);
    if (!lua_istable(L, -1)) goto bail;
    if (lua_getmetatable(L, -1)) goto bail;
    sg_ev_idx = lua_gettop(L);
  } else {
    lua_pop(L, 1);
  }

  /* 2. Validate inst.brain (if truthy).
     Opt 43 fix: Klei's Class(Brain, ctor) shallow-copies Brain's methods into
     SubBrain and sets SubBrain.__index = SubBrain (with getmetatable(SubBrain)
     pointing to the constructor wrapper, NOT Brain). Checking mt.__index == mt
     AND rawget(mt, "PushEvent") == g_ev_stock_brain_push_fn verifies Brain AND
     100% of unmodified Class(Brain, ...) subclasses in O(1)! */
  sj_ev_push_key(L, SJ_EVK_BRAIN);
  lua_rawget(L, inst_idx);
  if (lua_toboolean(L, -1)) {
    int br_idx = lua_gettop(L);
    int raw_nil, raw_stock, mt_tbl = 0, mt_self = 0, mt_stock = 0, ev_plain = 0;
    if (!sg_brain_ok || !lua_istable(L, br_idx))
      goto bail;

    sj_ev_push_key(L, SJ_EVK_PUSH_EVENT);
    lua_rawget(L, br_idx);
    raw_nil = lua_isnil(L, -1);
    raw_stock = (!raw_nil && lua_topointer(L, -1) == g_ev_stock_brain_push_fn);
    lua_pop(L, 1);

    if (!raw_stock) {
      if (!raw_nil || !lua_getmetatable(L, br_idx))
        goto bail;
      mt_tbl = lua_istable(L, -1);
      if (mt_tbl) {
        int mt_idx = lua_gettop(L);
        sj_ev_push_key(L, SJ_EVK_INDEX);
        lua_rawget(L, mt_idx);
        mt_self = lua_rawequal(L, -1, mt_idx);
        lua_pop(L, 1);
        if (mt_self) {
          sj_ev_push_key(L, SJ_EVK_PUSH_EVENT);
          lua_rawget(L, mt_idx);
          mt_stock = (lua_topointer(L, -1) == g_ev_stock_brain_push_fn);
          lua_pop(L, 1);
        }
      }
      lua_pop(L, 1); /* pop mt */
    }

    sj_ev_push_key(L, SJ_EVK_EVENTS);
    lua_rawget(L, br_idx);
    if (lua_istable(L, -1)) {
      if (!lua_getmetatable(L, -1)) {
        ev_plain = 1;
        br_ev_idx = lua_gettop(L);
      } else {
        lua_pop(L, 1);
      }
    }
    if (!sj_ev_verify_class_method_decide(raw_nil, raw_stock, mt_tbl, mt_self,
                                          mt_stock, ev_plain))
      goto bail;
  } else {
    lua_pop(L, 1);
  }

  /* 3. Extract inst.event_listeners (may be nil or plain table). */
  sj_ev_push_key(L, SJ_EVK_EVENT_LISTENERS);
  lua_rawget(L, inst_idx);
  if (lua_istable(L, -1)) {
    if (lua_getmetatable(L, -1)) goto bail;
    el_idx = lua_gettop(L);
  } else if (lua_isnil(L, -1) || !lua_toboolean(L, -1)) {
    lua_pop(L, 1);
    el_idx = 0;
  } else {
    goto bail;
  }

  /* 4. Per-event exact listener check across event_listeners, sg, and brain. */
  for (i = 0; i < ev_count; i++) {
    int has_l = 0, sg_l = 0, br_l = 0;
    sj_ev_push_event_name(L, ev_names[i]);
    if (el_idx) {
      lua_pushvalue(L, -1);
      lua_rawget(L, el_idx);
      has_l = lua_toboolean(L, -1) ? 1 : 0;
      lua_pop(L, 1);
    }
    if (!has_l && cs_ev_idx) {
      lua_pushvalue(L, -1);
      lua_rawget(L, cs_ev_idx);
      if (!lua_isnil(L, -1)) sg_l = 1;
      lua_pop(L, 1);
    }
    if (!has_l && !sg_l && sg_ev_idx) {
      lua_pushvalue(L, -1);
      lua_rawget(L, sg_ev_idx);
      if (!lua_isnil(L, -1)) sg_l = 1;
      lua_pop(L, 1);
    }
    if (!has_l && !sg_l && br_ev_idx) {
      lua_pushvalue(L, -1);
      lua_rawget(L, br_ev_idx);
      if (lua_toboolean(L, -1)) br_l = 1;
      lua_pop(L, 1);
    }
    lua_pop(L, 1); /* pop event name string */

    if (sj_push_event_skip_decide_ex(1, 0, has_l, sg_l, br_l))
      skip_mask[i] = 1;
  }

bail:
  lua_settop(L, top);
}

static void sj_ev_filter_with_sg_brain(lua_State *L, int ents_idx, uint32_t guid,
                                       int sg_brain_ok,
                                       const char ev_names[][96],
                                       size_t ev_count,
                                       uint8_t *skip_mask)
{
  int top = lua_gettop(L);
  lua_rawgeti(L, ents_idx, (int)guid);
  if (lua_istable(L, -1)) {
    sj_ev_filter_with_sg_brain_inst(L, lua_gettop(L), sg_brain_ok,
                                    ev_names, ev_count, skip_mask);
  }
  lua_settop(L, top);
}
#endif

static void sj_ent_register_nv_hook(void *ent, uint32_t hash, void *nv)
{
  if (g_opt_netvar_fast_reg) {
    sj_ent_register_nv_fast(ent, hash, nv);
    return;
  }
  g_orig_ent_register_nv(ent, hash, nv);
  SjEntNetCache *c = sj_ent_cache_get(ent, 0);
  if (c) sj_ent_cache_on_register_nv(c);
}

#ifndef STARVEJIT_OPT_UNIT_TEST
#define SJ_EMWU_EV_CACHE_SIZE 64u
#define SJ_EMWU_EV_HT_SIZE    128u
#define SJ_EMWU_EV_HT_MASK    (SJ_EMWU_EV_HT_SIZE - 1u)

typedef struct SjEmwuEvCache {
  const char *cstr[SJ_EMWU_EV_CACHE_SIZE];
  uint32_t    len[SJ_EMWU_EV_CACHE_SIZE];
  const void *gstr[SJ_EMWU_EV_CACHE_SIZE];
  uint8_t     ht[SJ_EMWU_EV_HT_SIZE];
  uint32_t    cnt;
} SjEmwuEvCache;
#endif

static inline uint32_t sj_emwu_ev_hash(const char *s, uint32_t len)
{
  uint32_t h = len * 2654435761u;
  if (len > 0) {
    h ^= (uint32_t)(uint8_t)s[0] * 16777619u;
    h ^= (uint32_t)(uint8_t)s[len - 1u] * 2166136261u;
    h ^= (uint32_t)(uint8_t)s[len >> 1] * 40503u;
  }
  return (h ^ (h >> 16)) & SJ_EMWU_EV_HT_MASK;
}

SJ_OPT_API const void *sj_emwu_ev_cache_lookup(const SjEmwuEvCache *cache,
                                               const char *s, uint32_t len)
{
  uint32_t slot, probes;
  if (!cache || !s || cache->cnt == 0)
    return NULL;
  slot = sj_emwu_ev_hash(s, len);
  for (probes = 0; probes < SJ_EMWU_EV_HT_SIZE; probes++) {
    uint8_t v = cache->ht[slot];
    if (v == 0)
      return NULL;
    {
      uint32_t idx = (uint32_t)v - 1u;
      if (cache->len[idx] == len &&
          (cache->cstr[idx] == s || memcmp(cache->cstr[idx], s, len) == 0))
        return cache->gstr[idx];
    }
    slot = (slot + 1u) & SJ_EMWU_EV_HT_MASK;
  }
  return NULL;
}

SJ_OPT_API int sj_emwu_ev_cache_insert(SjEmwuEvCache *cache,
                                       const char *s, uint32_t len,
                                       const void *gstr)
{
  uint32_t idx, slot, probes;
  if (!cache || !s || !gstr || cache->cnt >= SJ_EMWU_EV_CACHE_SIZE)
    return 0;
  slot = sj_emwu_ev_hash(s, len);
  for (probes = 0; probes < SJ_EMWU_EV_HT_SIZE; probes++) {
    uint8_t v = cache->ht[slot];
    if (v == 0) {
      idx = cache->cnt++;
      cache->cstr[idx] = s;
      cache->len[idx] = len;
      cache->gstr[idx] = gstr;
      cache->ht[slot] = (uint8_t)(idx + 1u);
      return 1;
    }
    {
      uint32_t cur = (uint32_t)v - 1u;
      if (cache->len[cur] == len &&
          (cache->cstr[cur] == s || memcmp(cache->cstr[cur], s, len) == 0)) {
        cache->gstr[cur] = gstr;
        return 1;
      }
    }
    slot = (slot + 1u) & SJ_EMWU_EV_HT_MASK;
  }
  return 0;
}

SJ_OPT_API uint64_t sj_fastmod_u32_compute_inv(uint32_t d)
{
  if (d == 0)
    return 0;
  return (UINT64_MAX / (uint64_t)d) + 1ULL;
}

SJ_OPT_API uint32_t sj_fastmod_u32(uint32_t n, uint64_t inv, uint32_t d)
{
  if (d <= 1u)
    return 0u;
  {
    uint64_t lowbits = inv * (uint64_t)n;
    return (uint32_t)(((__uint128_t)lowbits * (uint64_t)d) >> 64);
  }
}

#define SJ_EV_BRAIN_MT_CACHE_SIZE 32u
#define SJ_EV_BRAIN_MT_CACHE_MASK (SJ_EV_BRAIN_MT_CACHE_SIZE - 1u)
#define SJ_EV_SG_NOLIST_CACHE_SIZE 32u
#define SJ_EV_SG_NOLIST_CACHE_MASK (SJ_EV_SG_NOLIST_CACHE_SIZE - 1u)

typedef struct SjEvBatchCtx {
  const void *sim;
#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_ENTITY_SKIP_PROBES)
  lua_State *L;
  const GCtab *ents_tab;
  uint32_t ents_hmod;
  uint64_t ents_inv;
  int ev_stack_ok;
#else
  void *L;
#endif
  int saved_top;
  int ents_idx;
  int stock_ok;
  int sg_brain_ok;
  int active;
  uint32_t release_gen;
#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_R12_TABLE_HELPERS)
  const void *brain_mt_cache[SJ_EV_BRAIN_MT_CACHE_SIZE];
  uint8_t     brain_mt_state[SJ_EV_BRAIN_MT_CACHE_SIZE];
  const void *sg_nl_tab[SJ_EV_SG_NOLIST_CACHE_SIZE];
  const void *sg_nl_sev[SJ_EV_SG_NOLIST_CACHE_SIZE];
#endif
  SjEmwuEvCache ev_cache;
} SjEvBatchCtx;

static void sj_ev_batch_release(SjEvBatchCtx *b)
{
#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_ENTITY_SKIP_PROBES)
  if (b && b->active && b->L) {
    lua_settop(b->L, b->saved_top);
  }
#endif
  if (b) {
    if (b->active)
      b->release_gen++;
    b->sim = NULL;
    b->L = NULL;
#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_ENTITY_SKIP_PROBES)
    b->ents_tab = NULL;
    b->ents_hmod = 0;
    b->ents_inv = 0;
    b->ev_stack_ok = 0;
#endif
    b->saved_top = 0;
    b->ents_idx = 0;
    b->stock_ok = 0;
    b->sg_brain_ok = 0;
    b->active = 0;
#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_R12_TABLE_HELPERS)
    memset(b->brain_mt_cache, 0, sizeof(b->brain_mt_cache));
    memset(b->brain_mt_state, 0, sizeof(b->brain_mt_state));
    memset(b->sg_nl_tab, 0, sizeof(b->sg_nl_tab));
    memset(b->sg_nl_sev, 0, sizeof(b->sg_nl_sev));
#endif
    memset(b->ev_cache.ht, 0, sizeof(b->ev_cache.ht));
    b->ev_cache.cnt = 0;
  }
}

#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_ENTITY_SKIP_PROBES)
static int sj_ev_batch_ensure(SjEvBatchCtx *b, const void *sim)
{
  const uint8_t *sb;
  lua_State *L;
  int sg_br_ok = 0;
  if (!b || !sim || !g_opt_event_wake_skip)
    return 0;
  if (b->active) {
    if (b->sim == sim)
      return b->stock_ok;
    sj_ev_batch_release(b);
  }
  sb = (const uint8_t *)sim;
  L = *(lua_State *const *)(sb + 0xd8);
  if (!L)
    return 0;
  if (!sj_verify_stock_push_event(L, sb, &sg_br_ok)) {
    b->sim = sim;
    b->L = NULL;
    b->ents_tab = NULL;
    b->ev_stack_ok = 0;
    b->stock_ok = 0;
    b->sg_brain_ok = 0;
    b->active = 1;
    return 0;
  }
  if (!g_ev_keys_ready)
    sj_ev_keys_ensure(L);
  b->saved_top = lua_gettop(L);
  lua_getfield(L, LUA_GLOBALSINDEX, "Ents");
  if (!lua_istable(L, -1)) {
    lua_settop(L, b->saved_top);
    b->sim = sim;
    b->L = NULL;
    b->ents_tab = NULL;
    b->ev_stack_ok = 0;
    b->stock_ok = 0;
    b->sg_brain_ok = 0;
    b->active = 1;
    return 0;
  }
  b->sim = sim;
  b->L = L;
  b->ents_idx = lua_gettop(L);
  b->ents_tab = (const GCtab *)lua_topointer(L, -1);
  b->ents_hmod = b->ents_tab ? (b->ents_tab->hmask | 1u) : 1u;
  b->ents_inv = sj_fastmod_u32_compute_inv(b->ents_hmod);
  b->ev_stack_ok = lua_checkstack(L, (int)SJ_EMWU_EV_CACHE_SIZE + 8) ? 1 : 0;
  memset(b->ev_cache.ht, 0, sizeof(b->ev_cache.ht));
  b->ev_cache.cnt = 0;
  b->stock_ok = 1;
  b->sg_brain_ok = sg_br_ok;
  b->active = 1;
  return 1;
}

static inline cTValue *sj_lj_tab_getu32_fastmod(const GCtab *t, uint32_t k,
                                                uint64_t inv, uint32_t hmod)
{
  TValue kv;
  const Node *n;
  if (!t) return NULL;
  if (k < t->asize)
    return arrayslot(t, k);
  kv.n = (lua_Number)k;
  if (kv.n == 0.0) {
    n = noderef(t->node);
  } else {
    uint32_t slot = sj_fastmod_u32(kv.u32.lo + kv.u32.hi, inv, hmod);
    n = &noderef(t->node)[slot];
  }
  do {
    if (tvisnum(&n->key) && n->key.n == kv.n)
      return &n->val;
  } while ((n = nextnode(n)));
  return NULL;
}

static inline void sj_lj_tab_prefetch_u32_fastmod(const GCtab *t, uint32_t k,
                                                  uint64_t inv, uint32_t hmod)
{
  if (!t) return;
  if (k < t->asize) {
    __builtin_prefetch(arrayslot(t, k), 0, 1);
  } else {
    TValue kv;
    uint32_t slot;
    kv.n = (lua_Number)k;
    slot = (kv.n == 0.0) ? 0u : sj_fastmod_u32(kv.u32.lo + kv.u32.hi, inv, hmod);
    __builtin_prefetch(&noderef(t->node)[slot], 0, 1);
  }
}

static inline const GCstr *sj_emwu_resolve_ev_gstr(SjEvBatchCtx *b,
                                                   const char *ep, uint32_t elen)
{
  const GCstr *sev = (const GCstr *)sj_emwu_ev_cache_lookup(&b->ev_cache, ep, elen);
  if (sev)
    return sev;
  if (b->ev_stack_ok && b->ev_cache.cnt < SJ_EMWU_EV_CACHE_SIZE) {
    lua_State *L = b->L;
    lua_pushlstring(L, ep, (size_t)elen);
    sev = tvisstr(L->top - 1) ? strV(L->top - 1) : NULL;
    if (sev)
      (void)sj_emwu_ev_cache_insert(&b->ev_cache, ep, elen, sev);
    return sev;
  }
  return NULL;
}

/* Opt 59A + 59D-4: Zero-interning direct GCtab* dirty-event filter on an
   already-resolved inst GCtab* (with cached (cs,sev) / (sgdef,sev) no-listen
   table and bloom-filtered negative probes). */
static int sj_emwu_filter_inst_gctab_fast(SjEvBatchCtx *b, const GCtab *inst,
                                          int sg_brain_ok,
                                          const char *const *ev_ptrs,
                                          const uint32_t *ev_lens,
                                          size_t ev_count,
                                          uint8_t *skip_mask)
{
  const GCtab *el = NULL, *cs_ev = NULL, *sg_ev = NULL, *br_ev = NULL;
  const GCtab *cs_tab = NULL, *sgdef_tab = NULL;
  cTValue *tv;
  const GCstr *s_pe     = g_ev_key_gstrs[SJ_EVK_PUSH_EVENT];
  const GCstr *s_pe_int = g_ev_key_gstrs[SJ_EVK_PUSH_EVENT_INT];
  const GCstr *s_sg     = g_ev_key_gstrs[SJ_EVK_SG];
  const GCstr *s_ev     = g_ev_key_gstrs[SJ_EVK_EVENTS];
  const GCstr *s_br     = g_ev_key_gstrs[SJ_EVK_BRAIN];
  const GCstr *s_el     = g_ev_key_gstrs[SJ_EVK_EVENT_LISTENERS];
  const GCstr *s_idx    = g_ev_key_gstrs[SJ_EVK_INDEX];
  size_t i;

  if (!inst || !s_pe || !s_pe_int || !s_sg || !s_ev || !s_br || !s_el || !s_idx)
    return -1;

  tv = sj_lj_tab_getstr_fast(inst, s_pe);
  if (tv && !tvisnil(tv))
    return 0;

  tv = sj_lj_tab_getstr_fast(inst, s_pe_int);
  if (tv && !tvisnil(tv))
    return 0;

  /* 1. Validate inst.sg if truthy. */
  tv = sj_lj_tab_getstr_fast(inst, s_sg);
  if (tv && tvistruecond(tv)) {
    const GCtab *sg;
    const GCstr *s_islist = g_ev_key_gstrs[SJ_EVK_IS_LISTENING];
    const GCstr *s_cs     = g_ev_key_gstrs[SJ_EVK_CURRENTSTATE];
    cTValue *v;
    int raw_nil, raw_stock;
    if (!sg_brain_ok || !tvistab(tv) || !s_islist || !s_cs)
      return 0;
    sg = tabV(tv);
    v = sj_lj_tab_getstr_fast(sg, s_pe);
    if (v && !tvisnil(v))
      return 0;
    v = sj_lj_tab_getstr_fast(sg, s_islist);
    raw_nil = (!v || tvisnil(v));
    raw_stock = (!raw_nil && g_ev_stock_sg_islist_fn != NULL && tvisfunc(v) &&
                 (const void *)funcV(v) == g_ev_stock_sg_islist_fn);
    if (!raw_stock) {
      const GCtab *mt;
      if (!raw_nil)
        return 0;
      mt = tabref(sg->metatable);
      if (!mt)
        return 0;
      if (g_ev_stock_sg_mt == NULL || (const void *)mt != g_ev_stock_sg_mt) {
        cTValue *idx_tv = sj_lj_tab_getstr_fast(mt, s_idx);
        cTValue *fn_tv;
        if (!idx_tv || !tvistab(idx_tv) || tabV(idx_tv) != mt)
          return 0;
        fn_tv = sj_lj_tab_getstr_fast(mt, s_islist);
        if (!fn_tv || !tvisfunc(fn_tv) || g_ev_stock_sg_islist_fn == NULL ||
            (const void *)funcV(fn_tv) != g_ev_stock_sg_islist_fn)
          return 0;
      }
    }
    v = sj_lj_tab_getstr_fast(sg, s_cs);
    if (!v || !tvistab(v))
      return 0;
    cs_tab = tabV(v);

    v = sj_lj_tab_getstr_fast(sg, s_sg);
    if (!v || !tvistab(v))
      return 0;
    sgdef_tab = tabV(v);
  }

  /* 2. Validate inst.brain if truthy. */
  tv = sj_lj_tab_getstr_fast(inst, s_br);
  if (tv && tvistruecond(tv)) {
    const GCtab *br;
    cTValue *v;
    int raw_nil, raw_stock;
    if (!sg_brain_ok || !tvistab(tv))
      return 0;
    br = tabV(tv);
    v = sj_lj_tab_getstr_fast(br, s_pe);
    raw_nil = (!v || tvisnil(v));
    raw_stock = (!raw_nil && g_ev_stock_brain_push_fn != NULL && tvisfunc(v) &&
                 (const void *)funcV(v) == g_ev_stock_brain_push_fn);
    if (!raw_stock) {
      const GCtab *mt;
      uint8_t st = 0u;
      uint32_t slot = 0u;
      if (!raw_nil)
        return 0;
      mt = tabref(br->metatable);
      if (!mt)
        return 0;
      slot = (uint32_t)((((uintptr_t)mt >> 4) ^ ((uintptr_t)mt >> 12)) &
                        SJ_EV_BRAIN_MT_CACHE_MASK);
      if (b->brain_mt_cache[slot] == (const void *)mt &&
          b->brain_mt_state[slot] != 0u)
        st = b->brain_mt_state[slot];
      if (st == 0u) {
        cTValue *idx_tv = sj_lj_tab_getstr_fast(mt, s_idx);
        cTValue *fn_tv = NULL;
        int ok = 0;
        if (idx_tv && tvistab(idx_tv) && tabV(idx_tv) == mt) {
          fn_tv = sj_lj_tab_getstr_fast(mt, s_pe);
          if (fn_tv && tvisfunc(fn_tv) && g_ev_stock_brain_push_fn != NULL &&
              (const void *)funcV(fn_tv) == g_ev_stock_brain_push_fn)
            ok = 1;
        }
        st = ok ? 1u : 2u;
        b->brain_mt_cache[slot] = (const void *)mt;
        b->brain_mt_state[slot] = st;
      }
      if (st != 1u)
        return 0;
    }
    v = sj_lj_tab_getstr_fast(br, s_ev);
    if (!v || !tvistab(v) || tabref(tabV(v)->metatable) != NULL)
      return 0;
    br_ev = tabV(v);
  }

  /* 3. Extract inst.event_listeners (nil/false or plain table). */
  tv = sj_lj_tab_getstr_fast(inst, s_el);
  if (tv && tvistruecond(tv)) {
    if (!tvistab(tv) || tabref(tabV(tv)->metatable) != NULL)
      return 0;
    el = tabV(tv);
  }

  if (ev_count == 0) {
    if (cs_tab || sgdef_tab || br_ev)
      return 0;
    if (el != NULL && !sj_lj_tab_is_empty_fast(el))
      return 0;
    return 1;
  }

  /* 4. Per-event exact listener check with batch-cached (cs_tab, sev) & (sgdef_tab, sev)
     no-listen hits (all mobs sharing SGpig/SGspider/idle skip repeated probes!). */
  for (i = 0; i < ev_count; i++) {
    const char *ep = ev_ptrs[i];
    uint32_t elen;
    const GCstr *sev;
    cTValue *v;
    if (!ep) {
      skip_mask[i] = 0;
      continue;
    }
    elen = ev_lens ? ev_lens[i] : (uint32_t)strlen(ep);
    sev = sj_emwu_resolve_ev_gstr(b, ep, elen);
    if (!sev)
      return -1;
    if (el && (v = sj_lj_tab_getstr_fast(el, sev)) != NULL && tvistruecond(v))
      continue;
    if (cs_tab) {
      uint32_t h = (uint32_t)((((uintptr_t)cs_tab >> 4) ^ ((uintptr_t)sev >> 3)) &
                              SJ_EV_SG_NOLIST_CACHE_MASK);
      if (b->sg_nl_tab[h] != (const void *)cs_tab || b->sg_nl_sev[h] != (const void *)sev) {
        if (!cs_ev) {
          cTValue *evv = sj_lj_tab_getstr_fast(cs_tab, s_ev);
          if (!evv || !tvistab(evv) || tabref(tabV(evv)->metatable) != NULL)
            return 0;
          cs_ev = tabV(evv);
        }
        v = sj_lj_tab_getstr_fast(cs_ev, sev);
        if (v && !tvisnil(v))
          continue;
        b->sg_nl_tab[h] = (const void *)cs_tab;
        b->sg_nl_sev[h] = (const void *)sev;
      }
    }
    if (sgdef_tab) {
      uint32_t h = (uint32_t)((((uintptr_t)sgdef_tab >> 4) ^ ((uintptr_t)sev >> 3)) &
                              SJ_EV_SG_NOLIST_CACHE_MASK);
      if (b->sg_nl_tab[h] != (const void *)sgdef_tab || b->sg_nl_sev[h] != (const void *)sev) {
        if (!sg_ev) {
          cTValue *evv = sj_lj_tab_getstr_fast(sgdef_tab, s_ev);
          if (!evv || !tvistab(evv) || tabref(tabV(evv)->metatable) != NULL)
            return 0;
          sg_ev = tabV(evv);
        }
        v = sj_lj_tab_getstr_fast(sg_ev, sev);
        if (v && !tvisnil(v))
          continue;
        b->sg_nl_tab[h] = (const void *)sgdef_tab;
        b->sg_nl_sev[h] = (const void *)sev;
      }
    }
    if (br_ev && (v = sj_lj_tab_getstr_fast(br_ev, sev)) != NULL && tvistruecond(v))
      continue;
    skip_mask[i] = 1;
  }
  return 1;
}

/* Opt 59E: Direct filter using pre-extracted (sg, br, el) from Pass 1.5 so inst
   is never re-probed and sg/br/el + their node arrays are already hot in L1/L2! */
static int sj_emwu_filter_preextracted_fast(SjEvBatchCtx *b,
                                            const GCtab *sg,
                                            const GCtab *br,
                                            const GCtab *el,
                                            int sg_brain_ok,
                                            const char *const *ev_ptrs,
                                            const uint32_t *ev_lens,
                                            size_t ev_count,
                                            uint8_t *skip_mask)
{
  const GCtab *cs_ev = NULL, *sg_ev = NULL, *br_ev = NULL;
  const GCtab *cs_tab = NULL, *sgdef_tab = NULL;
  const GCstr *s_pe  = g_ev_key_gstrs[SJ_EVK_PUSH_EVENT];
  const GCstr *s_ev  = g_ev_key_gstrs[SJ_EVK_EVENTS];
  const GCstr *s_idx = g_ev_key_gstrs[SJ_EVK_INDEX];
  size_t i;

  if (!s_pe || !s_ev || !s_idx)
    return -1;

  if (sg) {
    const GCstr *s_islist = g_ev_key_gstrs[SJ_EVK_IS_LISTENING];
    const GCstr *s_cs     = g_ev_key_gstrs[SJ_EVK_CURRENTSTATE];
    const GCstr *s_sg     = g_ev_key_gstrs[SJ_EVK_SG];
    cTValue *v;
    int raw_nil, raw_stock;
    if (!sg_brain_ok || !s_islist || !s_cs || !s_sg)
      return 0;
    v = sj_lj_tab_getstr_fast(sg, s_pe);
    if (v && !tvisnil(v))
      return 0;
    v = sj_lj_tab_getstr_fast(sg, s_islist);
    raw_nil = (!v || tvisnil(v));
    raw_stock = (!raw_nil && g_ev_stock_sg_islist_fn != NULL && tvisfunc(v) &&
                 (const void *)funcV(v) == g_ev_stock_sg_islist_fn);
    if (!raw_stock) {
      const GCtab *mt;
      if (!raw_nil)
        return 0;
      mt = tabref(sg->metatable);
      if (!mt)
        return 0;
      if (g_ev_stock_sg_mt == NULL || (const void *)mt != g_ev_stock_sg_mt) {
        cTValue *idx_tv = sj_lj_tab_getstr_fast(mt, s_idx);
        cTValue *fn_tv;
        if (!idx_tv || !tvistab(idx_tv) || tabV(idx_tv) != mt)
          return 0;
        fn_tv = sj_lj_tab_getstr_fast(mt, s_islist);
        if (!fn_tv || !tvisfunc(fn_tv) || g_ev_stock_sg_islist_fn == NULL ||
            (const void *)funcV(fn_tv) != g_ev_stock_sg_islist_fn)
          return 0;
      }
    }
    v = sj_lj_tab_getstr_fast(sg, s_cs);
    if (!v || !tvistab(v))
      return 0;
    cs_tab = tabV(v);
    v = sj_lj_tab_getstr_fast(sg, s_sg);
    if (!v || !tvistab(v))
      return 0;
    sgdef_tab = tabV(v);
  }

  if (br) {
    cTValue *v;
    int raw_nil, raw_stock;
    if (!sg_brain_ok)
      return 0;
    v = sj_lj_tab_getstr_fast(br, s_pe);
    raw_nil = (!v || tvisnil(v));
    raw_stock = (!raw_nil && g_ev_stock_brain_push_fn != NULL && tvisfunc(v) &&
                 (const void *)funcV(v) == g_ev_stock_brain_push_fn);
    if (!raw_stock) {
      const GCtab *mt;
      uint8_t st = 0u;
      uint32_t slot = 0u;
      if (!raw_nil)
        return 0;
      mt = tabref(br->metatable);
      if (!mt)
        return 0;
      slot = (uint32_t)((((uintptr_t)mt >> 4) ^ ((uintptr_t)mt >> 12)) &
                        SJ_EV_BRAIN_MT_CACHE_MASK);
      if (b->brain_mt_cache[slot] == (const void *)mt &&
          b->brain_mt_state[slot] != 0u)
        st = b->brain_mt_state[slot];
      if (st == 0u) {
        cTValue *idx_tv = sj_lj_tab_getstr_fast(mt, s_idx);
        cTValue *fn_tv = NULL;
        int ok = 0;
        if (idx_tv && tvistab(idx_tv) && tabV(idx_tv) == mt) {
          fn_tv = sj_lj_tab_getstr_fast(mt, s_pe);
          if (fn_tv && tvisfunc(fn_tv) && g_ev_stock_brain_push_fn != NULL &&
              (const void *)funcV(fn_tv) == g_ev_stock_brain_push_fn)
            ok = 1;
        }
        st = ok ? 1u : 2u;
        b->brain_mt_cache[slot] = (const void *)mt;
        b->brain_mt_state[slot] = st;
      }
      if (st != 1u)
        return 0;
    }
    v = sj_lj_tab_getstr_fast(br, s_ev);
    if (!v || !tvistab(v) || tabref(tabV(v)->metatable) != NULL)
      return 0;
    br_ev = tabV(v);
  }

  for (i = 0; i < ev_count; i++) {
    const char *ep = ev_ptrs[i];
    uint32_t elen;
    const GCstr *sev;
    cTValue *v;
    if (!ep) {
      skip_mask[i] = 0;
      continue;
    }
    elen = ev_lens ? ev_lens[i] : (uint32_t)strlen(ep);
    sev = sj_emwu_resolve_ev_gstr(b, ep, elen);
    if (!sev)
      return -1;
    if (el && (v = sj_lj_tab_getstr_fast(el, sev)) != NULL && tvistruecond(v))
      continue;
    if (cs_tab) {
      uint32_t h = (uint32_t)((((uintptr_t)cs_tab >> 4) ^ ((uintptr_t)sev >> 3)) &
                              SJ_EV_SG_NOLIST_CACHE_MASK);
      if (b->sg_nl_tab[h] != (const void *)cs_tab || b->sg_nl_sev[h] != (const void *)sev) {
        if (!cs_ev) {
          cTValue *evv = sj_lj_tab_getstr_fast(cs_tab, s_ev);
          if (!evv || !tvistab(evv) || tabref(tabV(evv)->metatable) != NULL)
            return 0;
          cs_ev = tabV(evv);
        }
        v = sj_lj_tab_getstr_fast(cs_ev, sev);
        if (v && !tvisnil(v))
          continue;
        b->sg_nl_tab[h] = (const void *)cs_tab;
        b->sg_nl_sev[h] = (const void *)sev;
      }
    }
    if (sgdef_tab) {
      uint32_t h = (uint32_t)((((uintptr_t)sgdef_tab >> 4) ^ ((uintptr_t)sev >> 3)) &
                              SJ_EV_SG_NOLIST_CACHE_MASK);
      if (b->sg_nl_tab[h] != (const void *)sgdef_tab || b->sg_nl_sev[h] != (const void *)sev) {
        if (!sg_ev) {
          cTValue *evv = sj_lj_tab_getstr_fast(sgdef_tab, s_ev);
          if (!evv || !tvistab(evv) || tabref(tabV(evv)->metatable) != NULL)
            return 0;
          sg_ev = tabV(evv);
        }
        v = sj_lj_tab_getstr_fast(sg_ev, sev);
        if (v && !tvisnil(v))
          continue;
        b->sg_nl_tab[h] = (const void *)sgdef_tab;
        b->sg_nl_sev[h] = (const void *)sev;
      }
    }
    if (br_ev && (v = sj_lj_tab_getstr_fast(br_ev, sev)) != NULL && tvistruecond(v))
      continue;
    skip_mask[i] = 1;
  }
  return 1;
}

static int sj_emwu_filter_gctab_fast(SjEvBatchCtx *b, uint32_t guid,
                                     int sg_brain_ok,
                                     const char *const *ev_ptrs,
                                     const uint32_t *ev_lens,
                                     size_t ev_count,
                                     uint8_t *skip_mask)
{
  const GCtab *ents_tab = b->ents_tab;
  cTValue *inst_tv;
  if (!ents_tab)
    return -1;
  inst_tv = sj_lj_tab_getu32_fastmod(ents_tab, guid, b->ents_inv, b->ents_hmod);
  if (!inst_tv || !tvistab(inst_tv))
    return -1;
  return sj_emwu_filter_inst_gctab_fast(b, tabV(inst_tv), sg_brain_ok,
                                        ev_ptrs, ev_lens, ev_count, skip_mask);
}
#endif

static void sj_ent_clear_all_event_bits_direct(uint8_t *e, SjEntNetCache *c,
                                               uint64_t node_count)
{
  if (c && !c->ev_dirty_overflow && c->ev_dirty_cnt > 0 && c->ev_dirty_list) {
    uint8_t i;
    for (i = 0; i < c->ev_dirty_cnt; i++) {
      uint8_t *nv = c->ev_dirty_list[i];
      if (nv) nv[0x08] &= (uint8_t)~0x01u;
    }
    sj_ent_cache_clear_ev_dirty(c);
    if (!c->layout_dirty) {
      uint32_t nw = c->mask_words;
      if (nw > SJ_NV_MASK_WORDS) nw = SJ_NV_MASK_WORDS;
      memset(c->event_mask, 0, nw * sizeof(uint64_t));
    }
    return;
  }
  if (c && !c->ev_dirty_overflow && !c->layout_dirty && !c->has_unknown_dirty &&
      c->count == (uint16_t)node_count && c->vars) {
    uint32_t w, nw = c->mask_words;
    if (nw > SJ_NV_MASK_WORDS) nw = SJ_NV_MASK_WORDS;
    for (w = 0; w < nw; w++) {
      uint64_t bits = c->event_mask[w];
      if (!bits) continue;
      c->event_mask[w] = 0;
      while (bits != 0) {
        uint32_t b = (uint32_t)__builtin_ctzll(bits);
        bits &= bits - 1;
        c->vars[(w << 6) + b][0x08] &= (uint8_t)~0x01u;
      }
    }
    sj_ent_cache_clear_ev_dirty(c);
    return;
  }
  /* Walk RB-tree directly without allocating or rebuilding SjEntNetCache. */
  {
    const SjRbNode *header = (const SjRbNode *)(e + 0x180);
    const SjRbNode *node = *(const SjRbNode *const *)(e + 0x190);
    uint64_t visited = 0;
    while (node && node != header && visited < node_count) {
      uint8_t *nv = node->val;
      if (nv && (nv[0x08] & 0x01u))
        nv[0x08] &= (uint8_t)~0x01u;
      node = sj_rb_next(node);
      visited++;
    }
    if (c) {
      sj_ent_cache_clear_ev_dirty(c);
      memset(c->event_mask, 0, sizeof(c->event_mask));
    }
  }
}

#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_R12_TABLE_HELPERS)
/* Opt 52: Zero-copy event-name pointer collection (avoids 96B strcpy during
   collect + sort; only copied to stack if an event actually fires!). */
static int sj_ev_collect_nv_ptr(uint8_t *nv, const char *ev_ptrs[32],
                                uint32_t ev_lens[32], size_t *io_ev_count)
{
  uint64_t slen;
  const char *sptr;
  size_t k, cnt = *io_ev_count;
  if (!nv || !(nv[0x08] & 0x01u))
    return 1;
  slen = *(const uint64_t *)(nv + 0x18);
  if (slen == 0)
    return 1;
  if (slen >= 96u)
    return 0; /* overflow -> safe fallback */
  sptr = *(const char *const *)(nv + 0x10);
  for (k = 0; k < cnt; k++) {
    if (ev_lens[k] == (uint32_t)slen &&
        (ev_ptrs[k] == sptr || memcmp(ev_ptrs[k], sptr, (size_t)slen) == 0))
      return 1;
  }
  if (cnt >= 32u)
    return 0; /* overflow -> safe fallback */
  ev_ptrs[cnt] = sptr;
  ev_lens[cnt] = (uint32_t)slen;
  *io_ev_count = cnt + 1u;
  return 1;
}
#endif

static int sj_ev_collect_nv_name(uint8_t *nv, char ev_names[32][96],
                                 size_t *io_ev_count)
{
  uint64_t slen;
  const char *sptr;
  size_t k, cnt = *io_ev_count;
  if (!nv || !(nv[0x08] & 0x01u))
    return 1;
  slen = *(const uint64_t *)(nv + 0x18);
  if (slen == 0)
    return 1;
  if (slen >= 96u)
    return 0; /* overflow */
  sptr = *(const char *const *)(nv + 0x10);
  for (k = 0; k < cnt; k++) {
    if (strcmp(ev_names[k], sptr) == 0)
      return 1;
  }
  if (cnt >= 32u)
    return 0; /* overflow */
  memcpy(ev_names[cnt], sptr, (size_t)slen + 1u);
  *io_ev_count = cnt + 1u;
  return 1;
}

/* Opt 56: Only run the ev_count==0 early Lua probe before collecting dirty
   event pointers when we would otherwise walk a large RB-tree (>16 nodes).
   When use_incremental or use_mask is active, collecting 1-4 dirty pointers
   takes ~15ns whereas the early probe does ~22 Lua hash lookups and returns 0
   on ~100% of creatures/buildings (cutting filter calls in half on F#35!). */
SJ_OPT_API int sj_emwu_should_early_probe(int use_incremental, int use_mask,
                                          uint64_t node_count,
                                          int net_wall_fast)
{
  if (!net_wall_fast)
    return 1;
  if (use_incremental || use_mask)
    return 0;
  return (node_count > 16u) ? 1 : 0;
}

#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_R12_TABLE_HELPERS) && defined(STARVEJIT_HAS_ENTITY_SKIP_PROBES)
__attribute__((noinline))
static void sj_ent_fire_dirty_events_cold(void *sim, uint32_t guid,
                                          SjEvBatchCtx *batch,
                                          const char *const *ev_ptrs,
                                          const uint32_t *ev_lens,
                                          const uint8_t *skip_mask,
                                          size_t zc_count)
{
  sim_push_ev_fn push_ev = (sim_push_ev_fn)(g_opt_pie + DST_OFF_SIM_PUSH_EVENT);
  char ev_names[32][96];
  size_t i, fi = 0;

  /* Copy surviving event strings to stack BEFORE invoking Lua PushEvent
     so entity destruction inside listener 0 cannot dangle ev_ptrs[1..]. */
  for (i = 0; i < zc_count; i++) {
    if (!skip_mask[i]) {
      memcpy(ev_names[fi], ev_ptrs[i], (size_t)ev_lens[i] + 1u);
      fi++;
    }
  }
  sj_ev_batch_release(batch);
  if (__builtin_expect(g_opt_profile_cpp, 0)) {
    uint64_t t0 = sj_prof_now_ns();
    g_prof_emwu.n_to_fire_ents++;
    g_prof_emwu.n_push_ev += (uint32_t)fi;
    for (i = 0; i < fi; i++)
      push_ev(sim, ev_names[i], guid);
    g_prof_emwu.ns_fire += sj_prof_now_ns() - t0;
    return;
  }
  for (i = 0; i < fi; i++)
    push_ev(sim, ev_names[i], guid);
}
#endif

static void sj_ent_push_dirty_events_impl(void *ent, SjEntNetCache *c_hint,
                                          SjEvBatchCtx *batch)
{
  uint8_t *e = (uint8_t *)ent;
  SjEntNetCache *c = c_hint ? c_hint : sj_ent_cache_get(e, 0);
  uint64_t node_count;
  void *sim;
  uint32_t guid;
#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_ENTITY_SKIP_PROBES)
  int has_any_override = -1;
  int inst_idx = 0;
  int saved_inst_top = -1;
#endif
  int use_incremental = 0;
  int use_mask = 0;
  char ev_names[32][96];
  size_t ev_count = 0;
  int overflow = 0;

  if (c) c->in_wall_queue = 0;

  node_count = *(const uint64_t *)(e + 0x1a0);
  if (node_count == 0)
    return;

  if (g_opt_netvar_evfast) {
    /* Fast O(1) zero-work skip when no NetVar on this entity was ever dirtied. */
    if (!c && ((e[0x1a9] | e[0x1a8]) & 0x02u) == 0)
      return;

    if (c && !c->ev_dirty_overflow) {
      if (!c->layout_dirty && !c->has_unknown_dirty &&
          c->count == (uint16_t)node_count && c->vars) {
        uint32_t w, nw = c->mask_words;
        uint64_t any_ev = 0;
        if (nw > SJ_NV_MASK_WORDS) nw = SJ_NV_MASK_WORDS;
        for (w = 0; w < nw; w++)
          any_ev |= c->event_mask[w];
        if (any_ev == 0 && c->ev_dirty_cnt == 0)
          return;
        use_mask = 1;
      } else if (c->ev_dirty_cnt == 0) {
        /* layout_dirty or has_unknown_dirty, but ZERO dirty-event netvars! */
        return;
      } else if (c->ev_dirty_list != NULL) {
        use_incremental = 1;
      }
    }
  } else {
    /* Legacy Opt 10 path (when STARVEJIT_DST_OPT_NETVAR_EVFAST=0). */
    if (!c && node_count <= SJ_NV_MAX_VARS)
      c = sj_ent_cache_get(e, 1);
    if (!c || node_count > SJ_NV_MAX_VARS) {
      sj_ev_batch_release(batch);
      g_orig_ent_push_dirty_ev(ent);
      return;
    }
    if (c->layout_dirty || c->has_unknown_dirty ||
        c->count != (uint16_t)node_count) {
      if (!sj_ent_cache_rebuild(e, c)) {
        sj_ev_batch_release(batch);
        g_orig_ent_push_dirty_ev(ent);
        return;
      }
    }
    use_mask = 1;
  }

  sim = *(void **)(e + 0xc8);
  guid = *(const uint32_t *)(e + 0x08);

#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_R12_TABLE_HELPERS) && defined(STARVEJIT_HAS_ENTITY_SKIP_PROBES)
  /* Opt 52 + Opt 56: Single-probe zero-stack GCtab* dirty-event filter +
     fast 1-event inline path + zero-copy collection + cold fire helper. */
  if (g_opt_emwu_fast) {
    const char *ev_ptrs[32];
    uint32_t ev_lens[32];
    size_t zc_count = 0;
    int zc_overflow = 0;

    if (g_opt_netvar_evfast && g_opt_event_wake_skip && sim &&
        sj_emwu_should_early_probe(use_incremental, use_mask, node_count,
                                   g_opt_net_wall_fast) &&
        sj_ev_batch_ensure(batch, sim)) {
      uint64_t pt0 = __builtin_expect(g_opt_profile_cpp, 0) ? sj_prof_now_ns() : 0;
      int early_rc = starvejit_filter_dirty_events(
          batch->L, batch->ents_idx, guid,
          g_opt_netvar_evfast_sg ? batch->sg_brain_ok : 0,
          g_ev_stock_sg_mt, g_ev_stock_sg_islist_fn, g_ev_stock_brain_push_fn,
          batch->brain_mt_cache, batch->brain_mt_state,
          SJ_EV_BRAIN_MT_CACHE_MASK, NULL, NULL, 0, NULL);
      if (__builtin_expect(pt0 != 0, 0))
        g_prof_emwu.ns_filter += sj_prof_now_ns() - pt0;
      if (early_rc == 1) {
        if (__builtin_expect(g_opt_profile_cpp, 0))
          g_prof_emwu.n_early_skip++;
        sj_ent_clear_all_event_bits_direct(e, c, node_count);
        return;
      }
    }

    {
      uint64_t col_t0 = __builtin_expect(g_opt_profile_cpp, 0) ? sj_prof_now_ns() : 0;
    if (use_incremental) {
      if (g_opt_net_wall_fast && c->ev_dirty_cnt == 1u) {
        if (__builtin_expect(g_opt_profile_cpp, 0)) g_prof_emwu.n_inc1++;
        /* Ultra-fast 1-event path (>90% of spawned entities: actioncomponentsdirty). */
        uint8_t *nv = c->ev_dirty_list[0];
        if (nv && (nv[0x08] & 0x01u)) {
          uint64_t slen = *(const uint64_t *)(nv + 0x18);
          if (slen > 0) {
            if (slen >= 96u) {
              sj_ent_cache_clear_ev_dirty(c);
              memset(c->event_mask, 0, sizeof(c->event_mask));
              sj_ev_batch_release(batch);
              g_orig_ent_push_dirty_ev(ent);
              return;
            }
            ev_ptrs[0] = *(const char *const *)(nv + 0x10);
            ev_lens[0] = (uint32_t)slen;
            zc_count = 1u;
          }
          nv[0x08] &= (uint8_t)~0x01u;
        }
        sj_ent_cache_clear_ev_dirty(c);
      } else {
        if (__builtin_expect(g_opt_profile_cpp, 0)) g_prof_emwu.n_incN++;
        uint8_t i;
        for (i = 0; i < c->ev_dirty_cnt; i++) {
          if (!sj_ev_collect_nv_ptr(c->ev_dirty_list[i], ev_ptrs, ev_lens, &zc_count)) {
            zc_overflow = 1;
            break;
          }
        }
        if (zc_overflow) {
          sj_ent_cache_clear_ev_dirty(c);
          memset(c->event_mask, 0, sizeof(c->event_mask));
          sj_ev_batch_release(batch);
          g_orig_ent_push_dirty_ev(ent);
          return;
        }
        {
          uint8_t *snap[SJ_NV_EV_DIRTY_MAX];
          uint8_t cnt = c->ev_dirty_cnt;
          memcpy(snap, c->ev_dirty_list, (size_t)cnt * sizeof(uint8_t *));
          sj_ent_cache_clear_ev_dirty(c);
          for (i = 0; i < cnt; i++) {
            if (snap[i]) snap[i][0x08] &= (uint8_t)~0x01u;
          }
        }
      }
    } else if (use_mask) {
      if (__builtin_expect(g_opt_profile_cpp, 0)) g_prof_emwu.n_mask++;
      uint32_t w, nw = c->mask_words;
      if (nw > SJ_NV_MASK_WORDS) nw = SJ_NV_MASK_WORDS;
      for (w = 0; w < nw && !zc_overflow; w++) {
        uint64_t bits = c->event_mask[w];
        while (bits != 0) {
          uint32_t b = (uint32_t)__builtin_ctzll(bits);
          bits &= bits - 1;
          if (!sj_ev_collect_nv_ptr(c->vars[(w << 6) + b], ev_ptrs, ev_lens, &zc_count)) {
            zc_overflow = 1;
            break;
          }
        }
      }
      if (!zc_overflow && c->ev_dirty_cnt > 0 && c->ev_dirty_list) {
        uint8_t i;
        for (i = 0; i < c->ev_dirty_cnt; i++) {
          if (!sj_ev_collect_nv_ptr(c->ev_dirty_list[i], ev_ptrs, ev_lens, &zc_count)) {
            zc_overflow = 1;
            break;
          }
        }
      }
      if (zc_overflow) {
        memset(c->event_mask, 0, nw * sizeof(uint64_t));
        sj_ent_cache_clear_ev_dirty(c);
        sj_ev_batch_release(batch);
        g_orig_ent_push_dirty_ev(ent);
        return;
      }
      for (w = 0; w < nw; w++) {
        uint64_t bits = c->event_mask[w];
        if (!bits) continue;
        c->event_mask[w] = 0;
        while (bits != 0) {
          uint32_t b = (uint32_t)__builtin_ctzll(bits);
          bits &= bits - 1;
          c->vars[(w << 6) + b][0x08] &= (uint8_t)~0x01u;
        }
      }
      if (c->ev_dirty_cnt > 0 && c->ev_dirty_list) {
        uint8_t i;
        for (i = 0; i < c->ev_dirty_cnt; i++) {
          if (c->ev_dirty_list[i])
            c->ev_dirty_list[i][0x08] &= (uint8_t)~0x01u;
        }
      }
      sj_ent_cache_clear_ev_dirty(c);
    } else {
      if (__builtin_expect(g_opt_profile_cpp, 0)) g_prof_emwu.n_rbtree++;
      const SjRbNode *header = (const SjRbNode *)(e + 0x180);
      const SjRbNode *node = *(const SjRbNode *const *)(e + 0x190);
      uint64_t visited = 0;
      while (node && node != header && visited < node_count) {
        if (!sj_ev_collect_nv_ptr(node->val, ev_ptrs, ev_lens, &zc_count)) {
          zc_overflow = 1;
          break;
        }
        node = sj_rb_next(node);
        visited++;
      }
      if (zc_overflow) {
        if (c) {
          sj_ent_cache_clear_ev_dirty(c);
          memset(c->event_mask, 0, sizeof(c->event_mask));
        }
        sj_ev_batch_release(batch);
        g_orig_ent_push_dirty_ev(ent);
        return;
      }
      sj_ent_clear_all_event_bits_direct(e, c, node_count);
    }
    if (__builtin_expect(col_t0 != 0, 0))
      g_prof_emwu.ns_collect += sj_prof_now_ns() - col_t0;
    }

    if (zc_count == 0 || !sim)
      return;

    if (__builtin_expect(g_opt_profile_cpp, 0)) {
      if (g_prof_emwu.sample_ev[0] == '\0') {
        size_t sl = ev_lens[0] < 47u ? ev_lens[0] : 47u;
        memcpy(g_prof_emwu.sample_ev, ev_ptrs[0], sl);
        g_prof_emwu.sample_ev[sl] = '\0';
        g_prof_emwu.sample_ev_cnt = 1u;
      } else if (strcmp(g_prof_emwu.sample_ev, ev_ptrs[0]) == 0) {
        g_prof_emwu.sample_ev_cnt++;
      }
    }

    /* Pointer insertion-sort preserving exact std::set<std::string> order. */
    if (zc_count > 1) {
      size_t i, j;
      for (i = 1; i < zc_count; i++) {
        const char *tp = ev_ptrs[i];
        uint32_t tl = ev_lens[i];
        j = i;
        while (j > 0 && strcmp(ev_ptrs[j - 1], tp) > 0) {
          ev_ptrs[j] = ev_ptrs[j - 1];
          ev_lens[j] = ev_lens[j - 1];
          j--;
        }
        ev_ptrs[j] = tp;
        ev_lens[j] = tl;
      }
    }

    {
      uint8_t skip_mask[32];
      size_t i, to_fire = 0;
      memset(skip_mask, 0, zc_count);
      if (g_opt_event_wake_skip && sj_ev_batch_ensure(batch, sim)) {
        uint64_t ft0 = __builtin_expect(g_opt_profile_cpp, 0) ? sj_prof_now_ns() : 0;
        int frc = -1;
        if (g_opt_emwu_v2) {
          frc = sj_emwu_filter_gctab_fast(
              batch, guid, g_opt_netvar_evfast_sg ? batch->sg_brain_ok : 0,
              ev_ptrs, ev_lens, zc_count, skip_mask);
          if (__builtin_expect(ft0 != 0, 0)) {
            if (frc >= 0) g_prof_emwu.n_gctab_hit++;
            else g_prof_emwu.n_gctab_fb++;
          }
        }
        if (frc < 0) {
          frc = starvejit_filter_dirty_events(
              batch->L, batch->ents_idx, guid,
              g_opt_netvar_evfast_sg ? batch->sg_brain_ok : 0,
              g_ev_stock_sg_mt, g_ev_stock_sg_islist_fn, g_ev_stock_brain_push_fn,
              batch->brain_mt_cache, batch->brain_mt_state,
              SJ_EV_BRAIN_MT_CACHE_MASK, ev_ptrs, ev_lens, zc_count, skip_mask);
        }
        if (__builtin_expect(ft0 != 0, 0)) {
          g_prof_emwu.ns_filter += sj_prof_now_ns() - ft0;
          g_prof_emwu.n_filter_calls++;
          if (frc == 1) g_prof_emwu.n_filter_rc1++;
          else if (frc == 0) g_prof_emwu.n_filter_rc0++;
          else g_prof_emwu.n_filter_rcm1++;
        }
      }
      for (i = 0; i < zc_count; i++) {
        if (!skip_mask[i]) to_fire++;
      }
      if (to_fire > 0) {
        sj_ent_fire_dirty_events_cold(sim, guid, batch, ev_ptrs, ev_lens,
                                      skip_mask, zc_count);
      }
    }
    return;
  }
#endif

#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_ENTITY_SKIP_PROBES)
  /* Opt 31B + Opt 37 + Opt 47C: Single Ents[guid] lookup reused across the early
     no-listener skip AND per-event SG/Brain filter (eliminating 3 redundant
     Ents[guid] lookups and repeated string interning). */
  if (g_opt_netvar_evfast && g_opt_event_wake_skip && sim &&
      sj_ev_batch_ensure(batch, sim)) {
    if (g_opt_netvar_evfast_sg) {
      lua_State *L = batch->L;
      int base_top = lua_gettop(L);
      if (!g_ev_keys_ready)
        sj_ev_keys_ensure(L);
      lua_rawgeti(L, batch->ents_idx, (int)guid);
      if (lua_istable(L, -1)) {
        int has_pe, has_pe_int, has_sg, has_br;
        inst_idx = lua_gettop(L);
        saved_inst_top = base_top;

        sj_ev_push_key(L, SJ_EVK_PUSH_EVENT);
        lua_rawget(L, inst_idx);
        has_pe = !lua_isnil(L, -1);
        lua_pop(L, 1);

        has_pe_int = 0;
        if (!has_pe) {
          sj_ev_push_key(L, SJ_EVK_PUSH_EVENT_INT);
          lua_rawget(L, inst_idx);
          has_pe_int = !lua_isnil(L, -1);
          lua_pop(L, 1);
        }
        has_any_override = (has_pe || has_pe_int) ? 1 : 0;

        if (has_any_override == 0) {
          sj_ev_push_key(L, SJ_EVK_SG);
          lua_rawget(L, inst_idx);
          has_sg = lua_toboolean(L, -1) ? 1 : 0;
          lua_pop(L, 1);

          has_br = 0;
          if (!has_sg) {
            sj_ev_push_key(L, SJ_EVK_BRAIN);
            lua_rawget(L, inst_idx);
            has_br = lua_toboolean(L, -1) ? 1 : 0;
            lua_pop(L, 1);
          }

          if (!has_sg && !has_br) {
            int listeners_empty = 0;
            sj_ev_push_key(L, SJ_EVK_EVENT_LISTENERS);
            lua_rawget(L, inst_idx);
            if (lua_isnil(L, -1) || !lua_toboolean(L, -1)) {
              listeners_empty = 1;
            } else if (lua_istable(L, -1)) {
              if (!lua_getmetatable(L, -1)) {
                lua_pushnil(L);
                if (lua_next(L, -2) == 0) {
                  listeners_empty = 1;
                } else {
                  lua_pop(L, 2);
                }
              } else {
                lua_pop(L, 1);
              }
            }
            lua_pop(L, 1);
            if (sj_push_all_events_skip_decide(1, 0, listeners_empty)) {
              lua_settop(L, saved_inst_top);
              sj_ent_clear_all_event_bits_direct(e, c, node_count);
              return;
            }
          }
        }
      } else {
        lua_settop(L, base_top);
      }
    } else {
      static const char *const k_pe_fields[4] = {
        "sg", "brain", "PushEvent", "PushEvent_Internal"
      };
      has_any_override = starvejit_table_has_any_nonzero_field(
          batch->L, batch->ents_idx, guid, k_pe_fields, 4);
      if (has_any_override == 0) {
        int listeners_empty = starvejit_table_subtable_empty(
            batch->L, batch->ents_idx, guid, "event_listeners");
        if (sj_push_all_events_skip_decide(1, has_any_override, listeners_empty)) {
          sj_ent_clear_all_event_bits_direct(e, c, node_count);
          return;
        }
      }
    }
  }
#endif

  /* Collect unique non-empty event names into stack buffer (up to 32) BEFORE
     clearing flags so any overflow cleanly falls back to g_orig_ent_push_dirty_ev. */
  if (use_incremental) {
    uint8_t i;
    for (i = 0; i < c->ev_dirty_cnt; i++) {
      if (!sj_ev_collect_nv_name(c->ev_dirty_list[i], ev_names, &ev_count)) {
        overflow = 1;
        break;
      }
    }
    if (overflow) {
      sj_ent_cache_clear_ev_dirty(c);
      memset(c->event_mask, 0, sizeof(c->event_mask));
      sj_ev_batch_release(batch);
      g_orig_ent_push_dirty_ev(ent);
      return;
    }
    /* Snapshot and clear BEFORE invoking Lua PushEvent so re-entrant writes
       inside listeners queue cleanly for next tick. */
    {
      uint8_t *snap[SJ_NV_EV_DIRTY_MAX];
      uint8_t cnt = c->ev_dirty_cnt;
      memcpy(snap, c->ev_dirty_list, (size_t)cnt * sizeof(uint8_t *));
      sj_ent_cache_clear_ev_dirty(c);
      for (i = 0; i < cnt; i++) {
        if (snap[i]) snap[i][0x08] &= (uint8_t)~0x01u;
      }
    }
  } else if (use_mask) {
    uint32_t w, nw = c->mask_words;
    if (nw > SJ_NV_MASK_WORDS) nw = SJ_NV_MASK_WORDS;
    for (w = 0; w < nw && !overflow; w++) {
      uint64_t bits = c->event_mask[w];
      while (bits != 0) {
        uint32_t b = (uint32_t)__builtin_ctzll(bits);
        bits &= bits - 1;
        if (!sj_ev_collect_nv_name(c->vars[(w << 6) + b], ev_names, &ev_count)) {
          overflow = 1;
          break;
        }
      }
    }
    if (!overflow && c->ev_dirty_cnt > 0 && c->ev_dirty_list) {
      uint8_t i;
      for (i = 0; i < c->ev_dirty_cnt; i++) {
        if (!sj_ev_collect_nv_name(c->ev_dirty_list[i], ev_names, &ev_count)) {
          overflow = 1;
          break;
        }
      }
    }
    if (overflow) {
      memset(c->event_mask, 0, nw * sizeof(uint64_t));
      sj_ent_cache_clear_ev_dirty(c);
      sj_ev_batch_release(batch);
      g_orig_ent_push_dirty_ev(ent);
      return;
    }
    for (w = 0; w < nw; w++) {
      uint64_t bits = c->event_mask[w];
      if (!bits) continue;
      c->event_mask[w] = 0;
      while (bits != 0) {
        uint32_t b = (uint32_t)__builtin_ctzll(bits);
        bits &= bits - 1;
        c->vars[(w << 6) + b][0x08] &= (uint8_t)~0x01u;
      }
    }
    if (c->ev_dirty_cnt > 0 && c->ev_dirty_list) {
      uint8_t i;
      for (i = 0; i < c->ev_dirty_cnt; i++) {
        if (c->ev_dirty_list[i])
          c->ev_dirty_list[i][0x08] &= (uint8_t)~0x01u;
      }
    }
    sj_ent_cache_clear_ev_dirty(c);
  } else {
    /* Overflow or uncached entity: single RB-tree walk WITHOUT rebuilding
       SjEntNetCache (no malloc, no stamping). */
    const SjRbNode *header = (const SjRbNode *)(e + 0x180);
    const SjRbNode *node = *(const SjRbNode *const *)(e + 0x190);
    uint64_t visited = 0;
    while (node && node != header && visited < node_count) {
      if (!sj_ev_collect_nv_name(node->val, ev_names, &ev_count)) {
        overflow = 1;
        break;
      }
      node = sj_rb_next(node);
      visited++;
    }
    if (overflow) {
      if (c) {
        sj_ent_cache_clear_ev_dirty(c);
        memset(c->event_mask, 0, sizeof(c->event_mask));
      }
      sj_ev_batch_release(batch);
      g_orig_ent_push_dirty_ev(ent);
      return;
    }
    sj_ent_clear_all_event_bits_direct(e, c, node_count);
  }

  if (ev_count == 0) {
#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_ENTITY_SKIP_PROBES)
    if (saved_inst_top >= 0)
      lua_settop(batch->L, saved_inst_top);
#endif
    return;
  }

  /* Insertion-sort to preserve exact std::set<std::string> lexicographical order. */
  if (ev_count > 1) {
    size_t i, j;
    for (i = 1; i < ev_count; i++) {
      char tmp[96];
      memcpy(tmp, ev_names[i], sizeof(tmp));
      j = i;
      while (j > 0 && strcmp(ev_names[j - 1], tmp) > 0) {
        memcpy(ev_names[j], ev_names[j - 1], sizeof(tmp));
        j--;
      }
      memcpy(ev_names[j], tmp, sizeof(tmp));
    }
  }

  if (sim) {
    sim_push_ev_fn push_ev = (sim_push_ev_fn)(g_opt_pie + DST_OFF_SIM_PUSH_EVENT);
    uint8_t skip_mask[32];
    size_t i, to_fire = 0;
    memset(skip_mask, 0, sizeof(skip_mask));
#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_ENTITY_SKIP_PROBES)
    if (g_opt_event_wake_skip && sj_ev_batch_ensure(batch, sim)) {
      if (g_opt_netvar_evfast_sg) {
        if (inst_idx > 0) {
          if (has_any_override == 0) {
            sj_ev_filter_with_sg_brain_inst(batch->L, inst_idx,
                                            batch->sg_brain_ok, ev_names,
                                            ev_count, skip_mask);
          }
        } else {
          if (has_any_override < 0) {
            static const char *const k_pe_methods[2] = {
              "PushEvent", "PushEvent_Internal"
            };
            has_any_override = starvejit_table_has_any_nonzero_field(
                batch->L, batch->ents_idx, guid, k_pe_methods, 2);
          }
          if (has_any_override == 0) {
            sj_ev_filter_with_sg_brain(batch->L, batch->ents_idx, guid,
                                       batch->sg_brain_ok, ev_names, ev_count,
                                       skip_mask);
          }
        }
      } else {
        if (has_any_override < 0) {
          static const char *const k_pe_fields[4] = {
            "sg", "brain", "PushEvent", "PushEvent_Internal"
          };
          has_any_override = starvejit_table_has_any_nonzero_field(
              batch->L, batch->ents_idx, guid, k_pe_fields, 4);
        }
        if (has_any_override == 0) {
          for (i = 0; i < ev_count; i++) {
            int has_l = starvejit_table_nested_has_key(
                batch->L, batch->ents_idx, guid, "event_listeners", ev_names[i]);
            if (sj_push_event_skip_decide(1, has_any_override, has_l))
              skip_mask[i] = 1;
          }
        }
      }
    }
#endif
    for (i = 0; i < ev_count; i++) {
      if (!skip_mask[i]) to_fire++;
    }
    if (to_fire > 0) {
      /* Release cached Lua stack frame BEFORE calling into Lua PushEvent. */
      sj_ev_batch_release(batch);
      for (i = 0; i < ev_count; i++) {
        if (!skip_mask[i])
          push_ev(sim, ev_names[i], guid);
      }
    } else {
#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_ENTITY_SKIP_PROBES)
      if (saved_inst_top >= 0)
        lua_settop(batch->L, saved_inst_top);
#endif
    }
  } else {
#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_ENTITY_SKIP_PROBES)
    if (saved_inst_top >= 0)
      lua_settop(batch->L, saved_inst_top);
#endif
  }
}

static void sj_ent_push_dirty_events_hook(void *ent)
{
  SjEvBatchCtx local_batch;
  memset(&local_batch, 0, sizeof(local_batch));
  sj_ent_push_dirty_events_impl(ent, NULL, &local_batch);
  sj_ev_batch_release(&local_batch);
}

static void sj_net_comp_wall_update_hook(void)
{
  void ***q_beg = (void ***)(g_opt_pie + DST_OFF_DIRTY_NV_VEC_BEGIN);
  void ***q_end = (void ***)(g_opt_pie + DST_OFF_DIRTY_NV_VEC_END);
  void **beg = *q_beg;
  void **end = *q_end;
  size_t raw_n;

  if (beg == end)
    return;

  uint8_t *nm = *(uint8_t **)(g_opt_pie + DST_OFF_NM_GLOBAL_PTR);
  if (!nm || nm[0x2d1] == 0) {
    void **p;
    for (p = beg; p < end; p++) {
      if (*p) {
        SjEntNetCache *c = sj_ent_cache_get(*p, 0);
        if (c) c->in_wall_queue = 0;
      }
    }
    *q_end = beg;
    return;
  }

  raw_n = (size_t)(end - beg);
  void *stack_buf[1024];
  SjEntNetCache *stack_c[1024];
  void **scratch = stack_buf;
  SjEntNetCache **scratch_c = stack_c;
  int heap_buf = 0;
  if (raw_n > 1024) {
    scratch = (void **)malloc(raw_n * sizeof(void *));
    scratch_c = (SjEntNetCache **)malloc(raw_n * sizeof(SjEntNetCache *));
    if (!scratch || !scratch_c) {
      free(scratch == stack_buf ? NULL : scratch);
      free(scratch_c == stack_c ? NULL : scratch_c);
      /* OOM fallback: process in-place after resetting queue chunk-by-chunk */
      scratch = stack_buf;
      scratch_c = stack_c;
      raw_n = 1024;
    } else {
      heap_buf = 1;
    }
  }

  size_t count = 0;
  void **p;
  uint64_t wall_t0 = 0;
  if (__builtin_expect(g_opt_profile_cpp, 0)) {
    memset(&g_prof_emwu, 0, sizeof(g_prof_emwu));
    g_prof_emwu.raw_n = (uint32_t)raw_n;
    wall_t0 = sj_prof_now_ns();
  }
  for (p = beg; p < end && count < raw_n; p++) {
    void *ent = *p;
    if (g_opt_emwu_v2) {
      if (p + 8 < end && *(p + 8)) {
        sj_ent_cache_prefetch(*(p + 8));
        __builtin_prefetch(*(p + 8), 0, 1);
      }
      if (p + 4 < end && *(p + 4)) {
        sj_ent_cache_prefetch_val(*(p + 4));
      }
    }
    if (!ent) continue;
    SjEntNetCache *c = sj_ent_cache_get(ent, 0);
    if (c) {
      if (!c->in_wall_queue) {
        if (__builtin_expect(wall_t0 != 0, 0)) g_prof_emwu.skip_notinq++;
        continue;
      }
      c->in_wall_queue = 0;
      /* Opt 47B: O(1) skip entities with zero pending events (no Lua touch!). */
      if (!sj_ent_cache_has_pending_events(
              c, *(const uint64_t *)((const uint8_t *)ent + 0x1a0),
              g_opt_netvar_evfast)) {
        if (__builtin_expect(wall_t0 != 0, 0)) g_prof_emwu.skip_nopend++;
        continue;
      }
    }
    scratch[count] = ent;
    scratch_c[count] = c;
    count++;
  }
  if (__builtin_expect(wall_t0 != 0, 0)) {
    g_prof_emwu.count = (uint32_t)count;
    g_prof_emwu.ns_scan = sj_prof_now_ns() - wall_t0;
  }

  /* Reset vector before invoking Lua PushEvent handlers so re-entrant writes
     append cleanly for the next wall update. */
  if (p < end) {
    /* Only possible on extreme OOM with >1024 entries: preserve remainder */
    size_t rem = (size_t)(end - p);
    memmove(beg, p, rem * sizeof(void *));
    *q_end = beg + rem;
  } else {
    *q_end = beg;
  }

  {
    SjEvBatchCtx batch;
    size_t i;
    memset(&batch, 0, sizeof(batch));
#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_R12_TABLE_HELPERS) && defined(STARVEJIT_HAS_ENTITY_SKIP_PROBES)
    /* Opt 59D-4: Batched 2-pass MLP pipeline for incremental dirty-event entities
       (zero 3KB per-entity stack frame, fastmod Ents[guid], 8-ahead prefetch of
       Ents buckets + inst GCtab* + inst->node, cached (cs,sev)/(sgdef,sev)!). */
    if (g_opt_emwu_v2 && g_opt_net_wall_fast && g_opt_emwu_fast &&
        g_opt_netvar_evfast && g_opt_event_wake_skip && count >= 4u) {
      void *sim0 = NULL;
      for (i = 0; i < count; i++) {
        uint8_t *e = (uint8_t *)scratch[i];
        if (e[0x1f4] == 0 && *(void **)(e + 0xc8) != NULL) {
          sim0 = *(void **)(e + 0xc8);
          break;
        }
      }
      if (sim0 && sj_ev_batch_ensure(&batch, sim0) && batch.ents_tab) {
        const GCtab *ents_tab = batch.ents_tab;
        uint64_t ents_inv = batch.ents_inv;
        uint32_t ents_hmod = batch.ents_hmod;
        int sg_br_ok = g_opt_netvar_evfast_sg ? batch.sg_brain_ok : 0;
        uint32_t gen0 = batch.release_gen;
        const GCtab *stack_insts[1024];
        const GCtab **insts = stack_insts;
        int insts_heap = 0;
        typedef struct SjEmwuSub {
          const GCtab *sg;
          const GCtab *br;
          const GCtab *el;
          uint8_t      st; /* 0 = provably no listeners, 1 = filter, 2 = bail */
        } SjEmwuSub;
        SjEmwuSub stack_subs[1024];
        SjEmwuSub *subs = stack_subs;
        int subs_heap = 0;
        if (count > 1024u) {
          insts = (const GCtab **)malloc(count * sizeof(const GCtab *));
          subs  = (SjEmwuSub *)malloc(count * sizeof(SjEmwuSub));
          if (!insts || !subs) {
            free(insts == stack_insts ? NULL : insts);
            free(subs  == stack_subs  ? NULL : subs);
            insts = stack_insts;
            subs = stack_subs;
          } else {
            insts_heap = 1;
            subs_heap = 1;
          }
        }
        if ((insts != stack_insts && subs != stack_subs) || count <= 1024u) {
          uint64_t pt_col = __builtin_expect(wall_t0 != 0, 0) ? sj_prof_now_ns() : 0;
          const GCstr *s_pe     = g_ev_key_gstrs[SJ_EVK_PUSH_EVENT];
          const GCstr *s_pe_int = g_ev_key_gstrs[SJ_EVK_PUSH_EVENT_INT];
          const GCstr *s_sg     = g_ev_key_gstrs[SJ_EVK_SG];
          const GCstr *s_br     = g_ev_key_gstrs[SJ_EVK_BRAIN];
          const GCstr *s_el     = g_ev_key_gstrs[SJ_EVK_EVENT_LISTENERS];
          /* Pass 1: Resolve Ents[guid] for all entities with 8-ahead bucket prefetch! */
          for (i = 0; i < count; i++) {
            if (i + 8u < count) {
              const uint8_t *e8 = (const uint8_t *)scratch[i + 8u];
              sj_lj_tab_prefetch_u32_fastmod(ents_tab, *(const uint32_t *)(e8 + 0x08),
                                             ents_inv, ents_hmod);
            }
            {
              const uint8_t *e = (const uint8_t *)scratch[i];
              cTValue *tv = sj_lj_tab_getu32_fastmod(
                  ents_tab, *(const uint32_t *)(e + 0x08), ents_inv, ents_hmod);
              const GCtab *it = (tv && tvistab(tv)) ? tabV(tv) : NULL;
              insts[i] = it;
              if (it) __builtin_prefetch(it, 0, 1);
            }
          }
          /* Pass 1.5: Extract (sg, br, el) from inst with 6-ahead inst->node prefetch,
             and immediately prefetch sg/br/el + their node arrays! */
          for (i = 0; i < count; i++) {
            const GCtab *inst = insts[i];
            SjEmwuSub *sb = &subs[i];
            if (i + 6u < count) {
              const GCtab *i6 = insts[i + 6u];
              if (i6) __builtin_prefetch(noderef(i6->node), 0, 1);
            }
            sb->sg = NULL; sb->br = NULL; sb->el = NULL; sb->st = 2u;
            if (inst && s_pe && s_pe_int && s_sg && s_br && s_el) {
              cTValue *tv;
              tv = sj_lj_tab_getstr_fast(inst, s_pe);
              if (tv && !tvisnil(tv)) continue;
              tv = sj_lj_tab_getstr_fast(inst, s_pe_int);
              if (tv && !tvisnil(tv)) continue;
              tv = sj_lj_tab_getstr_fast(inst, s_sg);
              if (tv && tvistruecond(tv)) {
                if (!sg_br_ok || !tvistab(tv)) continue;
                sb->sg = tabV(tv);
                __builtin_prefetch(sb->sg, 0, 1);
              }
              tv = sj_lj_tab_getstr_fast(inst, s_br);
              if (tv && tvistruecond(tv)) {
                if (!sg_br_ok || !tvistab(tv)) continue;
                sb->br = tabV(tv);
                __builtin_prefetch(sb->br, 0, 1);
              }
              tv = sj_lj_tab_getstr_fast(inst, s_el);
              if (tv && tvistruecond(tv)) {
                if (!tvistab(tv) || tabref(tabV(tv)->metatable) != NULL) continue;
                sb->el = tabV(tv);
                __builtin_prefetch(sb->el, 0, 1);
              }
              sb->st = (sb->sg || sb->br || sb->el) ? 1u : 0u;
            }
          }
          if (__builtin_expect(pt_col != 0, 0)) {
            uint64_t t_now = sj_prof_now_ns();
            g_prof_emwu.ns_collect += t_now - pt_col;
            pt_col = t_now;
          }
          /* Pass 2: Filter & clear dirty bits with 4-ahead sg/br/el->node + nv prefetch! */
          for (i = 0; i < count; i++) {
            uint8_t *e = (uint8_t *)scratch[i];
            SjEntNetCache *c = scratch_c[i];
            const SjEmwuSub *sb = &subs[i];
            uint64_t node_count;
            if (batch.release_gen != gen0) {
              for (; i < count; i++) {
                uint8_t *er = (uint8_t *)scratch[i];
                if (er[0x1f4] == 0)
                  sj_ent_push_dirty_events_impl(er, scratch_c[i], &batch);
              }
              break;
            }
            if (i + 4u < count) {
              const SjEmwuSub *sb4 = &subs[i + 4u];
              if (sb4->st == 1u) {
                if (sb4->sg) __builtin_prefetch(noderef(sb4->sg->node), 0, 1);
                if (sb4->br) __builtin_prefetch(noderef(sb4->br->node), 0, 1);
                if (sb4->el) __builtin_prefetch(noderef(sb4->el->node), 0, 1);
              }
              if (scratch_c[i + 4u] && scratch_c[i + 4u]->ev_dirty_cnt > 0 &&
                  scratch_c[i + 4u]->ev_dirty_list &&
                  scratch_c[i + 4u]->ev_dirty_list[0]) {
                __builtin_prefetch(scratch_c[i + 4u]->ev_dirty_list[0], 1, 1);
              }
            }
            if (e[0x1f4] != 0)
              continue;
            node_count = *(const uint64_t *)(e + 0x1a0);
            if (node_count == 0) {
              if (c) c->in_wall_queue = 0;
              continue;
            }
            if (sb->st <= 1u && *(void **)(e + 0xc8) == sim0 && c &&
                !c->ev_dirty_overflow && c->ev_dirty_list && c->ev_dirty_cnt > 0 &&
                (c->layout_dirty || c->has_unknown_dirty ||
                 c->count != (uint16_t)node_count || !c->vars)) {
              c->in_wall_queue = 0;
              /* Instant O(1) clear when entity has no sg, no brain, no event_listeners! */
              if (sb->st == 0u) {
                uint8_t k, cnt_d = c->ev_dirty_cnt;
                for (k = 0; k < cnt_d; k++) {
                  if (c->ev_dirty_list[k])
                    c->ev_dirty_list[k][0x08] &= (uint8_t)~0x01u;
                }
                sj_ent_cache_clear_ev_dirty(c);
                if (__builtin_expect(wall_t0 != 0, 0)) {
                  if (cnt_d == 1u) g_prof_emwu.n_inc1++;
                  else g_prof_emwu.n_incN++;
                  g_prof_emwu.n_filter_calls++;
                  g_prof_emwu.n_filter_rc1++;
                  g_prof_emwu.n_gctab_hit++;
                  g_prof_emwu.n_batch_fast++;
                }
                continue;
              }
              {
                const char *ev_ptrs[32];
                uint32_t ev_lens[32];
                size_t zc_count = 0;
                int ovf = 0;
                if (c->ev_dirty_cnt == 1u) {
                  uint8_t *nv = c->ev_dirty_list[0];
                  if (nv && (nv[0x08] & 0x01u)) {
                    uint64_t slen = *(const uint64_t *)(nv + 0x18);
                    if (slen >= 96u) {
                      ovf = 1;
                    } else if (slen > 0) {
                      ev_ptrs[0] = *(const char *const *)(nv + 0x10);
                      ev_lens[0] = (uint32_t)slen;
                      zc_count = 1u;
                    }
                    if (!ovf)
                      nv[0x08] &= (uint8_t)~0x01u;
                  }
                  if (!ovf) {
                    sj_ent_cache_clear_ev_dirty(c);
                    if (__builtin_expect(wall_t0 != 0, 0)) g_prof_emwu.n_inc1++;
                  }
                } else {
                  uint8_t k, cnt_d = c->ev_dirty_cnt;
                  for (k = 0; k < cnt_d; k++) {
                    if (!sj_ev_collect_nv_ptr(c->ev_dirty_list[k], ev_ptrs, ev_lens, &zc_count)) {
                      ovf = 1;
                      break;
                    }
                  }
                  if (!ovf) {
                    for (k = 0; k < cnt_d; k++) {
                      if (c->ev_dirty_list[k])
                        c->ev_dirty_list[k][0x08] &= (uint8_t)~0x01u;
                    }
                    sj_ent_cache_clear_ev_dirty(c);
                    if (__builtin_expect(wall_t0 != 0, 0)) g_prof_emwu.n_incN++;
                  }
                }
                if (ovf) {
                  sj_ent_push_dirty_events_impl(e, c, &batch);
                  continue;
                }
                if (zc_count == 0)
                  continue;
                if (zc_count > 1u) {
                  size_t a, b2;
                  for (a = 1; a < zc_count; a++) {
                    const char *tp = ev_ptrs[a];
                    uint32_t tl = ev_lens[a];
                    b2 = a;
                    while (b2 > 0 && strcmp(ev_ptrs[b2 - 1], tp) > 0) {
                      ev_ptrs[b2] = ev_ptrs[b2 - 1];
                      ev_lens[b2] = ev_lens[b2 - 1];
                      b2--;
                    }
                    ev_ptrs[b2] = tp;
                    ev_lens[b2] = tl;
                  }
                }
                {
                  uint8_t skip_mask[32];
                  size_t k, to_fire = 0;
                  int frc;
                  uint32_t guid = *(const uint32_t *)(e + 0x08);
                  memset(skip_mask, 0, zc_count);
                  frc = sj_emwu_filter_preextracted_fast(
                      &batch, sb->sg, sb->br, sb->el, sg_br_ok,
                      ev_ptrs, ev_lens, zc_count, skip_mask);
                  if (frc < 0) {
                    if (__builtin_expect(wall_t0 != 0, 0)) g_prof_emwu.n_gctab_fb++;
                    frc = starvejit_filter_dirty_events(
                        batch.L, batch.ents_idx, guid, sg_br_ok,
                        g_ev_stock_sg_mt, g_ev_stock_sg_islist_fn, g_ev_stock_brain_push_fn,
                        batch.brain_mt_cache, batch.brain_mt_state,
                        SJ_EV_BRAIN_MT_CACHE_MASK, ev_ptrs, ev_lens, zc_count, skip_mask);
                  } else if (__builtin_expect(wall_t0 != 0, 0)) {
                    g_prof_emwu.n_gctab_hit++;
                    g_prof_emwu.n_batch_fast++;
                  }
                  if (__builtin_expect(wall_t0 != 0, 0)) {
                    g_prof_emwu.n_filter_calls++;
                    if (frc == 1) g_prof_emwu.n_filter_rc1++;
                    else if (frc == 0) g_prof_emwu.n_filter_rc0++;
                    else g_prof_emwu.n_filter_rcm1++;
                  }
                  for (k = 0; k < zc_count; k++) {
                    if (!skip_mask[k]) to_fire++;
                  }
                  if (to_fire > 0) {
                    sj_ent_fire_dirty_events_cold(sim0, guid, &batch, ev_ptrs, ev_lens,
                                                  skip_mask, zc_count);
                  }
                }
              }
              continue;
            }
            sj_ent_push_dirty_events_impl(e, c, &batch);
          }
          if (__builtin_expect(pt_col != 0, 0)) {
            g_prof_emwu.ns_filter += sj_prof_now_ns() - pt_col;
            g_prof_emwu.ev_cache_cnt = batch.ev_cache.cnt;
          }
          if (insts_heap) free(insts);
          if (subs_heap)  free(subs);
          goto emwu_batch_done;
        }
      }
    }
#endif
    for (i = 0; i < count; i++) {
      uint8_t *e = (uint8_t *)scratch[i];
      if (g_opt_net_wall_fast) {
        if (i + 4u < count) {
          __builtin_prefetch(scratch[i + 4u], 0, 1);
          if (scratch_c[i + 4u])
            __builtin_prefetch(scratch_c[i + 4u], 1, 1);
        }
      }
      if (e[0x1f4] == 0)
        sj_ent_push_dirty_events_impl(e, g_opt_net_wall_fast ? scratch_c[i] : NULL, &batch);
    }
#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_R12_TABLE_HELPERS) && defined(STARVEJIT_HAS_ENTITY_SKIP_PROBES)
emwu_batch_done:
#endif
    sj_ev_batch_release(&batch);
  }

  if (heap_buf) {
    free(scratch);
    free(scratch_c);
  }
  if (__builtin_expect(wall_t0 != 0, 0)) {
    uint64_t tot = sj_prof_now_ns() - wall_t0;
    if (tot >= 100000ULL) {
      fprintf(stderr,
              "[SJ_PROF_EMWU] tot=%luus scan=%luus col=%luus flt=%luus fire=%luus | "
              "raw=%u cnt=%u noq=%u nopend=%u | inc1=%u incN=%u mask=%u rbt=%u early=%u | "
              "flt_calls=%u rc1=%u rc0=%u rcm1=%u gcHit=%u gcFb=%u bFast=%u evC=%u | "
              "fire_ents=%u push_ev=%u | ev0=%s(%u)\n",
              (unsigned long)(tot / 1000ULL),
              (unsigned long)(g_prof_emwu.ns_scan / 1000ULL),
              (unsigned long)(g_prof_emwu.ns_collect / 1000ULL),
              (unsigned long)(g_prof_emwu.ns_filter / 1000ULL),
              (unsigned long)(g_prof_emwu.ns_fire / 1000ULL),
              g_prof_emwu.raw_n, g_prof_emwu.count,
              g_prof_emwu.skip_notinq, g_prof_emwu.skip_nopend,
              g_prof_emwu.n_inc1, g_prof_emwu.n_incN, g_prof_emwu.n_mask,
              g_prof_emwu.n_rbtree, g_prof_emwu.n_early_skip,
              g_prof_emwu.n_filter_calls, g_prof_emwu.n_filter_rc1,
              g_prof_emwu.n_filter_rc0, g_prof_emwu.n_filter_rcm1,
              g_prof_emwu.n_gctab_hit, g_prof_emwu.n_gctab_fb,
              g_prof_emwu.n_batch_fast, g_prof_emwu.ev_cache_cnt,
              g_prof_emwu.n_to_fire_ents, g_prof_emwu.n_push_ev,
              g_prof_emwu.sample_ev, g_prof_emwu.sample_ev_cnt);
    }
  }
}

static void sj_nv_clear_dirty_queue_hook(void *ent)
{
  void **p = *(void ***)(g_opt_pie + DST_OFF_DIRTY_NV_VEC_BEGIN);
  void **end = *(void ***)(g_opt_pie + DST_OFF_DIRTY_NV_VEC_END);
  for (; p < end; p++) {
    if (*p == ent) *p = NULL;
  }
  sj_ent_cache_remove(ent);
}

static void sj_ent_dtor_hook(void *ent)
{
  sj_guid_mru_invalidate(ent);
  sj_ent_cache_remove(ent);
  g_orig_ent_dtor(ent);
  sj_guid_mru_invalidate(ent);
  sj_ent_cache_remove(ent);
}

static int install_opt_netvar(void)
{
  typedef struct SjNvVtblSpec {
    const char *name;
    uintptr_t vtbl_rva;
    uintptr_t sl_rva;
    uintptr_t set_rva;
    nv_lua_fn hook_sl;
    nv_lua_fn hook_set;
  } SjNvVtblSpec;

  static const SjNvVtblSpec specs[SJ_NV_NUM_TYPES] = {
    { "net_float",          DST_OFF_NV_VTBL_FLOAT,          DST_OFF_NV_SL_FLOAT,          DST_OFF_NV_SET_FLOAT,          sj_nv_sl_0,  sj_nv_set_0  },
    { "net_byte",           DST_OFF_NV_VTBL_BYTE,           DST_OFF_NV_SL_BYTE,           DST_OFF_NV_SET_BYTE,           sj_nv_sl_1,  sj_nv_set_1  },
    { "net_shortint",       DST_OFF_NV_VTBL_SHORTINT,       DST_OFF_NV_SL_SHORTINT,       DST_OFF_NV_SET_SHORTINT,       sj_nv_sl_2,  sj_nv_set_2  },
    { "net_ushortint",      DST_OFF_NV_VTBL_USHORTINT,      DST_OFF_NV_SL_USHORTINT,      DST_OFF_NV_SET_USHORTINT,      sj_nv_sl_3,  sj_nv_set_3  },
    { "net_int",            DST_OFF_NV_VTBL_INT,            DST_OFF_NV_SL_INT,            DST_OFF_NV_SET_INT,            sj_nv_sl_4,  sj_nv_set_4  },
    { "net_uint",           DST_OFF_NV_VTBL_UINT,           DST_OFF_NV_SL_UINT,           DST_OFF_NV_SET_UINT,           sj_nv_sl_5,  sj_nv_set_5  },
    { "net_bool",           DST_OFF_NV_VTBL_BOOL,           DST_OFF_NV_SL_BOOL,           DST_OFF_NV_SET_BOOL,           sj_nv_sl_6,  sj_nv_set_6  },
    { "net_hash",           DST_OFF_NV_VTBL_HASH,           DST_OFF_NV_SL_HASH,           DST_OFF_NV_SET_HASH,           sj_nv_sl_7,  sj_nv_set_7  },
    { "net_string",         DST_OFF_NV_VTBL_STRING,         DST_OFF_NV_SL_STRING,         DST_OFF_NV_SET_STRING,         sj_nv_sl_8,  sj_nv_set_8  },
    { "net_entity",         DST_OFF_NV_VTBL_ENTITY,         DST_OFF_NV_SL_ENTITY,         DST_OFF_NV_SET_ENTITY,         sj_nv_sl_9,  sj_nv_set_9  },
    { "net_tinybyte",       DST_OFF_NV_VTBL_TINYBYTE,       DST_OFF_NV_SL_TINYBYTE,       DST_OFF_NV_SET_TINYBYTE,       sj_nv_sl_10, sj_nv_set_10 },
    { "net_smallbyte",      DST_OFF_NV_VTBL_SMALLBYTE,      DST_OFF_NV_SL_SMALLBYTE,      DST_OFF_NV_SET_SMALLBYTE,      sj_nv_sl_11, sj_nv_set_11 },
    { "net_bytearray",      DST_OFF_NV_VTBL_BYTEARRAY,      DST_OFF_NV_SL_BYTEARRAY,      DST_OFF_NV_SET_BYTEARRAY,      sj_nv_sl_12, sj_nv_set_12 },
    { "net_ushortarray",    DST_OFF_NV_VTBL_USHORTARRAY,    DST_OFF_NV_SL_USHORTARRAY,    DST_OFF_NV_SET_USHORTARRAY,    sj_nv_sl_13, sj_nv_set_13 },
    { "net_smallbytearray", DST_OFF_NV_VTBL_SMALLBYTEARRAY, DST_OFF_NV_SL_SMALLBYTEARRAY, DST_OFF_NV_SET_SMALLBYTEARRAY, sj_nv_sl_14, sj_nv_set_14 },
  };

  /* Verified Build-765779 exact prologues and stolen-byte boundaries. */
  static const uint8_t p_ser[10] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x56,0x41,0x55,0x41,0x54
  };
  static const uint8_t p_ser_lua[10] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x41,0x56,0x41,0x55
  };
  static const uint8_t p_post_ser[9] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x55,0x41,0x54,0x55
  };
  static const uint8_t p_pristine[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x55,0x48,0x89,0xfd,0x53,0x48,0x83,0xec,0x08,0x48,0x8b,0x15
  };
  static const uint8_t p_mark_all[15] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x54,0x55,0x53,0x48,0x8b,0xaf,0x90,0x01,0x00,0x00
  };
  static const uint8_t p_reg_nv[15] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x41,0x56,0x4c,0x8d,0xb7,0x80,0x01,0x00,0x00
  };
  static const uint8_t p_push_ev[10] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x41,0x56,0x41,0x55
  };
  static const uint8_t p_wall_upd[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0xb9,0x07,0x03,0x00,0x00,0x48,0x8d,0x15,0x36,0xdb
  };
  static const uint8_t p_dtor[11] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x54,0x55,0x53,0x48,0x89,0xfb
  };
  static const uint8_t p_clr_q[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x48,0x8b,0x15,0xdd,0x9e,0x3e,0x00,0x48,0x8b,0x05,0xce,0x9e
  };
  /* Confirm ClearNetVarOwners (0x1a99b0) still unconditionally tail-jumps to 0x196db0. */
  static const uint8_t p_clr_own_tail[5] = {
    0xe9,0xb9,0xd3,0xfe,0xff
  };

  int i;
  for (i = 0; i < SJ_NV_NUM_TYPES; i++) {
    if (!opt_verify_vtable_slot(specs[i].vtbl_rva + 0x38, specs[i].sl_rva, specs[i].name) ||
        !opt_verify_vtable_slot(specs[i].vtbl_rva + 0x40, specs[i].set_rva, specs[i].name))
      return 0;
  }

  if (!opt_verify_bytes(DST_OFF_ENT_SERIALIZE, p_ser, sizeof(p_ser), "ent_serialize") ||
      !opt_verify_bytes(DST_OFF_ENT_SERIALIZE_LUA, p_ser_lua, sizeof(p_ser_lua), "ent_serialize_lua") ||
      !opt_verify_bytes(DST_OFF_ENT_POST_SERIALIZE, p_post_ser, sizeof(p_post_ser), "ent_post_serialize") ||
      !opt_verify_bytes(DST_OFF_ENT_SET_PRISTINE, p_pristine, sizeof(p_pristine), "ent_set_pristine") ||
      !opt_verify_bytes(DST_OFF_ENT_MARK_ALL_DIRTY, p_mark_all, sizeof(p_mark_all), "ent_mark_all_dirty") ||
      !opt_verify_bytes(DST_OFF_ENT_REGISTER_NV, p_reg_nv, sizeof(p_reg_nv), "ent_register_nv") ||
      !opt_verify_bytes(DST_OFF_ENT_PUSH_DIRTY_EV, p_push_ev, sizeof(p_push_ev), "ent_push_dirty_ev") ||
      !opt_verify_bytes(DST_OFF_NET_COMP_WALL_UPDATE, p_wall_upd, sizeof(p_wall_upd), "net_comp_wall_update") ||
      !opt_verify_bytes(DST_OFF_ENT_DTOR, p_dtor, sizeof(p_dtor), "ent_dtor") ||
      !opt_verify_bytes(DST_OFF_NV_CLEAR_DIRTY_QUEUE, p_clr_q, sizeof(p_clr_q), "nv_clear_dirty_queue") ||
      !opt_verify_bytes(DST_OFF_ENT_CLEAR_NV_OWNERS + 0x42, p_clr_own_tail, sizeof(p_clr_own_tail), "ent_clear_nv_owners_tail"))
    return 0;

  void *o_ser = NULL, *o_ser_lua = NULL, *o_post = NULL, *o_prist = NULL;
  void *o_mark = NULL, *o_reg = NULL, *o_push = NULL, *o_dtor = NULL;

  if (!opt_install_callorig(DST_OFF_ENT_SERIALIZE, p_ser, 6, (void *)sj_ent_serialize_hook, &o_ser, "ent_serialize") ||
      !opt_install_callorig(DST_OFF_ENT_SERIALIZE_LUA, p_ser_lua, 6, (void *)sj_ent_serialize_lua_hook, &o_ser_lua, "ent_serialize_lua") ||
      !opt_install_callorig(DST_OFF_ENT_POST_SERIALIZE, p_post_ser, 5, (void *)sj_ent_post_serialize_hook, &o_post, "ent_post_serialize") ||
      !opt_install_callorig(DST_OFF_ENT_SET_PRISTINE, p_pristine, 5, (void *)sj_ent_set_pristine_hook, &o_prist, "ent_set_pristine") ||
      !opt_install_callorig(DST_OFF_ENT_MARK_ALL_DIRTY, p_mark_all, 11, (void *)sj_ent_mark_all_dirty_hook, &o_mark, "ent_mark_all_dirty") ||
      !opt_install_callorig(DST_OFF_ENT_REGISTER_NV, p_reg_nv, 11, (void *)sj_ent_register_nv_hook, &o_reg, "ent_register_nv") ||
      !opt_install_callorig(DST_OFF_ENT_PUSH_DIRTY_EV, p_push_ev, 6, (void *)sj_ent_push_dirty_events_hook, &o_push, "ent_push_dirty_ev") ||
      !opt_install_callorig(DST_OFF_ENT_DTOR, p_dtor, 7, (void *)sj_ent_dtor_hook, &o_dtor, "ent_dtor") ||
      !opt_install_dropin(DST_OFF_NET_COMP_WALL_UPDATE, p_wall_upd, sizeof(p_wall_upd), (void *)sj_net_comp_wall_update_hook, "net_comp_wall_update") ||
      !opt_install_dropin(DST_OFF_NV_CLEAR_DIRTY_QUEUE, p_clr_q, sizeof(p_clr_q), (void *)sj_nv_clear_dirty_queue_hook, "nv_clear_dirty_queue"))
    return 0;

  g_orig_ent_serialize      = (ent_ser_fn)o_ser;
  g_orig_ent_serialize_lua  = (ent_ser_lua_fn)o_ser_lua;
  g_orig_ent_post_serialize = (ent_void_fn)o_post;
  g_orig_ent_set_pristine   = (ent_void_fn)o_prist;
  g_orig_ent_mark_all_dirty = (ent_void_fn)o_mark;
  g_orig_ent_register_nv    = (ent_reg_nv_fn)o_reg;
  g_ent_register_nv_hooked  = 1;
  g_orig_ent_push_dirty_ev  = (ent_void_fn)o_push;
  g_orig_ent_dtor           = (ent_void_fn)o_dtor;
  g_opt_ent_dtor_hooked     = 1;

  for (i = 0; i < SJ_NV_NUM_TYPES; i++) {
    void *old_sl = NULL, *old_set = NULL;
    if (!opt_patch_vtable_slot(specs[i].vtbl_rva + 0x38, specs[i].sl_rva,
                               (void *)specs[i].hook_sl, &old_sl, specs[i].name) ||
        !opt_patch_vtable_slot(specs[i].vtbl_rva + 0x40, specs[i].set_rva,
                               (void *)specs[i].hook_set, &old_set, specs[i].name))
      return 0;
    g_orig_nv_set_local[i] = (nv_lua_fn)old_sl;
    g_orig_nv_set[i]       = (nv_lua_fn)old_set;
  }

  return 1;
}

/* =========================================================================
** Opt 11: cNetworkTileChunk::Serialize Unchanged Chunk Fast-Path
** ========================================================================= */

typedef int (*tc_serialize_fn)(void *chunk, void *sp);
static tc_serialize_fn g_orig_tilechunk_serialize = NULL;

static int sj_tilechunk_serialize_hook(void *chunk, void *sp)
{
  typedef void (*bs_write_bits_fn)(void *bs, const void *in,
                                   uint32_t nbits, uint8_t right_aligned);
  uint8_t *c = (uint8_t *)chunk;
  uint8_t *s = (uint8_t *)sp;
  uint8_t *grid = *(uint8_t **)(c + 0x1a8);
  uint16_t *cached = *(uint16_t **)(c + 0x1b8);
  uint8_t *sp_last = *(uint8_t **)(s + 0x120);
  uint8_t *chunk_last = c + 0x50;

  if (!grid || !cached)
    return g_orig_tilechunk_serialize(chunk, sp);

  int32_t w = *(const int32_t *)(grid + 0x08);
  int32_t h = *(const int32_t *)(grid + 0x0c);
  int32_t grid_w = *(const int32_t *)(grid + 0x10);
  const uint16_t *tiles = *(const uint16_t *const *)(grid + 0x18);
  if (!tiles || w <= 0 || h <= 0 || grid_w <= 0)
    return g_orig_tilechunk_serialize(chunk, sp);

  int32_t cx = *(const int32_t *)(c + 0x19c);
  int32_t cy = *(const int32_t *)(c + 0x1a0);
  int64_t off = (int64_t)(cy * grid_w * h) + (int64_t)(cx * w);
  const uint16_t *src = tiles + off;
  const uint16_t *dst = cached;
  size_t row_bytes = (size_t)w * sizeof(uint16_t);
  int32_t r;
  int same = 1;

  for (r = 0; r < h; r++) {
    if (memcmp(dst, src, row_bytes) != 0) {
      same = 0;
      break;
    }
    dst += w;
    src += grid_w;
  }

  if (!same) {
    int rc = g_orig_tilechunk_serialize(chunk, sp);
    /* Race guard: if SendConstruction (sp_last != chunk_last) serialized a
       modified chunk before SerializeOnTick updated chunk+0x50, invalidate
       cached[0] so the next SerializeOnTick still broadcasts the change. */
    if (sp_last != chunk_last && *(const uint32_t *)chunk_last > 0)
      cached[0] ^= 1u;
    return rc;
  }

  if (sp_last && *(const uint32_t *)sp_last > 0)
    return 5; /* RM3SR_DO_NOT_SERIALIZE */

  uint32_t cached_bits = *(const uint32_t *)chunk_last;
  if (cached_bits > 0) {
    const void *cached_data = *(const void *const *)(chunk_last + 0x10);
    if (cached_data) {
      *(uint32_t *)(s + 0x134) = 3u;
      *(uint32_t *)(s + 0x13c) = 0u;
      ((bs_write_bits_fn)(g_opt_pie + DST_OFF_BS_WRITE_BITS))(
          sp, cached_data, cached_bits, 0);
      return 0; /* RM3SR_BROADCAST_IDENTICALLY */
    }
  }

  return g_orig_tilechunk_serialize(chunk, sp);
}

static int install_opt_tilechunk(void)
{
  static const uint8_t p_tc[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x41,0x56,0x49,0x89,0xf6,0x41,0x55,0x41,0x54,0x55
  };
  void *old_fn = NULL;

  if (!opt_verify_vtable_slot(DST_OFF_TC_SERIALIZE_SLOT, DST_OFF_TC_SERIALIZE_FN, "tilechunk_serialize") ||
      !opt_verify_bytes(DST_OFF_TC_SERIALIZE_FN, p_tc, sizeof(p_tc), "tilechunk_serialize"))
    return 0;

  if (!opt_patch_vtable_slot(DST_OFF_TC_SERIALIZE_SLOT, DST_OFF_TC_SERIALIZE_FN,
                             (void *)sj_tilechunk_serialize_hook, &old_fn,
                             "tilechunk_serialize"))
    return 0;

  g_orig_tilechunk_serialize = (tc_serialize_fn)old_fn;
  return 1;
}

/* =========================================================================
** Opt 12: Safe Headless AnimState Micro-Nops
** ========================================================================= */

static int install_opt_anim(void)
{
  static const uint8_t p_haunt[16] = {
    0xf3,0x0f,0x1e,0xfa, 0xf3,0x0f,0x10,0x8f,0xe8,0x00,0x00,0x00, 0x0f,0x28,0xd0,0xf3
  };
  static const uint8_t p_cs_build[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x54,0x45,0x31,0xc0,0x55,0x53,0x48, 0x83,0xec,0x20,0x64
  };
  static const uint8_t patch_ret[5] = {
    0xf3,0x0f,0x1e,0xfa, 0xc3
  };
  static const uint8_t patch_ret0[7] = {
    0xf3,0x0f,0x1e,0xfa, 0x31,0xc0,0xc3
  };

  if (!opt_verify_bytes(DST_OFF_ANIM_UPDATE_HAUNT, p_haunt, sizeof(p_haunt), "anim_update_haunt") ||
      !opt_verify_bytes(DST_OFF_ANIM_CHECK_CS_BUILD, p_cs_build, sizeof(p_cs_build), "anim_check_cs_build"))
    return 0;

  return opt_patch_code_bytes(DST_OFF_ANIM_UPDATE_HAUNT, p_haunt, sizeof(p_haunt),
                              patch_ret, sizeof(patch_ret), "anim_update_haunt") &&
         opt_patch_code_bytes(DST_OFF_ANIM_CHECK_CS_BUILD, p_cs_build, sizeof(p_cs_build),
                              patch_ret0, sizeof(patch_ret0), "anim_check_cs_build");
}

/* =========================================================================
** Opt 13 + Opt 27 + Opt 35: Direct-to-Native C++ JIT Intrinsics (130 Methods)
** ========================================================================= */

static int g_opt_netvar_on = 0;
static int g_direct_bridge_ready = 0;
static int g_direct_bridge_count = 0;
static int g_direct_bridge_r8_on = 1;

/* Exact match to Klei StringHash (0x34bbf0): lowercase SDBM up to NUL. */
static uint32_t sj_dst_string_hash(const char *s, size_t len)
{
  return sj_string_hash_fast_len(s, len);
}

/* Opt 27 pure conversion / clamping kernels (unit-tested in r6). */
SJ_OPT_API int32_t sj_dir_clamp_sort_order(int32_t v)
{
  if (v < -3) return -3;
  if (v > 3) return 3;
  return v;
}

SJ_OPT_API int32_t sj_dir_clamp_final_offset(int32_t v)
{
  if (v < -7) return -7;
  if (v > 7) return 7;
  return v;
}

/* Exact match to Light::SetColour (0xff92d..0xffa18). */
SJ_OPT_API uint8_t sj_dir_light_colour_byte(double v)
{
  float f = (float)v * 255.0f + 0.5f;
  if (!(255.0f > f)) return 0xffu; /* covers f >= 255.0f and NaN */
  if (f > 0.0f) return (uint8_t)(int)f;
  return 0u;
}

/* Opt 35: Exact match to AnimState::SetAddColour / SetMultColour (0xd8c49..0xd8d74). */
SJ_OPT_API uint32_t sj_anim_pack_rgba(double r, double g, double b, double a)
{
  uint32_t rb = (uint32_t)sj_dir_light_colour_byte(r);
  uint32_t gb = (uint32_t)sj_dir_light_colour_byte(g);
  uint32_t bb = (uint32_t)sj_dir_light_colour_byte(b);
  uint32_t ab = (uint32_t)sj_dir_light_colour_byte(a);
  return rb | (gb << 8) | (bb << 16) | (ab << 24);
}

/* Opt 40A/B & Opt 41 pure kernels (unit-tested in r9). */
SJ_OPT_API int sj_tagset_contains_u32(const uint32_t *arr, uint32_t n,
                                      uint32_t target)
{
  uint32_t lo = 0, hi = n;
  if (!arr || n == 0) return 0;
  while (lo < hi) {
    uint32_t mid = lo + ((hi - lo) >> 1);
    if (arr[mid] < target)
      lo = mid + 1;
    else
      hi = mid;
  }
  return (lo < n && arr[lo] == target) ? 1 : 0;
}

#ifdef STARVEJIT_OPT_UNIT_TEST
SJ_OPT_API int sj_tagset_try_remove_u32(uint32_t *arr, uint32_t *n_ptr,
                                        uint8_t *dirty_ptr, uint32_t target)
{
  uint32_t n, lo = 0, hi, i;
  if (!arr || !n_ptr) return 0;
  n = *n_ptr;
  if (n == 0) return 0;
  hi = n;
  while (lo < hi) {
    uint32_t mid = lo + ((hi - lo) >> 1);
    if (arr[mid] < target)
      lo = mid + 1;
    else
      hi = mid;
  }
  if (lo >= n || arr[lo] != target)
    return 0;
  for (i = lo; i + 1u < n; i++)
    arr[i] = arr[i + 1u];
  *n_ptr = n - 1u;
  if (dirty_ptr) *dirty_ptr = 1u;
  return 1;
}
#endif

SJ_OPT_API int sj_anim_colour_unchanged(uint32_t current_rgba, double r,
                                        double g, double b, double a,
                                        uint32_t *out_rgba)
{
  uint32_t packed = sj_anim_pack_rgba(r, g, b, a);
  if (out_rgba) *out_rgba = packed;
  return (packed == current_rgba) ? 1 : 0;
}

/* Opt 58: Bitwise-safe AnimState SetAddColour/SetMultColour RGBA dedup & 1-entry MRU. */
#ifndef STARVEJIT_OPT_UNIT_TEST
typedef struct SjAnimRgbaMru {
  const void *comp;
  uint64_t    r_bits;
  uint64_t    g_bits;
  uint64_t    b_bits;
  uint64_t    a_bits;
  uint32_t    packed_rgba;
  uint32_t    valid;
} SjAnimRgbaMru;
#endif

static inline uint64_t sj_f64_to_u64_bits(double v)
{
  uint64_t u;
  memcpy(&u, &v, sizeof(u));
  return u;
}

SJ_OPT_API int sj_anim_rgba_dedup_raw(uint32_t cur_rgba, double r, double g,
                                      double b, double a, uint32_t *out_rgba)
{
  /* Stock 0xd8c49 clamps NaN to 0xff and 0xb3e50 compares packed uint32_t
     directly against mAddColour (+0xac) / mMultColour (+0xb0), so exact
     packed uint32_t equality is bit-exact! */
  return sj_anim_colour_unchanged(cur_rgba, r, g, b, a, out_rgba);
}

SJ_OPT_API int sj_anim_rgba_mru_hit(const SjAnimRgbaMru *mru, const void *comp,
                                    uint32_t cur_rgba, double r, double g,
                                    double b, double a)
{
  if (!mru || !mru->valid || mru->comp != comp || mru->packed_rgba != cur_rgba)
    return 0;
  return (mru->r_bits == sj_f64_to_u64_bits(r) &&
          mru->g_bits == sj_f64_to_u64_bits(g) &&
          mru->b_bits == sj_f64_to_u64_bits(b) &&
          mru->a_bits == sj_f64_to_u64_bits(a)) ? 1 : 0;
}

SJ_OPT_API void sj_anim_rgba_mru_store(SjAnimRgbaMru *mru, const void *comp,
                                       double r, double g, double b, double a,
                                       uint32_t packed_rgba)
{
  if (!mru) return;
  /* Never cache NaN bit patterns in MRU. */
  if (isnan(r) || isnan(g) || isnan(b) || isnan(a)) {
    mru->valid = 0u;
    return;
  }
  mru->comp = comp;
  mru->r_bits = sj_f64_to_u64_bits(r);
  mru->g_bits = sj_f64_to_u64_bits(g);
  mru->b_bits = sj_f64_to_u64_bits(b);
  mru->a_bits = sj_f64_to_u64_bits(a);
  mru->packed_rgba = packed_rgba;
  mru->valid = 1u;
}

#ifdef STARVEJIT_OPT_UNIT_TEST
SJ_OPT_API int sj_spawn_wrapper_should_fastpath(int has_skin, int has_skin_id,
                                                int has_creator,
                                                int name_is_str,
                                                int can_fast_spawn)
{
  return (!has_skin && !has_skin_id && !has_creator &&
          name_is_str && can_fast_spawn) ? 1 : 0;
}
#endif

typedef struct SjHashedStr {
  uint32_t hash;
  uint32_t pad;
  const char *str;
} SjHashedStr;

/* Opt 49: Pure HashString 2048-slot intern cache & inline 12-tag SBO/heap
   sorted insert kernels (unit-tested in r11). */
#ifndef STARVEJIT_OPT_UNIT_TEST
#define SJ_HS_INTERN_CACHE_SIZE 2048u
#define SJ_HS_INTERN_CACHE_MASK (SJ_HS_INTERN_CACHE_SIZE - 1u)

typedef struct SjHsInternSlot {
  uint32_t hash;
  uint32_t pad;
  const char *interned;
} SjHsInternSlot;
#endif

SJ_OPT_API const char *sj_hs_intern_cache_lookup(const SjHsInternSlot *cache,
                                                 uint32_t hash)
{
  const SjHsInternSlot *sl;
  if (!cache || hash == 0u) return NULL;
  sl = &cache[hash & SJ_HS_INTERN_CACHE_MASK];
  return (sl->hash == hash) ? sl->interned : NULL;
}

SJ_OPT_API void sj_hs_intern_cache_store(SjHsInternSlot *cache, uint32_t hash,
                                         const char *interned)
{
  SjHsInternSlot *sl;
  if (!cache || hash == 0u || !interned) return;
  sl = &cache[hash & SJ_HS_INTERN_CACHE_MASK];
  sl->hash = hash;
  sl->interned = interned;
}

/* Pure inline sorted insert into cTagSet (verified against 0x3463f0):
     +0x00..+0x2f : uint32_t inline_buf[12] (SBO)
     +0x30        : uint32_t *ptr (inline_buf or heap)
     +0x38        : uint32_t *heap
     +0x40        : uint32_t count
     +0x44        : uint32_t cap
     +0x48        : uint8_t  dirty
   Returns 1 if handled inline (inserted or already present), 0 if spill/grow needed. */
SJ_OPT_API int sj_tagset_try_insert_inline_u32(uint8_t *tagset, uint32_t hash)
{
  uint32_t *ptr = *(uint32_t **)(tagset + 0x30);
  uint32_t *heap = *(uint32_t **)(tagset + 0x38);
  uint32_t n = *(uint32_t *)(tagset + 0x40);
  uint32_t cap = *(uint32_t *)(tagset + 0x44);
  uint32_t lo = 0, hi = n, i;

  if (!ptr)
    return 0;

  while (lo < hi) {
    uint32_t mid = lo + ((hi - lo) >> 1);
    if (ptr[mid] < hash)
      lo = mid + 1u;
    else
      hi = mid;
  }
  if (lo < n && ptr[lo] == hash)
    return 1; /* already present, dirty untouched */

  if (ptr == (uint32_t *)tagset) {
    if (n >= 12u)
      return 0; /* SBO full -> spill via 0x3463f0 */
  } else if (ptr == heap) {
    if (n >= cap)
      return 0; /* heap full -> grow via 0x3463f0 */
  } else {
    return 0;
  }

  for (i = n; i > lo; i--)
    ptr[i] = ptr[i - 1u];
  ptr[lo] = hash;
  *(uint32_t *)(tagset + 0x40) = n + 1u;
  tagset[0x48] = 1u;
  return 1;
}

/* Opt 50A/B: Pure DynamicShadow & AnimState:SetRayTestOnBB/Hide/Show leaf kernels
   (exact match to 0x147f60, 0x147fa0, 0xb5260, 0xb7610, 0xb3590). */
SJ_OPT_API void sj_dynshadow_set_size_raw(uint8_t *comp, float w, float h)
{
  if (!(w == *(const float *)(comp + 0x20))) {
    comp[0x2a] |= 0x02u;
    *(float *)(comp + 0x20) = w;
  }
  if (!(h == *(const float *)(comp + 0x24))) {
    comp[0x2a] |= 0x04u;
    *(float *)(comp + 0x24) = h;
  }
}

__attribute__((target("no-sse")))
SJ_OPT_API void sj_dynshadow_enable_raw(uint8_t *comp, int32_t en)
{
  uint8_t b = en ? 1u : 0u;
  if (comp[0x28] != b) {
    comp[0x2a] ^= 1u;
    comp[0x28] = b;
  }
}

__attribute__((target("no-sse")))
SJ_OPT_API void sj_anim_set_ray_test_on_bb_raw(uint8_t *comp, int32_t en)
{
  uint8_t b = en ? 1u : 0u;
  if (comp[0x98] != b) {
    *(uint32_t *)(comp + 0xa0) ^= 0x10000u;
    comp[0x98] = b;
  }
}

SJ_OPT_API int sj_anim_hide_inline(uint8_t *comp, uint32_t hash,
                                   const char *interned_str)
{
  uint8_t *m_anim = *(uint8_t **)(comp + 0xf0);
  SjHashedStr *beg, *end, *cap;
  size_t n, lo = 0, hi, i;

  if (!m_anim) return 0;
  beg = *(SjHashedStr **)(m_anim + 0x130);
  end = *(SjHashedStr **)(m_anim + 0x138);
  cap = *(SjHashedStr **)(m_anim + 0x140);
  n = (end > beg) ? (size_t)(end - beg) : 0;
  hi = n;

  while (lo < hi) {
    size_t mid = lo + ((hi - lo) >> 1);
    if (beg[mid].hash < hash)
      lo = mid + 1u;
    else
      hi = mid;
  }
  if (lo < n && beg[lo].hash == hash)
    return 1; /* already hidden; dirty bit untouched */
  if (end == cap)
    return 0; /* realloc needed -> fallback to 0xb7610 */

  for (i = n; i > lo; i--)
    beg[i] = beg[i - 1u];
  beg[lo].hash = hash;
  beg[lo].pad = 0;
  beg[lo].str = interned_str;
  *(SjHashedStr **)(m_anim + 0x138) = end + 1;
  *(uint32_t *)(comp + 0xa0) |= 0x80u;
  return 1;
}

__attribute__((target("no-sse")))
SJ_OPT_API void sj_anim_show_inline(uint8_t *comp, uint32_t hash)
{
  uint8_t *m_anim = *(uint8_t **)(comp + 0xf0);
  SjHashedStr *beg, *end;
  size_t n, lo = 0, hi, i;

  if (!m_anim) return;
  beg = *(SjHashedStr **)(m_anim + 0x130);
  end = *(SjHashedStr **)(m_anim + 0x138);
  n = (end > beg) ? (size_t)(end - beg) : 0;
  hi = n;

  while (lo < hi) {
    size_t mid = lo + ((hi - lo) >> 1);
    if (beg[mid].hash < hash)
      lo = mid + 1u;
    else
      hi = mid;
  }
  if (lo >= n || beg[lo].hash != hash)
    return; /* not hidden; dirty bit untouched */

  for (i = lo; i + 1u < n; i++) {
    uint64_t *dst = (uint64_t *)(void *)&beg[i];
    const uint64_t *src = (const uint64_t *)(const void *)&beg[i + 1u];
    dst[0] = src[0];
    dst[1] = src[1];
  }
  *(SjHashedStr **)(m_anim + 0x138) = end - 1;
  *(uint32_t *)(comp + 0xa0) |= 0x80u;
}

#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_DIRECT_CFUNC)

/* EntityProxy::Resolve() matching 0x1af2b0 / 0x1af770 / 0x1af5d0.
   Macro form ensures always-inline across both normal and target("no-sse") leaves. */
#define SJ_RESOLVE_ENTITY_PROXY(proxy_ptr, ent_out) do { \
  uint8_t *_p = (uint8_t *)(proxy_ptr); \
  uint8_t *_ent = *(uint8_t **)(_p + 0x00); \
  uint8_t *_sim = *(uint8_t **)(_p + 0x08); \
  if (_sim) { \
    uint32_t _step = *(const uint32_t *)(_sim + 0xa8); \
    if (_step > *(const uint32_t *)(_p + 0x14)) { \
      if (_ent && *(const uint32_t *)(_ent + 0x08) == *(const uint32_t *)(_p + 0x10)) { \
        *(uint32_t *)(_p + 0x14) = _step; \
      } else { \
        *(uint8_t **)(_p + 0x00) = NULL; \
        *(uint32_t *)(_p + 0x14) = *(const uint32_t *)(_sim + 0xa8); \
        _ent = NULL; \
      } \
    } \
  } \
  (ent_out) = _ent; \
} while (0)

/* ComponentProxy::Resolve() matching Transform/Physics/AnimState/Map.
   Macro form ensures always-inline across both normal and target("no-sse") leaves.
   Returns NULL WITHOUT mutating proxy on stale/invalid component so caller
   returns -1 and deopts cleanly to Klei's original warning + traceback path. */
#define SJ_RESOLVE_COMP_PROXY(proxy_ptr, comp_out) do { \
  uint8_t *_p = (uint8_t *)(proxy_ptr); \
  uint8_t *_comp = *(uint8_t **)(_p + 0x08); \
  if (_comp) { \
    uint8_t *_sim = *(uint8_t **)(_p + 0x10); \
    if (_sim) { \
      uint32_t _step = *(const uint32_t *)(_sim + 0xa8); \
      if (_step > *(const uint32_t *)(_p + 0x1c)) { \
        uint8_t *_owner = *(uint8_t **)(_comp + 0x18); \
        if (_owner && *(const uint32_t *)(_owner + 0x08) == *(const uint32_t *)(_p + 0x18)) { \
          *(uint32_t *)(_p + 0x1c) = _step; \
        } else { \
          _comp = NULL; \
        } \
      } \
    } \
  } \
  (comp_out) = _comp; \
} while (0)

static inline __attribute__((always_inline)) uint8_t *
sj_resolve_comp_proxy(uint8_t *proxy)
{
  uint8_t *comp;
  SJ_RESOLVE_COMP_PROXY(proxy, comp);
  return comp;
}

/* --- Transform (4 intrinsics) --- */

static int32_t sj_dir_transform_get_world_pos(void *proxy, double *out)
{
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  void *vfn;
  const float *pos;
  if (!comp) return -1;
  vfn = (*(void *const *const *)comp)[0xf8 / sizeof(void *)];
  if (vfn != (void *)(g_opt_pie + DST_OFF_DB_TRANSFORM_WPOS_VFN))
    return -1;
  pos = (const float *)(comp + 0x50);
  out[0] = (double)pos[0];
  out[1] = (double)pos[1];
  out[2] = (double)pos[2];
  return 0;
}

static int32_t sj_dir_transform_set_pos(void *proxy, double x, double y, double z)
{
  typedef void (*phys_setpos_fn)(void *phys, const float *pos, int flag);
  typedef void (*tr_setpos_fn)(void *comp, const float *pos);
  float fx = (float)x, fy = (float)y, fz = (float)z;
  uint8_t *comp;
  void *phys;
  float pos[3];
  if (!(fabsf(fx) <= FLT_MAX && fabsf(fy) <= FLT_MAX && fabsf(fz) <= FLT_MAX))
    return -1;
  comp = *(uint8_t **)((uint8_t *)proxy + 0x08);
  if (!comp) return -1;
  pos[0] = fx; pos[1] = fy; pos[2] = fz;
  phys = *(void **)(comp + 0x28);
  if (phys)
    ((phys_setpos_fn)(g_opt_pie + DST_OFF_DB_PHYS_SETPOS_FN))(phys, pos, 1);
  else
    ((tr_setpos_fn)(g_opt_pie + DST_OFF_DB_TRANSFORM_SETPOS_FN))(comp, pos);
  return 0;
}

static int32_t sj_dir_transform_get_rot(void *proxy, double *out)
{
  uint8_t *comp = *(uint8_t **)((uint8_t *)proxy + 0x08);
  float rad, deg2rad;
  if (!comp) return -1;
  rad = *(const float *)(comp + 0x88);
  deg2rad = *(const float *)(g_opt_pie + DST_OFF_DB_DEG2RAD_F32);
  out[0] = (double)(rad / deg2rad);
  return 1;
}

static int32_t sj_dir_transform_set_rot(void *proxy, double deg)
{
  typedef void (*tr_setrot_fn)(void *comp, int a, int b, float deg_f);
  uint8_t *comp = *(uint8_t **)((uint8_t *)proxy + 0x08);
  if (!comp) return -1;
  ((tr_setrot_fn)(g_opt_pie + DST_OFF_DB_TRANSFORM_SETROT_FN))(comp, 1, 1, (float)deg);
  return 0;
}

/* --- Entity (7 intrinsics; NOFPR leaves compiled strictly no-sse!) --- */

__attribute__((target("no-sse")))
static int32_t sj_dir_ent_has_tag(void *proxy, uint32_t hash)
{
  uint8_t *ent;
  uint32_t n, lo, hi;
  const uint32_t *base;
  SJ_RESOLVE_ENTITY_PROXY(proxy, ent);
  if (!ent) return 0;
  n = *(const uint32_t *)(ent + 0x160);
  if (n == 0) return 0;
  base = *(const uint32_t *const *)(ent + 0x150);
  lo = 0;
  hi = n;
  while (lo < hi) {
    uint32_t mid = lo + ((hi - lo) >> 1);
    if (base[mid] < hash)
      lo = mid + 1;
    else
      hi = mid;
  }
  return (lo < n && base[lo] == hash) ? 1 : 0;
}

static SjHsInternSlot g_hs_intern_cache[SJ_HS_INTERN_CACHE_SIZE];

static const char *sj_hs_intern_cached(uint32_t h, const char *s)
{
  typedef void (*hs_ctor_fn)(void *hs, const char *str);
  const char *cached;
  SjHashedStr hs;

  if (h == 0u)
    return *(const char *const *)(g_opt_pie + DST_OFF_DB_EMPTY_STR_PTR);
  cached = sj_hs_intern_cache_lookup(g_hs_intern_cache, h);
  if (cached)
    return cached;
  hs.hash = 0;
  hs.pad = 0;
  hs.str = *(const char *const *)(g_opt_pie + DST_OFF_DB_EMPTY_STR_PTR);
  ((hs_ctor_fn)(g_opt_pie + DST_OFF_DB_HASHSTR_CTOR_REG))(&hs, s);
  if (hs.hash == h && hs.str != NULL)
    sj_hs_intern_cache_store(g_hs_intern_cache, h, hs.str);
  return hs.str;
}

static int32_t sj_dir_ent_add_tag(void *proxy, const char *tag_str)
{
  typedef void (*hs_ctor_fn)(void *hs, const char *s);
  typedef void (*tagset_add_fn)(void *tagset, const void *hs);
  struct { uint32_t hash; uint32_t pad; const char *str; } hs;
  uint8_t *ent;
  uint32_t n, h;
  SJ_RESOLVE_ENTITY_PROXY(proxy, ent);
  if (!ent) return 0;

  h = sj_string_hash_fast(tag_str);
  n = *(const uint32_t *)(ent + 0x160);
  if (n > 0) {
    const uint32_t *base = *(const uint32_t *const *)(ent + 0x150);
    if (sj_tagset_contains_u32(base, n, h))
      return 0;
  }

  if (g_opt_addtag_fast) {
    /* Opt 49: Register in global StringTable ONLY on 2048-entry cache miss,
       then inline sorted SBO/heap insert (calling 0x3463f0 ONLY on spill/grow). */
    const char *istr = sj_hs_intern_cached(h, tag_str);
    if (!sj_tagset_try_insert_inline_u32(ent + 0x120, h)) {
      hs.hash = h;
      hs.pad = 0;
      hs.str = istr;
      ((tagset_add_fn)(g_opt_pie + DST_OFF_DB_TAGSET_ADD))(ent + 0x120, &hs);
    }
  } else {
    hs.hash = 0;
    hs.pad = 0;
    hs.str = *(const char *const *)(g_opt_pie + DST_OFF_DB_EMPTY_STR_PTR);
    ((hs_ctor_fn)(g_opt_pie + DST_OFF_DB_HASHSTR_CTOR_REG))(&hs, tag_str);
    ((tagset_add_fn)(g_opt_pie + DST_OFF_DB_TAGSET_ADD))(ent + 0x120, &hs);
  }
  *(uint64_t *)(ent + 0x100) = UINT64_MAX;
  *(uint64_t *)(ent + 0x108) = UINT64_MAX;
  return 0;
}

__attribute__((target("no-sse")))
static int32_t sj_dir_ent_remove_tag(void *proxy, uint32_t hash)
{
  uint8_t *ent;
  uint32_t n, lo, hi, i;
  uint32_t *base;
  SJ_RESOLVE_ENTITY_PROXY(proxy, ent);
  if (!ent) return 0;
  /* Opt 40B: Pure-GPR O(log N) binary search with early-exit when absent
     (eliminates 95%+ of SGTagsToEntTags RemoveTag calls in ~2ns, zero XMM). */
  n = *(const uint32_t *)(ent + 0x160);
  if (n == 0) return 0;
  base = *(uint32_t **)(ent + 0x150);
  lo = 0;
  hi = n;
  while (lo < hi) {
    uint32_t mid = lo + ((hi - lo) >> 1);
    if (base[mid] < hash)
      lo = mid + 1;
    else
      hi = mid;
  }
  if (lo >= n || base[lo] != hash)
    return 0;
  for (i = lo; i + 1u < n; i++)
    base[i] = base[i + 1u];
  *(uint32_t *)(ent + 0x160) = n - 1u;
  ent[0x168] = 1u;
  *(uint64_t *)(ent + 0x100) = UINT64_MAX;
  *(uint64_t *)(ent + 0x108) = UINT64_MAX;
  return 0;
}

__attribute__((target("no-sse")))
static int32_t sj_dir_ent_is_valid(void *proxy)
{
  uint8_t *ent;
  SJ_RESOLVE_ENTITY_PROXY(proxy, ent);
  if (!ent) return 0;
  return (ent[0x1f4] == 0) ? 1 : 0;
}

__attribute__((target("no-sse")))
static int32_t sj_dir_ent_is_visible(void *proxy)
{
  uint8_t *ent;
  SJ_RESOLVE_ENTITY_PROXY(proxy, ent);
  if (!ent) return 2; /* nil (Klei returns 0 Lua values on invalid entity) */
  return (ent[0xf8] != 0) ? 1 : 0;
}

__attribute__((target("no-sse")))
static int32_t sj_dir_ent_is_awake(void *proxy)
{
  uint8_t *ent;
  SJ_RESOLVE_ENTITY_PROXY(proxy, ent);
  if (!ent) return 0;
  return (ent[0x1ac] == 0) ? 1 : 0;
}

static int32_t sj_dir_ent_get_guid(void *proxy, double *out)
{
  uint8_t *ent;
  SJ_RESOLVE_ENTITY_PROXY(proxy, ent);
  if (!ent) return 0; /* nil */
  out[0] = (double)(*(const uint32_t *)(ent + 0x08));
  return 1;
}

__attribute__((target("no-sse")))
static int32_t sj_dir_ent_show(void *proxy)
{
  typedef void (*ent_setvis_fn)(void *ent, uint8_t vis);
  uint8_t *ent;
  SJ_RESOLVE_ENTITY_PROXY(proxy, ent);
  if (!ent) return 0;
  /* 0x1aa0e0 -> 0x1aa070 verified pure-GPR (0 XMM insns, 0 external calls). */
  ((ent_setvis_fn)(g_opt_pie + DST_OFF_DB_ENTITY_SETVIS_FN))(ent, 1);
  return 0;
}

__attribute__((target("no-sse")))
static int32_t sj_dir_ent_hide(void *proxy)
{
  typedef void (*ent_setvis_fn)(void *ent, uint8_t vis);
  uint8_t *ent;
  SJ_RESOLVE_ENTITY_PROXY(proxy, ent);
  if (!ent) return 0;
  ((ent_setvis_fn)(g_opt_pie + DST_OFF_DB_ENTITY_SETVIS_FN))(ent, 0);
  return 0;
}

static int32_t sj_dir_ent_set_pristine(void *proxy)
{
  uint8_t *ent;
  SJ_RESOLVE_ENTITY_PROXY(proxy, ent);
  if (!ent || *(void *const *)(ent + 0x1b8) == NULL) return 0;
  ((ent_void_fn)(g_opt_pie + DST_OFF_ENT_SET_PRISTINE))(ent);
  return 0;
}

/* --- TheSim (3 intrinsics) --- */

static double sj_dir_sim_get_tick(void *proxy)
{
  const uint8_t *sim = *(const uint8_t *const *)proxy;
  return (double)(*(const uint32_t *)(sim + 0xb8));
}

static double sj_dir_sim_get_step(void *proxy)
{
  const uint8_t *sim = *(const uint8_t *const *)proxy;
  return (double)(*(const uint32_t *)(sim + 0xa8));
}

static double sj_dir_sim_get_tick_time(void *proxy)
{
  (void)proxy;
  return *(const double *)(g_opt_pie + DST_OFF_DB_TICK_TIME_F64);
}

/* --- Physics (10 intrinsics) --- */

static int32_t sj_dir_phys_set_motor_vel(void *proxy, double x, double y, double z)
{
  typedef void (*phys_mvel_fn)(void *comp, const float *vel);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  float vel[3];
  if (!comp) return -1;
  vel[0] = (float)x; vel[1] = (float)y; vel[2] = (float)z;
  ((phys_mvel_fn)(g_opt_pie + DST_OFF_DB_PHYSICS_SETMVEL_FN))(comp, vel);
  return 0;
}

static int32_t sj_dir_phys_get_motor_speed(void *proxy, double *out)
{
  typedef float (*phys_mspd_fn)(void *comp);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  out[0] = (double)((phys_mspd_fn)(g_opt_pie + DST_OFF_DB_PHYSICS_GETMSPD_FN))(comp);
  return 1;
}

static int32_t sj_dir_phys_set_coll_mask(void *proxy, int32_t mask)
{
  typedef void (*phys_setcmask_fn)(void *comp, int16_t mask);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((phys_setcmask_fn)(g_opt_pie + DST_OFF_DB_PHYSICS_SETCMASK_FN))(comp, (int16_t)mask);
  return 0;
}

static int32_t sj_dir_phys_collides_with(void *proxy, int32_t mask)
{
  typedef void (*phys_setcmask_fn)(void *comp, int16_t mask);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  uint16_t cur;
  if (!comp) return -1;
  cur = *(const uint16_t *)(comp + 0xac);
  ((phys_setcmask_fn)(g_opt_pie + DST_OFF_DB_PHYSICS_SETCMASK_FN))(
      comp, (int16_t)(uint16_t)(cur | (uint16_t)mask));
  return 0;
}

static int32_t sj_dir_phys_clear_collides_with(void *proxy, int32_t mask)
{
  typedef void (*phys_setcmask_fn)(void *comp, int16_t mask);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  uint16_t cur;
  if (!comp) return -1;
  cur = *(const uint16_t *)(comp + 0xac);
  ((phys_setcmask_fn)(g_opt_pie + DST_OFF_DB_PHYSICS_SETCMASK_FN))(
      comp, (int16_t)(uint16_t)(cur & (uint16_t)(~mask)));
  return 0;
}

static int32_t sj_dir_phys_clear_coll_mask(void *proxy)
{
  typedef void (*phys_setcmask_fn)(void *comp, int16_t mask);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((phys_setcmask_fn)(g_opt_pie + DST_OFF_DB_PHYSICS_SETCMASK_FN))(comp, 0);
  return 0;
}

static int32_t sj_dir_phys_stop(void *proxy)
{
  typedef void (*phys_void_fn)(void *comp);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((phys_void_fn)(g_opt_pie + DST_OFF_DB_PHYSICS_STOP_FN))(comp);
  return 0;
}

static int32_t sj_dir_phys_set_motor_vel_override(void *proxy, double x,
                                                  double y, double z)
{
  typedef void (*phys_mvel_fn)(void *comp, const float *vel);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  float vel[3];
  if (!comp) return -1;
  vel[0] = (float)x; vel[1] = (float)y; vel[2] = (float)z;
  ((phys_mvel_fn)(g_opt_pie + DST_OFF_DB_PHYSICS_SETMVELOVR_FN))(comp, vel);
  return 0;
}

static int32_t sj_dir_phys_clear_motor_vel_override(void *proxy)
{
  typedef void (*phys_void_fn)(void *comp);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((phys_void_fn)(g_opt_pie + DST_OFF_DB_PHYSICS_CLRMVELOVR_FN))(comp);
  return 0;
}

static int32_t sj_dir_phys_teleport(void *proxy, double x, double y, double z)
{
  typedef void (*phys_setpos_fn)(void *phys, const float *pos, int flag);
  typedef void (*phys_void_fn)(void *comp);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  float pos[3];
  if (!comp) return -1;
  pos[0] = (float)x; pos[1] = (float)y; pos[2] = (float)z;
  ((phys_setpos_fn)(g_opt_pie + DST_OFF_DB_PHYS_SETPOS_FN))(comp, pos, 1);
  ((phys_void_fn)(g_opt_pie + DST_OFF_DB_PHYSICS_TELEPOST_FN))(comp);
  return 0;
}

/* --- AnimState (2 intrinsics) --- */

__attribute__((target("no-sse")))
static int32_t sj_dir_anim_is_current_animation(void *proxy, uint32_t hash)
{
  uint8_t *comp;
  SJ_RESOLVE_COMP_PROXY(proxy, comp);
  if (!comp) return -1;
  return (*(const uint32_t *)(comp + 0x30) == hash) ? 1 : 0;
}

static int32_t sj_dir_anim_done(void *proxy)
{
  typedef uint8_t (*anim_done_fn)(void *comp);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  return ((anim_done_fn)(g_opt_pie + DST_OFF_DB_ANIM_ANIMDONE_FN))(comp) ? 1 : 0;
}

/* --- Map (2 intrinsics) --- */

static double sj_dir_map_get_tile_at_point(void *proxy, double x, double y, double z)
{
  typedef uint16_t (*map_tile_fn)(void *map, const float *pos);
  uint8_t *map = *(uint8_t **)((uint8_t *)proxy + 0x08);
  float pos[3];
  if (!map) return 0.0;
  pos[0] = (float)x; pos[1] = (float)y; pos[2] = (float)z;
  return (double)((map_tile_fn)(g_opt_pie + DST_OFF_DB_MAP_GETTILEATPT_FN))(map, pos);
}

static int32_t sj_dir_map_is_visual_ground_at_point(void *proxy, double x,
                                                    double y, double z)
{
  typedef uint8_t (*map_visgnd_fn)(void *map, const float *pos);
  uint8_t *map = sj_resolve_comp_proxy((uint8_t *)proxy);
  float pos[3];
  if (!map) return -1;
  pos[0] = (float)x; pos[1] = (float)y; pos[2] = (float)z;
  return ((map_visgnd_fn)(g_opt_pie + DST_OFF_DB_MAP_ISVISGNDATPT_FN))(map, pos) ? 1 : 0;
}

/* --- Scalar net_* (10 value() + 10 set() = 20 intrinsics) --- */

static inline void sj_nv_push_dirty_vec(void **owner_slot)
{
  typedef void (*vec_realloc_ins_fn)(void *vec, void **pos, void **val_ptr);
  void **vec = (void **)(g_opt_pie + DST_OFF_DIRTY_NV_VEC_BEGIN);
  void **finish = (void **)vec[1];
  void **end_cap = (void **)vec[2];
  if (finish != end_cap) {
    *finish = *owner_slot;
    vec[1] = (void *)(finish + 1);
  } else {
    ((vec_realloc_ins_fn)(g_opt_pie + DST_OFF_DIRTY_NV_VEC_REALLOC))(
        (void *)vec, finish, owner_slot);
  }
}

static void sj_nv_mark_dirty_and_queue(uint8_t *nv)
{
  uint8_t *owner = *(uint8_t **)(nv + 0x30);
  /* Opt 47A: Eventless NetVars (event_name.len == 0) only need replication bits
     (0x02 | 0x08) and owner[0x1a9] |= 0x02; skip bit 0x01, dirty_nv_vec push,
     lazy SjEntNetCache allocation, and ev_dirty_list completely! */
  if (g_opt_netvar_on && g_opt_netvar_evfast && !sj_nv_has_event_name(nv)) {
    nv[0x08] = 0x0au;
    if (!owner) return;
    owner[0x1a9] |= 0x02u;
    {
      SjEntNetCache *c = sj_ent_cache_get(owner, 0);
      if (c) sj_ent_cache_on_set(c, nv);
    }
    return;
  }
  nv[0x08] = 0x0bu;
  if (g_opt_netvar_on) {
    if (!owner) return;
    owner[0x1a9] |= 0x02u;
    SjEntNetCache *c = sj_ent_cache_get(owner, 1);
    if (c) {
      if (!c->in_wall_queue) {
        sj_nv_push_dirty_vec((void **)(nv + 0x30));
        c->in_wall_queue = 1;
      }
      sj_ent_cache_on_set(c, nv);
    } else {
      sj_nv_push_dirty_vec((void **)(nv + 0x30));
    }
  } else {
    sj_nv_push_dirty_vec((void **)(nv + 0x30));
  }
}

static double sj_dir_nv_float_val(void *nv)
{
  return (double)(*(const float *)((const uint8_t *)nv + 0x38));
}

static int32_t sj_dir_nv_float_set(void *nv, double v)
{
  uint8_t *n = (uint8_t *)nv;
  float fv, old;
  if (*(const uintptr_t *)n != g_opt_pie + DST_OFF_NV_VTBL_FLOAT)
    return -1;
  fv = (float)v;
  old = *(const float *)(n + 0x38);
  if (!(fv == old)) {
    *(float *)(n + 0x38) = fv;
    sj_nv_mark_dirty_and_queue(n);
  } else if (n[0x08] & 0x04u) {
    sj_nv_mark_dirty_and_queue(n);
  }
  return 0;
}

static double sj_dir_nv_u8_val(void *nv)
{
  return (double)(*(const uint8_t *)((const uint8_t *)nv + 0x38));
}

static int32_t sj_dir_nv_byte_set(void *nv, double v)
{
  uint8_t *n = (uint8_t *)nv;
  uint8_t val;
  if (*(const uintptr_t *)n != g_opt_pie + DST_OFF_NV_VTBL_BYTE)
    return -1;
  val = (uint8_t)(int32_t)v;
  if (n[0x38] != val) {
    n[0x38] = val;
    sj_nv_mark_dirty_and_queue(n);
  } else if (n[0x08] & 0x04u) {
    sj_nv_mark_dirty_and_queue(n);
  }
  return 0;
}

static int32_t sj_dir_nv_tinybyte_set(void *nv, double v)
{
  uint8_t *n = (uint8_t *)nv;
  uint8_t val;
  if (*(const uintptr_t *)n != g_opt_pie + DST_OFF_NV_VTBL_TINYBYTE)
    return -1;
  val = (uint8_t)(int32_t)v;
  if (n[0x38] != val) {
    n[0x38] = val;
    sj_nv_mark_dirty_and_queue(n);
  } else if (n[0x08] & 0x04u) {
    sj_nv_mark_dirty_and_queue(n);
  }
  return 0;
}

static int32_t sj_dir_nv_smallbyte_set(void *nv, double v)
{
  uint8_t *n = (uint8_t *)nv;
  uint8_t val;
  if (*(const uintptr_t *)n != g_opt_pie + DST_OFF_NV_VTBL_SMALLBYTE)
    return -1;
  val = (uint8_t)(int32_t)v;
  if (n[0x38] != val) {
    n[0x38] = val;
    sj_nv_mark_dirty_and_queue(n);
  } else if (n[0x08] & 0x04u) {
    sj_nv_mark_dirty_and_queue(n);
  }
  return 0;
}

static double sj_dir_nv_shortint_val(void *nv)
{
  return (double)(*(const int16_t *)((const uint8_t *)nv + 0x38));
}

static int32_t sj_dir_nv_shortint_set(void *nv, double v)
{
  uint8_t *n = (uint8_t *)nv;
  int16_t val;
  if (*(const uintptr_t *)n != g_opt_pie + DST_OFF_NV_VTBL_SHORTINT)
    return -1;
  val = (int16_t)(int32_t)v;
  if (*(const int16_t *)(n + 0x38) != val) {
    *(int16_t *)(n + 0x38) = val;
    sj_nv_mark_dirty_and_queue(n);
  } else if (n[0x08] & 0x04u) {
    sj_nv_mark_dirty_and_queue(n);
  }
  return 0;
}

static double sj_dir_nv_ushortint_val(void *nv)
{
  return (double)(*(const uint16_t *)((const uint8_t *)nv + 0x38));
}

static int32_t sj_dir_nv_ushortint_set(void *nv, double v)
{
  uint8_t *n = (uint8_t *)nv;
  uint16_t val;
  if (*(const uintptr_t *)n != g_opt_pie + DST_OFF_NV_VTBL_USHORTINT)
    return -1;
  val = (uint16_t)(int32_t)v;
  if (*(const uint16_t *)(n + 0x38) != val) {
    *(uint16_t *)(n + 0x38) = val;
    sj_nv_mark_dirty_and_queue(n);
  } else if (n[0x08] & 0x04u) {
    sj_nv_mark_dirty_and_queue(n);
  }
  return 0;
}

static double sj_dir_nv_int_val(void *nv)
{
  return (double)(*(const int32_t *)((const uint8_t *)nv + 0x38));
}

static int32_t sj_dir_nv_int_set(void *nv, double v)
{
  uint8_t *n = (uint8_t *)nv;
  int32_t val;
  if (*(const uintptr_t *)n != g_opt_pie + DST_OFF_NV_VTBL_INT)
    return -1;
  val = (int32_t)v;
  if (*(const int32_t *)(n + 0x38) != val) {
    *(int32_t *)(n + 0x38) = val;
    sj_nv_mark_dirty_and_queue(n);
  } else if (n[0x08] & 0x04u) {
    sj_nv_mark_dirty_and_queue(n);
  }
  return 0;
}

static double sj_dir_nv_u32_val(void *nv)
{
  return (double)(*(const uint32_t *)((const uint8_t *)nv + 0x38));
}

static int32_t sj_dir_nv_uint_set(void *nv, double v)
{
  uint8_t *n = (uint8_t *)nv;
  uint32_t val;
  if (*(const uintptr_t *)n != g_opt_pie + DST_OFF_NV_VTBL_UINT)
    return -1;
  val = (uint32_t)(int64_t)v;
  if (*(const uint32_t *)(n + 0x38) != val) {
    *(uint32_t *)(n + 0x38) = val;
    sj_nv_mark_dirty_and_queue(n);
  } else if (n[0x08] & 0x04u) {
    sj_nv_mark_dirty_and_queue(n);
  }
  return 0;
}

__attribute__((target("no-sse")))
static int32_t sj_dir_nv_bool_val(void *nv)
{
  const uint8_t *n = (const uint8_t *)nv;
  if (*(const uintptr_t *)n != g_opt_pie + DST_OFF_NV_VTBL_BOOL)
    return -1;
  return (n[0x38] != 0) ? 1 : 0;
}

static int32_t sj_dir_nv_bool_set(void *nv, int32_t b)
{
  uint8_t *n = (uint8_t *)nv;
  uint8_t val;
  if (*(const uintptr_t *)n != g_opt_pie + DST_OFF_NV_VTBL_BOOL)
    return -1;
  val = (b != 0) ? 1u : 0u;
  if (n[0x38] != val) {
    n[0x38] = val;
    sj_nv_mark_dirty_and_queue(n);
  } else if (n[0x08] & 0x04u) {
    sj_nv_mark_dirty_and_queue(n);
  }
  return 0;
}

static int32_t sj_dir_nv_hash_set(void *nv, uint32_t hash)
{
  uint8_t *n = (uint8_t *)nv;
  if (*(const uintptr_t *)n != g_opt_pie + DST_OFF_NV_VTBL_HASH)
    return -1;
  if (*(const uint32_t *)(n + 0x38) != hash) {
    *(uint32_t *)(n + 0x38) = hash;
    *(uint32_t *)(n + 0x3c) = 0u;
    *(uint64_t *)(n + 0x40) = 0ULL;
    sj_nv_mark_dirty_and_queue(n);
  } else if (n[0x08] & 0x04u) {
    sj_nv_mark_dirty_and_queue(n);
  }
  return 0;
}

/* --- Opt 39B: Direct-Bridge Scalar net_*:set_local(v) (+10 intrinsics) --- */

static inline void sj_nv_mark_set_local(uint8_t *n)
{
  uint8_t *owner;
  if (n[0x08] != 0x0bu)
    n[0x08] |= 0x0cu;
  owner = *(uint8_t **)(n + 0x30);
  if (owner && g_opt_netvar_on) {
    owner[0x1a8] |= 0x02u;
    SjEntNetCache *c = sj_ent_cache_get(owner, 0);
    if (c) sj_ent_cache_on_set_local(c, n);
  }
}

static int32_t sj_dir_nv_float_set_local(void *nv, double v)
{
  uint8_t *n = (uint8_t *)nv;
  if (*(const uintptr_t *)n != g_opt_pie + DST_OFF_NV_VTBL_FLOAT)
    return -1;
  *(float *)(n + 0x38) = (float)v;
  sj_nv_mark_set_local(n);
  return 0;
}

static int32_t sj_dir_nv_byte_set_local(void *nv, double v)
{
  uint8_t *n = (uint8_t *)nv;
  if (*(const uintptr_t *)n != g_opt_pie + DST_OFF_NV_VTBL_BYTE)
    return -1;
  n[0x38] = (uint8_t)(int32_t)v;
  sj_nv_mark_set_local(n);
  return 0;
}

static int32_t sj_dir_nv_tinybyte_set_local(void *nv, double v)
{
  uint8_t *n = (uint8_t *)nv;
  if (*(const uintptr_t *)n != g_opt_pie + DST_OFF_NV_VTBL_TINYBYTE)
    return -1;
  n[0x38] = (uint8_t)(int32_t)v;
  sj_nv_mark_set_local(n);
  return 0;
}

static int32_t sj_dir_nv_smallbyte_set_local(void *nv, double v)
{
  uint8_t *n = (uint8_t *)nv;
  if (*(const uintptr_t *)n != g_opt_pie + DST_OFF_NV_VTBL_SMALLBYTE)
    return -1;
  n[0x38] = (uint8_t)(int32_t)v;
  sj_nv_mark_set_local(n);
  return 0;
}

static int32_t sj_dir_nv_shortint_set_local(void *nv, double v)
{
  uint8_t *n = (uint8_t *)nv;
  if (*(const uintptr_t *)n != g_opt_pie + DST_OFF_NV_VTBL_SHORTINT)
    return -1;
  *(int16_t *)(n + 0x38) = (int16_t)(int32_t)v;
  sj_nv_mark_set_local(n);
  return 0;
}

static int32_t sj_dir_nv_ushortint_set_local(void *nv, double v)
{
  uint8_t *n = (uint8_t *)nv;
  if (*(const uintptr_t *)n != g_opt_pie + DST_OFF_NV_VTBL_USHORTINT)
    return -1;
  *(uint16_t *)(n + 0x38) = (uint16_t)(int32_t)v;
  sj_nv_mark_set_local(n);
  return 0;
}

static int32_t sj_dir_nv_int_set_local(void *nv, double v)
{
  uint8_t *n = (uint8_t *)nv;
  if (*(const uintptr_t *)n != g_opt_pie + DST_OFF_NV_VTBL_INT)
    return -1;
  *(int32_t *)(n + 0x38) = (int32_t)v;
  sj_nv_mark_set_local(n);
  return 0;
}

static int32_t sj_dir_nv_uint_set_local(void *nv, double v)
{
  uint8_t *n = (uint8_t *)nv;
  if (*(const uintptr_t *)n != g_opt_pie + DST_OFF_NV_VTBL_UINT)
    return -1;
  *(uint32_t *)(n + 0x38) = (uint32_t)(int64_t)v;
  sj_nv_mark_set_local(n);
  return 0;
}

static int32_t sj_dir_nv_bool_set_local(void *nv, int32_t b)
{
  uint8_t *n = (uint8_t *)nv;
  if (*(const uintptr_t *)n != g_opt_pie + DST_OFF_NV_VTBL_BOOL)
    return -1;
  n[0x38] = (b != 0) ? 1u : 0u;
  sj_nv_mark_set_local(n);
  return 0;
}

static int32_t sj_dir_nv_hash_set_local(void *nv, uint32_t hash)
{
  uint8_t *n = (uint8_t *)nv;
  if (*(const uintptr_t *)n != g_opt_pie + DST_OFF_NV_VTBL_HASH)
    return -1;
  *(uint32_t *)(n + 0x38) = hash;
  *(uint32_t *)(n + 0x3c) = 0u;
  *(uint64_t *)(n + 0x40) = 0ULL;
  sj_nv_mark_set_local(n);
  return 0;
}

/* --- Opt 27: Direct-Bridge Round 2 (+42 Verified Leaf Intrinsics) --- */

/* SjHashedStr defined above for unit-testable Opt 50B kernels. */

/* Transform (+6) */
static int32_t sj_dir_transform_set_scale(void *proxy, double sx, double sy, double sz)
{
  typedef void (*tr_setscale_fn)(void *comp, const float *sc);
  uint8_t *comp = *(uint8_t **)((uint8_t *)proxy + 0x08);
  float sc[3];
  if (!comp) return -1;
  sc[0] = (float)sx; sc[1] = (float)sy; sc[2] = (float)sz;
  ((tr_setscale_fn)(g_opt_pie + DST_OFF_DB_TRANSFORM_SETSCALE_FN))(comp, sc);
  return 0;
}

static int32_t sj_dir_transform_set_faced_impl(void *proxy, int faced)
{
  typedef void (*tr_setfaced_fn)(void *comp, int faced, int flag);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((tr_setfaced_fn)(g_opt_pie + DST_OFF_DB_TRANSFORM_SETFACED_FN))(comp, faced, 0);
  return 0;
}

static int32_t sj_dir_transform_set_nofaced(void *proxy)    { return sj_dir_transform_set_faced_impl(proxy, 4); }
static int32_t sj_dir_transform_set_twofaced(void *proxy)   { return sj_dir_transform_set_faced_impl(proxy, 0); }
static int32_t sj_dir_transform_set_fourfaced(void *proxy)  { return sj_dir_transform_set_faced_impl(proxy, 1); }
static int32_t sj_dir_transform_set_sixfaced(void *proxy)   { return sj_dir_transform_set_faced_impl(proxy, 2); }
static int32_t sj_dir_transform_set_eightfaced(void *proxy) { return sj_dir_transform_set_faced_impl(proxy, 3); }

/* Physics (+6; SetActive & SetDontRemoveOnSleep intentionally excluded — they can invoke Lua OnPhysicsWake) */
static int32_t sj_dir_phys_get_radius(void *proxy, double *out)
{
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  out[0] = (double)(*(const float *)(comp + 0x30));
  return 1;
}

static int32_t sj_dir_phys_set_mass(void *proxy, double mass)
{
  typedef void (*phys_setf_fn)(void *comp, float v);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((phys_setf_fn)(g_opt_pie + DST_OFF_DB_PHYSICS_SETMASS_FN))(comp, (float)mass);
  return 0;
}

static int32_t sj_dir_phys_set_cgroup(void *proxy, int32_t grp)
{
  typedef void (*phys_seti_fn)(void *comp, int v);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((phys_seti_fn)(g_opt_pie + DST_OFF_DB_PHYSICS_SETCGROUP_FN))(comp, (int)(int16_t)grp);
  return 0;
}

static int32_t sj_dir_phys_set_friction(void *proxy, double v)
{
  typedef void (*phys_setf_fn)(void *comp, float v);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((phys_setf_fn)(g_opt_pie + DST_OFF_DB_PHYSICS_SETFRIC_FN))(comp, (float)v);
  return 0;
}

static int32_t sj_dir_phys_set_restitution(void *proxy, double v)
{
  typedef void (*phys_setf_fn)(void *comp, float v);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((phys_setf_fn)(g_opt_pie + DST_OFF_DB_PHYSICS_SETREST_FN))(comp, (float)v);
  return 0;
}

static int32_t sj_dir_phys_set_damping(void *proxy, double v)
{
  typedef void (*phys_setf_fn)(void *comp, float v);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((phys_setf_fn)(g_opt_pie + DST_OFF_DB_PHYSICS_SETDAMP_FN))(comp, (float)v);
  return 0;
}

/* AnimState (+18) */
static int32_t sj_dir_anim_play_anim1(void *proxy, uint32_t hash)
{
  typedef void (*anim_play_fn)(void *comp, const SjHashedStr *hs, int loop);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  SjHashedStr hs;
  if (!comp) return -1;
  hs.hash = hash; hs.pad = 0; hs.str = NULL;
  ((anim_play_fn)(g_opt_pie + DST_OFF_DB_ANIM_PLAYANIM_FN))(comp, &hs, 0);
  return 0;
}

static int32_t sj_dir_anim_push_anim2(void *proxy, uint32_t hash, int32_t loop)
{
  typedef void (*anim_push_fn)(void *comp, const SjHashedStr *hs, int loop);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  SjHashedStr hs;
  if (!comp) return -1;
  hs.hash = hash; hs.pad = 0; hs.str = NULL;
  ((anim_push_fn)(g_opt_pie + DST_OFF_DB_ANIM_PUSHANIM_FN))(comp, &hs, loop ? 1 : 0);
  return 0;
}

static int32_t sj_dir_anim_set_build(void *proxy, uint32_t hash)
{
  typedef void (*anim_hs_fn)(void *comp, const SjHashedStr *hs);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  SjHashedStr hs;
  if (!comp) return -1;
  hs.hash = hash; hs.pad = 0; hs.str = NULL;
  ((anim_hs_fn)(g_opt_pie + DST_OFF_DB_ANIM_SETBUILD_FN))(comp, &hs);
  return 0;
}

static int32_t sj_dir_anim_set_bank(void *proxy, uint32_t hash)
{
  typedef void (*anim_hs_fn)(void *comp, const SjHashedStr *hs);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  SjHashedStr hs;
  if (!comp) return -1;
  hs.hash = hash; hs.pad = 0; hs.str = NULL;
  ((anim_hs_fn)(g_opt_pie + DST_OFF_DB_ANIM_SETBANK_FN))(comp, &hs);
  return 0;
}

static int32_t sj_dir_anim_set_layer(void *proxy, int32_t layer)
{
  typedef void (*anim_seti_fn)(void *comp, int64_t v);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((anim_seti_fn)(g_opt_pie + DST_OFF_DB_ANIM_SETLAYER_FN))(comp, (int64_t)layer);
  return 0;
}

static int32_t sj_dir_anim_pause(void *proxy)
{
  typedef void (*anim_pause_fn)(void *comp, int pause);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((anim_pause_fn)(g_opt_pie + DST_OFF_DB_ANIM_PAUSERES_FN))(comp, 1);
  return 0;
}

static int32_t sj_dir_anim_resume(void *proxy)
{
  typedef void (*anim_pause_fn)(void *comp, int pause);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((anim_pause_fn)(g_opt_pie + DST_OFF_DB_ANIM_PAUSERES_FN))(comp, 0);
  return 0;
}

static int32_t sj_dir_anim_set_percent(void *proxy, const char *anim_str, double pct)
{
  typedef void (*anim_pct_fn)(void *comp, const SjHashedStr *hs, float pct);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  SjHashedStr hs;
  if (!comp) return -1;
  hs.hash = sj_string_hash_fast(anim_str); hs.pad = 0; hs.str = NULL;
  ((anim_pct_fn)(g_opt_pie + DST_OFF_DB_ANIM_SETPERCENT_FN))(comp, &hs, (float)pct);
  return 0;
}

static int32_t sj_dir_anim_set_time(void *proxy, double t)
{
  typedef void (*anim_setf_fn)(void *comp, float v);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((anim_setf_fn)(g_opt_pie + DST_OFF_DB_ANIM_SETTIME_FN))(comp, (float)t);
  return 0;
}

static int32_t sj_dir_anim_set_dt_mult(void *proxy, double m)
{
  typedef void (*anim_setf_fn)(void *comp, float v);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((anim_setf_fn)(g_opt_pie + DST_OFF_DB_ANIM_SETDTMUL_FN))(comp, (float)m);
  return 0;
}

static int32_t sj_dir_anim_override_symbol(void *proxy, const char *sym,
                                           const char *build, const char *new_sym)
{
  typedef void (*anim_ovr_fn)(void *comp, const SjHashedStr *s1,
                              const SjHashedStr *s2, const SjHashedStr *s3);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  SjHashedStr hs1, hs2, hs3;
  if (!comp) return -1;
  hs1.hash = sj_string_hash_fast(sym); hs1.pad = 0; hs1.str = NULL;
  hs2.hash = sj_string_hash_fast(build); hs2.pad = 0; hs2.str = NULL;
  hs3.hash = sj_string_hash_fast(new_sym); hs3.pad = 0; hs3.str = NULL;
  ((anim_ovr_fn)(g_opt_pie + DST_OFF_DB_ANIM_OVRSYM_FN))(comp, &hs1, &hs2, &hs3);
  return 0;
}

static int32_t sj_dir_anim_clear_override_symbol(void *proxy, const char *sym)
{
  typedef void (*anim_hs_fn)(void *comp, const SjHashedStr *hs);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  SjHashedStr hs;
  if (!comp) return -1;
  hs.hash = sj_string_hash_fast(sym); hs.pad = 0; hs.str = NULL;
  ((anim_hs_fn)(g_opt_pie + DST_OFF_DB_ANIM_CLROVRSYM_FN))(comp, &hs);
  return 0;
}

static int32_t sj_dir_anim_set_final_offset(void *proxy, int32_t ofs)
{
  typedef void (*anim_seti_fn)(void *comp, int v);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((anim_seti_fn)(g_opt_pie + DST_OFF_DB_ANIM_SETFINOFS_FN))(
      comp, sj_dir_clamp_final_offset(ofs));
  return 0;
}

static int32_t sj_dir_anim_set_sort_order(void *proxy, int32_t ord)
{
  typedef void (*anim_seti_fn)(void *comp, int v);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((anim_seti_fn)(g_opt_pie + DST_OFF_DB_ANIM_SETSORTORD_FN))(
      comp, sj_dir_clamp_sort_order(ord));
  return 0;
}

static int32_t sj_dir_anim_set_orientation1(void *proxy, int32_t orient)
{
  typedef void (*anim_orient_fn)(void *comp, int orient, float angle);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((anim_orient_fn)(g_opt_pie + DST_OFF_DB_ANIM_SETORIENT_FN))(comp, orient, 0.0f);
  return 0;
}

static int32_t sj_dir_anim_clear_bloom(void *proxy)
{
  typedef void (*anim_bloom_fn)(void *comp, const char *handle);
  uint8_t *comp = *(uint8_t **)((uint8_t *)proxy + 0x08);
  if (!comp) return -1;
  ((anim_bloom_fn)(g_opt_pie + DST_OFF_DB_ANIM_SETBLOOM_FN))(comp, NULL);
  return 0;
}

static int32_t sj_dir_anim_set_bloom(void *proxy, const char *handle)
{
  typedef void (*anim_bloom_fn)(void *comp, const char *handle);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((anim_bloom_fn)(g_opt_pie + DST_OFF_DB_ANIM_SETBLOOM_FN))(comp, handle);
  return 0;
}

static int32_t sj_dir_anim_set_haunted(void *proxy, int32_t haunted)
{
  typedef void (*anim_setf_fn)(void *comp, float v);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((anim_setf_fn)(g_opt_pie + DST_OFF_DB_ANIM_SETHAUNT_FN))(comp, haunted ? 1.0f : 0.0f);
  return 0;
}

/* SoundEmitter (+3) */
static int32_t sj_dir_sound_play1(void *proxy, const char *ev_str)
{
  typedef void (*snd_play1_fn)(void *comp, const char *ev, void *unused,
                               int no_auto_kill, float vol);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((snd_play1_fn)(g_opt_pie + DST_OFF_DB_SOUND_PLAY1_FN))(comp, ev_str, NULL, 0, 1.0f);
  return 0;
}

static int32_t sj_dir_sound_kill(void *proxy, const char *name)
{
  typedef void (*snd_kill_fn)(void *comp, const SjHashedStr *hs);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  SjHashedStr hs;
  if (!comp) return -1;
  hs.hash = sj_string_hash_fast(name); hs.pad = 0; hs.str = NULL;
  ((snd_kill_fn)(g_opt_pie + DST_OFF_DB_SOUND_KILL_FN))(comp, &hs);
  return 0;
}

static int32_t sj_dir_sound_kill_all(void *proxy)
{
  typedef void (*snd_void_fn)(void *comp);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((snd_void_fn)(g_opt_pie + DST_OFF_DB_SOUND_KILLALL_FN))(comp);
  return 0;
}

/* DynamicShadow (+2; SetSize & Enable both inlined) */
static int32_t sj_dir_dynshadow_set_size(void *proxy, double w, double h)
{
  typedef void (*ds_size_fn)(void *comp, float w, float h);
  uint8_t *comp = *(uint8_t **)((uint8_t *)proxy + 0x08);
  if (!comp) return -1;
  if (g_opt_spawn_c_direct) {
    sj_dynshadow_set_size_raw(comp, (float)w, (float)h);
  } else {
    ((ds_size_fn)(g_opt_pie + DST_OFF_DB_DYNSHAD_SETSIZE_FN))(comp, (float)w, (float)h);
  }
  return 0;
}

__attribute__((target("no-sse")))
static int32_t sj_dir_dynshadow_enable(void *proxy, int32_t en)
{
  uint8_t *comp = *(uint8_t **)((uint8_t *)proxy + 0x08);
  if (!comp) return -1;
  sj_dynshadow_enable_raw(comp, en);
  return 0;
}

/* Light (+5) */
static int32_t sj_dir_light_enable(void *proxy, int32_t en)
{
  typedef void (*light_en_fn)(void *comp, uint8_t en);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((light_en_fn)(g_opt_pie + DST_OFF_DB_LIGHT_ENABLE_FN))(comp, (uint8_t)(en ? 1 : 0));
  return 0;
}

static int32_t sj_dir_light_set_radius(void *proxy, double r)
{
  typedef void (*light_setf_fn)(void *comp, float v);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((light_setf_fn)(g_opt_pie + DST_OFF_DB_LIGHT_SETRADIUS_FN))(comp, (float)r);
  return 0;
}

static int32_t sj_dir_light_set_falloff(void *proxy, double f)
{
  typedef void (*light_setf_fn)(void *comp, float v);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((light_setf_fn)(g_opt_pie + DST_OFF_DB_LIGHT_SETFALLOFF_FN))(comp, (float)f);
  return 0;
}

static int32_t sj_dir_light_set_intensity(void *proxy, double v)
{
  typedef void (*light_setf_fn)(void *comp, float v);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((light_setf_fn)(g_opt_pie + DST_OFF_DB_LIGHT_SETINTENS_FN))(comp, (float)v);
  return 0;
}

static int32_t sj_dir_light_set_colour(void *proxy, double r, double g, double b)
{
  typedef void (*light_col_fn)(void *comp, const uint8_t *rgba);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  uint8_t rgba[4];
  if (!comp) return -1;
  rgba[0] = sj_dir_light_colour_byte(r);
  rgba[1] = sj_dir_light_colour_byte(g);
  rgba[2] = sj_dir_light_colour_byte(b);
  rgba[3] = 0xffu;
  ((light_col_fn)(g_opt_pie + DST_OFF_DB_LIGHT_SETCOLOUR_FN))(comp, rgba);
  return 0;
}

/* MiniMapEntity (+2; SetPriority is inlined pure-GPR NOFPRCLOBBER leaf) */
static int32_t sj_dir_minimap_set_icon(void *proxy, const char *icon)
{
  typedef void (*mm_icon_fn)(void *comp, const char *icon);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((mm_icon_fn)(g_opt_pie + DST_OFF_DB_MINIMAP_SETICON_FN))(comp, icon);
  return 0;
}

__attribute__((target("no-sse")))
static int32_t sj_dir_minimap_set_priority(void *proxy, int32_t prio)
{
  uint8_t *comp = *(uint8_t **)((uint8_t *)proxy + 0x08);
  uint8_t p = (uint8_t)(int8_t)prio;
  if (!comp) return -1;
  /* Exact match to 0x0dcf20: if (comp[0x20] != p) { comp[0x3a] |= 8; comp[0x20] = p; } */
  if (comp[0x20] != p) {
    comp[0x3a] |= 0x08u;
    comp[0x20] = p;
  }
  return 0;
}

/* --- Opt 35: Direct-Bridge Round 3 (+37 Verified Leaf Intrinsics: 93 -> 130) --- */

/* Entity (+5; SetCanSleep / SetInLimbo / SetClickable are pure-GPR NOFPRCLOBBER) */
__attribute__((target("no-sse")))
static int32_t sj_dir_ent_set_can_sleep(void *proxy, int32_t v)
{
  uint8_t *e;
  SJ_RESOLVE_ENTITY_PROXY(proxy, e);
  if (e)
    e[0x1ae] = v ? e[0x1b3] : 0u;
  return 0;
}

__attribute__((target("no-sse")))
static int32_t sj_dir_ent_set_in_limbo(void *proxy, int32_t v)
{
  uint8_t *e;
  SJ_RESOLVE_ENTITY_PROXY(proxy, e);
  if (e)
    e[0x1b0] = v ? 1u : 0u;
  return 0;
}

__attribute__((target("no-sse")))
static int32_t sj_dir_ent_set_clickable(void *proxy, int32_t v)
{
  uint8_t *e;
  SJ_RESOLVE_ENTITY_PROXY(proxy, e);
  if (e)
    e[0x1af] = v ? 1u : 0u;
  return 0;
}

static int32_t sj_dir_ent_set_prefab_name(void *proxy, const char *name)
{
  typedef void (*ent_setstr_fn)(void *ent, const char *s);
  uint8_t *e;
  SJ_RESOLVE_ENTITY_PROXY(proxy, e);
  if (e)
    ((ent_setstr_fn)(g_opt_pie + DST_OFF_DB_ENTITY_SETPREFAB_FN))(e, name);
  return 0;
}

static int32_t sj_dir_ent_set_aabb(void *proxy, double rad, double h)
{
  typedef void (*ent_setaabb_fn)(void *ent, float rad, float h);
  uint8_t *e;
  SJ_RESOLVE_ENTITY_PROXY(proxy, e);
  if (e)
    ((ent_setaabb_fn)(g_opt_pie + DST_OFF_DB_ENTITY_SETAABB_FN))(e, (float)rad, (float)h);
  return 0;
}

/* Transform (+5) */
static int32_t sj_dir_transform_get_facing(void *proxy, double *out)
{
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  out[0] = (double)(*(const int32_t *)(comp + 0x190));
  return 1;
}

static int32_t sj_dir_transform_get_facing_rot(void *proxy, double *out)
{
  typedef int (*tr_getfrot_fn)(void *comp);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  out[0] = (double)((tr_getfrot_fn)(g_opt_pie + DST_OFF_DB_TRANSFORM_GETFROT_FN))(comp);
  return 1;
}

static int32_t sj_dir_transform_get_scale(void *proxy, double *out)
{
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  out[0] = (double)(*(const float *)(comp + 0x70));
  out[1] = (double)(*(const float *)(comp + 0x74));
  out[2] = (double)(*(const float *)(comp + 0x78));
  return 0;
}

static int32_t sj_dir_transform_update(void *proxy)
{
  typedef void (*comp_void_fn)(void *comp);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((comp_void_fn)(g_opt_pie + DST_OFF_DB_TRANSFORM_UPDATE_FN))(comp);
  return 0;
}

static int32_t sj_dir_transform_clear_hist(void *proxy)
{
  typedef void (*comp_void_fn)(void *comp);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((comp_void_fn)(g_opt_pie + DST_OFF_DB_TRANSFORM_CLRHIST_FN))(comp);
  return 0;
}

/* Physics (+10; IsActive is pure-GPR NOFPRCLOBBER) */
__attribute__((target("no-sse")))
static int32_t sj_dir_phys_is_active(void *proxy)
{
  uint8_t *comp;
  SJ_RESOLVE_COMP_PROXY(proxy, comp);
  if (!comp) return -1;
  return (comp[0xa4] != 0) ? 1 : 0;
}

static int32_t sj_dir_phys_get_mass(void *proxy, double *out)
{
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  out[0] = (double)(*(const float *)(comp + 0x34));
  return 1;
}

static int32_t sj_dir_phys_get_height(void *proxy, double *out)
{
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  out[0] = (double)(*(const float *)(comp + 0x38));
  return 1;
}

static int32_t sj_dir_phys_get_coll_mask(void *proxy, double *out)
{
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  out[0] = (double)(*(const int16_t *)(comp + 0xac));
  return 1;
}

static int32_t sj_dir_phys_get_coll_group(void *proxy, double *out)
{
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  out[0] = (double)(*(const int16_t *)(comp + 0xb0));
  return 1;
}

static int32_t sj_dir_phys_get_velocity(void *proxy, double *out)
{
  /* Exact match to 0x12f803..0x12f808: NRVO hidden out-ptr in rdi, comp in rsi. */
  typedef void (*phys_getvel_fn)(float *out_vec3, void *comp);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  float vel[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
  if (!comp) return -1;
  ((phys_getvel_fn)(g_opt_pie + DST_OFF_DB_PHYSICS_GETVEL_FN))(vel, comp);
  out[0] = (double)vel[0];
  out[1] = (double)vel[1];
  out[2] = (double)vel[2];
  return 0;
}

static int32_t sj_dir_phys_get_motor_vel(void *proxy, double *out)
{
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  out[0] = (double)(*(const float *)(comp + 0x54));
  out[1] = (double)(*(const float *)(comp + 0x58));
  out[2] = (double)(*(const float *)(comp + 0x5c));
  return 0;
}

static int32_t sj_dir_phys_set_collides(void *proxy, int32_t v)
{
  typedef void (*phys_setb_fn)(void *comp, uint8_t b);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((phys_setb_fn)(g_opt_pie + DST_OFF_DB_PHYSICS_SETCOLL_FN))(comp, (uint8_t)(v ? 1u : 0u));
  return 0;
}

static int32_t sj_dir_phys_set_temp_mass0(void *proxy, int32_t v)
{
  typedef void (*phys_setb_fn)(void *comp, uint8_t b);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((phys_setb_fn)(g_opt_pie + DST_OFF_DB_PHYSICS_SETTEMPM0_FN))(comp, (uint8_t)(v ? 1u : 0u));
  return 0;
}

static int32_t sj_dir_phys_clear_hist(void *proxy)
{
  typedef void (*comp_void_fn)(void *comp);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((comp_void_fn)(g_opt_pie + DST_OFF_DB_PHYSICS_CLRHIST_FN))(comp);
  return 0;
}

/* AnimState (+10) */
static int32_t sj_dir_anim_hs_str_call(void *proxy, const char *s, uintptr_t fn_rva)
{
  typedef void (*hs_ctor_fn)(SjHashedStr *hs, const char *str);
  typedef void (*anim_hs_fn)(void *comp, const SjHashedStr *hs);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  SjHashedStr hs;
  if (!comp) return -1;
  ((hs_ctor_fn)(g_opt_pie + DST_OFF_DB_HASHSTR_CTOR_REG))(&hs, s);
  ((anim_hs_fn)(g_opt_pie + fn_rva))(comp, &hs);
  return 0;
}

static int32_t sj_dir_anim_hide(void *proxy, const char *s)
{
  typedef void (*anim_hs_fn)(void *comp, const SjHashedStr *hs);
  if (!g_opt_spawn_c_direct)
    return sj_dir_anim_hs_str_call(proxy, s, DST_OFF_DB_ANIM_HIDE_FN);
  {
    uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
    uint32_t h;
    const char *istr;
    if (!comp) return -1;
    h = sj_string_hash_fast(s);
    /* Fast check if already hidden before even consulting StringTable. */
    {
      uint8_t *m_anim = *(uint8_t **)(comp + 0xf0);
      if (m_anim) {
        SjHashedStr *beg = *(SjHashedStr **)(m_anim + 0x130);
        SjHashedStr *end = *(SjHashedStr **)(m_anim + 0x138);
        size_t n = (end > beg) ? (size_t)(end - beg) : 0;
        size_t lo = 0, hi = n;
        while (lo < hi) {
          size_t mid = lo + ((hi - lo) >> 1);
          if (beg[mid].hash < h) lo = mid + 1u;
          else hi = mid;
        }
        if (lo < n && beg[lo].hash == h)
          return 0;
      }
    }
    istr = sj_hs_intern_cached(h, s);
    if (!sj_anim_hide_inline(comp, h, istr)) {
      SjHashedStr hs;
      hs.hash = h;
      hs.pad = 0;
      hs.str = istr;
      ((anim_hs_fn)(g_opt_pie + DST_OFF_DB_ANIM_HIDE_FN))(comp, &hs);
    }
    return 0;
  }
}

static int32_t sj_dir_anim_show_legacy(void *proxy, const char *s)
{
  return sj_dir_anim_hs_str_call(proxy, s, DST_OFF_DB_ANIM_SHOW_FN);
}

__attribute__((target("no-sse")))
static int32_t sj_dir_anim_show_fast(void *proxy, uint32_t hash)
{
  uint8_t *comp;
  SJ_RESOLVE_COMP_PROXY(proxy, comp);
  if (!comp) return -1;
  sj_anim_show_inline(comp, hash);
  return 0;
}

__attribute__((target("no-sse")))
static int32_t sj_dir_anim_set_ray_test_on_bb(void *proxy, int32_t en)
{
  uint8_t *comp;
  SJ_RESOLVE_COMP_PROXY(proxy, comp);
  if (!comp) return -1;
  sj_anim_set_ray_test_on_bb_raw(comp, en);
  return 0;
}

static int32_t sj_dir_anim_hide_sym(void *proxy, const char *s)  { return sj_dir_anim_hs_str_call(proxy, s, DST_OFF_DB_ANIM_HIDESYM_FN); }
static int32_t sj_dir_anim_show_sym(void *proxy, const char *s)  { return sj_dir_anim_hs_str_call(proxy, s, DST_OFF_DB_ANIM_SHOWSYM_FN); }

static int32_t sj_dir_anim_set_hue(void *proxy, double v)
{
  typedef void (*anim_setf_fn)(void *comp, float f);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((anim_setf_fn)(g_opt_pie + DST_OFF_DB_ANIM_SETHUE_FN))(comp, (float)v);
  return 0;
}

static int32_t sj_dir_anim_set_saturation(void *proxy, double v)
{
  typedef void (*anim_setf_fn)(void *comp, float f);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((anim_setf_fn)(g_opt_pie + DST_OFF_DB_ANIM_SETSAT_FN))(comp, (float)v);
  return 0;
}

static int32_t sj_dir_anim_set_brightness(void *proxy, double v)
{
  typedef void (*anim_setf_fn)(void *comp, float f);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((anim_setf_fn)(g_opt_pie + DST_OFF_DB_ANIM_SETBRIGHT_FN))(comp, (float)v);
  return 0;
}

static int32_t sj_dir_anim_set_frame(void *proxy, double v)
{
  typedef void (*anim_seti_fn)(void *comp, int32_t f);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  int32_t f;
  if (!comp) return -1;
  f = (int32_t)v;
  if (f < 0) f = 0;
  ((anim_seti_fn)(g_opt_pie + DST_OFF_DB_ANIM_SETFRAME_FN))(comp, f);
  return 0;
}

static int32_t sj_dir_anim_get_layer(void *proxy, double *out)
{
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  uint8_t *sub;
  if (!comp) return -1;
  sub = *(uint8_t **)(comp + 0xf0);
  if (!sub) return -1;
  out[0] = (double)(*(const int32_t *)(sub + 0x4c));
  return 1;
}

static int32_t sj_dir_anim_clear_all_override_symbols(void *proxy)
{
  typedef void (*comp_void_fn)(void *comp);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((comp_void_fn)(g_opt_pie + DST_OFF_DB_ANIM_CLRALLOVR_FN))(comp);
  return 0;
}

/* Light (+5; IsEnabled is pure-GPR NOFPRCLOBBER) */
__attribute__((target("no-sse")))
static int32_t sj_dir_light_is_enabled(void *proxy)
{
  uint8_t *comp;
  SJ_RESOLVE_COMP_PROXY(proxy, comp);
  if (!comp) return -1;
  return (comp[0x34] != 0) ? 1 : 0;
}

static int32_t sj_dir_light_get_radius(void *proxy, double *out)
{
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  out[0] = (double)(*(const float *)(comp + 0x2c));
  return 1;
}

static int32_t sj_dir_light_get_falloff(void *proxy, double *out)
{
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  out[0] = (double)(*(const float *)(comp + 0x24));
  return 1;
}

static int32_t sj_dir_light_get_intensity(void *proxy, double *out)
{
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  out[0] = (double)(*(const float *)(comp + 0x28));
  return 1;
}

static int32_t sj_dir_light_enable_client_mod(void *proxy, int32_t v)
{
  typedef void (*light_setb_fn)(void *comp, uint8_t b);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((light_setb_fn)(g_opt_pie + DST_OFF_DB_LIGHT_ENCLIMOD_FN))(comp, (uint8_t)(v ? 1u : 0u));
  return 0;
}

/* SoundEmitter (+1) */
static int32_t sj_dir_sound_playing(void *proxy, const char *name)
{
  typedef void (*hs_ctor_fn)(SjHashedStr *hs, const char *str);
  typedef uint8_t (*snd_play_fn)(void *comp, const SjHashedStr *hs);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  SjHashedStr hs;
  if (!comp) return -1;
  ((hs_ctor_fn)(g_opt_pie + DST_OFF_DB_HASHSTR_CTOR_REG))(&hs, name);
  return ((snd_play_fn)(g_opt_pie + DST_OFF_DB_SOUND_PLAYING_FN))(comp, &hs) ? 1 : 0;
}

/* Network (+1) */
static int32_t sj_dir_network_get_netid(void *proxy, double *out)
{
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  void *const *vt;
  if (!comp) return -1;
  vt = *(void *const *const *)(comp + 0x20);
  if (!vt || vt[0x20 / sizeof(void *)] != (void *)(g_opt_pie + DST_OFF_NETIDOBJ_GET_ID))
    return -1;
  out[0] = (double)(int64_t)(*(const uint64_t *)(comp + 0x28));
  return 1;
}

typedef struct SjDirectSpec {
  const char *class_name;
  const char *method_name;
  uintptr_t thunk_rva;
  uintptr_t cn_rva;
  uintptr_t reg_rva;
  uintptr_t expected_mfunc; /* PIE-relative RVA or virtual ptr-to-member (0x41/0x49) */
  int mfunc_is_rva;         /* 1 if mfunc is PIE+RVA, 0 if raw vtable offset+1 */
  void *native_fn;
  uint8_t nlua_args;
  uint8_t nnative_args;
  uint8_t arg_kinds[SJ_DIRECT_MAX_NATIVE_ARGS];
  uint8_t ret_kind;
  uint32_t flags;
  uint32_t (*str_hash_fn)(const char *s, size_t len);
} SjDirectSpec;

static const SjDirectSpec g_dst_direct_specs[] = {
  /* Transform (4) */
  { "Transform", "GetWorldPosition", DST_OFF_DB_TRANSFORM_THUNK, DST_OFF_DB_TRANSFORM_CN,
    DST_OFF_DB_TRANSFORM_GETWPOS, DST_OFF_DB_TRANSFORM_GETWPOS_M, 1,
    (void *)sj_dir_transform_get_world_pos, 1, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_NUM3, SJ_DCALL_PURE_READ, NULL },
  { "Transform", "SetPosition", DST_OFF_DB_TRANSFORM_THUNK, DST_OFF_DB_TRANSFORM_CN,
    DST_OFF_DB_TRANSFORM_SETPOS, DST_OFF_DB_TRANSFORM_SETPOS_M, 1,
    (void *)sj_dir_transform_set_pos, 4, 4,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "Transform", "GetRotation", DST_OFF_DB_TRANSFORM_THUNK, DST_OFF_DB_TRANSFORM_CN,
    DST_OFF_DB_TRANSFORM_GETROT, DST_OFF_DB_TRANSFORM_GETROT_M, 1,
    (void *)sj_dir_transform_get_rot, 1, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, NULL },
  { "Transform", "SetRotation", DST_OFF_DB_TRANSFORM_THUNK, DST_OFF_DB_TRANSFORM_CN,
    DST_OFF_DB_TRANSFORM_SETROT, DST_OFF_DB_TRANSFORM_SETROT_M, 1,
    (void *)sj_dir_transform_set_rot, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },

  /* Entity (7) */
  { "Entity", "HasTag", DST_OFF_DB_ENTITY_THUNK, DST_OFF_DB_ENTITY_CN,
    DST_OFF_DB_ENTITY_HASTAG, DST_OFF_DB_ENTITY_HASTAG_M, 1,
    (void *)sj_dir_ent_has_tag, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM_OR_STRHASH }, SJ_DRET_BOOL,
    SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ, sj_dst_string_hash },
  { "Entity", "AddTag", DST_OFF_DB_ENTITY_THUNK, DST_OFF_DB_ENTITY_CN,
    DST_OFF_DB_ENTITY_ADDTAG, DST_OFF_DB_ENTITY_ADDTAG_M, 1,
    (void *)sj_dir_ent_add_tag, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR }, SJ_DRET_VOID, 0, NULL },
  { "Entity", "RemoveTag", DST_OFF_DB_ENTITY_THUNK, DST_OFF_DB_ENTITY_CN,
    DST_OFF_DB_ENTITY_REMOVETAG, DST_OFF_DB_ENTITY_REMOVETAG_M, 1,
    (void *)sj_dir_ent_remove_tag, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STR_HASH }, SJ_DRET_VOID,
    SJ_DCALL_NOFPRCLOBBER, sj_dst_string_hash },
  { "Entity", "IsValid", DST_OFF_DB_ENTITY_THUNK, DST_OFF_DB_ENTITY_CN,
    DST_OFF_DB_ENTITY_ISVALID, DST_OFF_DB_ENTITY_ISVALID_M, 1,
    (void *)sj_dir_ent_is_valid, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_BOOL,
    SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ, NULL },
  { "Entity", "IsVisible", DST_OFF_DB_ENTITY_THUNK, DST_OFF_DB_ENTITY_CN,
    DST_OFF_DB_ENTITY_ISVISIBLE, DST_OFF_DB_ENTITY_ISVISIBLE_M, 1,
    (void *)sj_dir_ent_is_visible, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_OPT_BOOL,
    SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ, NULL },
  { "Entity", "IsAwake", DST_OFF_DB_ENTITY_THUNK, DST_OFF_DB_ENTITY_CN,
    DST_OFF_DB_ENTITY_ISAWAKE, DST_OFF_DB_ENTITY_ISAWAKE_M, 1,
    (void *)sj_dir_ent_is_awake, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_BOOL,
    SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ, NULL },
  { "Entity", "GetGUID", DST_OFF_DB_ENTITY_THUNK, DST_OFF_DB_ENTITY_CN,
    DST_OFF_DB_ENTITY_GETGUID, DST_OFF_DB_ENTITY_GETGUID_M, 1,
    (void *)sj_dir_ent_get_guid, 1, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, NULL },
  { "Entity", "Show", DST_OFF_DB_ENTITY_THUNK, DST_OFF_DB_ENTITY_CN,
    DST_OFF_DB_ENTITY_SHOW, DST_OFF_DB_ENTITY_SHOW_M, 1,
    (void *)sj_dir_ent_show, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_VOID, SJ_DCALL_NOFPRCLOBBER, NULL },
  { "Entity", "Hide", DST_OFF_DB_ENTITY_THUNK, DST_OFF_DB_ENTITY_CN,
    DST_OFF_DB_ENTITY_HIDE, DST_OFF_DB_ENTITY_HIDE_M, 1,
    (void *)sj_dir_ent_hide, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_VOID, SJ_DCALL_NOFPRCLOBBER, NULL },
  { "Entity", "SetPristine", DST_OFF_DB_ENTITY_THUNK, DST_OFF_DB_ENTITY_CN,
    DST_OFF_DB_ENTITY_SETPRISTINE, DST_OFF_DB_ENTITY_SETPRISTINE_M, 1,
    (void *)sj_dir_ent_set_pristine, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_VOID, 0, NULL },

  /* TheSim (3) */
  { "Sim", "GetTick", DST_OFF_DB_SIM_THUNK, DST_OFF_DB_SIM_CN,
    DST_OFF_DB_SIM_GETTICK, DST_OFF_DB_SIM_GETTICK_M, 1,
    (void *)sj_dir_sim_get_tick, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_NUM, SJ_DCALL_PURE_READ, NULL },
  { "Sim", "GetStep", DST_OFF_DB_SIM_THUNK, DST_OFF_DB_SIM_CN,
    DST_OFF_DB_SIM_GETSTEP, DST_OFF_DB_SIM_GETSTEP_M, 1,
    (void *)sj_dir_sim_get_step, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_NUM, SJ_DCALL_PURE_READ, NULL },
  { "Sim", "GetTickTime", DST_OFF_DB_SIM_THUNK, DST_OFF_DB_SIM_CN,
    DST_OFF_DB_SIM_GETTICKTIME, DST_OFF_DB_SIM_GETTICKTIME_M, 1,
    (void *)sj_dir_sim_get_tick_time, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_NUM, SJ_DCALL_PURE_READ, NULL },

  /* Physics (10) */
  { "Physics", "SetMotorVel", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_SETMVEL, DST_OFF_DB_PHYSICS_SETMVEL_M, 1,
    (void *)sj_dir_phys_set_motor_vel, 4, 4,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "Physics", "GetMotorSpeed", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_GETMSPD, DST_OFF_DB_PHYSICS_GETMSPD_M, 1,
    (void *)sj_dir_phys_get_motor_speed, 1, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, NULL },
  { "Physics", "SetCollisionMask", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_SETCMASK, DST_OFF_DB_PHYSICS_SETCMASK_M, 1,
    (void *)sj_dir_phys_set_coll_mask, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_INT32 }, SJ_DRET_VOID, 0, NULL },
  { "Physics", "CollidesWith", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_COLLWITH, DST_OFF_DB_PHYSICS_COLLWITH_M, 1,
    (void *)sj_dir_phys_collides_with, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_INT32 }, SJ_DRET_VOID, 0, NULL },
  { "Physics", "ClearCollidesWith", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_CLRCOLLWITH, DST_OFF_DB_PHYSICS_CLRCOLLWITH_M, 1,
    (void *)sj_dir_phys_clear_collides_with, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_INT32 }, SJ_DRET_VOID, 0, NULL },
  { "Physics", "ClearCollisionMask", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_CLRCMASK, DST_OFF_DB_PHYSICS_CLRCMASK_M, 1,
    (void *)sj_dir_phys_clear_coll_mask, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_VOID, 0, NULL },
  { "Physics", "Stop", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_STOP, DST_OFF_DB_PHYSICS_STOP_M, 1,
    (void *)sj_dir_phys_stop, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_VOID, 0, NULL },
  { "Physics", "SetMotorVelOverride", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_SETMVELOVR, DST_OFF_DB_PHYSICS_SETMVELOVR_M, 1,
    (void *)sj_dir_phys_set_motor_vel_override, 4, 4,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "Physics", "ClearMotorVelOverride", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_CLRMVELOVR, DST_OFF_DB_PHYSICS_CLRMVELOVR_M, 1,
    (void *)sj_dir_phys_clear_motor_vel_override, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_VOID, 0, NULL },
  { "Physics", "Teleport", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_TELEPORT, DST_OFF_DB_PHYSICS_TELEPORT_M, 1,
    (void *)sj_dir_phys_teleport, 4, 4,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },

  /* AnimState (2) */
  { "AnimState", "IsCurrentAnimation", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_ISCURANIM, DST_OFF_DB_ANIM_ISCURANIM_M, 1,
    (void *)sj_dir_anim_is_current_animation, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STR_HASH }, SJ_DRET_BOOL,
    SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ, sj_dst_string_hash },
  { "AnimState", "AnimDone", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_ANIMDONE, DST_OFF_DB_ANIM_ANIMDONE_M, 1,
    (void *)sj_dir_anim_done, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_BOOL, SJ_DCALL_PURE_READ, NULL },

  /* Map (2) */
  { "Map", "GetTileAtPoint", DST_OFF_DB_MAP_THUNK, DST_OFF_DB_MAP_CN,
    DST_OFF_DB_MAP_GETTILEATPT, DST_OFF_DB_MAP_GETTILEATPT_M, 1,
    (void *)sj_dir_map_get_tile_at_point, 4, 4,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM },
    SJ_DRET_NUM, SJ_DCALL_PURE_READ, NULL },
  { "Map", "IsVisualGroundAtPoint", DST_OFF_DB_MAP_THUNK, DST_OFF_DB_MAP_CN,
    DST_OFF_DB_MAP_ISVISGNDATPT, DST_OFF_DB_MAP_ISVISGNDATPT_M, 1,
    (void *)sj_dir_map_is_visual_ground_at_point, 4, 4,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM },
    SJ_DRET_BOOL, SJ_DCALL_PURE_READ, NULL },

  /* Scalar net_* value() & set() (20) */
  { "net_float", "value", DST_OFF_DB_NV_FLOAT_THUNK, DST_OFF_DB_NV_FLOAT_CN,
    DST_OFF_DB_NV_FLOAT_VAL_REG, 0x49UL, 0, (void *)sj_dir_nv_float_val, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_NUM, SJ_DCALL_PURE_READ, NULL },
  { "net_float", "set", DST_OFF_DB_NV_FLOAT_THUNK, DST_OFF_DB_NV_FLOAT_CN,
    DST_OFF_DB_NV_FLOAT_SET_REG, 0x41UL, 0, (void *)sj_dir_nv_float_set, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },

  { "net_byte", "value", DST_OFF_DB_NV_BYTE_THUNK, DST_OFF_DB_NV_BYTE_CN,
    DST_OFF_DB_NV_BYTE_VAL_REG, 0x49UL, 0, (void *)sj_dir_nv_u8_val, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_NUM, SJ_DCALL_PURE_READ, NULL },
  { "net_byte", "set", DST_OFF_DB_NV_BYTE_THUNK, DST_OFF_DB_NV_BYTE_CN,
    DST_OFF_DB_NV_BYTE_SET_REG, 0x41UL, 0, (void *)sj_dir_nv_byte_set, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },

  { "net_shortint", "value", DST_OFF_DB_NV_SHORT_THUNK, DST_OFF_DB_NV_SHORT_CN,
    DST_OFF_DB_NV_SHORT_VAL_REG, 0x49UL, 0, (void *)sj_dir_nv_shortint_val, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_NUM, SJ_DCALL_PURE_READ, NULL },
  { "net_shortint", "set", DST_OFF_DB_NV_SHORT_THUNK, DST_OFF_DB_NV_SHORT_CN,
    DST_OFF_DB_NV_SHORT_SET_REG, 0x41UL, 0, (void *)sj_dir_nv_shortint_set, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },

  { "net_ushortint", "value", DST_OFF_DB_NV_USHORT_THUNK, DST_OFF_DB_NV_USHORT_CN,
    DST_OFF_DB_NV_USHORT_VAL_REG, 0x49UL, 0, (void *)sj_dir_nv_ushortint_val, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_NUM, SJ_DCALL_PURE_READ, NULL },
  { "net_ushortint", "set", DST_OFF_DB_NV_USHORT_THUNK, DST_OFF_DB_NV_USHORT_CN,
    DST_OFF_DB_NV_USHORT_SET_REG, 0x41UL, 0, (void *)sj_dir_nv_ushortint_set, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },

  { "net_int", "value", DST_OFF_DB_NV_INT_THUNK, DST_OFF_DB_NV_INT_CN,
    DST_OFF_DB_NV_INT_VAL_REG, 0x49UL, 0, (void *)sj_dir_nv_int_val, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_NUM, SJ_DCALL_PURE_READ, NULL },
  { "net_int", "set", DST_OFF_DB_NV_INT_THUNK, DST_OFF_DB_NV_INT_CN,
    DST_OFF_DB_NV_INT_SET_REG, 0x41UL, 0, (void *)sj_dir_nv_int_set, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },

  { "net_uint", "value", DST_OFF_DB_NV_UINT_THUNK, DST_OFF_DB_NV_UINT_CN,
    DST_OFF_DB_NV_UINT_VAL_REG, 0x49UL, 0, (void *)sj_dir_nv_u32_val, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_NUM, SJ_DCALL_PURE_READ, NULL },
  { "net_uint", "set", DST_OFF_DB_NV_UINT_THUNK, DST_OFF_DB_NV_UINT_CN,
    DST_OFF_DB_NV_UINT_SET_REG, 0x41UL, 0, (void *)sj_dir_nv_uint_set, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },

  { "net_bool", "value", DST_OFF_DB_NV_BOOL_THUNK, DST_OFF_DB_NV_BOOL_CN,
    DST_OFF_DB_NV_BOOL_VAL_REG, 0x49UL, 0, (void *)sj_dir_nv_bool_val, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_BOOL,
    SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ, NULL },
  { "net_bool", "set", DST_OFF_DB_NV_BOOL_THUNK, DST_OFF_DB_NV_BOOL_CN,
    DST_OFF_DB_NV_BOOL_SET_REG, 0x41UL, 0, (void *)sj_dir_nv_bool_set, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL }, SJ_DRET_VOID, 0, NULL },

  { "net_hash", "value", DST_OFF_DB_NV_HASH_THUNK, DST_OFF_DB_NV_HASH_CN,
    DST_OFF_DB_NV_HASH_VAL_REG, 0x49UL, 0, (void *)sj_dir_nv_u32_val, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_NUM, SJ_DCALL_PURE_READ, NULL },
  { "net_hash", "set", DST_OFF_DB_NV_HASH_THUNK, DST_OFF_DB_NV_HASH_CN,
    DST_OFF_DB_NV_HASH_SET_REG, 0x41UL, 0, (void *)sj_dir_nv_hash_set, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM_OR_STRHASH }, SJ_DRET_VOID, 0, sj_dst_string_hash },

  { "net_tinybyte", "value", DST_OFF_DB_NV_TINYBYTE_THUNK, DST_OFF_DB_NV_TINYBYTE_CN,
    DST_OFF_DB_NV_TINYBYTE_VAL_REG, 0x49UL, 0, (void *)sj_dir_nv_u8_val, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_NUM, SJ_DCALL_PURE_READ, NULL },
  { "net_tinybyte", "set", DST_OFF_DB_NV_TINYBYTE_THUNK, DST_OFF_DB_NV_TINYBYTE_CN,
    DST_OFF_DB_NV_TINYBYTE_SET_REG, 0x41UL, 0, (void *)sj_dir_nv_tinybyte_set, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },

  { "net_smallbyte", "value", DST_OFF_DB_NV_SMBYTE_THUNK, DST_OFF_DB_NV_SMBYTE_CN,
    DST_OFF_DB_NV_SMBYTE_VAL_REG, 0x49UL, 0, (void *)sj_dir_nv_u8_val, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_NUM, SJ_DCALL_PURE_READ, NULL },
  { "net_smallbyte", "set", DST_OFF_DB_NV_SMBYTE_THUNK, DST_OFF_DB_NV_SMBYTE_CN,
    DST_OFF_DB_NV_SMBYTE_SET_REG, 0x41UL, 0, (void *)sj_dir_nv_smallbyte_set, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },

  /* Opt 27 Round 2: Transform (+6) */
  { "Transform", "SetScale", DST_OFF_DB_TRANSFORM_THUNK, DST_OFF_DB_TRANSFORM_CN,
    DST_OFF_DB_TRANSFORM_SETSCALE, DST_OFF_DB_TRANSFORM_SETSCALE_M, 1,
    (void *)sj_dir_transform_set_scale, 4, 4,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "Transform", "SetNoFaced", DST_OFF_DB_TRANSFORM_THUNK, DST_OFF_DB_TRANSFORM_CN,
    DST_OFF_DB_TRANSFORM_SETNOFACED, DST_OFF_DB_TRANSFORM_SETNOF_M, 1,
    (void *)sj_dir_transform_set_nofaced, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_VOID, 0, NULL },
  { "Transform", "SetTwoFaced", DST_OFF_DB_TRANSFORM_THUNK, DST_OFF_DB_TRANSFORM_CN,
    DST_OFF_DB_TRANSFORM_SET2FACED, DST_OFF_DB_TRANSFORM_SET2F_M, 1,
    (void *)sj_dir_transform_set_twofaced, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_VOID, 0, NULL },
  { "Transform", "SetFourFaced", DST_OFF_DB_TRANSFORM_THUNK, DST_OFF_DB_TRANSFORM_CN,
    DST_OFF_DB_TRANSFORM_SET4FACED, DST_OFF_DB_TRANSFORM_SET4F_M, 1,
    (void *)sj_dir_transform_set_fourfaced, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_VOID, 0, NULL },
  { "Transform", "SetSixFaced", DST_OFF_DB_TRANSFORM_THUNK, DST_OFF_DB_TRANSFORM_CN,
    DST_OFF_DB_TRANSFORM_SET6FACED, DST_OFF_DB_TRANSFORM_SET6F_M, 1,
    (void *)sj_dir_transform_set_sixfaced, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_VOID, 0, NULL },
  { "Transform", "SetEightFaced", DST_OFF_DB_TRANSFORM_THUNK, DST_OFF_DB_TRANSFORM_CN,
    DST_OFF_DB_TRANSFORM_SET8FACED, DST_OFF_DB_TRANSFORM_SET8F_M, 1,
    (void *)sj_dir_transform_set_eightfaced, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_VOID, 0, NULL },

  /* Opt 27 Round 2: Physics (+6) */
  { "Physics", "GetRadius", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_GETRADIUS, DST_OFF_DB_PHYSICS_GETRADIUS_M, 1,
    (void *)sj_dir_phys_get_radius, 1, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, NULL },
  { "Physics", "SetMass", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_SETMASS, DST_OFF_DB_PHYSICS_SETMASS_M, 1,
    (void *)sj_dir_phys_set_mass, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "Physics", "SetCollisionGroup", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_SETCGROUP, DST_OFF_DB_PHYSICS_SETCGROUP_M, 1,
    (void *)sj_dir_phys_set_cgroup, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_INT32 }, SJ_DRET_VOID, 0, NULL },
  { "Physics", "SetFriction", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_SETFRIC, DST_OFF_DB_PHYSICS_SETFRIC_M, 1,
    (void *)sj_dir_phys_set_friction, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "Physics", "SetRestitution", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_SETREST, DST_OFF_DB_PHYSICS_SETREST_M, 1,
    (void *)sj_dir_phys_set_restitution, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "Physics", "SetDamping", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_SETDAMP, DST_OFF_DB_PHYSICS_SETDAMP_M, 1,
    (void *)sj_dir_phys_set_damping, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },

  /* Opt 27 Round 2: AnimState (+18) */
  { "AnimState", "PlayAnimation", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_PLAYANIM, DST_OFF_DB_ANIM_PLAYANIM_M, 1,
    (void *)sj_dir_anim_play_anim1, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM_OR_STRHASH }, SJ_DRET_VOID, 0, sj_dst_string_hash },
  { "AnimState", "PushAnimation", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_PUSHANIM, DST_OFF_DB_ANIM_PUSHANIM_M, 1,
    (void *)sj_dir_anim_push_anim2, 3, 3,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM_OR_STRHASH, SJ_DARG_STRICT_BOOL },
    SJ_DRET_VOID, 0, sj_dst_string_hash },
  { "AnimState", "SetBuild", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_SETBUILD, DST_OFF_DB_ANIM_SETBUILD_M, 1,
    (void *)sj_dir_anim_set_build, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM_OR_STRHASH }, SJ_DRET_VOID, 0, sj_dst_string_hash },
  { "AnimState", "SetBank", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_SETBANK, DST_OFF_DB_ANIM_SETBANK_M, 1,
    (void *)sj_dir_anim_set_bank, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM_OR_STRHASH }, SJ_DRET_VOID, 0, sj_dst_string_hash },
  { "AnimState", "SetLayer", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_SETLAYER, DST_OFF_DB_ANIM_SETLAYER_M, 1,
    (void *)sj_dir_anim_set_layer, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_INT32 }, SJ_DRET_VOID, 0, NULL },
  { "AnimState", "Pause", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_PAUSE, DST_OFF_DB_ANIM_PAUSE_M, 1,
    (void *)sj_dir_anim_pause, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_VOID, 0, NULL },
  { "AnimState", "Resume", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_RESUME, DST_OFF_DB_ANIM_RESUME_M, 1,
    (void *)sj_dir_anim_resume, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_VOID, 0, NULL },
  { "AnimState", "SetPercent", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_SETPERCENT, DST_OFF_DB_ANIM_SETPERCENT_M, 1,
    (void *)sj_dir_anim_set_percent, 3, 3,
    { SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "AnimState", "SetTime", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_SETTIME, DST_OFF_DB_ANIM_SETTIME_M, 1,
    (void *)sj_dir_anim_set_time, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "AnimState", "SetDeltaTimeMultiplier", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_SETDTMUL, DST_OFF_DB_ANIM_SETDTMUL_M, 1,
    (void *)sj_dir_anim_set_dt_mult, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "AnimState", "OverrideSymbol", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_OVRSYM, DST_OFF_DB_ANIM_OVRSYM_M, 1,
    (void *)sj_dir_anim_override_symbol, 4, 4,
    { SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR, SJ_DARG_STR_PTR, SJ_DARG_STR_PTR },
    SJ_DRET_VOID, 0, NULL },
  { "AnimState", "ClearOverrideSymbol", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_CLROVRSYM, DST_OFF_DB_ANIM_CLROVRSYM_M, 1,
    (void *)sj_dir_anim_clear_override_symbol, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR }, SJ_DRET_VOID, 0, NULL },
  { "AnimState", "SetFinalOffset", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_SETFINOFS, DST_OFF_DB_ANIM_SETFINOFS_M, 1,
    (void *)sj_dir_anim_set_final_offset, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_INT32 }, SJ_DRET_VOID, 0, NULL },
  { "AnimState", "SetSortOrder", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_SETSORTORD, DST_OFF_DB_ANIM_SETSORTORD_M, 1,
    (void *)sj_dir_anim_set_sort_order, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_INT32 }, SJ_DRET_VOID, 0, NULL },
  { "AnimState", "SetOrientation", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_SETORIENT, DST_OFF_DB_ANIM_SETORIENT_M, 1,
    (void *)sj_dir_anim_set_orientation1, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_INT32 }, SJ_DRET_VOID, 0, NULL },
  { "AnimState", "ClearBloomEffectHandle", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_CLRBLOOM, DST_OFF_DB_ANIM_CLRBLOOM_M, 1,
    (void *)sj_dir_anim_clear_bloom, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_VOID, 0, NULL },
  { "AnimState", "SetBloomEffectHandle", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_SETBLOOM, DST_OFF_DB_ANIM_SETBLOOM_M, 1,
    (void *)sj_dir_anim_set_bloom, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR }, SJ_DRET_VOID, 0, NULL },
  { "AnimState", "SetHaunted", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_SETHAUNT, DST_OFF_DB_ANIM_SETHAUNT_M, 1,
    (void *)sj_dir_anim_set_haunted, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL }, SJ_DRET_VOID, 0, NULL },

  /* Opt 27 Round 2: SoundEmitter (+3) */
  { "SoundEmitter", "PlaySound", DST_OFF_DB_SOUND_THUNK, DST_OFF_DB_SOUND_CN,
    DST_OFF_DB_SOUND_PLAY, DST_OFF_DB_SOUND_PLAY_M, 1,
    (void *)sj_dir_sound_play1, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR }, SJ_DRET_VOID, 0, NULL },
  { "SoundEmitter", "KillSound", DST_OFF_DB_SOUND_THUNK, DST_OFF_DB_SOUND_CN,
    DST_OFF_DB_SOUND_KILL, DST_OFF_DB_SOUND_KILL_M, 1,
    (void *)sj_dir_sound_kill, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR }, SJ_DRET_VOID, 0, NULL },
  { "SoundEmitter", "KillAllSounds", DST_OFF_DB_SOUND_THUNK, DST_OFF_DB_SOUND_CN,
    DST_OFF_DB_SOUND_KILLALL, DST_OFF_DB_SOUND_KILLALL_M, 1,
    (void *)sj_dir_sound_kill_all, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_VOID, 0, NULL },

  /* Opt 27 Round 2: DynamicShadow (+2) */
  { "DynamicShadow", "SetSize", DST_OFF_DB_DYNSHAD_THUNK, DST_OFF_DB_DYNSHAD_CN,
    DST_OFF_DB_DYNSHAD_SETSIZE, DST_OFF_DB_DYNSHAD_SETSIZE_M, 1,
    (void *)sj_dir_dynshadow_set_size, 3, 3,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "DynamicShadow", "Enable", DST_OFF_DB_DYNSHAD_THUNK, DST_OFF_DB_DYNSHAD_CN,
    DST_OFF_DB_DYNSHAD_ENABLE, DST_OFF_DB_DYNSHAD_ENABLE_M, 1,
    (void *)sj_dir_dynshadow_enable, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL }, SJ_DRET_VOID, SJ_DCALL_NOFPRCLOBBER, NULL },

  /* Opt 27 Round 2: Light (+5) */
  { "Light", "Enable", DST_OFF_DB_LIGHT_THUNK, DST_OFF_DB_LIGHT_CN,
    DST_OFF_DB_LIGHT_ENABLE, DST_OFF_DB_LIGHT_ENABLE_M, 1,
    (void *)sj_dir_light_enable, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL }, SJ_DRET_VOID, 0, NULL },
  { "Light", "SetRadius", DST_OFF_DB_LIGHT_THUNK, DST_OFF_DB_LIGHT_CN,
    DST_OFF_DB_LIGHT_SETRADIUS, DST_OFF_DB_LIGHT_SETRADIUS_M, 1,
    (void *)sj_dir_light_set_radius, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "Light", "SetFalloff", DST_OFF_DB_LIGHT_THUNK, DST_OFF_DB_LIGHT_CN,
    DST_OFF_DB_LIGHT_SETFALLOFF, DST_OFF_DB_LIGHT_SETFALLOFF_M, 1,
    (void *)sj_dir_light_set_falloff, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "Light", "SetIntensity", DST_OFF_DB_LIGHT_THUNK, DST_OFF_DB_LIGHT_CN,
    DST_OFF_DB_LIGHT_SETINTENS, DST_OFF_DB_LIGHT_SETINTENS_M, 1,
    (void *)sj_dir_light_set_intensity, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "Light", "SetColour", DST_OFF_DB_LIGHT_THUNK, DST_OFF_DB_LIGHT_CN,
    DST_OFF_DB_LIGHT_SETCOLOUR, DST_OFF_DB_LIGHT_SETCOLOUR_M, 1,
    (void *)sj_dir_light_set_colour, 4, 4,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },

  /* Opt 27 Round 2: MiniMapEntity (+2) */
  { "MiniMapEntity", "SetIcon", DST_OFF_DB_MINIMAP_THUNK, DST_OFF_DB_MINIMAP_CN,
    DST_OFF_DB_MINIMAP_SETICON, DST_OFF_DB_MINIMAP_SETICON_M, 1,
    (void *)sj_dir_minimap_set_icon, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR }, SJ_DRET_VOID, 0, NULL },
  { "MiniMapEntity", "SetPriority", DST_OFF_DB_MINIMAP_THUNK, DST_OFF_DB_MINIMAP_CN,
    DST_OFF_DB_MINIMAP_SETPRIO, DST_OFF_DB_MINIMAP_SETPRIO_M, 1,
    (void *)sj_dir_minimap_set_priority, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_INT32 }, SJ_DRET_VOID, SJ_DCALL_NOFPRCLOBBER, NULL },

  /* Opt 35 Round 3: Entity (+5) */
  { "Entity", "SetCanSleep", DST_OFF_DB_ENTITY_THUNK, DST_OFF_DB_ENTITY_CN,
    DST_OFF_DB_ENTITY_SETCANSLEEP, DST_OFF_DB_ENTITY_SETCANSLEEP_M, 1,
    (void *)sj_dir_ent_set_can_sleep, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL }, SJ_DRET_VOID, SJ_DCALL_NOFPRCLOBBER, NULL },
  { "Entity", "SetInLimbo", DST_OFF_DB_ENTITY_THUNK, DST_OFF_DB_ENTITY_CN,
    DST_OFF_DB_ENTITY_SETINLIMBO, DST_OFF_DB_ENTITY_SETINLIMBO_M, 1,
    (void *)sj_dir_ent_set_in_limbo, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL }, SJ_DRET_VOID, SJ_DCALL_NOFPRCLOBBER, NULL },
  { "Entity", "SetClickable", DST_OFF_DB_ENTITY_THUNK, DST_OFF_DB_ENTITY_CN,
    DST_OFF_DB_ENTITY_SETCLICKABLE, DST_OFF_DB_ENTITY_SETCLICKABLE_M, 1,
    (void *)sj_dir_ent_set_clickable, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL }, SJ_DRET_VOID, SJ_DCALL_NOFPRCLOBBER, NULL },
  { "Entity", "SetPrefabName", DST_OFF_DB_ENTITY_THUNK, DST_OFF_DB_ENTITY_CN,
    DST_OFF_DB_ENTITY_SETPREFAB, DST_OFF_DB_ENTITY_SETPREFAB_M, 1,
    (void *)sj_dir_ent_set_prefab_name, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR }, SJ_DRET_VOID, 0, NULL },
  { "Entity", "SetAABB", DST_OFF_DB_ENTITY_THUNK, DST_OFF_DB_ENTITY_CN,
    DST_OFF_DB_ENTITY_SETAABB, DST_OFF_DB_ENTITY_SETAABB_M, 1,
    (void *)sj_dir_ent_set_aabb, 3, 3,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },

  /* Opt 35 Round 3: Transform (+5) */
  { "Transform", "GetFacing", DST_OFF_DB_TRANSFORM_THUNK, DST_OFF_DB_TRANSFORM_CN,
    DST_OFF_DB_TRANSFORM_GETFACING, DST_OFF_DB_TRANSFORM_GETFACING_M, 1,
    (void *)sj_dir_transform_get_facing, 1, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, NULL },
  { "Transform", "GetFacingRotation", DST_OFF_DB_TRANSFORM_THUNK, DST_OFF_DB_TRANSFORM_CN,
    DST_OFF_DB_TRANSFORM_GETFROT, DST_OFF_DB_TRANSFORM_GETFROT_M, 1,
    (void *)sj_dir_transform_get_facing_rot, 1, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, NULL },
  { "Transform", "GetScale", DST_OFF_DB_TRANSFORM_THUNK, DST_OFF_DB_TRANSFORM_CN,
    DST_OFF_DB_TRANSFORM_GETSCALE, DST_OFF_DB_TRANSFORM_GETSCALE_M, 1,
    (void *)sj_dir_transform_get_scale, 1, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_NUM3, SJ_DCALL_PURE_READ, NULL },
  { "Transform", "UpdateTransform", DST_OFF_DB_TRANSFORM_THUNK, DST_OFF_DB_TRANSFORM_CN,
    DST_OFF_DB_TRANSFORM_UPDATE, DST_OFF_DB_TRANSFORM_UPDATE_M, 1,
    (void *)sj_dir_transform_update, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_VOID, 0, NULL },
  { "Transform", "ClearTransformationHistory", DST_OFF_DB_TRANSFORM_THUNK, DST_OFF_DB_TRANSFORM_CN,
    DST_OFF_DB_TRANSFORM_CLRHIST, DST_OFF_DB_TRANSFORM_CLRHIST_M, 1,
    (void *)sj_dir_transform_clear_hist, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_VOID, 0, NULL },

  /* Opt 35 Round 3: Physics (+10) */
  { "Physics", "IsActive", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_ISACTIVE, DST_OFF_DB_PHYSICS_ISACTIVE_M, 1,
    (void *)sj_dir_phys_is_active, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_BOOL, SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ, NULL },
  { "Physics", "GetMass", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_GETMASS, DST_OFF_DB_PHYSICS_GETMASS_M, 1,
    (void *)sj_dir_phys_get_mass, 1, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, NULL },
  { "Physics", "GetHeight", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_GETHEIGHT, DST_OFF_DB_PHYSICS_GETHEIGHT_M, 1,
    (void *)sj_dir_phys_get_height, 1, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, NULL },
  { "Physics", "GetCollisionMask", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_GETCMASK, DST_OFF_DB_PHYSICS_GETCMASK_M, 1,
    (void *)sj_dir_phys_get_coll_mask, 1, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, NULL },
  { "Physics", "GetCollisionGroup", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_GETCGROUP, DST_OFF_DB_PHYSICS_GETCGROUP_M, 1,
    (void *)sj_dir_phys_get_coll_group, 1, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, NULL },
  { "Physics", "GetVelocity", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_GETVEL, DST_OFF_DB_PHYSICS_GETVEL_M, 1,
    (void *)sj_dir_phys_get_velocity, 1, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_NUM3, SJ_DCALL_PURE_READ, NULL },
  { "Physics", "GetMotorVel", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_GETMVEL, DST_OFF_DB_PHYSICS_GETMVEL_M, 1,
    (void *)sj_dir_phys_get_motor_vel, 1, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_NUM3, SJ_DCALL_PURE_READ, NULL },
  { "Physics", "SetCollides", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_SETCOLL, DST_OFF_DB_PHYSICS_SETCOLL_M, 1,
    (void *)sj_dir_phys_set_collides, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL }, SJ_DRET_VOID, 0, NULL },
  { "Physics", "SetTempMass0", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_SETTEMPM0, DST_OFF_DB_PHYSICS_SETTEMPM0_M, 1,
    (void *)sj_dir_phys_set_temp_mass0, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL }, SJ_DRET_VOID, 0, NULL },
  { "Physics", "ClearTransformationHistory", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_CLRHIST, DST_OFF_DB_PHYSICS_CLRHIST_M, 1,
    (void *)sj_dir_phys_clear_hist, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_VOID, 0, NULL },

  /* Opt 35 Round 3: AnimState (+10) */
  { "AnimState", "Hide", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_HIDE, DST_OFF_DB_ANIM_HIDE_M, 1,
    (void *)sj_dir_anim_hide, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR }, SJ_DRET_VOID, 0, NULL },
  { "AnimState", "Show", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_SHOW, DST_OFF_DB_ANIM_SHOW_M, 1,
    (void *)sj_dir_anim_show_legacy, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR }, SJ_DRET_VOID, 0, NULL },
  { "AnimState", "HideSymbol", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_HIDESYM, DST_OFF_DB_ANIM_HIDESYM_M, 1,
    (void *)sj_dir_anim_hide_sym, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR }, SJ_DRET_VOID, 0, NULL },
  { "AnimState", "ShowSymbol", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_SHOWSYM, DST_OFF_DB_ANIM_SHOWSYM_M, 1,
    (void *)sj_dir_anim_show_sym, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR }, SJ_DRET_VOID, 0, NULL },
  { "AnimState", "SetHue", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_SETHUE, DST_OFF_DB_ANIM_SETHUE_M, 1,
    (void *)sj_dir_anim_set_hue, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "AnimState", "SetSaturation", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_SETSAT, DST_OFF_DB_ANIM_SETSAT_M, 1,
    (void *)sj_dir_anim_set_saturation, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "AnimState", "SetBrightness", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_SETBRIGHT, DST_OFF_DB_ANIM_SETBRIGHT_M, 1,
    (void *)sj_dir_anim_set_brightness, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "AnimState", "SetFrame", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_SETFRAME, DST_OFF_DB_ANIM_SETFRAME_M, 1,
    (void *)sj_dir_anim_set_frame, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "AnimState", "GetLayer", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_GETLAYER, DST_OFF_DB_ANIM_GETLAYER_M, 1,
    (void *)sj_dir_anim_get_layer, 1, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, NULL },
  { "AnimState", "ClearAllOverrideSymbols", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_CLRALLOVR, DST_OFF_DB_ANIM_CLRALLOVR_M, 1,
    (void *)sj_dir_anim_clear_all_override_symbols, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_VOID, 0, NULL },

  /* Opt 35 Round 3: Light (+5) */
  { "Light", "IsEnabled", DST_OFF_DB_LIGHT_THUNK, DST_OFF_DB_LIGHT_CN,
    DST_OFF_DB_LIGHT_ISENABLED, DST_OFF_DB_LIGHT_ISENABLED_M, 1,
    (void *)sj_dir_light_is_enabled, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_BOOL, SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ, NULL },
  { "Light", "GetRadius", DST_OFF_DB_LIGHT_THUNK, DST_OFF_DB_LIGHT_CN,
    DST_OFF_DB_LIGHT_GETRADIUS, DST_OFF_DB_LIGHT_GETRADIUS_M, 1,
    (void *)sj_dir_light_get_radius, 1, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, NULL },
  { "Light", "GetFalloff", DST_OFF_DB_LIGHT_THUNK, DST_OFF_DB_LIGHT_CN,
    DST_OFF_DB_LIGHT_GETFALLOFF, DST_OFF_DB_LIGHT_GETFALLOFF_M, 1,
    (void *)sj_dir_light_get_falloff, 1, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, NULL },
  { "Light", "GetIntensity", DST_OFF_DB_LIGHT_THUNK, DST_OFF_DB_LIGHT_CN,
    DST_OFF_DB_LIGHT_GETINTENS, DST_OFF_DB_LIGHT_GETINTENS_M, 1,
    (void *)sj_dir_light_get_intensity, 1, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, NULL },
  { "Light", "EnableClientModulation", DST_OFF_DB_LIGHT_THUNK, DST_OFF_DB_LIGHT_CN,
    DST_OFF_DB_LIGHT_ENCLIMOD, DST_OFF_DB_LIGHT_ENCLIMOD_M, 1,
    (void *)sj_dir_light_enable_client_mod, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL }, SJ_DRET_VOID, 0, NULL },

  /* Opt 35 Round 3: SoundEmitter (+1) */
  { "SoundEmitter", "PlayingSound", DST_OFF_DB_SOUND_THUNK, DST_OFF_DB_SOUND_CN,
    DST_OFF_DB_SOUND_PLAYING, DST_OFF_DB_SOUND_PLAYING_M, 1,
    (void *)sj_dir_sound_playing, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR }, SJ_DRET_BOOL, SJ_DCALL_PURE_READ, NULL },

  /* Opt 35 Round 3: Network (+1) */
  { "Network", "GetNetworkID", DST_OFF_DB_NETWORK_THUNK, DST_OFF_DB_NETWORK_CN,
    DST_OFF_DB_NETWORK_GETNETID, DST_OFF_DB_NETWORK_GETNETID_M, 1,
    (void *)sj_dir_network_get_netid, 1, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, NULL },

  /* Opt 39B Round 4: Scalar net_*:set_local(v) (+10) */
  { "net_float", "set_local", DST_OFF_DB_NV_FLOAT_THUNK, DST_OFF_DB_NV_FLOAT_CN,
    DST_OFF_DB_NV_FLOAT_SL_REG, 0x39UL, 0, (void *)sj_dir_nv_float_set_local, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "net_byte", "set_local", DST_OFF_DB_NV_BYTE_THUNK, DST_OFF_DB_NV_BYTE_CN,
    DST_OFF_DB_NV_BYTE_SL_REG, 0x39UL, 0, (void *)sj_dir_nv_byte_set_local, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "net_shortint", "set_local", DST_OFF_DB_NV_SHORT_THUNK, DST_OFF_DB_NV_SHORT_CN,
    DST_OFF_DB_NV_SHORT_SL_REG, 0x39UL, 0, (void *)sj_dir_nv_shortint_set_local, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "net_ushortint", "set_local", DST_OFF_DB_NV_USHORT_THUNK, DST_OFF_DB_NV_USHORT_CN,
    DST_OFF_DB_NV_USHORT_SL_REG, 0x39UL, 0, (void *)sj_dir_nv_ushortint_set_local, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "net_int", "set_local", DST_OFF_DB_NV_INT_THUNK, DST_OFF_DB_NV_INT_CN,
    DST_OFF_DB_NV_INT_SL_REG, 0x39UL, 0, (void *)sj_dir_nv_int_set_local, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "net_uint", "set_local", DST_OFF_DB_NV_UINT_THUNK, DST_OFF_DB_NV_UINT_CN,
    DST_OFF_DB_NV_UINT_SL_REG, 0x39UL, 0, (void *)sj_dir_nv_uint_set_local, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "net_bool", "set_local", DST_OFF_DB_NV_BOOL_THUNK, DST_OFF_DB_NV_BOOL_CN,
    DST_OFF_DB_NV_BOOL_SL_REG, 0x39UL, 0, (void *)sj_dir_nv_bool_set_local, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL }, SJ_DRET_VOID, 0, NULL },
  { "net_hash", "set_local", DST_OFF_DB_NV_HASH_THUNK, DST_OFF_DB_NV_HASH_CN,
    DST_OFF_DB_NV_HASH_SL_REG, 0x39UL, 0, (void *)sj_dir_nv_hash_set_local, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM_OR_STRHASH }, SJ_DRET_VOID, 0, sj_dst_string_hash },
  { "net_tinybyte", "set_local", DST_OFF_DB_NV_TINYBYTE_THUNK, DST_OFF_DB_NV_TINYBYTE_CN,
    DST_OFF_DB_NV_TINYBYTE_SL_REG, 0x39UL, 0, (void *)sj_dir_nv_tinybyte_set_local, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "net_smallbyte", "set_local", DST_OFF_DB_NV_SMBYTE_THUNK, DST_OFF_DB_NV_SMBYTE_CN,
    DST_OFF_DB_NV_SMBYTE_SL_REG, 0x39UL, 0, (void *)sj_dir_nv_smallbyte_set_local, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
};

static const size_t k_direct_bridge_r7_count = 93u;
static const size_t k_direct_bridge_r8_count = 130u;

/* Opt 40A & Opt 41: Helper Direct-Bridge leaves (match_uv0_lud = 0) +
   traceable AnimState metatable wrappers (SetAddColour, SetMultColour, PlayAnimation). */
static int g_opt_anim_tag_addcomp = 0;
static int g_opt_spawn_traceable = 0;
static int g_opt_postspawn_fast = 0;

static SjAnimRgbaMru g_anim_add_mru = { NULL, 0, 0, 0, 0, 0, 0 };
static SjAnimRgbaMru g_anim_mult_mru = { NULL, 0, 0, 0, 0, 0, 0 };

static int32_t sj_dir_anim_set_add_rgba(void *proxy, double rgba_d)
{
  typedef void (*anim_setcol_fn)(void *comp, const uint32_t *rgba);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  uint32_t rgba = (uint32_t)rgba_d;
  if (!comp) return -1;
  if (g_opt_anim_rgba_dedup && *(const uint32_t *)(comp + 0xac) == rgba)
    return 0;
  ((anim_setcol_fn)(g_opt_pie + DST_OFF_ANIM_SETADDCOL_FN))(comp, &rgba);
  return 0;
}

static int32_t sj_dir_anim_set_mult_rgba(void *proxy, double rgba_d)
{
  typedef void (*anim_setcol_fn)(void *comp, const uint32_t *rgba);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  uint32_t rgba = (uint32_t)rgba_d;
  if (!comp) return -1;
  if (g_opt_anim_rgba_dedup && *(const uint32_t *)(comp + 0xb0) == rgba)
    return 0;
  ((anim_setcol_fn)(g_opt_pie + DST_OFF_ANIM_SETMULTCOL_FN))(comp, &rgba);
  return 0;
}

static int32_t sj_dir_anim_play_anim2(void *proxy, const char *anim_str, int32_t loop)
{
  typedef void (*anim_play_fn)(void *comp, const SjHashedStr *hs, int loop);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  SjHashedStr hs;
  if (!comp) return -1;
  hs.hash = sj_string_hash_fast(anim_str); hs.pad = 0; hs.str = NULL;
  ((anim_play_fn)(g_opt_pie + DST_OFF_DB_ANIM_PLAYANIM_FN))(comp, &hs, loop ? 1 : 0);
  return 0;
}

static int sj_lua_anim_set_add_rgba(lua_State *L)
{
  uint8_t *ud = (uint8_t *)lua_touserdata(L, 1);
  if (ud && lua_objlen(L, 1) >= 24u &&
      *(void **)(ud + 0x08) == (void *)(g_opt_pie + DST_OFF_DB_ANIM_CN) &&
      *(void **)(ud + 0x00) != NULL) {
    double rgba_d = lua_tonumber(L, 2);
    if (sj_dir_anim_set_add_rgba(*(void **)(ud + 0x00), rgba_d) == 0)
      return 0;
  }
  return 0;
}

static int sj_lua_anim_set_mult_rgba(lua_State *L)
{
  uint8_t *ud = (uint8_t *)lua_touserdata(L, 1);
  if (ud && lua_objlen(L, 1) >= 24u &&
      *(void **)(ud + 0x08) == (void *)(g_opt_pie + DST_OFF_DB_ANIM_CN) &&
      *(void **)(ud + 0x00) != NULL) {
    double rgba_d = lua_tonumber(L, 2);
    if (sj_dir_anim_set_mult_rgba(*(void **)(ud + 0x00), rgba_d) == 0)
      return 0;
  }
  return 0;
}

static int sj_lua_anim_play2(lua_State *L)
{
  uint8_t *ud = (uint8_t *)lua_touserdata(L, 1);
  const char *anim = lua_tostring(L, 2);
  int loop = lua_toboolean(L, 3);
  if (ud && anim && lua_objlen(L, 1) >= 24u &&
      *(void **)(ud + 0x08) == (void *)(g_opt_pie + DST_OFF_DB_ANIM_CN) &&
      *(void **)(ud + 0x00) != NULL) {
    if (sj_dir_anim_play_anim2(*(void **)(ud + 0x00), anim, loop) == 0)
      return 0;
  }
  return 0;
}

/* Opt 41: Fast cEntity::PostSpawn (0x1a9d00) skipping 30+ noop PostSpawn vtables
   and redundant virtual GetComponentTypeID scans on dedicated server. */
static void sj_ent_post_spawn_fast(uint8_t *ent)
{
  if (!g_opt_postspawn_fast) {
    ((ent_void_fn)(g_opt_pie + DST_OFF_ENT_POST_SPAWN_FN))(ent);
    return;
  }
  {
    typedef void (*comp_void_fn)(void *comp);
    void *ps_noop = (void *)(g_opt_pie + DST_OFF_COMP_POSTSPAWN_NOOP);
    void **it = *(void ***)(ent + 0xd0);
    uint8_t can_sleep = ent[0x1b3];
    uint8_t *nm = *(uint8_t **)(g_opt_pie + DST_OFF_NM_GLOBAL_PTR);

    while (it < *(void ***)(ent + 0xd8)) {
      void *comp = *it;
      void *const *vt = *(void *const *const *)comp;
      void *ps_fn = vt[0x40 / sizeof(void *)];
      if (ps_fn != ps_noop)
        ((comp_void_fn)ps_fn)(comp);
      it++;
    }
    /* Match 0x1a9d32..0x1a9d73: if entity has cNetworkComponent, clear bit; then
       OR with nm[0x2d1] (server=1) and AND into ent[0x1ae]. */
    if (*(void *const *)(ent + 0x1b8) != NULL)
      can_sleep = 0u;
    if (nm)
      can_sleep |= nm[0x2d1];
    ent[0x1ae] &= can_sleep;
    ent[0x1b3] = can_sleep;
  }
}

__attribute__((target("no-sse")))
static int32_t sj_dir_sim_can_fast_spawn(void *sim_proxy)
{
  const uint8_t *sim = *(const uint8_t *const *)sim_proxy;
  const uint8_t *sim_state;
  if (!sim) return 0;
  sim_state = *(const uint8_t *const *)(sim + 0xe0);
  if (sim_state && *(const int *)(sim_state + 0x38) == 2)
    return 0;
  return 1;
}

static int32_t sj_dir_sim_finish_spawn(void *sim_proxy, int32_t guid_i, double *out)
{
  typedef void (*rm3_ref_fn)(void *rm, void *rep, uint8_t flag);
  uint8_t *sim = *(uint8_t **)sim_proxy;
  uint8_t *ent, *nm;
  if (!sim) return 0;
  ent = (uint8_t *)sj_get_entity_by_guid(*(void **)(sim + 0xa0), (uint32_t)guid_i);
  if (!ent) return 0;
  sj_ent_post_spawn_fast(ent);
  nm = *(uint8_t **)(g_opt_pie + DST_OFF_NM_GLOBAL_PTR);
  if (nm && nm[0x2d1] != 0) {
    uint8_t *net = *(uint8_t **)(ent + 0x1b8);
    if (net && *(void **)(net + 0x68) == NULL) {
      void *rm = *(void **)(nm + 0x250);
      ((rm3_ref_fn)(g_opt_pie + DST_OFF_RM3_REFERENCE))(rm, net + 0x20, 0);
    }
  }
  out[0] = (double)(*(const uint32_t *)(ent + 0x08));
  return 1;
}

static int sj_lua_sim_can_fast_spawn(lua_State *L)
{
  uint8_t *ud = (uint8_t *)lua_touserdata(L, 1);
  int ok = 0;
  if (ud && lua_objlen(L, 1) >= 24u &&
      *(void **)(ud + 0x08) == (void *)(g_opt_pie + DST_OFF_DB_SIM_CN) &&
      *(void **)(ud + 0x00) != NULL) {
    ok = sj_dir_sim_can_fast_spawn(*(void **)(ud + 0x00));
  }
  lua_pushboolean(L, ok);
  return 1;
}

static int sj_lua_sim_finish_spawn(lua_State *L)
{
  uint8_t *ud = (uint8_t *)lua_touserdata(L, 1);
  double out = 0.0;
  if (ud && lua_isnumber(L, 2) && lua_objlen(L, 1) >= 24u &&
      *(void **)(ud + 0x08) == (void *)(g_opt_pie + DST_OFF_DB_SIM_CN) &&
      *(void **)(ud + 0x00) != NULL) {
    int32_t guid = (int32_t)(uint32_t)lua_tointeger(L, 2);
    if (sj_dir_sim_finish_spawn(*(void **)(ud + 0x00), guid, &out) == 1) {
      lua_pushnumber(L, out);
      return 1;
    }
  }
  lua_pushnil(L);
  return 1;
}

#if SJ_DIRECT_MAX_NATIVE_ARGS >= 5
static int32_t sj_dir_anim_set_add_colour5(void *proxy, double r, double g, double b, double a)
{
  typedef void (*anim_setcol_fn)(void *comp, const uint32_t *rgba);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  uint32_t cur, rgba;
  if (!comp) return -1;
  cur = *(const uint32_t *)(comp + 0xac);
  if (g_opt_anim_rgba_dedup) {
    if (sj_anim_rgba_mru_hit(&g_anim_add_mru, comp, cur, r, g, b, a))
      return 0;
    if (sj_anim_rgba_dedup_raw(cur, r, g, b, a, &rgba)) {
      sj_anim_rgba_mru_store(&g_anim_add_mru, comp, r, g, b, a, rgba);
      return 0;
    }
  } else {
    rgba = sj_anim_pack_rgba(r, g, b, a);
  }
  ((anim_setcol_fn)(g_opt_pie + DST_OFF_ANIM_SETADDCOL_FN))(comp, &rgba);
  if (g_opt_anim_rgba_dedup)
    sj_anim_rgba_mru_store(&g_anim_add_mru, comp, r, g, b, a, rgba);
  return 0;
}

static int32_t sj_dir_anim_set_mult_colour5(void *proxy, double r, double g, double b, double a)
{
  typedef void (*anim_setcol_fn)(void *comp, const uint32_t *rgba);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  uint32_t cur, rgba;
  if (!comp) return -1;
  cur = *(const uint32_t *)(comp + 0xb0);
  if (g_opt_anim_rgba_dedup) {
    if (sj_anim_rgba_mru_hit(&g_anim_mult_mru, comp, cur, r, g, b, a))
      return 0;
    if (sj_anim_rgba_dedup_raw(cur, r, g, b, a, &rgba)) {
      sj_anim_rgba_mru_store(&g_anim_mult_mru, comp, r, g, b, a, rgba);
      return 0;
    }
  } else {
    rgba = sj_anim_pack_rgba(r, g, b, a);
  }
  ((anim_setcol_fn)(g_opt_pie + DST_OFF_ANIM_SETMULTCOL_FN))(comp, &rgba);
  if (g_opt_anim_rgba_dedup)
    sj_anim_rgba_mru_store(&g_anim_mult_mru, comp, r, g, b, a, rgba);
  return 0;
}
#endif

/* Helper: verify a Luna C method slot on a metatable still holds the stock C closure. */
static int sj_mt_slot_is_stock_luna(lua_State *L, int mt_idx, const char *method,
                                    uintptr_t thunk_rva, uintptr_t reg_rva)
{
  int top = lua_gettop(L);
  int match = 0;
  lua_pushstring(L, method);
  lua_rawget(L, mt_idx);
  if (lua_iscfunction(L, -1) &&
      lua_tocfunction(L, -1) == (lua_CFunction)(g_opt_pie + thunk_rva)) {
    if (lua_getupvalue(L, -1, 1) != NULL) {
      if (lua_islightuserdata(L, -1) &&
          lua_touserdata(L, -1) == (void *)(g_opt_pie + reg_rva)) {
        match = 1;
      }
      lua_pop(L, 1);
    }
  }
  lua_settop(L, top);
  return match;
}

static lua_State *g_anim_wrap_L = NULL;

static void sj_anim_install_traceable_wrappers(lua_State *L)
{
  int top;
  const char *anim_cn;
  int mt_idx;

  if (!L || !g_opt_anim_tag_addcomp || !g_direct_bridge_ready || L == g_anim_wrap_L)
    return;
  g_anim_wrap_L = L;

  top = lua_gettop(L);
  anim_cn = *(const char *const *)(g_opt_pie + DST_OFF_DB_ANIM_CN);
  if (!anim_cn) {
    lua_settop(L, top);
    return;
  }
  lua_getfield(L, LUA_REGISTRYINDEX, anim_cn);
  if (!lua_istable(L, -1)) {
    g_anim_wrap_L = NULL; /* retry once AnimState MT is registered */
    lua_settop(L, top);
    return;
  }
  /* Lunar stores methods on mt.__index (a separate methods table). */
  lua_pushliteral(L, "__index");
  lua_rawget(L, -2);
  if (lua_istable(L, -1)) {
    mt_idx = lua_gettop(L);
  } else {
    lua_pop(L, 1);
    mt_idx = lua_gettop(L);
  }

  /* 1. Traceable 1-arg / 2-arg PlayAnimation wrapper (only if stock C closure). */
  if (sj_mt_slot_is_stock_luna(L, mt_idx, "PlayAnimation",
                               DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_PLAYANIM)) {
    static const char k_pa_src[] =
      "local orig, play2, ty = ...\n"
      "return function(self, anim, loop)\n"
      "  if loop == nil then return orig(self, anim)\n"
      "  elseif ty(anim) == 'string' and ty(loop) == 'boolean' then\n"
      "    return play2(self, anim, loop)\n"
      "  end\n"
      "  return orig(self, anim, loop)\n"
      "end\n";
    if (luaL_loadbuffer(L, k_pa_src, sizeof(k_pa_src) - 1, "=[sj_anim_play]") == 0) {
      lua_pushliteral(L, "PlayAnimation");
      lua_rawget(L, mt_idx);
      lua_pushcfunction(L, sj_lua_anim_play2);
      lua_getfield(L, LUA_GLOBALSINDEX, "type");
      if (lua_isfunction(L, -1) && lua_pcall(L, 3, 1, 0) == 0 && lua_isfunction(L, -1)) {
        lua_pushliteral(L, "PlayAnimation");
        lua_insert(L, -2);
        lua_rawset(L, mt_idx);
      }
    }
    lua_settop(L, mt_idx);
  }

#if SJ_DIRECT_MAX_NATIVE_ARGS < 5
  /* 2. Traceable SetAddColour & SetMultColour wrappers packing [0,1] RGBA in LuaJIT
        trace -> 2-arg Direct-Bridge leaf (zero trace exits on 17,466 UpdateTint calls!). */
  {
    static const char k_col_src[] =
      "local orig, fast_rgba, ty, fl = ...\n"
      "return function(self, r, g, b, a)\n"
      "  if ty(r) == 'number' and ty(g) == 'number' and ty(b) == 'number' and ty(a) == 'number'\n"
      "     and r >= 0 and r <= 1 and g >= 0 and g <= 1 and b >= 0 and b <= 1 and a >= 0 and a <= 1 then\n"
      "    local rgba = fl(r * 255 + 0.5) + fl(g * 255 + 0.5) * 256\n"
      "               + fl(b * 255 + 0.5) * 65536 + fl(a * 255 + 0.5) * 16777216\n"
      "    return fast_rgba(self, rgba)\n"
      "  end\n"
      "  return orig(self, r, g, b, a)\n"
      "end\n";
    int which;
    for (which = 0; which < 2; which++) {
      const char *mname = which == 0 ? "SetAddColour" : "SetMultColour";
      uintptr_t reg_rva = which == 0 ? DST_OFF_DB_ANIM_SETADDCOL : DST_OFF_DB_ANIM_SETMULTCOL;
      lua_CFunction fast_cf = which == 0 ? sj_lua_anim_set_add_rgba : sj_lua_anim_set_mult_rgba;
      if (!sj_mt_slot_is_stock_luna(L, mt_idx, mname, DST_OFF_DB_ANIM_THUNK, reg_rva))
        continue;
      if (luaL_loadbuffer(L, k_col_src, sizeof(k_col_src) - 1, "=[sj_anim_col]") == 0) {
        lua_pushstring(L, mname);
        lua_rawget(L, mt_idx);
        lua_pushcfunction(L, fast_cf);
        lua_getfield(L, LUA_GLOBALSINDEX, "type");
        lua_getfield(L, LUA_GLOBALSINDEX, "math");
        if (lua_istable(L, -1)) {
          lua_getfield(L, -1, "floor");
          lua_remove(L, -2);
        }
        if (lua_isfunction(L, -1) && lua_isfunction(L, -2) &&
            lua_pcall(L, 4, 1, 0) == 0 && lua_isfunction(L, -1)) {
          lua_pushstring(L, mname);
          lua_insert(L, -2);
          lua_rawset(L, mt_idx);
        }
      }
      lua_settop(L, mt_idx);
    }
  }
#endif

  lua_settop(L, top);
}

/* Opt 35: Fast AnimState:SetAddColour (0xd8ae0) & SetMultColour (0xd8840) hooks
   with identical-colour early exit (eliminates 8,733+ redundant frozen UpdateTint calls). */
typedef int (*anim_lua_method_fn)(void *proxy, lua_State *L);
static anim_lua_method_fn g_orig_anim_set_add_colour  = NULL;
static anim_lua_method_fn g_orig_anim_set_mult_colour = NULL;

static int sj_anim_set_add_colour_hook(void *proxy, lua_State *L)
{
  typedef void (*anim_setcol_fn)(void *comp, const uint32_t *rgba);
  uint8_t *comp;
  if (g_opt_anim_tag_addcomp && L != g_anim_wrap_L)
    sj_anim_install_traceable_wrappers(L);
  comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (comp &&
      lua_type(L, 1) == LUA_TNUMBER &&
      lua_type(L, 2) == LUA_TNUMBER &&
      lua_type(L, 3) == LUA_TNUMBER &&
      lua_type(L, 4) == LUA_TNUMBER) {
    double r = lua_tonumber(L, 1), g = lua_tonumber(L, 2);
    double b = lua_tonumber(L, 3), a = lua_tonumber(L, 4);
    uint32_t cur = *(const uint32_t *)(comp + 0xac);
    uint32_t rgba;
    if (g_opt_anim_rgba_dedup) {
      if (sj_anim_rgba_mru_hit(&g_anim_add_mru, comp, cur, r, g, b, a))
        return 0;
      if (sj_anim_rgba_dedup_raw(cur, r, g, b, a, &rgba)) {
        sj_anim_rgba_mru_store(&g_anim_add_mru, comp, r, g, b, a, rgba);
        return 0;
      }
    } else {
      rgba = sj_anim_pack_rgba(r, g, b, a);
    }
    ((anim_setcol_fn)(g_opt_pie + DST_OFF_ANIM_SETADDCOL_FN))(comp, &rgba);
    if (g_opt_anim_rgba_dedup)
      sj_anim_rgba_mru_store(&g_anim_add_mru, comp, r, g, b, a, rgba);
    return 0;
  }
  return g_orig_anim_set_add_colour(proxy, L);
}

static int sj_anim_set_mult_colour_hook(void *proxy, lua_State *L)
{
  typedef void (*anim_setcol_fn)(void *comp, const uint32_t *rgba);
  uint8_t *comp;
  if (g_opt_anim_tag_addcomp && L != g_anim_wrap_L)
    sj_anim_install_traceable_wrappers(L);
  comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (comp &&
      lua_type(L, 1) == LUA_TNUMBER &&
      lua_type(L, 2) == LUA_TNUMBER &&
      lua_type(L, 3) == LUA_TNUMBER &&
      lua_type(L, 4) == LUA_TNUMBER) {
    double r = lua_tonumber(L, 1), g = lua_tonumber(L, 2);
    double b = lua_tonumber(L, 3), a = lua_tonumber(L, 4);
    uint32_t cur = *(const uint32_t *)(comp + 0xb0);
    uint32_t rgba;
    if (g_opt_anim_rgba_dedup) {
      if (sj_anim_rgba_mru_hit(&g_anim_mult_mru, comp, cur, r, g, b, a))
        return 0;
      if (sj_anim_rgba_dedup_raw(cur, r, g, b, a, &rgba)) {
        sj_anim_rgba_mru_store(&g_anim_mult_mru, comp, r, g, b, a, rgba);
        return 0;
      }
    } else {
      rgba = sj_anim_pack_rgba(r, g, b, a);
    }
    ((anim_setcol_fn)(g_opt_pie + DST_OFF_ANIM_SETMULTCOL_FN))(comp, &rgba);
    if (g_opt_anim_rgba_dedup)
      sj_anim_rgba_mru_store(&g_anim_mult_mru, comp, r, g, b, a, rgba);
    return 0;
  }
  return g_orig_anim_set_mult_colour(proxy, L);
}

static int install_opt_anim_colour_fast(void)
{
  /* 0xd8ae0 & 0xd8840: endbr64; push r12 (2B); push rbp (1B); push rbx (1B);
     mov rbx, rdi (3B) -> 7B stolen after endbr64 */
  static const uint8_t p_col[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x54,0x55,0x53, 0x48,0x89,0xfb, 0x48,0x81,0xec,0xb0,0x00
  };
  static const uint8_t p_add_fn[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x8b,0x06, 0x39,0x87,0xac,0x00,0x00,0x00, 0x75,0x02,0xc3,0x90
  };
  static const uint8_t p_mult_fn[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x8b,0x06, 0x39,0x87,0xb0,0x00,0x00,0x00, 0x75,0x02,0xc3,0x90
  };
  void *o_add = NULL, *o_mult = NULL;
  int ok = 0;

  if (opt_verify_bytes(DST_OFF_ANIM_SETADDCOL_FN, p_add_fn, sizeof(p_add_fn), "canim_setaddcol") &&
      opt_install_callorig(DST_OFF_ANIM_SETADDCOL_M, p_col, 7,
                           (void *)sj_anim_set_add_colour_hook, &o_add,
                           "anim_setaddcol")) {
    g_orig_anim_set_add_colour = (anim_lua_method_fn)o_add;
    ok = 1;
  }
  if (opt_verify_bytes(DST_OFF_ANIM_SETMULTCOL_FN, p_mult_fn, sizeof(p_mult_fn), "canim_setmultcol") &&
      opt_install_callorig(DST_OFF_ANIM_SETMULTCOL_M, p_col, 7,
                           (void *)sj_anim_set_mult_colour_hook, &o_mult,
                           "anim_setmultcol")) {
    g_orig_anim_set_mult_colour = (anim_lua_method_fn)o_mult;
    ok = 1;
  }
  return ok;
}

static int g_direct_bridge_r9_on = 1;
static int g_direct_bridge_r11_raytest_ok = 0;
#ifdef STARVEJIT_HAS_DIRECT_CFUNC_R12
static int sj_verify_r12_nv_direct(void);
static int sj_register_r12_nv_direct(struct lua_State *L);
#endif

static int verify_opt_direct_bridge(int en_r8, int en_r9)
{
  static const uint8_t endbr64[4] = { 0xf3, 0x0f, 0x1e, 0xfa };
  static const uintptr_t helper_rvas_r7[] = {
    DST_OFF_DB_TRANSFORM_WPOS_VFN,
    DST_OFF_DB_TRANSFORM_SETPOS_FN,
    DST_OFF_DB_TRANSFORM_SETROT_FN,
    DST_OFF_DB_PHYS_SETPOS_FN,
    DST_OFF_DB_HASHSTR_CTOR_REG,
    DST_OFF_DB_TAGSET_ADD,
    DST_OFF_DB_TAGSET_REMOVE,
    DST_OFF_DB_PHYSICS_SETMVEL_FN,
    DST_OFF_DB_PHYSICS_GETMSPD_FN,
    DST_OFF_DB_PHYSICS_STOP_FN,
    DST_OFF_DB_PHYSICS_SETMVELOVR_FN,
    DST_OFF_DB_PHYSICS_CLRMVELOVR_FN,
    DST_OFF_DB_PHYSICS_TELEPOST_FN,
    DST_OFF_DB_PHYSICS_SETCMASK_FN,
    DST_OFF_DB_ENTITY_SETVIS_FN,
    DST_OFF_ENT_SET_PRISTINE,
    DST_OFF_DB_ANIM_ANIMDONE_FN,
    DST_OFF_DB_MAP_GETTILEATPT_FN,
    DST_OFF_DB_MAP_ISVISGNDATPT_FN,
    DST_OFF_DIRTY_NV_VEC_REALLOC,
    DST_OFF_DB_TRANSFORM_SETSCALE_FN,
    DST_OFF_DB_TRANSFORM_SETFACED_FN,
    DST_OFF_DB_PHYSICS_SETMASS_FN,
    DST_OFF_DB_PHYSICS_SETCGROUP_FN,
    DST_OFF_DB_PHYSICS_SETFRIC_FN,
    DST_OFF_DB_PHYSICS_SETREST_FN,
    DST_OFF_DB_PHYSICS_SETDAMP_FN,
    DST_OFF_DB_ANIM_PLAYANIM_FN,
    DST_OFF_DB_ANIM_SETBUILD_FN,
    DST_OFF_DB_ANIM_SETBANK_FN,
    DST_OFF_DB_ANIM_SETLAYER_FN,
    DST_OFF_DB_ANIM_PUSHANIM_FN,
    DST_OFF_DB_ANIM_PAUSERES_FN,
    DST_OFF_DB_ANIM_SETPERCENT_FN,
    DST_OFF_DB_ANIM_SETTIME_FN,
    DST_OFF_DB_ANIM_SETDTMUL_FN,
    DST_OFF_DB_ANIM_OVRSYM_FN,
    DST_OFF_DB_ANIM_CLROVRSYM_FN,
    DST_OFF_DB_ANIM_SETFINOFS_FN,
    DST_OFF_DB_ANIM_SETSORTORD_FN,
    DST_OFF_DB_ANIM_SETORIENT_FN,
    DST_OFF_DB_ANIM_SETBLOOM_FN,
    DST_OFF_DB_ANIM_SETHAUNT_FN,
    DST_OFF_DB_SOUND_KILL_FN,
    DST_OFF_DB_SOUND_KILLALL_FN,
    DST_OFF_DB_SOUND_PLAY1_FN,
    DST_OFF_DB_DYNSHAD_SETSIZE_FN,
    DST_OFF_DB_LIGHT_ENABLE_FN,
    DST_OFF_DB_LIGHT_SETRADIUS_FN,
    DST_OFF_DB_LIGHT_SETFALLOFF_FN,
    DST_OFF_DB_LIGHT_SETINTENS_FN,
    DST_OFF_DB_LIGHT_SETCOLOUR_FN,
    DST_OFF_DB_MINIMAP_SETICON_FN,
  };
  static const uintptr_t helper_rvas_r8[] = {
    DST_OFF_DB_ENTITY_SETPREFAB_FN,
    DST_OFF_DB_ENTITY_SETAABB_FN,
    DST_OFF_DB_TRANSFORM_GETFROT_FN,
    DST_OFF_DB_TRANSFORM_UPDATE_FN,
    DST_OFF_DB_TRANSFORM_CLRHIST_FN,
    DST_OFF_DB_PHYSICS_GETVEL_FN,
    DST_OFF_DB_PHYSICS_SETCOLL_FN,
    DST_OFF_DB_PHYSICS_SETTEMPM0_FN,
    DST_OFF_DB_PHYSICS_CLRHIST_FN,
    DST_OFF_DB_ANIM_HIDE_FN,
    DST_OFF_DB_ANIM_SHOW_FN,
    DST_OFF_DB_ANIM_HIDESYM_FN,
    DST_OFF_DB_ANIM_SHOWSYM_FN,
    DST_OFF_DB_ANIM_SETHUE_FN,
    DST_OFF_DB_ANIM_SETSAT_FN,
    DST_OFF_DB_ANIM_SETBRIGHT_FN,
    DST_OFF_DB_ANIM_SETFRAME_FN,
    DST_OFF_DB_ANIM_CLRALLOVR_FN,
    DST_OFF_DB_LIGHT_ENCLIMOD_FN,
    DST_OFF_DB_SOUND_PLAYING_FN,
    DST_OFF_NETIDOBJ_GET_ID,
  };
  static const uintptr_t helper_rvas_r9[] = {
    DST_OFF_ANIM_SETADDCOL_FN,
    DST_OFF_ANIM_SETMULTCOL_FN,
    DST_OFF_ENT_POST_SPAWN_FN,
    DST_OFF_RM3_REFERENCE,
  };
  size_t total = sizeof(g_dst_direct_specs) / sizeof(g_dst_direct_specs[0]);
  size_t nspec = en_r8 ? (en_r9 ? total : k_direct_bridge_r8_count) : k_direct_bridge_r7_count;
  size_t i;
  int extra = 0;

  for (i = 0; i < sizeof(helper_rvas_r7) / sizeof(helper_rvas_r7[0]); i++) {
    if (!opt_verify_bytes(helper_rvas_r7[i], endbr64, 4, "direct_bridge_helper"))
      return 0;
  }
  if (en_r8) {
    for (i = 0; i < sizeof(helper_rvas_r8) / sizeof(helper_rvas_r8[0]); i++) {
      if (!opt_verify_bytes(helper_rvas_r8[i], endbr64, 4, "direct_bridge_helper_r8"))
        return 0;
    }
  }
  if (en_r9) {
    for (i = 0; i < sizeof(helper_rvas_r9) / sizeof(helper_rvas_r9[0]); i++) {
      if (!opt_verify_bytes(helper_rvas_r9[i], endbr64, 4, "direct_bridge_helper_r9"))
        return 0;
    }
    extra = 5; /* AnimState rgba/play2 (3) + Sim fast-spawn helpers (2) */
#if SJ_DIRECT_MAX_NATIVE_ARGS >= 5
    extra += 2; /* Native 5-arg AnimState SetAddColour / SetMultColour */
#endif
  }

  for (i = 0; i < nspec; i++) {
    const SjDirectSpec *s = &g_dst_direct_specs[i];
    const char *cn_str = *(const char *const *)(g_opt_pie + s->cn_rva);
    const char *reg_name = *(const char *const *)(g_opt_pie + s->reg_rva);
    uintptr_t reg_mfunc = *(const uintptr_t *)(g_opt_pie + s->reg_rva + 8);
    uintptr_t reg_adj = *(const uintptr_t *)(g_opt_pie + s->reg_rva + 16);
    uintptr_t exp_mfunc = s->mfunc_is_rva ? (g_opt_pie + s->expected_mfunc) : s->expected_mfunc;

    if (!opt_verify_bytes(s->thunk_rva, endbr64, 4, s->class_name))
      return 0;
    if (!cn_str || strcmp(cn_str, s->class_name) != 0)
      return 0;
    if (!reg_name || strcmp(reg_name, s->method_name) != 0)
      return 0;
    if (reg_mfunc != exp_mfunc || reg_adj != 0)
      return 0;
  }

  /* Opt 50A: Independently verify AnimState:SetRayTestOnBB (0x526160 -> 0xd04d0 -> 0xb5260). */
  g_direct_bridge_r11_raytest_ok = 0;
  if (g_opt_spawn_c_direct) {
    const char *cn_str = *(const char *const *)(g_opt_pie + DST_OFF_DB_ANIM_CN);
    const char *reg_name = *(const char *const *)(g_opt_pie + DST_OFF_DB_ANIM_SETRAYTEST);
    uintptr_t reg_mfunc = *(const uintptr_t *)(g_opt_pie + DST_OFF_DB_ANIM_SETRAYTEST + 8);
    uintptr_t reg_adj = *(const uintptr_t *)(g_opt_pie + DST_OFF_DB_ANIM_SETRAYTEST + 16);
    if (opt_verify_bytes(DST_OFF_DB_ANIM_THUNK, endbr64, 4, "AnimState") &&
        opt_verify_bytes(DST_OFF_DB_ANIM_SETRAYTEST_FN, endbr64, 4, "SetRayTestOnBB") &&
        cn_str && strcmp(cn_str, "AnimState") == 0 &&
        reg_name && strcmp(reg_name, "SetRayTestOnBB") == 0 &&
        reg_mfunc == (g_opt_pie + DST_OFF_DB_ANIM_SETRAYTEST_M) &&
        reg_adj == 0) {
      g_direct_bridge_r11_raytest_ok = 1;
      extra += 1;
    }
  }
#ifdef STARVEJIT_HAS_DIRECT_CFUNC_R12
  if (g_opt_nv_direct_v2)
    extra += sj_verify_r12_nv_direct();
#endif
  return (int)nspec + extra;
}

int sj_dst_opt_linux_register_direct(struct lua_State *L)
{
  size_t total = sizeof(g_dst_direct_specs) / sizeof(g_dst_direct_specs[0]);
  size_t nspec = g_direct_bridge_r8_on
      ? (g_direct_bridge_r9_on ? total : k_direct_bridge_r8_count)
      : k_direct_bridge_r7_count;
  size_t i;
  int reg_ok = 0;
  if (!L || !g_opt_pie || !g_direct_bridge_ready)
    return 0;

  for (i = 0; i < nspec; i++) {
    const SjDirectSpec *s = &g_dst_direct_specs[i];
    SJDirectCFuncDesc d;
    memset(&d, 0, sizeof(d));
    d.lua_cfunc = (lua_CFunction)(g_opt_pie + s->thunk_rva);
    d.match_uv0_lud = 1;
    d.expected_uv0_lud = (void *)(g_opt_pie + s->reg_rva);
    d.native_fn = s->native_fn;
    d.nlua_args = s->nlua_args;
    d.nnative_args = s->nnative_args;
    memcpy(d.arg_kinds, s->arg_kinds, sizeof(d.arg_kinds));
    d.ret_kind = s->ret_kind;
    d.flags = s->flags;
    d.ud_mt_name = s->class_name;
    d.min_ud_len = 24u;
    d.tag_ofs = 8u;
    d.this_ofs = 0u;
    d.expected_tag = (void *)(g_opt_pie + s->cn_rva);
    d.str_hash_fn = s->str_hash_fn;
    /* Opt 50B: Upgrade AnimState:Show to pure-GPR NOFPRCLOBBER SJ_DARG_STR_HASH leaf. */
    if (g_opt_spawn_c_direct && s->reg_rva == DST_OFF_DB_ANIM_SHOW) {
      d.native_fn = (void *)sj_dir_anim_show_fast;
      d.arg_kinds[1] = SJ_DARG_STR_HASH;
      d.flags = SJ_DCALL_NOFPRCLOBBER;
      d.str_hash_fn = sj_dst_string_hash;
    }
    if (starvejit_register_direct_cfunc(L, &d) == 0)
      reg_ok++;
  }

  /* Opt 50A: Register AnimState:SetRayTestOnBB pure-GPR NOFPRCLOBBER leaf. */
  if (g_opt_spawn_c_direct && g_direct_bridge_r11_raytest_ok) {
    SJDirectCFuncDesc d;
    memset(&d, 0, sizeof(d));
    d.lua_cfunc = (lua_CFunction)(g_opt_pie + DST_OFF_DB_ANIM_THUNK);
    d.match_uv0_lud = 1;
    d.expected_uv0_lud = (void *)(g_opt_pie + DST_OFF_DB_ANIM_SETRAYTEST);
    d.native_fn = (void *)sj_dir_anim_set_ray_test_on_bb;
    d.nlua_args = 2;
    d.nnative_args = 2;
    d.arg_kinds[0] = SJ_DARG_SELF_THIS;
    d.arg_kinds[1] = SJ_DARG_STRICT_BOOL;
    d.ret_kind = SJ_DRET_VOID;
    d.flags = SJ_DCALL_NOFPRCLOBBER;
    d.ud_mt_name = "AnimState";
    d.min_ud_len = 24u;
    d.tag_ofs = 8u;
    d.this_ofs = 0u;
    d.expected_tag = (void *)(g_opt_pie + DST_OFF_DB_ANIM_CN);
    if (starvejit_register_direct_cfunc(L, &d) == 0)
      reg_ok++;
  }

  /* Opt 40A + Opt 41: Register bare C helper Direct-Bridge leaves (match_uv0_lud = 0). */
  if (g_direct_bridge_r9_on) {
    SJDirectCFuncDesc d;

    /* 1. AnimState SetAddColour packed RGBA (2-arg) */
    memset(&d, 0, sizeof(d));
    d.lua_cfunc = sj_lua_anim_set_add_rgba;
    d.native_fn = (void *)sj_dir_anim_set_add_rgba;
    d.nlua_args = 2; d.nnative_args = 2;
    d.arg_kinds[0] = SJ_DARG_SELF_THIS;
    d.arg_kinds[1] = SJ_DARG_NUM;
    d.ret_kind = SJ_DRET_VOID;
    d.ud_mt_name = "AnimState"; d.min_ud_len = 24u; d.tag_ofs = 8u; d.this_ofs = 0u;
    d.expected_tag = (void *)(g_opt_pie + DST_OFF_DB_ANIM_CN);
    if (starvejit_register_direct_cfunc(L, &d) == 0) reg_ok++;

    /* 2. AnimState SetMultColour packed RGBA (2-arg) */
    d.lua_cfunc = sj_lua_anim_set_mult_rgba;
    d.native_fn = (void *)sj_dir_anim_set_mult_rgba;
    if (starvejit_register_direct_cfunc(L, &d) == 0) reg_ok++;

    /* 3. AnimState PlayAnimation 2-arg (self, anim_str, loop_bool) */
    memset(&d, 0, sizeof(d));
    d.lua_cfunc = sj_lua_anim_play2;
    d.native_fn = (void *)sj_dir_anim_play_anim2;
    d.nlua_args = 3; d.nnative_args = 3;
    d.arg_kinds[0] = SJ_DARG_SELF_THIS;
    d.arg_kinds[1] = SJ_DARG_STR_PTR;
    d.arg_kinds[2] = SJ_DARG_STRICT_BOOL;
    d.ret_kind = SJ_DRET_VOID;
    d.ud_mt_name = "AnimState"; d.min_ud_len = 24u; d.tag_ofs = 8u; d.this_ofs = 0u;
    d.expected_tag = (void *)(g_opt_pie + DST_OFF_DB_ANIM_CN);
    if (starvejit_register_direct_cfunc(L, &d) == 0) reg_ok++;

    /* 4. Sim can_fast_spawn (1-arg pure-GPR leaf) */
    memset(&d, 0, sizeof(d));
    d.lua_cfunc = sj_lua_sim_can_fast_spawn;
    d.native_fn = (void *)sj_dir_sim_can_fast_spawn;
    d.nlua_args = 1; d.nnative_args = 1;
    d.arg_kinds[0] = SJ_DARG_SELF_THIS;
    d.ret_kind = SJ_DRET_BOOL;
    d.flags = SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ;
    d.ud_mt_name = "Sim"; d.min_ud_len = 24u; d.tag_ofs = 8u; d.this_ofs = 0u;
    d.expected_tag = (void *)(g_opt_pie + DST_OFF_DB_SIM_CN);
    if (starvejit_register_direct_cfunc(L, &d) == 0) reg_ok++;

    /* 5. Sim finish_spawn (2-arg -> optional number guid) */
    memset(&d, 0, sizeof(d));
    d.lua_cfunc = sj_lua_sim_finish_spawn;
    d.native_fn = (void *)sj_dir_sim_finish_spawn;
    d.nlua_args = 2; d.nnative_args = 3;
    d.arg_kinds[0] = SJ_DARG_SELF_THIS;
    d.arg_kinds[1] = SJ_DARG_INT32;
    d.arg_kinds[2] = SJ_DARG_OUT3_PTR;
    d.ret_kind = SJ_DRET_OPT_NUM;
    d.ud_mt_name = "Sim"; d.min_ud_len = 24u; d.tag_ofs = 8u; d.this_ofs = 0u;
    d.expected_tag = (void *)(g_opt_pie + DST_OFF_DB_SIM_CN);
    if (starvejit_register_direct_cfunc(L, &d) == 0) reg_ok++;

#if SJ_DIRECT_MAX_NATIVE_ARGS >= 5
    /* Native 5-arg AnimState:SetAddColour & SetMultColour when VM supports >=5 args. */
    memset(&d, 0, sizeof(d));
    d.lua_cfunc = (lua_CFunction)(g_opt_pie + DST_OFF_DB_ANIM_THUNK);
    d.match_uv0_lud = 1;
    d.expected_uv0_lud = (void *)(g_opt_pie + DST_OFF_DB_ANIM_SETADDCOL);
    d.native_fn = (void *)sj_dir_anim_set_add_colour5;
    d.nlua_args = 5; d.nnative_args = 5;
    d.arg_kinds[0] = SJ_DARG_SELF_THIS;
    d.arg_kinds[1] = SJ_DARG_NUM;
    d.arg_kinds[2] = SJ_DARG_NUM;
    d.arg_kinds[3] = SJ_DARG_NUM;
    d.arg_kinds[4] = SJ_DARG_NUM;
    d.ret_kind = SJ_DRET_VOID;
    d.ud_mt_name = "AnimState"; d.min_ud_len = 24u; d.tag_ofs = 8u; d.this_ofs = 0u;
    d.expected_tag = (void *)(g_opt_pie + DST_OFF_DB_ANIM_CN);
    if (starvejit_register_direct_cfunc(L, &d) == 0) reg_ok++;

    d.expected_uv0_lud = (void *)(g_opt_pie + DST_OFF_DB_ANIM_SETMULTCOL);
    d.native_fn = (void *)sj_dir_anim_set_mult_colour5;
    if (starvejit_register_direct_cfunc(L, &d) == 0) reg_ok++;
#endif
  }

#ifdef STARVEJIT_HAS_DIRECT_CFUNC_R12
  if (g_opt_nv_direct_v2)
    reg_ok += sj_register_r12_nv_direct(L);
#endif

  return reg_ok;
}

#else

static int install_opt_anim_colour_fast(void)
{
  return 0;
}

static int verify_opt_direct_bridge(int en_r8, int en_r9)
{
  (void)en_r8;
  (void)en_r9;
  return 0;
}

int sj_dst_opt_linux_register_direct(struct lua_State *L)
{
  (void)L;
  return 0;
}

#endif /* !STARVEJIT_OPT_UNIT_TEST && STARVEJIT_HAS_DIRECT_CFUNC */

/* =========================================================================
** Opt 14: cSimulation::FixedUpdate 1-Sim-Tick / 60Hz-Frame Backlog Pacing
** ========================================================================= */

#ifndef STARVEJIT_OPT_UNIT_TEST
typedef struct SjFixedUpdatePacer {
  void *last_sim;
  float backlog;
} SjFixedUpdatePacer;
#endif

#define SJ_FU_TICK_DT          0.03333333507180214f /* 1/30 s (0x43f4c4) */
#define SJ_FU_MAX_INCOMING_DT  0.13333334028720856f /* 4/30 s (0x448de8) */
#define SJ_FU_MAX_BACKLOG      0.2666666805744171f  /* 8/30 s max buffered */
#define SJ_FU_MAX_STEP_SCALED  0.033330f            /* strictly < TICK_DT -> <=1 Physics step */

typedef uint8_t (*sim_fixed_update_fn)(void *sim, float dt, uint8_t arg2);
static sim_fixed_update_fn g_orig_fixed_update = NULL;
static SjFixedUpdatePacer  g_fixed_update_pacer = { NULL, 0.0f };

SJ_OPT_API float sj_fixed_update_pace(SjFixedUpdatePacer *pacer, void *sim,
                                      float dt, float time_scale,
                                      float sim_acc, float static_acc,
                                      int paused_or_reset)
{
  float max_acc, max_scaled, avail_scaled, step;

  if (sim != pacer->last_sim) {
    pacer->last_sim = sim;
    pacer->backlog = 0.0f;
  }

  if (paused_or_reset || !(time_scale > 0.0f) || !(dt >= 0.0f && dt < 1e6f)) {
    pacer->backlog = 0.0f;
    return dt;
  }

  if (dt > SJ_FU_MAX_INCOMING_DT)
    dt = SJ_FU_MAX_INCOMING_DT;

  pacer->backlog += dt;
  if (pacer->backlog > SJ_FU_MAX_BACKLOG)
    pacer->backlog = SJ_FU_MAX_BACKLOG;

  max_acc = (sim_acc > static_acc) ? sim_acc : static_acc;
  max_scaled = (2.0f * SJ_FU_TICK_DT - 1e-4f) - max_acc;
  if (max_scaled > SJ_FU_MAX_STEP_SCALED)
    max_scaled = SJ_FU_MAX_STEP_SCALED;
  if (max_scaled < 0.0f)
    max_scaled = 0.0f;

  avail_scaled = pacer->backlog * time_scale;
  if (avail_scaled <= max_scaled) {
    step = pacer->backlog;
    pacer->backlog = 0.0f;
    return step;
  }

  step = max_scaled / time_scale;
  if (step >= pacer->backlog) {
    step = pacer->backlog;
    pacer->backlog = 0.0f;
  } else {
    pacer->backlog -= step;
  }
  return step;
}

static uint8_t sj_fixed_update_hook(void *sim, float dt, uint8_t arg2)
{
  const uint8_t *s = (const uint8_t *)sim;
  const uint8_t *nm = *(const uint8_t *const *)(g_opt_pie + DST_OFF_NM_GLOBAL_PTR);
  int paused_or_reset = (s[0x78] != 0 || s[0x79] != 0 || s[0x7a] != 0 ||
                         s[0x2b8] != 0 || (nm != NULL && nm[0x1a48] != 0));
  float time_scale = *(const float *)(s + 0x74);
  float sim_acc    = *(const float *)(s + 0x2a0);
  float static_acc = *(const float *)(s + 0x2a4);
  float paced_dt = sj_fixed_update_pace(&g_fixed_update_pacer, sim, dt,
                                        time_scale, sim_acc, static_acc,
                                        paused_or_reset);
  return g_orig_fixed_update(sim, paced_dt, arg2);
}

static int install_opt_fixed_update(void)
{
  /* 0x1a2b50: endbr64; push r15; mov r15d, esi (5B stolen) */
  static const uint8_t p_fu[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x41,0x89,0xf7,0x41,0x56,0x41,0x55,0x41,0x54,0x55
  };
  void *orig_fn = NULL;
  if (!opt_verify_bytes(DST_OFF_SIM_FIXED_UPDATE, p_fu, sizeof(p_fu), "fixed_update"))
    return 0;
  if (!opt_install_callorig(DST_OFF_SIM_FIXED_UPDATE, p_fu, 5,
                            (void *)sj_fixed_update_hook, &orig_fn,
                            "fixed_update"))
    return 0;
  g_orig_fixed_update = (sim_fixed_update_fn)orig_fn;
  return 1;
}

/* =========================================================================
** Mid-function JMP rel32 patch helper (used by Opts 15, 16, 17)
** ========================================================================= */

static int opt_patch_mid_jmp(uintptr_t site_rva, const uint8_t *expected,
                             size_t expected_len, const uint8_t *stub,
                             size_t nop_to_len, const char *name)
{
  uint8_t patch[16];
  uint8_t *site = (uint8_t *)(g_opt_pie + site_rva);
  intptr_t rel;
  int32_t rel32;
  size_t k;

  if (nop_to_len < 5 || nop_to_len > sizeof(patch) || nop_to_len > expected_len)
    return 0;
  rel = (intptr_t)(stub - (site + 5));
  if (rel < INT32_MIN || rel > INT32_MAX)
    return 0;
  rel32 = (int32_t)rel;
  patch[0] = 0xe9;
  memcpy(patch + 1, &rel32, sizeof(rel32));
  for (k = 5; k < nop_to_len; k++)
    patch[k] = 0x90;
  return opt_patch_code_bytes(site_rva, expected, expected_len,
                              patch, nop_to_len, name);
}

/* =========================================================================
** Opt 15: RakNet::ReplicaManager3::ReferenceInternal O(1) Fast-Path
** ========================================================================= */

static int install_opt_ref_internal(void)
{
  static const uint8_t p_entry[16] = {
    0xf3,0x0f,0x1e,0xfa,0x55,0x0f,0xb6,0xd2,0x53,0x48,0x89,0xfb,0x48,0x89,0xf7,0x48
  };
  static const uint8_t p_scan[16] = {
    0x8b,0x45,0x18,0x48,0x8b,0x4d,0x10,0x85,0xc0,0x74,0x35,0x8d,0x70,0xff,0x31,0xc0
  };
  uint8_t *stub;
  uintptr_t dst_not_found = g_opt_pie + DST_OFF_RM3_REF_NOT_FOUND;
  uintptr_t dst_scan_cont = g_opt_pie + DST_OFF_RM3_REF_SCAN_CONT;
  intptr_t rel_nf, rel_cont;
  int32_t r32_nf, r32_cont;

  if (!opt_verify_bytes(DST_OFF_RM3_REF_INTERNAL, p_entry, sizeof(p_entry), "rm3_ref_entry") ||
      !opt_verify_bytes(DST_OFF_RM3_REF_SCAN, p_scan, sizeof(p_scan), "rm3_ref_scan"))
    return 0;

  stub = opt_tramp_alloc(32);
  if (!stub) return 0;

  /* Stub (23 bytes):
       cmp qword ptr [rdi+0x48], 0   ; replica->replicaManager == NULL?
       je  0x30d950                  ; brand-new replica -> skip O(N) scan!
       mov eax, dword ptr [rbp+0x18] ; stolen 0x30d910
       mov rcx, qword ptr [rbp+0x10] ; stolen 0x30d913
       jmp 0x30d917                  ; continue stock scan */
  rel_nf   = (intptr_t)(dst_not_found - (uintptr_t)(stub + 11));
  rel_cont = (intptr_t)(dst_scan_cont - (uintptr_t)(stub + 23));
  if (rel_nf < INT32_MIN || rel_nf > INT32_MAX ||
      rel_cont < INT32_MIN || rel_cont > INT32_MAX)
    return 0;
  r32_nf   = (int32_t)rel_nf;
  r32_cont = (int32_t)rel_cont;

  memset(stub, 0x90, 32);
  stub[0] = 0x48; stub[1] = 0x83; stub[2] = 0x7f; stub[3] = 0x48; stub[4] = 0x00;
  stub[5] = 0x0f; stub[6] = 0x84;
  memcpy(stub + 7, &r32_nf, sizeof(r32_nf));
  stub[11] = 0x8b; stub[12] = 0x45; stub[13] = 0x18;
  stub[14] = 0x48; stub[15] = 0x8b; stub[16] = 0x4d; stub[17] = 0x10;
  stub[18] = 0xe9;
  memcpy(stub + 19, &r32_cont, sizeof(r32_cont));

  return opt_patch_mid_jmp(DST_OFF_RM3_REF_SCAN, p_scan, sizeof(p_scan),
                           stub, 7, "rm3_ref_scan");
}

/* =========================================================================
** Opt 16: cEntityManager mAwakeEntities O(1) Hash Index
** ========================================================================= */

#ifndef STARVEJIT_OPT_UNIT_TEST
typedef struct SjAwakeSlot {
  uintptr_t key; /* 0 = empty, 1 = tombstone, else cEntity* */
  uint32_t idx;
  uint32_t pad;
} SjAwakeSlot;

typedef struct SjAwakeIndex {
  void *mgr;
  SjAwakeSlot *slots;
  uint32_t cap;
  uint32_t size;
  uint32_t used;
  size_t tracked_count;
} SjAwakeIndex;
#endif

static SjAwakeIndex g_awake_idx = { NULL, NULL, 0, 0, 0, 0 };

static inline uint32_t sj_awake_hash(uintptr_t k, uint32_t mask)
{
  uint64_t h = (uint64_t)k * 11400714819323198485ULL;
  h ^= h >> 32;
  return (uint32_t)h & mask;
}

#ifdef STARVEJIT_OPT_UNIT_TEST
SJ_OPT_API void sj_awake_idx_init(SjAwakeIndex *ai, void *mgr)
{
  memset(ai, 0, sizeof(*ai));
  ai->mgr = mgr;
}

SJ_OPT_API void sj_awake_idx_free(SjAwakeIndex *ai)
{
  free(ai->slots);
  memset(ai, 0, sizeof(*ai));
}
#endif

SJ_OPT_API void sj_awake_idx_clear(SjAwakeIndex *ai)
{
  if (ai->slots)
    memset(ai->slots, 0, (size_t)ai->cap * sizeof(SjAwakeSlot));
  ai->size = 0;
  ai->used = 0;
  ai->tracked_count = 0;
}

static void sj_awake_idx_rehash(SjAwakeIndex *ai, uint32_t min_cap)
{
  uint32_t cap = 256u;
  SjAwakeSlot *ns;
  uint32_t mask, i;

  while (cap < min_cap && cap < (1u << 26)) cap <<= 1;
  ns = (SjAwakeSlot *)calloc(cap, sizeof(SjAwakeSlot));
  if (!ns) return;

  mask = cap - 1u;
  if (ai->slots) {
    for (i = 0; i < ai->cap; i++) {
      uintptr_t k = ai->slots[i].key;
      if (k > 1u) {
        uint32_t pos = sj_awake_hash(k, mask);
        while (ns[pos].key != 0) pos = (pos + 1u) & mask;
        ns[pos].key = k;
        ns[pos].idx = ai->slots[i].idx;
      }
    }
    free(ai->slots);
  }
  ai->slots = ns;
  ai->cap = cap;
  ai->used = ai->size;
}

static void sj_awake_map_set(SjAwakeIndex *ai, void *ent, uint32_t idx)
{
  uintptr_t k = (uintptr_t)ent;
  uint32_t mask, pos;
  SjAwakeSlot *first_tomb = NULL;

  if (k <= 1u) return;
  if (!ai->slots || (uint64_t)(ai->used + 1u) * 10ULL >= (uint64_t)ai->cap * 7ULL) {
    sj_awake_idx_rehash(ai, ai->size * 2u + 256u);
    if (!ai->slots) return;
  }

  mask = ai->cap - 1u;
  pos = sj_awake_hash(k, mask);
  for (;;) {
    SjAwakeSlot *s = &ai->slots[pos];
    if (s->key == k) {
      s->idx = idx;
      return;
    }
    if (s->key == 1u) {
      if (!first_tomb) first_tomb = s;
    } else if (s->key == 0) {
      if (first_tomb) {
        first_tomb->key = k;
        first_tomb->idx = idx;
        ai->size++;
      } else {
        s->key = k;
        s->idx = idx;
        ai->size++;
        ai->used++;
      }
      return;
    }
    pos = (pos + 1u) & mask;
  }
}

static int sj_awake_map_find(const SjAwakeIndex *ai, void *ent,
                             uint32_t *out_idx, uint32_t *out_pos)
{
  uintptr_t k = (uintptr_t)ent;
  uint32_t mask, pos;

  if (!ai->slots || ai->size == 0 || k <= 1u)
    return 0;
  mask = ai->cap - 1u;
  pos = sj_awake_hash(k, mask);
  for (;;) {
    uintptr_t sk = ai->slots[pos].key;
    if (sk == k) {
      if (out_idx) *out_idx = ai->slots[pos].idx;
      if (out_pos) *out_pos = pos;
      return 1;
    }
    if (sk == 0) return 0;
    pos = (pos + 1u) & mask;
  }
}

SJ_OPT_API void sj_awake_idx_rebuild(SjAwakeIndex *ai, void *const *begin,
                                     size_t len)
{
  size_t i;
  if (len > 0 && (!ai->slots || (uint64_t)len * 10ULL >= (uint64_t)ai->cap * 6ULL)) {
    uint32_t want = (uint32_t)(len * 2u + 256u);
    free(ai->slots);
    ai->slots = NULL;
    ai->cap = 0;
    ai->size = 0;
    ai->used = 0;
    sj_awake_idx_rehash(ai, want);
  } else {
    sj_awake_idx_clear(ai);
  }
  if (!ai->slots) {
    ai->tracked_count = 0;
    return;
  }
  for (i = 0; i < len; i++) {
    sj_awake_map_set(ai, begin[i], (uint32_t)i);
  }
  ai->tracked_count = len;
}

SJ_OPT_API int sj_awake_idx_remove(SjAwakeIndex *ai, void **vec_begin,
                                   void ***vec_end_ptr, void *ent)
{
  void **vec_end = *vec_end_ptr;
  size_t len = (vec_end > vec_begin) ? (size_t)(vec_end - vec_begin) : 0;
  uint32_t idx = 0, pos = 0;

  if (len == 0) {
    if (ai->tracked_count != 0) sj_awake_idx_clear(ai);
    return 0;
  }
  if (ai->tracked_count != len)
    sj_awake_idx_rebuild(ai, (void *const *)vec_begin, len);

  if (!ai->slots) {
    /* OOM fallback: linear scan + swap-pop */
    size_t i;
    for (i = 0; i < len; i++) {
      if (vec_begin[i] == ent) {
        vec_begin[i] = vec_begin[len - 1];
        *vec_end_ptr = vec_end - 1;
        return 1;
      }
    }
    return 0;
  }

  if (!sj_awake_map_find(ai, ent, &idx, &pos))
    return 0;

  if ((size_t)idx >= len || vec_begin[idx] != ent) {
    sj_awake_idx_rebuild(ai, (void *const *)vec_begin, len);
    if (!sj_awake_map_find(ai, ent, &idx, &pos) ||
        (size_t)idx >= len || vec_begin[idx] != ent)
      return 0;
  }

  ai->slots[pos].key = 1u;
  ai->slots[pos].idx = 0u;
  ai->size--;

  size_t last_idx = len - 1;
  void *moved = vec_begin[last_idx];
  vec_begin[idx] = moved;
  *vec_end_ptr = vec_end - 1;

  if ((size_t)idx != last_idx && moved != ent)
    sj_awake_map_set(ai, moved, idx);

  ai->tracked_count = last_idx;
  return 1;
}

SJ_OPT_API int sj_awake_idx_contains(const SjAwakeIndex *ai,
                                     void *const *vec_begin,
                                     size_t len, void *ent)
{
  uint32_t idx = 0;
  if (len == 0) return 0;
  if (!ai->slots || ai->tracked_count != len) {
    size_t i;
    for (i = 0; i < len; i++) {
      if (vec_begin[i] == ent) return 1;
    }
    return 0;
  }
  if (!sj_awake_map_find(ai, ent, &idx, NULL))
    return 0;
  return ((size_t)idx < len && vec_begin[idx] == ent) ? 1 : 0;
}

SJ_OPT_API void sj_awake_idx_record_add(SjAwakeIndex *ai, void *ent,
                                        uint32_t new_idx)
{
  sj_awake_map_set(ai, ent, new_idx);
  ai->tracked_count = (size_t)new_idx + 1u;
}

static void sj_awake_on_em_destroy(void *mgr)
{
  if (g_awake_idx.mgr == mgr) {
    sj_awake_idx_clear(&g_awake_idx);
    g_awake_idx.mgr = NULL;
  }
}

static void sj_awake_on_em_clear(void *mgr)
{
  if (g_awake_idx.mgr == mgr)
    sj_awake_idx_clear(&g_awake_idx);
}

static int sj_awake_remove_hook(void *mgr, void *ent)
{
  uint8_t *m = (uint8_t *)mgr;
  void **begin = *(void ***)(m + 0xf8);
  void ***end_ptr = (void ***)(m + 0x100);
  if (g_awake_idx.mgr != mgr) {
    sj_awake_idx_clear(&g_awake_idx);
    g_awake_idx.mgr = mgr;
  }
  return sj_awake_idx_remove(&g_awake_idx, begin, end_ptr, ent);
}

static int sj_awake_add_hook(void *mgr, void *ent)
{
  typedef void (*vec_realloc_ins_fn)(void *vec, void **pos, void **val_ptr);
  uint8_t *m = (uint8_t *)mgr;
  void **begin = *(void ***)(m + 0xf8);
  void **end   = *(void ***)(m + 0x100);
  void **cap   = *(void ***)(m + 0x108);
  size_t len = (end > begin) ? (size_t)(end - begin) : 0;

  if (g_awake_idx.mgr != mgr) {
    sj_awake_idx_clear(&g_awake_idx);
    g_awake_idx.mgr = mgr;
  }
  if (g_awake_idx.tracked_count != len)
    sj_awake_idx_rebuild(&g_awake_idx, (void *const *)begin, len);

  if (sj_awake_idx_contains(&g_awake_idx, (void *const *)begin, len, ent))
    return 0;

  if (end != cap) {
    *end = ent;
    *(void ***)(m + 0x100) = end + 1;
  } else {
    void *tmp = ent;
    ((vec_realloc_ins_fn)(g_opt_pie + DST_OFF_DIRTY_NV_VEC_REALLOC))(
        (void *)(m + 0xf8), end, &tmp);
  }
  sj_awake_idx_record_add(&g_awake_idx, ent, (uint32_t)len);
  return 1;
}

static int install_opt_awake_index(void)
{
  static const uint8_t p_ss[16] = {
    0xf3,0x0f,0x1e,0xfa,0x41,0x56,0x41,0x55,0x41,0x54,0x55,0x48,0x89,0xfd,0x48,0x89
  };
  static const uint8_t p_sleep_scan[16] = {
    0x48,0x85,0xd2,0x0f,0x8f,0xdf,0x01,0x00,0x00,0x0f,0x1f,0x00,0x48,0x83,0xf9,0x02
  };
  static const uint8_t p_wake_scan[16] = {
    0x48,0x85,0xd2,0x0f,0x8f,0x03,0x01,0x00,0x00,0x0f,0x1f,0x80,0x00,0x00,0x00,0x00
  };
  static const uint8_t p_flush_scan[16] = {
    0x49,0x8b,0xb6,0x00,0x01,0x00,0x00,0x49,0x8b,0x86,0xf8,0x00,0x00,0x00,0x48,0x89
  };
  static const uint8_t p_clear[12] = {
    0xf3,0x0f,0x1e,0xfa,0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54
  };
  uint8_t *st_sleep, *st_wake, *st_flush;
  uintptr_t fn_rem = (uintptr_t)sj_awake_remove_hook;
  uintptr_t fn_add = (uintptr_t)sj_awake_add_hook;
  intptr_t rel;
  int32_t r32;

  if (!opt_verify_bytes(DST_OFF_EM_SET_SLEEPING, p_ss, sizeof(p_ss), "em_set_sleeping") ||
      !opt_verify_bytes(DST_OFF_EM_SLEEP_SCAN, p_sleep_scan, sizeof(p_sleep_scan), "em_sleep_scan") ||
      !opt_verify_bytes(DST_OFF_EM_WAKE_SCAN, p_wake_scan, sizeof(p_wake_scan), "em_wake_scan") ||
      !opt_verify_bytes(DST_OFF_EM_FLUSH_AWAKE_SCAN, p_flush_scan, sizeof(p_flush_scan), "em_flush_awake") ||
      (!g_em_clear_hooked &&
       !opt_verify_bytes(DST_OFF_EM_CLEAR, p_clear, sizeof(p_clear), "em_clear")))
    return 0;
  if (!g_em_dtor_hooked &&
      (!opt_verify_vtable_slot(DST_OFF_EM_VTBL + 0x00, DST_OFF_EM_DTOR, "em_dtor") ||
       !opt_verify_vtable_slot(DST_OFF_EM_VTBL + 0x08, DST_OFF_EM_DEL_DTOR, "em_del_dtor")))
    return 0;

  st_sleep = opt_tramp_alloc(48);
  st_wake  = opt_tramp_alloc(48);
  st_flush = opt_tramp_alloc(32);
  if (!st_sleep || !st_wake || !st_flush)
    return 0;

  /* Sleep stub (38 bytes):
       mov rdi, rbp; mov rsi, [rsp+8]; movabs rax, sj_awake_remove_hook; call rax;
       mov rdi, [rsp+8]; test eax, eax; jnz 0x1bb24d; jmp 0x1bb50a */
  memset(st_sleep, 0x90, 48);
  st_sleep[0] = 0x48; st_sleep[1] = 0x89; st_sleep[2] = 0xef;
  st_sleep[3] = 0x48; st_sleep[4] = 0x8b; st_sleep[5] = 0x74; st_sleep[6] = 0x24; st_sleep[7] = 0x08;
  st_sleep[8] = 0x48; st_sleep[9] = 0xb8;
  memcpy(st_sleep + 10, &fn_rem, sizeof(fn_rem));
  st_sleep[18] = 0xff; st_sleep[19] = 0xd0;
  st_sleep[20] = 0x48; st_sleep[21] = 0x8b; st_sleep[22] = 0x7c; st_sleep[23] = 0x24; st_sleep[24] = 0x08;
  st_sleep[25] = 0x85; st_sleep[26] = 0xc0;
  st_sleep[27] = 0x0f; st_sleep[28] = 0x85;
  rel = (intptr_t)((g_opt_pie + DST_OFF_EM_SLEEP_REMOVED) - (uintptr_t)(st_sleep + 33));
  if (rel < INT32_MIN || rel > INT32_MAX) return 0;
  r32 = (int32_t)rel;
  memcpy(st_sleep + 29, &r32, sizeof(r32));
  st_sleep[33] = 0xe9;
  rel = (intptr_t)((g_opt_pie + DST_OFF_EM_SLEEP_DONE) - (uintptr_t)(st_sleep + 38));
  if (rel < INT32_MIN || rel > INT32_MAX) return 0;
  r32 = (int32_t)rel;
  memcpy(st_sleep + 34, &r32, sizeof(r32));

  /* Wake stub (38 bytes):
       mov rdi, rbp; mov rsi, [rsp+8]; movabs rax, sj_awake_add_hook; call rax;
       mov rdi, [rsp+8]; test eax, eax; jnz 0x1bb440; jmp 0x1bb50a */
  memset(st_wake, 0x90, 48);
  st_wake[0] = 0x48; st_wake[1] = 0x89; st_wake[2] = 0xef;
  st_wake[3] = 0x48; st_wake[4] = 0x8b; st_wake[5] = 0x74; st_wake[6] = 0x24; st_wake[7] = 0x08;
  st_wake[8] = 0x48; st_wake[9] = 0xb8;
  memcpy(st_wake + 10, &fn_add, sizeof(fn_add));
  st_wake[18] = 0xff; st_wake[19] = 0xd0;
  st_wake[20] = 0x48; st_wake[21] = 0x8b; st_wake[22] = 0x7c; st_wake[23] = 0x24; st_wake[24] = 0x08;
  st_wake[25] = 0x85; st_wake[26] = 0xc0;
  st_wake[27] = 0x0f; st_wake[28] = 0x85;
  rel = (intptr_t)((g_opt_pie + DST_OFF_EM_WAKE_ADDED) - (uintptr_t)(st_wake + 33));
  if (rel < INT32_MIN || rel > INT32_MAX) return 0;
  r32 = (int32_t)rel;
  memcpy(st_wake + 29, &r32, sizeof(r32));
  st_wake[33] = 0xe9;
  rel = (intptr_t)((g_opt_pie + DST_OFF_EM_SLEEP_DONE) - (uintptr_t)(st_wake + 38));
  if (rel < INT32_MIN || rel > INT32_MAX) return 0;
  r32 = (int32_t)rel;
  memcpy(st_wake + 34, &r32, sizeof(r32));

  /* FlushPendingEntities awake-removal stub (23 bytes):
       mov rdi, r14; mov rsi, rbx; movabs rax, sj_awake_remove_hook; call rax;
       jmp 0x1b9b54 */
  memset(st_flush, 0x90, 32);
  st_flush[0] = 0x4c; st_flush[1] = 0x89; st_flush[2] = 0xf7;
  st_flush[3] = 0x48; st_flush[4] = 0x89; st_flush[5] = 0xde;
  st_flush[6] = 0x48; st_flush[7] = 0xb8;
  memcpy(st_flush + 8, &fn_rem, sizeof(fn_rem));
  st_flush[16] = 0xff; st_flush[17] = 0xd0;
  st_flush[18] = 0xe9;
  rel = (intptr_t)((g_opt_pie + DST_OFF_EM_FLUSH_AWAKE_DONE) - (uintptr_t)(st_flush + 23));
  if (rel < INT32_MIN || rel > INT32_MAX) return 0;
  r32 = (int32_t)rel;
  memcpy(st_flush + 19, &r32, sizeof(r32));

  if (!ensure_em_dtor_hooked() ||
      !ensure_em_clear_hooked() ||
      !opt_patch_mid_jmp(DST_OFF_EM_SLEEP_SCAN, p_sleep_scan, sizeof(p_sleep_scan), st_sleep, 9, "em_sleep_scan") ||
      !opt_patch_mid_jmp(DST_OFF_EM_WAKE_SCAN, p_wake_scan, sizeof(p_wake_scan), st_wake, 9, "em_wake_scan") ||
      !opt_patch_mid_jmp(DST_OFF_EM_FLUSH_AWAKE_SCAN, p_flush_scan, sizeof(p_flush_scan), st_flush, 7, "em_flush_awake"))
    return 0;

  return 1;
}

/* =========================================================================
** Opt 46B/46C: Fast cEntity::PostFlush (0x1a9d90), O(1) Component
**              RemoveFromAwakeList (0x1b3340) + AddToAwakeList (0x1b5870),
**              & Batched Phase D Pending-Removal Compaction (0x1b9a93)
** ========================================================================= */

SJ_OPT_API void sj_ent_post_flush_fast(void *ent, void *noop_fn)
{
  typedef void (*comp_pf_fn)(void *comp);
  uint8_t *e = (uint8_t *)ent;
  void **it = *(void ***)(e + 0xd0);
  while (it < *(void ***)(e + 0xd8)) {
    void *comp = *it++;
    void *fn = (*(void *const *const *)comp)[9];
    if (fn != noop_fn)
      ((comp_pf_fn)fn)(comp);
  }
  e[0x1aa] = 1u;
}

static void sj_ent_post_flush_hook(void *ent)
{
  if (__builtin_expect(g_opt_profile_cpp && g_prof_empu.active, 0)) {
    uint64_t t0 = sj_prof_now_ns();
    g_prof_empu.n_postflush++;
    sj_ent_post_flush_fast(ent, (void *)(g_opt_pie + DST_OFF_COMP_NOOP_POSTFLUSH));
    g_prof_empu.ns_postflush += sj_prof_now_ns() - t0;
    return;
  }
  sj_ent_post_flush_fast(ent, (void *)(g_opt_pie + DST_OFF_COMP_NOOP_POSTFLUSH));
}

/* Opt 46C Part 1: Per-component-pool O(1) hash index for mAwakeList vectors. */
#define SJ_COMP_AWAKE_MAX_POOLS 64u

typedef struct SjCompAwakePool {
  void *vec;
  SjAwakeIndex idx;
} SjCompAwakePool;

static SjCompAwakePool g_comp_awake_pools[SJ_COMP_AWAKE_MAX_POOLS];
static uint32_t        g_comp_awake_pool_cnt = 0;

/* Opt 57A: 128-slot direct-mapped open-addressing pointer hash table replacing
   the O(64) linear scan in sj_comp_awake_get_index (~8,700 calls on F#35). */
#ifndef STARVEJIT_OPT_UNIT_TEST
#define SJ_COMP_AWAKE_HT_SIZE 128u
#define SJ_COMP_AWAKE_HT_MASK (SJ_COMP_AWAKE_HT_SIZE - 1u)

typedef struct SjCompAwakeHtSlot {
  void    *vec;
  uint32_t pool_idx_plus1;
  uint32_t pad;
} SjCompAwakeHtSlot;
#endif

static SjCompAwakeHtSlot g_comp_awake_ht[SJ_COMP_AWAKE_HT_SIZE];

static inline uint32_t sj_comp_awake_ptr_hash(const void *vec)
{
  uintptr_t x = (uintptr_t)vec;
  x ^= x >> 16;
  x *= 0x45d9f3bu;
  return (uint32_t)((x >> 4) ^ (x >> 12)) & SJ_COMP_AWAKE_HT_MASK;
}

SJ_OPT_API uint32_t sj_comp_awake_ht_lookup(const SjCompAwakeHtSlot *ht,
                                            const void *vec)
{
  uint32_t pos;
  uint32_t probe;
  if (!ht || !vec)
    return 0u;
  pos = sj_comp_awake_ptr_hash(vec);
  for (probe = 0u; probe < SJ_COMP_AWAKE_HT_SIZE; probe++) {
    uint32_t idx = (pos + probe) & SJ_COMP_AWAKE_HT_MASK;
    if (ht[idx].vec == vec)
      return ht[idx].pool_idx_plus1;
    if (ht[idx].vec == NULL)
      return 0u;
  }
  return 0u;
}

SJ_OPT_API void sj_comp_awake_ht_insert(SjCompAwakeHtSlot *ht, void *vec,
                                        uint32_t pool_idx)
{
  uint32_t pos;
  uint32_t probe;
  if (!ht || !vec)
    return;
  pos = sj_comp_awake_ptr_hash(vec);
  for (probe = 0u; probe < SJ_COMP_AWAKE_HT_SIZE; probe++) {
    uint32_t idx = (pos + probe) & SJ_COMP_AWAKE_HT_MASK;
    if (ht[idx].vec == NULL || ht[idx].vec == vec) {
      ht[idx].vec = vec;
      ht[idx].pool_idx_plus1 = pool_idx + 1u;
      return;
    }
  }
}

typedef void (*comp_awake_fn)(void *mgr, void *comp);
static comp_awake_fn g_orig_comp_add_awake = NULL;

/* Opt 59B-3: 16-slot direct-mapped (mgr, comp_vtbl) -> (awake_vec, ai) cache
   so newly spawned components (comp->mAwakeVec == NULL) bind in O(1) without
   calling stock 0x1b5870's virtual GetTypeID + binary search! */
#ifndef STARVEJIT_OPT_UNIT_TEST
#define SJ_COMP_VTBL_CACHE_SIZE 16u

typedef struct SjCompVtblAwakeSlot {
  const void   *mgr;
  const void   *vtbl;
  void         *vec;
  SjAwakeIndex *ai;
} SjCompVtblAwakeSlot;
#endif

static SjCompVtblAwakeSlot g_comp_vtbl_awake[SJ_COMP_VTBL_CACHE_SIZE];

static inline uint32_t sj_comp_vtbl_cache_hash(const void *mgr, const void *vtbl)
{
  uintptr_t x = ((uintptr_t)vtbl >> 3) ^ ((uintptr_t)mgr >> 6);
  x ^= x >> 8;
  return (uint32_t)x & (SJ_COMP_VTBL_CACHE_SIZE - 1u);
}

SJ_OPT_API const SjCompVtblAwakeSlot *sj_comp_vtbl_awake_lookup(
    const SjCompVtblAwakeSlot *slots, const void *mgr, const void *vtbl)
{
  uint32_t h;
  const SjCompVtblAwakeSlot *s;
  if (!slots || !mgr || !vtbl)
    return NULL;
  h = sj_comp_vtbl_cache_hash(mgr, vtbl);
  s = &slots[h];
  if (s->mgr == mgr && s->vtbl == vtbl && s->vec != NULL)
    return s;
  s = &slots[(h + 1u) & (SJ_COMP_VTBL_CACHE_SIZE - 1u)];
  if (s->mgr == mgr && s->vtbl == vtbl && s->vec != NULL)
    return s;
  return NULL;
}

SJ_OPT_API void sj_comp_vtbl_awake_insert(SjCompVtblAwakeSlot *slots,
                                          const void *mgr, const void *vtbl,
                                          void *vec, SjAwakeIndex *ai)
{
  uint32_t h, h2;
  if (!slots || !mgr || !vtbl || !vec)
    return;
  h = sj_comp_vtbl_cache_hash(mgr, vtbl);
  h2 = (h + 1u) & (SJ_COMP_VTBL_CACHE_SIZE - 1u);
  if (slots[h].vec == NULL ||
      (slots[h].mgr == mgr && slots[h].vtbl == vtbl)) {
    slots[h].mgr = mgr;
    slots[h].vtbl = vtbl;
    slots[h].vec = vec;
    slots[h].ai = ai;
  } else if (slots[h2].vec == NULL ||
             (slots[h2].mgr == mgr && slots[h2].vtbl == vtbl)) {
    slots[h2].mgr = mgr;
    slots[h2].vtbl = vtbl;
    slots[h2].vec = vec;
    slots[h2].ai = ai;
  } else {
    slots[h].mgr = mgr;
    slots[h].vtbl = vtbl;
    slots[h].vec = vec;
    slots[h].ai = ai;
  }
}

static void sj_comp_awake_clear_all(void)
{
  uint32_t i;
  for (i = 0; i < g_comp_awake_pool_cnt; i++) {
    sj_awake_idx_clear(&g_comp_awake_pools[i].idx);
    g_comp_awake_pools[i].vec = NULL;
  }
  g_comp_awake_pool_cnt = 0;
  memset(g_comp_awake_ht, 0, sizeof(g_comp_awake_ht));
  memset(g_comp_vtbl_awake, 0, sizeof(g_comp_vtbl_awake));
}

static SjAwakeIndex *sj_comp_awake_get_index(void *vec)
{
  if (g_opt_empu_v3) {
    uint32_t hit = sj_comp_awake_ht_lookup(g_comp_awake_ht, vec);
    if (hit != 0u)
      return &g_comp_awake_pools[hit - 1u].idx;
    if (g_comp_awake_pool_cnt < SJ_COMP_AWAKE_MAX_POOLS) {
      uint32_t pidx = g_comp_awake_pool_cnt++;
      SjCompAwakePool *p = &g_comp_awake_pools[pidx];
      p->vec = vec;
      if (!p->idx.slots) {
        memset(&p->idx, 0, sizeof(p->idx));
        p->idx.mgr = vec;
      } else {
        sj_awake_idx_clear(&p->idx);
        p->idx.mgr = vec;
      }
      sj_comp_awake_ht_insert(g_comp_awake_ht, vec, pidx);
      return &p->idx;
    }
    return NULL;
  }
  {
    uint32_t i;
    for (i = 0; i < g_comp_awake_pool_cnt; i++) {
      if (g_comp_awake_pools[i].vec == vec)
        return &g_comp_awake_pools[i].idx;
    }
    if (g_comp_awake_pool_cnt < SJ_COMP_AWAKE_MAX_POOLS) {
      uint32_t pidx = g_comp_awake_pool_cnt++;
      SjCompAwakePool *p = &g_comp_awake_pools[pidx];
      p->vec = vec;
      if (!p->idx.slots) {
        memset(&p->idx, 0, sizeof(p->idx));
        p->idx.mgr = vec;
      } else {
        sj_awake_idx_clear(&p->idx);
        p->idx.mgr = vec;
      }
      sj_comp_awake_ht_insert(g_comp_awake_ht, vec, pidx);
      return &p->idx;
    }
  }
  return NULL;
}

__attribute__((used, noinline))
static void sj_comp_remove_from_awake_hook(void *mgr, void *comp_ptr)
{
  uint8_t *comp = (uint8_t *)comp_ptr;
  uint8_t *vec;
  void **begin;
  void ***end_ptr;
  SjAwakeIndex *ai;
  (void)mgr;

  if (!comp || comp[0x08] == 0)
    return;
  vec = *(uint8_t **)(comp + 0x10);
  if (!vec) {
    comp[0x08] = 0;
    return;
  }
  begin   = *(void ***)(vec + 0x00);
  end_ptr = (void ***)(vec + 0x08);
  ai = sj_comp_awake_get_index(vec);
  if (ai) {
    sj_awake_idx_remove(ai, begin, end_ptr, comp_ptr);
  } else {
    void **end = *end_ptr;
    void **p;
    for (p = begin; p < end; p++) {
      if (*p == comp_ptr) {
        *p = *(end - 1);
        *end_ptr = end - 1;
        break;
      }
    }
  }
  comp[0x08] = 0;
}

/* Stock 0x1b3340 is a pure leaf function; Build 765779 callers (e.g. 0x1bb270)
   use GCC IPA-RA keeping r8/r9/r10/r11/rdx/xmm0-7 live across `call 0x1b3340`.
   Preserve all of them around the C hook. */
__attribute__((naked))
static void sj_comp_remove_from_awake_tramp(void)
{
  __asm__ volatile(
    "endbr64\n\t"
    "push %%rdx\n\t"
    "push %%r8\n\t"
    "push %%r9\n\t"
    "push %%r10\n\t"
    "push %%r11\n\t"
    "sub $0x80, %%rsp\n\t"
    "movdqu %%xmm0, 0x00(%%rsp)\n\t"
    "movdqu %%xmm1, 0x10(%%rsp)\n\t"
    "movdqu %%xmm2, 0x20(%%rsp)\n\t"
    "movdqu %%xmm3, 0x30(%%rsp)\n\t"
    "movdqu %%xmm4, 0x40(%%rsp)\n\t"
    "movdqu %%xmm5, 0x50(%%rsp)\n\t"
    "movdqu %%xmm6, 0x60(%%rsp)\n\t"
    "movdqu %%xmm7, 0x70(%%rsp)\n\t"
    "call sj_comp_remove_from_awake_hook\n\t"
    "movdqu 0x00(%%rsp), %%xmm0\n\t"
    "movdqu 0x10(%%rsp), %%xmm1\n\t"
    "movdqu 0x20(%%rsp), %%xmm2\n\t"
    "movdqu 0x30(%%rsp), %%xmm3\n\t"
    "movdqu 0x40(%%rsp), %%xmm4\n\t"
    "movdqu 0x50(%%rsp), %%xmm5\n\t"
    "movdqu 0x60(%%rsp), %%xmm6\n\t"
    "movdqu 0x70(%%rsp), %%xmm7\n\t"
    "add $0x80, %%rsp\n\t"
    "pop %%r11\n\t"
    "pop %%r10\n\t"
    "pop %%r9\n\t"
    "pop %%r8\n\t"
    "pop %%rdx\n\t"
    "ret\n\t"
    ::: "memory"
  );
}

static void sj_comp_add_to_awake_hook(void *mgr, void *comp_ptr)
{
  uint8_t *comp = (uint8_t *)comp_ptr;
  uint64_t pt0 = __builtin_expect(g_opt_profile_cpp && g_prof_empu.active, 0) ? sj_prof_now_ns() : 0;
  if (!comp || comp[0x08] != 0)
    return;
  if (__builtin_expect(pt0 != 0, 0)) g_prof_empu.n_add_awake++;
  /* Opt 57A + Opt 59B-3: Direct fast-append both when comp->mAwakeVec (+0x10)
     is already bound AND when newly spawned (NULL) via (mgr, vtbl) cache! */
  if (g_opt_empu_v3) {
    uint8_t *vec = *(uint8_t **)(comp + 0x10);
    SjAwakeIndex *cached_ai = NULL;
    int bound_from_cache = 0;
    if (!vec && g_opt_empu_v4 && mgr) {
      const void *vtbl = *(void *const *)comp;
      const SjCompVtblAwakeSlot *sl =
          sj_comp_vtbl_awake_lookup(g_comp_vtbl_awake, mgr, vtbl);
      if (sl) {
        vec = (uint8_t *)sl->vec;
        cached_ai = sl->ai;
        bound_from_cache = 1;
      }
    }
    if (vec) {
      void **end = *(void ***)(vec + 0x08);
      void **cap = *(void ***)(vec + 0x10);
      if (end < cap) {
        void **begin = *(void ***)(vec + 0x00);
        size_t old_len = (end >= begin) ? (size_t)(end - begin) : 0;
        SjAwakeIndex *ai;
        if (bound_from_cache)
          *(void **)(comp + 0x10) = vec;
        *end = comp_ptr;
        *(void ***)(vec + 0x08) = end + 1;
        comp[0x08] = 1;
        ai = cached_ai ? cached_ai : sj_comp_awake_get_index(vec);
        if (ai && ai->tracked_count == old_len)
          sj_awake_idx_record_add(ai, comp_ptr, (uint32_t)old_len);
        if (__builtin_expect(pt0 != 0, 0)) {
          g_prof_empu.n_add_awake_fast++;
          g_prof_empu.ns_add_awake += sj_prof_now_ns() - pt0;
        }
        return;
      }
    }
  }
  g_orig_comp_add_awake(mgr, comp_ptr);
  if (comp[0x08] != 0) {
    uint8_t *vec = *(uint8_t **)(comp + 0x10);
    if (vec) {
      SjAwakeIndex *ai = sj_comp_awake_get_index(vec);
      if (g_opt_empu_v4 && mgr)
        sj_comp_vtbl_awake_insert(g_comp_vtbl_awake, mgr, *(void *const *)comp,
                                  vec, ai);
      if (ai) {
        void **begin = *(void ***)(vec + 0x00);
        void **end   = *(void ***)(vec + 0x08);
        size_t len   = (end > begin) ? (size_t)(end - begin) : 0;
        if (len > 0 && begin[len - 1] == comp_ptr &&
            ai->tracked_count == len - 1u) {
          sj_awake_idx_record_add(ai, comp_ptr, (uint32_t)(len - 1u));
        }
      }
    }
  }
  if (__builtin_expect(pt0 != 0, 0))
    g_prof_empu.ns_add_awake += sj_prof_now_ns() - pt0;
}

/* Opt 46C Part 2 + Opt 59D-3: Sorted pointer-vector compaction with sparse
   binary-search + gap memmove (O(K log N) when K*32 < N) and early tail
   memmove as soon as all K removals are found! */
SJ_OPT_API size_t sj_phase_d_compact_sorted_ptrs(
    void **arr, size_t n,
    void *const *rem_sorted, size_t k,
    const void *(*get_ent)(const void *elem),
    void **out_removed, size_t *io_rem_cnt)
{
  uint32_t first_guid;
  size_t lo, hi, r, w, j;

  if (n == 0 || k == 0)
    return n;

  first_guid = *(const uint32_t *)((const uint8_t *)rem_sorted[0] + 0x08);
  lo = 0;
  hi = n;
  while (lo < hi) {
    size_t mid = lo + ((hi - lo) >> 1);
    const uint8_t *e = (const uint8_t *)get_ent(arr[mid]);
    if (*(const uint32_t *)(e + 0x08) < first_guid)
      lo = mid + 1u;
    else
      hi = mid;
  }
  if (lo >= n)
    return n;

  if (k * 32u < (n - lo)) {
    w = lo;
    r = lo;
    j = 0;
    while (j < k && r < n) {
      uint32_t tg = *(const uint32_t *)((const uint8_t *)rem_sorted[j] + 0x08);
      size_t s_lo = r, s_hi = n;
      while (s_lo < s_hi) {
        size_t mid = s_lo + ((s_hi - s_lo) >> 1);
        const uint8_t *e = (const uint8_t *)get_ent(arr[mid]);
        if (*(const uint32_t *)(e + 0x08) < tg)
          s_lo = mid + 1u;
        else
          s_hi = mid;
      }
      if (s_lo > r) {
        size_t keep = s_lo - r;
        if (w != r)
          memmove(arr + w, arr + r, keep * sizeof(void *));
        w += keep;
        r = s_lo;
      }
      if (r >= n)
        break;
      {
        size_t j_end = j + 1u;
        while (j_end < k &&
               *(const uint32_t *)((const uint8_t *)rem_sorted[j_end] + 0x08) == tg) {
          j_end++;
        }
        while (r < n) {
          const uint8_t *e = (const uint8_t *)get_ent(arr[r]);
          uint32_t g = *(const uint32_t *)(e + 0x08);
          size_t jj;
          int matched = 0;
          if (g != tg)
            break;
          for (jj = j; jj < j_end; jj++) {
            if (rem_sorted[jj] == (const void *)e) {
              matched = 1;
              break;
            }
          }
          if (matched) {
            if (out_removed && io_rem_cnt)
              out_removed[(*io_rem_cnt)++] = arr[r];
          } else {
            if (w != r)
              arr[w] = arr[r];
            w++;
          }
          r++;
        }
        j = j_end;
      }
    }
    if (r < n) {
      size_t tail = n - r;
      if (w != r)
        memmove(arr + w, arr + r, tail * sizeof(void *));
      w += tail;
    }
    return w;
  }

  w = lo;
  j = 0;
  for (r = lo; r < n; r++) {
    const uint8_t *e = (const uint8_t *)get_ent(arr[r]);
    uint32_t g = *(const uint32_t *)(e + 0x08);
    while (j < k &&
           *(const uint32_t *)((const uint8_t *)rem_sorted[j] + 0x08) < g) {
      j++;
    }
    if (j >= k) {
      size_t tail = n - r;
      if (w != r)
        memmove(arr + w, arr + r, tail * sizeof(void *));
      return w + tail;
    }
    if (rem_sorted[j] == (const void *)e) {
      if (out_removed && io_rem_cnt)
        out_removed[(*io_rem_cnt)++] = arr[r];
    } else {
      size_t jj = j + 1u;
      int matched = 0;
      while (jj < k &&
             *(const uint32_t *)((const uint8_t *)rem_sorted[jj] + 0x08) == g) {
        if (rem_sorted[jj] == (const void *)e) {
          matched = 1;
          break;
        }
        jj++;
      }
      if (matched) {
        if (out_removed && io_rem_cnt)
          out_removed[(*io_rem_cnt)++] = arr[r];
      } else {
        if (w != r)
          arr[w] = arr[r];
        w++;
      }
    }
  }
  return w;
}

static const void *sj_pd_get_ent_self(const void *elem)
{
  return elem;
}

static const void *sj_pd_get_ent_from_comp(const void *elem)
{
  return *(const void *const *)((const uint8_t *)elem + 0x18);
}

static int sj_pd_ent_guid_cmp(const void *pa, const void *pb)
{
  const uint8_t *a = *(const uint8_t *const *)pa;
  const uint8_t *b = *(const uint8_t *const *)pb;
  uint32_t ga = *(const uint32_t *)(a + 0x08);
  uint32_t gb = *(const uint32_t *)(b + 0x08);
  if (ga < gb) return -1;
  if (ga > gb) return 1;
  return (a < b) ? -1 : ((a > b) ? 1 : 0);
}

static void sj_pd_remove_from_sh(uint8_t *sh, void *key,
                                 uintptr_t find_cell_rva,
                                 uintptr_t vec_erase_rva)
{
  typedef uint8_t *(*find_cell_fn)(void *beg, void *end, const uint64_t *cell_key);
  typedef void (*vec_erase_fn)(void *vec, void **pos);
  typedef void *(*rb_erase_fn)(void *node, void *header);
  typedef void (*op_del_fn)(void *p);

  uint8_t *header = sh + 0x20;
  uint8_t *node = *(uint8_t **)(sh + 0x28);
  uint8_t *y = header;
  if (!node) return;

  while (node) {
    if (*(void **)(node + 0x20) >= key) {
      y = node;
      node = *(uint8_t **)(node + 0x10);
    } else {
      node = *(uint8_t **)(node + 0x18);
    }
  }
  if (y == header || *(void **)(y + 0x20) != key)
    return;

  {
    uint64_t cell_key = *(const uint64_t *)(y + 0x28);
    uint8_t *cell_beg = *(uint8_t **)(sh + 0x00);
    uint8_t *cell_end = *(uint8_t **)(sh + 0x08);
    uint8_t *cell = ((find_cell_fn)(g_opt_pie + find_cell_rva))(
        cell_beg, cell_end, &cell_key);
    if (cell < cell_end) {
      void **p = *(void ***)(cell + 0x08);
      void **e = *(void ***)(cell + 0x10);
      for (; p < e; p++) {
        if (*p == key) {
          ((vec_erase_fn)(g_opt_pie + vec_erase_rva))(cell + 0x08, p);
          break;
        }
      }
    }
  }
  {
    void *erased = ((rb_erase_fn)(g_opt_pie + DST_OFF_RBTREE_ERASE_REBAL))(
        y, header);
    ((op_del_fn)(g_opt_pie + DST_OFF_OP_DELETE))(erased);
    *(uint64_t *)(sh + 0x40) -= 1ULL;
  }
}

static void *sj_find_comp_factory(uint8_t *mgr, uint32_t type_id)
{
  /* Binary search mgr->mFactories ([mgr+0x160..+0x168], 24-byte entries: u32 id, pad, ptr, factory*). */
  const uint8_t *beg = *(const uint8_t *const *)(mgr + 0x160);
  const uint8_t *end = *(const uint8_t *const *)(mgr + 0x168);
  size_t lo = 0, hi = (size_t)(end - beg) / 24u;
  while (lo < hi) {
    size_t mid = lo + ((hi - lo) >> 1);
    const uint8_t *e = beg + mid * 24u;
    uint32_t id = *(const uint32_t *)e;
    if (id < type_id)
      lo = mid + 1u;
    else
      hi = mid;
  }
  if (lo < (size_t)(end - beg) / 24u) {
    const uint8_t *e = beg + lo * 24u;
    if (*(const uint32_t *)e == type_id)
      return *(void *const *)(e + 0x10);
  }
  return NULL;
}

/* Opt 51B: O(N) sorted pointer list compaction & RM3::Dereference fast-path. */
SJ_OPT_API int sj_rm3_bsearch_ptr(void *const *sorted, size_t n, const void *key)
{
  size_t lo = 0, hi = n;
  uintptr_t kv = (uintptr_t)key;
  while (lo < hi) {
    size_t mid = lo + ((hi - lo) >> 1);
    uintptr_t mv = (uintptr_t)sorted[mid];
    if (mv == kv) return 1;
    if (mv < kv) lo = mid + 1u;
    else         hi = mid;
  }
  return 0;
}

SJ_OPT_API uint32_t sj_rm3_compact_ptr_list(void **arr, uint32_t n,
                                            void *const *rem_sorted, size_t k)
{
  uint32_t r, w = 0;
  uintptr_t min_p, max_p;
  if (!arr || n == 0 || !rem_sorted || k == 0)
    return n;
  min_p = (uintptr_t)rem_sorted[0];
  max_p = (uintptr_t)rem_sorted[k - 1u];
  for (r = 0; r < n; r++) {
    void *elem = arr[r];
    uintptr_t ev = (uintptr_t)elem;
    if (ev >= min_p && ev <= max_p && sj_rm3_bsearch_ptr(rem_sorted, k, elem))
      continue;
    if (w != r)
      arr[w] = elem;
    w++;
  }
  return w;
}

/* Opt 57C: Single-pass O(N) compaction of a Connection_RM3 list of
   LastSerializationResult* (where *(void**)lsr == Replica3* replica).
   Collects removed lsr pointers into out_lsr[] (if capacity permits). */
SJ_OPT_API uint32_t sj_rm3_compact_lsr_list(void **arr, uint32_t n,
                                            void *const *rem_sorted, size_t k,
                                            void **out_lsr, size_t *io_lsr_cnt,
                                            size_t max_lsr)
{
  uint32_t r, w = 0;
  uintptr_t min_p, max_p;
  if (!arr || n == 0 || !rem_sorted || k == 0)
    return n;
  min_p = (uintptr_t)rem_sorted[0];
  max_p = (uintptr_t)rem_sorted[k - 1u];
  for (r = 0; r < n; r++) {
    void *lsr = arr[r];
    if (lsr != NULL) {
      void *rep = *(void *const *)lsr;
      uintptr_t rv = (uintptr_t)rep;
      if (rv >= min_p && rv <= max_p && sj_rm3_bsearch_ptr(rem_sorted, k, rep)) {
        if (out_lsr && io_lsr_cnt && *io_lsr_cnt < max_lsr)
          out_lsr[(*io_lsr_cnt)++] = lsr;
        continue;
      }
    }
    if (w != r)
      arr[w] = lsr;
    w++;
  }
  return w;
}

static int sj_pd_raw_ptr_cmp(const void *pa, const void *pb)
{
  uintptr_t a = *(const uintptr_t *)pa;
  uintptr_t b = *(const uintptr_t *)pb;
  return (a < b) ? -1 : ((a > b) ? 1 : 0);
}

SJ_OPT_API size_t sj_rm3_dedup_ptrs(void **ptrs, size_t n)
{
  size_t r, w;
  if (!ptrs || n <= 1u)
    return n;
  qsort(ptrs, n, sizeof(void *), sj_pd_raw_ptr_cmp);
  w = 1u;
  for (r = 1u; r < n; r++) {
    if (ptrs[r] != ptrs[w - 1u])
      ptrs[w++] = ptrs[r];
  }
  return w;
}

typedef void (*rm3_bcast_destruct_fn)(void *rm, void *rep, const void *excl);
static rm3_bcast_destruct_fn g_orig_rm3_bcast_destruct = NULL;
static int    g_rm3_bcast_hooked = 0;
static int    g_rm3_deref_hooked = 0;
static void  *g_pd_rm3 = NULL;
static void  *g_pd_bcast_rm = NULL;
static void **g_pd_reps = NULL;
static size_t g_pd_reps_cnt = 0;
static int    g_pd_rm3_conns_compacted = 0;

static void sj_rm3_bcast_destruct_hook(void *rm, void *rep, const void *excl)
{
  if (g_opt_empu_v3 && rm != NULL && rm == g_pd_bcast_rm &&
      g_pd_reps_cnt > 0 && sj_rm3_bsearch_ptr(g_pd_reps, g_pd_reps_cnt, rep))
    return;
  g_orig_rm3_bcast_destruct(rm, rep, excl);
}

static void sj_rm3_dereference_hook(void *rm_ptr, void *rep, uint8_t world_id)
{
  typedef void (*deref_conn_fn)(void *conn, void *replica, void *rm);
  uint8_t *rm = (uint8_t *)rm_ptr;
  uint8_t *world = *(uint8_t **)(rm + 0x88 + (size_t)world_id * 8u);
  uint32_t conn_cnt, i;
  int in_batch;

  if (!world)
    return;

  in_batch = (world_id == 0 && rm_ptr == g_pd_rm3 && g_pd_reps_cnt > 0 &&
              sj_rm3_bsearch_ptr(g_pd_reps, g_pd_reps_cnt, rep)) ? 1 : 0;

  /* Opt 57C: When BOTH userReplicaList AND all connections' 4 LSR lists were
     already batch-compacted in Phase D Pass 3, return immediately in O(1)! */
  if (in_batch && g_pd_rm3_conns_compacted)
    return;

  /* Step 1: Remove rep from world->userReplicaList ([world+0x10], [world+0x18]).
     Skip O(N) scan completely when already batch-compacted in Phase D Pass 3! */
  if (!in_batch) {
    uint32_t n = *(uint32_t *)(world + 0x18);
    if (n > 0) {
      void **arr = *(void ***)(world + 0x10);
      uint32_t idx;
      for (idx = 0; idx < n; idx++) {
        if (arr[idx] == rep) {
          uint32_t tail = n - 1u - idx;
          if (tail > 0)
            memmove(arr + idx, arr + idx + 1u, (size_t)tail * sizeof(void *));
          *(uint32_t *)(world + 0x18) = n - 1u;
          break;
        }
      }
    }
  }

  /* Step 2: Dereference from every active connection's constructed list. */
  conn_cnt = *(uint32_t *)(world + 0x08);
  if (conn_cnt > 0) {
    deref_conn_fn deref_conn =
        (deref_conn_fn)(g_opt_pie + DST_OFF_RM3_DEREF_CONSTRUCTED);
    for (i = 0; i < conn_cnt; i++) {
      void **conns = *(void ***)(world + 0x00);
      deref_conn(conns[i], rep, rm_ptr);
      conn_cnt = *(uint32_t *)(world + 0x08);
    }
  }
}

static int install_opt_rm3_deref(void)
{
  /* 0x30c7f0: ReplicaManager3::Dereference (16B verified prologue) */
  static const uint8_t p_deref[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x55,0x0f,0xb6,0xd2,0x49,0x89,0xf5,0x41,0x54,0x49,0x89
  };
  /* 0x30deb0: ReplicaManager3::BroadcastDestruction (endbr64 + push r13 + mov ecx, 0x90f = 7B stolen) */
  static const uint8_t p_bcast[11] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x55, 0xb9,0x0f,0x09,0x00,0x00
  };
  static const uint8_t endbr64[4] = { 0xf3, 0x0f, 0x1e, 0xfa };
  /* Opt 59B-1: 0x30aeb0 (LSR destructor helper) starts with test rdi,rdi; je +0x1b (no endbr64). */
  static const uint8_t p_lsr_del[5] = { 0x48, 0x85, 0xff, 0x74, 0x1b };
  int ok = g_rm3_deref_hooked ? 1 : 0;

  if (!g_rm3_deref_hooked) {
    if (opt_verify_bytes(DST_OFF_RM3_DEREF_CONSTRUCTED, endbr64, 4, "rm3_deref_conn") &&
        opt_install_dropin(DST_OFF_RM3_DEREFERENCE, p_deref, sizeof(p_deref),
                           (void *)sj_rm3_dereference_hook, "rm3_dereference")) {
      g_rm3_deref_hooked = 1;
      ok = 1;
    }
  }
  if (g_opt_empu_v3 && !g_rm3_bcast_hooked &&
      opt_verify_bytes(DST_OFF_RM3_BCAST_DESTRUCT_LIST, endbr64, 4, "rm3_bcast_list") &&
      opt_verify_bytes(DST_OFF_RM3_LSR_DELETE, p_lsr_del, sizeof(p_lsr_del), "rm3_lsr_del") &&
      opt_verify_bytes(DST_OFF_NM_GET_SERVER_ADDR, endbr64, 4, "nm_get_srv_addr") &&
      opt_verify_bytes(DST_OFF_SYSADDR_NE, endbr64, 4, "sysaddr_ne")) {
    void *o_bcast = NULL;
    if (opt_install_callorig(DST_OFF_RM3_BCAST_DESTRUCT, p_bcast, 7,
                             (void *)sj_rm3_bcast_destruct_hook, &o_bcast,
                             "rm3_bcast_destruct")) {
      g_orig_rm3_bcast_destruct = (rm3_bcast_destruct_fn)o_bcast;
      g_rm3_bcast_hooked = 1;
    }
  }
  return ok;
}

static int sj_em_phase_d_batch(void *mgr)
{
  typedef void (*on_remove_ent_fn)(void *sim, uint32_t guid);
  typedef uint32_t (*comp_typeid_vfn)(void *comp);
  typedef void (*mutex_fn)(void *mtx);
  typedef void (*alloc_free_vfn)(void *alloc, void *comp);

  uint8_t *m = (uint8_t *)mgr;
  void **pend_beg = *(void ***)(m + 0xc0);
  void **pend_end = *(void ***)(m + 0xc8);
  size_t k = (pend_end > pend_beg) ? (size_t)(pend_end - pend_beg) : 0;
  void *stack_sorted[256];
  void *stack_tofree[256];
  void **rem_sorted = stack_sorted;
  void **to_free = stack_tofree;
  size_t buf_cap = 256u;
  int heap_bufs = 0;
  size_t i, unique_k = 0;

  if (k < (g_opt_empu_v2 ? 1u : 2u))
    return 0;

  uint64_t pd_t0 = 0, pd_p1_t0 = 0, pd_p2_t0 = 0, pd_p3_t0 = 0;
  if (__builtin_expect(g_opt_profile_cpp && g_prof_empu.active, 0)) {
    g_prof_empu.pd_calls++;
    pd_t0 = sj_prof_now_ns();
    pd_p1_t0 = pd_t0;
  }

  if (k > buf_cap) {
    size_t want = k + 64u;
    void **ns = (void **)malloc(want * sizeof(void *));
    void **nf = (void **)malloc(want * sizeof(void *));
    if (!ns || !nf) {
      free(ns);
      free(nf);
      return 0; /* Safe fallback BEFORE any mutation! */
    }
    rem_sorted = ns;
    to_free = nf;
    buf_cap = want;
    heap_bufs = 1;
  }

  /* Pass 1: Per-entity awake/SpatialHash/OnRemoveEntity teardown (re-reads
     [m+0xc0..0xc8] each step in case OnRemoveEntity appends more removals). */
  for (i = 0; ; i++) {
    uint8_t *ent;
    void *scene_node;
    pend_beg = *(void ***)(m + 0xc0);
    pend_end = *(void ***)(m + 0xc8);
    k = (pend_end > pend_beg) ? (size_t)(pend_end - pend_beg) : 0;
    if (i >= k) break;

    ent = (uint8_t *)pend_beg[i];
    if (!ent) continue;

    /* 1a. Remove scene node from awake SpatialHash [m+0x1b8] if awake. */
    scene_node = *(void **)(ent + 0x1d0);
    if (scene_node && ent[0x1ac] == 0) {
      uint8_t *sh_awake = *(uint8_t **)(m + 0x1b8);
      if (sh_awake)
        sj_pd_remove_from_sh(sh_awake, scene_node,
                             DST_OFF_SH_FIND_CELL_NODE, DST_OFF_VEC_ERASE_NODE);
    }

    /* 1b. Remove ent from mAwakeEntities [m+0xf8..0x100] in O(1). */
    sj_awake_remove_hook(mgr, ent);

    /* 1c. Remove all components from their awake lists in O(1). */
    {
      void **cbeg = *(void ***)(ent + 0xd0);
      void **cend = *(void ***)(ent + 0xd8);
      for (; cbeg < cend; cbeg++) {
        sj_comp_remove_from_awake_hook(mgr, *cbeg);
      }
    }

    /* 1d. Remove ent from main SpatialHash [m+0x1b0]. */
    {
      uint8_t *sh_main = *(uint8_t **)(m + 0x1b0);
      if (sh_main)
        sj_pd_remove_from_sh(sh_main, ent,
                             DST_OFF_SH_FIND_CELL_ENT, DST_OFF_VEC_ERASE_ENT);
    }

    /* 1e. Notify Lua OnRemoveEntity(guid). */
    ((on_remove_ent_fn)(g_opt_pie + DST_OFF_SIM_ON_REMOVE_ENT))(
        *(void **)(m + 0x10), *(const uint32_t *)(ent + 0x08));
  }

  /* Snapshot final pending removal list and sort ascending by GUID. */
  if (__builtin_expect(pd_p1_t0 != 0, 0)) {
    pd_p2_t0 = sj_prof_now_ns();
    g_prof_empu.ns_pd_p1 += pd_p2_t0 - pd_p1_t0;
  }
  pend_beg = *(void ***)(m + 0xc0);
  pend_end = *(void ***)(m + 0xc8);
  k = (pend_end > pend_beg) ? (size_t)(pend_end - pend_beg) : 0;
  if (k == 0) {
    if (heap_bufs) { free(rem_sorted); free(to_free); }
    return 1;
  }

  if (k > buf_cap) {
    void **ns = (void **)malloc(k * sizeof(void *));
    void **nf = (void **)malloc(k * sizeof(void *));
    if (ns && nf) {
      if (heap_bufs) { free(rem_sorted); free(to_free); }
      rem_sorted = ns;
      to_free = nf;
      buf_cap = k;
      heap_bufs = 1;
    } else {
      free(ns);
      free(nf);
      k = buf_cap;
    }
  }

  for (i = 0; i < k; i++) {
    if (pend_beg[i])
      rem_sorted[unique_k++] = pend_beg[i];
  }
  if (unique_k > 1u) {
    qsort(rem_sorted, unique_k, sizeof(void *), sj_pd_ent_guid_cmp);
    /* Deduplicate identical entity pointers. */
    size_t w = 1u;
    for (i = 1u; i < unique_k; i++) {
      if (rem_sorted[i] != rem_sorted[w - 1u])
        rem_sorted[w++] = rem_sorted[i];
    }
    unique_k = w;
  }

  if (unique_k > 0) {
    if (__builtin_expect(pd_t0 != 0, 0))
      g_prof_empu.pd_k += (uint32_t)unique_k;
    /* Pass 2: Single-pass O(N) compaction of mEntities [m+0xa8..0xb0]. */
    void **ent_beg = *(void ***)(m + 0xa8);
    void **ent_end = *(void ***)(m + 0xb0);
    size_t ent_n = (ent_end > ent_beg) ? (size_t)(ent_end - ent_beg) : 0;
    if (ent_n > 0) {
      size_t new_n = sj_phase_d_compact_sorted_ptrs(
          ent_beg, ent_n, rem_sorted, unique_k, sj_pd_get_ent_self, NULL, NULL);
      *(void ***)(m + 0xb0) = ent_beg + new_n;
    }
    if (__builtin_expect(pd_p2_t0 != 0, 0)) {
      pd_p3_t0 = sj_prof_now_ns();
      g_prof_empu.ns_pd_p2 += pd_p3_t0 - pd_p2_t0;
    }

    /* Pass 3: Identify touched component pools ONLY from removed entities'
       actual mComponents vectors, then compact & destroy each touched pool
       in ascending pool order (exact match to stock Phase D pool order). */
    {
      uint8_t *const *pools_beg = *(uint8_t *const *const *)(m + 0x18);
      uint8_t *const *pools_end = *(uint8_t *const *const *)(m + 0x20);
      size_t n_pools = (pools_end > pools_beg) ? (size_t)(pools_end - pools_beg) : 0;
      uint64_t touched_mask = 0ULL;
      uint8_t touched_extra[256];
      int use_extra = (n_pools > 64u);
      size_t pi;

      if (use_extra && n_pools <= sizeof(touched_extra))
        memset(touched_extra, 0, n_pools);

      for (i = 0; i < unique_k; i++) {
        uint8_t *ent = (uint8_t *)rem_sorted[i];
        void **cbeg = *(void ***)(ent + 0xd0);
        void **cend = *(void ***)(ent + 0xd8);
        for (; cbeg < cend; cbeg++) {
          void *comp = *cbeg;
          uint32_t tid;
          size_t lo, hi;
          if (!comp) continue;
          tid = ((comp_typeid_vfn)(*(void *const *const *)comp)[7])(comp);
          /* Binary search pools_beg[0..n_pools) sorted by *(uint32_t*)pool. */
          lo = 0;
          hi = n_pools;
          while (lo < hi) {
            size_t mid = lo + ((hi - lo) >> 1);
            if (*(const uint32_t *)pools_beg[mid] < tid)
              lo = mid + 1u;
            else
              hi = mid;
          }
          if (lo < n_pools && *(const uint32_t *)pools_beg[lo] == tid) {
            if (lo < 64u)
              touched_mask |= (1ULL << lo);
            else if (lo < sizeof(touched_extra))
              touched_extra[lo] = 1u;
          }
        }
      }

      for (pi = 0; pi < n_pools; pi++) {
        uint8_t *pool;
        void **cbeg, **cend;
        size_t cn, new_cn, tf_cnt = 0;

        if (pi < 64u) {
          if ((touched_mask & (1ULL << pi)) == 0ULL) continue;
        } else if (pi < sizeof(touched_extra)) {
          if (!touched_extra[pi]) continue;
        }

        pool = (uint8_t *)pools_beg[pi];
        cbeg = *(void ***)(pool + 0x08);
        cend = *(void ***)(pool + 0x10);
        cn = (cend > cbeg) ? (size_t)(cend - cbeg) : 0;
        if (cn == 0) continue;

        /* Single-pass O(N) compaction collecting removed components into to_free[]. */
        new_cn = sj_phase_d_compact_sorted_ptrs(
            cbeg, cn, rem_sorted, unique_k, sj_pd_get_ent_from_comp,
            to_free, &tf_cnt);
        *(void ***)(pool + 0x10) = cbeg + new_cn;

        if (tf_cnt > 0) {
          uint32_t pool_tid = *(const uint32_t *)pool;
          void *alloc = sj_find_comp_factory(m, pool_tid);
          if (alloc) {
            alloc_free_vfn free_fn =
                (alloc_free_vfn)(*(void *const *const *)alloc)[3];
            mutex_fn mtx_lock   = (mutex_fn)(g_opt_pie + DST_OFF_MUTEX_LOCK);
            mutex_fn mtx_unlock = (mutex_fn)(g_opt_pie + DST_OFF_MUTEX_UNLOCK);
            size_t t;
            void *stack_reps[256];
            void **rep_ptrs = NULL;
            int rep_heap = 0;
            size_t n_reps = 0;
            void *batch_rm = NULL;

            /* Opt 51B + Opt 57C: When destroying >=2 cNetworkComponents:
               1. Call ReplicaManager3::BroadcastDestructionList ONCE for the
                  entire batch (while conn->constructedList is still intact!).
               2. Pre-compact world->userReplicaList AND all connections' 4
                  LastSerializationResult* lists (0x30/0x40/0x50/0x60) in one
                  O(N) pass each, freeing unique removed LSRs via 0x30aeb0! */
            if (g_opt_empu_v2 && g_rm3_deref_hooked && tf_cnt >= 2u &&
                to_free[0] != NULL &&
                *(void **)to_free[0] == (void *)(g_opt_pie + DST_OFF_NETCOMP_VTBL)) {
              uint8_t *nm = *(uint8_t **)(g_opt_pie + DST_OFF_NM_GLOBAL_PTR);
              void *rm = nm ? *(void **)(nm + 0x250) : NULL;
              uint8_t *world0 = rm ? *(uint8_t **)((uint8_t *)rm + 0x88) : NULL;
              if (world0 && *(uint32_t *)(world0 + 0x18) > 0) {
                if (tf_cnt <= 256u) {
                  rep_ptrs = stack_reps;
                } else {
                  rep_ptrs = (void **)malloc(tf_cnt * sizeof(void *));
                  if (rep_ptrs) rep_heap = 1;
                }
                if (rep_ptrs) {
                  int all_have_nidm = 1;
                  for (t = 0; t < tf_cnt; t++) {
                    uint8_t *net = (uint8_t *)to_free[t];
                    if (net && *(void **)(net + 0x68) == rm) {
                      rep_ptrs[n_reps++] = (void *)(net + 0x20);
                      if (*(void **)(net + 0x30) == NULL)
                        all_have_nidm = 0;
                    }
                  }
                  if (n_reps >= 2u) {
                    /* Step 1 (Opt 57C): Batch BroadcastDestructionList in exact
                       original destruction order BEFORE compacting conn lists! */
                    if (g_opt_empu_v3 && g_rm3_bcast_hooked && nm[0x2d1] != 0) {
                      typedef struct SjSysAddr16 { uint64_t lo; uint64_t hi; } SjSysAddr16;
                      typedef struct SjRakPtrList {
                        void **arr;
                        uint32_t size;
                        uint32_t alloc;
                      } SjRakPtrList;
                      typedef SjSysAddr16 (*get_srv_addr_fn)(void *nm_p);
                      typedef uint8_t (*sysaddr_ne_fn)(const SjSysAddr16 *a, const SjSysAddr16 *b);
                      typedef void (*bcast_list_fn)(void *rm_p, const SjRakPtrList *list,
                                                    const SjSysAddr16 *excl, uint8_t world_id);
                      SjSysAddr16 excl = ((get_srv_addr_fn)(g_opt_pie + DST_OFF_NM_GET_SERVER_ADDR))(nm);
                      const SjSysAddr16 *unass =
                          (const SjSysAddr16 *)(g_opt_pie + DST_OFF_UNASSIGNED_SYSADDR);
                      if (((sysaddr_ne_fn)(g_opt_pie + DST_OFF_SYSADDR_NE))(&excl, unass) != 0) {
                        SjRakPtrList blist;
                        uint64_t bt0 = __builtin_expect(pd_t0 != 0, 0) ? sj_prof_now_ns() : 0;
                        blist.arr = rep_ptrs;
                        blist.size = (uint32_t)n_reps;
                        blist.alloc = (uint32_t)n_reps;
                        ((bcast_list_fn)(g_opt_pie + DST_OFF_RM3_BCAST_DESTRUCT_LIST))(
                            rm, &blist, &excl, 0u);
                        g_pd_bcast_rm = rm;
                        if (__builtin_expect(bt0 != 0, 0)) {
                          g_prof_empu.pd_reps += (uint32_t)n_reps;
                          g_prof_empu.ns_pd_bcast += sj_prof_now_ns() - bt0;
                        }
                      }
                    }

                    /* Step 2: Sort rep_ptrs ascending and compact userReplicaList. */
                    {
                      uint32_t ul_n = *(uint32_t *)(world0 + 0x18);
                      void **ul_arr = *(void ***)(world0 + 0x10);
                      qsort(rep_ptrs, n_reps, sizeof(void *), sj_pd_raw_ptr_cmp);
                      *(uint32_t *)(world0 + 0x18) =
                          sj_rm3_compact_ptr_list(ul_arr, ul_n, rep_ptrs, n_reps);
                    }

                    /* Step 3 (Opt 57C): Pre-compact ALL connections' 4 LSR lists
                       (0x30/0x40/0x50/0x60) in one O(N) pass each and free unique
                       removed LastSerializationResult* objects once via 0x30aeb0! */
                    g_pd_rm3_conns_compacted = 0;
                    if (g_opt_empu_v3 && g_rm3_bcast_hooked && all_have_nidm) {
                      typedef void (*lsr_del_fn)(void *lsr);
                      lsr_del_fn lsr_del = (lsr_del_fn)(g_opt_pie + DST_OFF_RM3_LSR_DELETE);
                      uint32_t conn_cnt = *(uint32_t *)(world0 + 0x08);
                      void **conns = *(void ***)(world0 + 0x00);
                      void *stack_lsrs[512];
                      void **lsr_buf = stack_lsrs;
                      size_t lsr_cap = 512u;
                      int lsr_heap = 0;
                      int all_conns_ok = 1;
                      uint32_t ci;

                      if (conn_cnt > 0 && n_reps * 4u > lsr_cap) {
                        size_t need = n_reps * 4u;
                        void **nb = (void **)malloc(need * sizeof(void *));
                        if (nb) {
                          lsr_buf = nb;
                          lsr_cap = need;
                          lsr_heap = 1;
                        } else {
                          all_conns_ok = 0;
                        }
                      }

                      if (all_conns_ok) {
                        uint64_t lt0 = __builtin_expect(pd_t0 != 0, 0) ? sj_prof_now_ns() : 0;
                        static const size_t k_conn_list_offs[4] = { 0x30u, 0x40u, 0x50u, 0x60u };
                        for (ci = 0; ci < conn_cnt; ci++) {
                          uint8_t *conn = (uint8_t *)conns[ci];
                          size_t lsr_cnt = 0;
                          size_t li, ui, uniq;
                          if (!conn) continue;
                          for (li = 0; li < 4u; li++) {
                            size_t off = k_conn_list_offs[li];
                            uint32_t ln = *(uint32_t *)(conn + off + 0x08u);
                            if (ln > 0) {
                              void **larr = *(void ***)(conn + off);
                              *(uint32_t *)(conn + off + 0x08u) = sj_rm3_compact_lsr_list(
                                  larr, ln, rep_ptrs, n_reps,
                                  lsr_buf, &lsr_cnt, lsr_cap);
                            }
                          }
                          if (lsr_cnt > 0) {
                            uniq = sj_rm3_dedup_ptrs(lsr_buf, lsr_cnt);
                            for (ui = 0; ui < uniq; ui++)
                              lsr_del(lsr_buf[ui]);
                          }
                        }
                        g_pd_rm3_conns_compacted = 1;
                        if (__builtin_expect(lt0 != 0, 0))
                          g_prof_empu.ns_pd_lsr += sj_prof_now_ns() - lt0;
                      }
                      if (lsr_heap)
                        free(lsr_buf);
                    }

                    batch_rm = rm;
                    g_pd_rm3 = rm;
                    g_pd_reps = rep_ptrs;
                    g_pd_reps_cnt = n_reps;
                  }
                }
              }
            }

            {
              uint64_t ft0 = __builtin_expect(pd_t0 != 0, 0) ? sj_prof_now_ns() : 0;
            if (g_opt_empu_v2) {
              /* Opt 51B: Hoist mFactoryMutex outside the component free loop. */
              mtx_lock(m + 0x130);
              for (t = 0; t < tf_cnt; t++)
                free_fn(alloc, to_free[t]);
              mtx_unlock(m + 0x130);
            } else {
              for (t = 0; t < tf_cnt; t++) {
                mtx_lock(m + 0x130);
                free_fn(alloc, to_free[t]);
                mtx_unlock(m + 0x130);
              }
            }
            if (__builtin_expect(ft0 != 0, 0)) {
              uint64_t fdt = sj_prof_now_ns() - ft0;
              g_prof_empu.ns_pd_free += fdt;
              if (fdt > g_prof_empu.pd_top_free_ns) {
                g_prof_empu.pd_top_free_ns = fdt;
                g_prof_empu.pd_top_free_tid = pool_tid;
              }
            }
            }

            if (batch_rm) {
              g_pd_rm3 = NULL;
              g_pd_bcast_rm = NULL;
              g_pd_reps = NULL;
              g_pd_reps_cnt = 0;
              g_pd_rm3_conns_compacted = 0;
            }
            if (rep_heap)
              free(rep_ptrs);
          }
        }
      }
    }
  }

  if (heap_bufs) {
    free(rem_sorted);
    free(to_free);
  }
  if (__builtin_expect(pd_t0 != 0, 0)) {
    uint64_t pd_end = sj_prof_now_ns();
    if (pd_p3_t0 != 0)
      g_prof_empu.ns_pd_p3 += pd_end - pd_p3_t0;
    g_prof_empu.ns_pd_total += pd_end - pd_t0;
  }
  return 1;
}

static int install_opt_flush_fast(void)
{
  /* 0x1a9d90: cEntity::PostFlush */
  static const uint8_t p_pf[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x55,0x48,0x89,0xfd, 0x53,0x48,0x83,0xec,0x08, 0x48,0x8b,0x9f
  };
  /* 0x06e9c0: noop PostFlush */
  static const uint8_t p_noop_pf[5] = {
    0xf3,0x0f,0x1e,0xfa, 0xc3
  };
  /* 0x1b3340: RemoveFromAwakeList */
  static const uint8_t p_rem_awake[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x80,0x7e,0x08,0x00, 0x75,0x06,0xc3, 0x0f,0x1f,0x44,0x00,0x00
  };
  /* 0x1b5870: AddToAwakeList (8B stolen after endbr64: push r12/rbp/rbx; sub rsp,0x20) */
  static const uint8_t p_add_awake[12] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x54,0x55,0x53, 0x48,0x83,0xec,0x20
  };
  /* 0x1b9a93: FlushPendingEntities Phase D entry (24B) */
  static const uint8_t p_phase_d[24] = {
    0x48,0x8d,0x44,0x24,0x10,
    0x49,0x8b,0xae,0xc0,0x00,0x00,0x00,
    0x48,0x89,0x44,0x24,0x08,
    0x49,0x39,0xae,0xc8,0x00,0x00,0x00
  };
  static const uint8_t endbr64[4] = { 0xf3,0x0f,0x1e,0xfa };
  int ok = 0;

  /* Ensure FlushPendingEntities wrapper is installed for Opt 46A wake batching. */
  if (ensure_em_flush_hooked())
    ok |= 1;

  /* 46B: Fast cEntity::PostFlush skipping noop vtbl[9] == 0x6e9c0. */
  if (opt_verify_bytes(DST_OFF_COMP_NOOP_POSTFLUSH, p_noop_pf, sizeof(p_noop_pf), "noop_postflush") &&
      opt_install_dropin(DST_OFF_ENT_POSTFLUSH, p_pf, sizeof(p_pf),
                         (void *)sj_ent_post_flush_hook, "ent_postflush")) {
    ok |= 2;
  }

  /* 46C Part 1: O(1) component RemoveFromAwakeList + AddToAwakeList. */
  if (ensure_em_dtor_hooked() && ensure_em_clear_hooked()) {
    void *o_add = NULL;
    if (opt_verify_bytes(DST_OFF_COMP_REMOVE_AWAKE, p_rem_awake, sizeof(p_rem_awake), "comp_rem_awake") &&
        opt_install_callorig(DST_OFF_COMP_ADD_AWAKE, p_add_awake, 8,
                             (void *)sj_comp_add_to_awake_hook, &o_add, "comp_add_awake")) {
      g_orig_comp_add_awake = (comp_awake_fn)o_add;
      if (opt_install_dropin(DST_OFF_COMP_REMOVE_AWAKE, p_rem_awake, sizeof(p_rem_awake),
                             (void *)sj_comp_remove_from_awake_tramp, "comp_rem_awake")) {
        ok |= 4;
      }
    }
  }

  /* 46C Part 2: Batched Phase D pending_removal compaction (K >= 2). */
  if ((ok & 4) &&
      opt_verify_bytes(DST_OFF_EM_FLUSH_PHASE_D_SITE, p_phase_d, sizeof(p_phase_d), "em_phase_d") &&
      opt_verify_bytes(DST_OFF_SH_FIND_CELL_ENT, endbr64, 4, "sh_find_cell_ent") &&
      opt_verify_bytes(DST_OFF_SH_FIND_CELL_NODE, endbr64, 4, "sh_find_cell_node") &&
      opt_verify_bytes(DST_OFF_VEC_ERASE_ENT, endbr64, 4, "vec_erase_ent") &&
      opt_verify_bytes(DST_OFF_VEC_ERASE_NODE, endbr64, 4, "vec_erase_node") &&
      opt_verify_bytes(DST_OFF_SIM_ON_REMOVE_ENT, endbr64, 4, "sim_on_remove_ent") &&
      opt_verify_bytes(DST_OFF_RBTREE_ERASE_REBAL, endbr64, 4, "rbtree_erase_plt") &&
      opt_verify_bytes(DST_OFF_MUTEX_LOCK, endbr64, 4, "mutex_lock_pd") &&
      opt_verify_bytes(DST_OFF_MUTEX_UNLOCK, endbr64, 4, "mutex_unlock_pd")) {
    uint8_t *stub = opt_tramp_alloc(48);
    if (stub) {
      uintptr_t fn_batch = (uintptr_t)sj_em_phase_d_batch;
      intptr_t rel_loop2 = (intptr_t)((g_opt_pie + DST_OFF_EM_FLUSH_PHASE_D_LOOP2) - (uintptr_t)(stub + 31));
      intptr_t rel_cont  = (intptr_t)((g_opt_pie + DST_OFF_EM_FLUSH_PHASE_D_CONT)  - (uintptr_t)(stub + 41));
      if (rel_loop2 >= INT32_MIN && rel_loop2 <= INT32_MAX &&
          rel_cont  >= INT32_MIN && rel_cont  <= INT32_MAX) {
        int32_t r_loop2 = (int32_t)rel_loop2;
        int32_t r_cont  = (int32_t)rel_cont;
        memset(stub, 0x90, 48);
        /* 0..2: mov rdi, r14 */
        stub[0] = 0x4c; stub[1] = 0x89; stub[2] = 0xf7;
        /* 3..12: movabs rax, sj_em_phase_d_batch */
        stub[3] = 0x48; stub[4] = 0xb8;
        memcpy(stub + 5, &fn_batch, sizeof(fn_batch));
        /* 13..18: call rax; test eax, eax; jz +12 (-> offset 31) */
        stub[13] = 0xff; stub[14] = 0xd0;
        stub[15] = 0x85; stub[16] = 0xc0;
        stub[17] = 0x74; stub[18] = 0x0c;
        /* 19..25: mov rbp, QWORD PTR [r14+0xc8] */
        stub[19] = 0x49; stub[20] = 0x8b; stub[21] = 0xae;
        stub[22] = 0xc8; stub[23] = 0x00; stub[24] = 0x00; stub[25] = 0x00;
        /* 26..30: jmp 0x1b9dad (Loop 2) */
        stub[26] = 0xe9;
        memcpy(stub + 27, &r_loop2, sizeof(r_loop2));
        /* 31..35: original lea rax, [rsp+0x10] */
        stub[31] = 0x48; stub[32] = 0x8d; stub[33] = 0x44; stub[34] = 0x24; stub[35] = 0x10;
        /* 36..40: jmp 0x1b9a98 */
        stub[36] = 0xe9;
        memcpy(stub + 37, &r_cont, sizeof(r_cont));

        if (opt_patch_mid_jmp(DST_OFF_EM_FLUSH_PHASE_D_SITE, p_phase_d,
                              sizeof(p_phase_d), stub, 5, "em_phase_d_batch")) {
          ok |= 8;
        }
      }
    }
  }

  return ok;
}

/* =========================================================================
** Opt 17: Zero-Copy SpatialHash Cell Iteration + Sim::FindEntities rawgeti
** ========================================================================= */

#ifndef STARVEJIT_OPT_UNIT_TEST
typedef struct SjSpatialCell {
  int32_t cx;
  int32_t cz;
  void **begin;
  void **end;
  void **cap;
} SjSpatialCell;
#endif

/* Exact lower_bound on (cx, cz) matching 0x1b5f80 (used by Opt 17 & Opt 44). */
SJ_OPT_API const SjSpatialCell *sj_spatial_lower_bound(const SjSpatialCell *begin,
                                                       const SjSpatialCell *end,
                                                       int32_t cx, int32_t cz)
{
  size_t lo = 0, hi = (end > begin) ? (size_t)(end - begin) : 0;
  while (lo < hi) {
    size_t mid = lo + ((hi - lo) >> 1);
    const SjSpatialCell *c = &begin[mid];
    if (c->cx < cx || (c->cx == cx && c->cz < cz))
      lo = mid + 1;
    else
      hi = mid;
  }
  return begin + lo;
}

#ifdef STARVEJIT_OPT_UNIT_TEST
SJ_OPT_API const SjSpatialCell *sj_spatial_find_cell(const SjSpatialCell *begin,
                                                     const SjSpatialCell *end,
                                                     int32_t cx, int32_t cz)
{
  const SjSpatialCell *c = sj_spatial_lower_bound(begin, end, cx, cz);
  if (c < end && c->cx == cx && c->cz == cz)
    return c;
  return NULL;
}
#endif

#ifndef STARVEJIT_OPT_UNIT_TEST
static void sj_sim_find_entities_fill(lua_State *L, int ents_idx,
                                      uint8_t *const *begin,
                                      uint8_t *const *end)
{
  ptrdiff_t cnt = end - begin;
  int has_mt;

  if (cnt <= 0) {
    lua_createtable(L, 0, 0);
    return;
  }

  has_mt = lua_getmetatable(L, ents_idx);
  if (has_mt) lua_pop(L, 1);

#ifdef STARVEJIT_HAS_TABLE_HELPERS
  if (!has_mt && cnt <= (ptrdiff_t)INT32_MAX) {
    uint32_t stack_buf[1024];
    uint32_t *guids = stack_buf;
    ptrdiff_t i;
    if (cnt > 1024)
      guids = (uint32_t *)malloc((size_t)cnt * sizeof(uint32_t));
    if (guids) {
      for (i = 0; i < cnt; i++)
        guids[i] = *(const uint32_t *)(begin[i] + 0x08);
      starvejit_table_gather_ints(L, ents_idx, guids, (int)cnt);
      if (guids != stack_buf)
        free(guids);
      return;
    }
  }
#endif

  lua_createtable(L, (cnt > (ptrdiff_t)INT32_MAX) ? INT32_MAX : (int)cnt, 0);
  {
    int out_i = 1;
    uint8_t *const *it;
    if (!has_mt) {
      for (it = begin; it < end; it++, out_i++) {
        uint32_t guid = *(const uint32_t *)((*it) + 0x08);
        if (guid <= (uint32_t)INT32_MAX) {
          lua_rawgeti(L, ents_idx, (int)guid);
        } else {
          lua_pushnumber(L, (lua_Number)guid);
          lua_rawget(L, ents_idx);
        }
        lua_rawseti(L, -2, out_i);
      }
    } else {
      for (it = begin; it < end; it++, out_i++) {
        uint32_t guid = *(const uint32_t *)((*it) + 0x08);
        lua_pushnumber(L, (lua_Number)guid);
        lua_gettable(L, ents_idx);
        lua_rawseti(L, -2, out_i);
      }
    }
  }
}
#endif

static int install_opt_find_entities(void)
{
  /* 0x1be95c in cEntityManager::FindEntities (zero-copy SpatialHash cell) */
  static const uint8_t p_fe_copy[16] = {
    0x48,0x8b,0x43,0x10,0x48,0x8b,0x73,0x08,0x48,0x89,0xc7,0x48,0x29,0xf7,0x48,0x89
  };
  static const uint8_t p_fe_post[12] = {
    0x48,0x85,0xed,0x0f,0x84,0x47,0xfd,0xff,0xff,0x48,0x89,0xef
  };
  /* 0x1be95c inline zero-copy replacement (38 bytes):
       mov rbp, [rbx+0x08]           ; cell->begin
       mov rcx, [rbx+0x10]           ; cell->end
       cmp rbp, rcx
       je  0x1be8f7                  ; empty cell -> next cell (rel32 = -0x76)
       mov [rsp+0x50], rcx           ; loop end
       mov [rsp+0x70], r13           ; save SpatialHash*
       mov qword ptr [rsp+0x78], 0   ; NULL -> skip operator delete at 0x1beba7
       jmp 0x1be9d8                  ; enter stock entity loop (rel8 = +0x56) */
  static const uint8_t patch_fe_copy[38] = {
    0x48,0x8b,0x6b,0x08,
    0x48,0x8b,0x4b,0x10,
    0x48,0x39,0xcd,
    0x0f,0x84,0x8a,0xff,0xff,0xff,
    0x48,0x89,0x4c,0x24,0x50,
    0x4c,0x89,0x6c,0x24,0x70,
    0x48,0xc7,0x44,0x24,0x78,0x00,0x00,0x00,0x00,
    0xeb,0x56
  };

  /* 0x1b6f52 in UpdateEntitySleepState / CheckSleepers (zero-copy cell) */
  static const uint8_t p_cs_copy[16] = {
    0x48,0x8b,0x45,0x10,0x48,0x8b,0x75,0x08,0x48,0x89,0xc7,0x48,0x29,0xf7,0x48,0x89
  };
  /* 0x1b6f52 inline zero-copy replacement (27 bytes):
       mov r15, [rbp+0x08]           ; cur = cell->begin
       mov rax, [rbp+0x10]           ; end = cell->end
       cmp r15, rax
       je  0x1b6efb                  ; empty cell -> next cell (rel32 = -0x68)
       mov r12d, ebx                 ; save cell_x
       mov rbx, rax                  ; end ptr
       xor ebp, ebp                  ; NULL -> skip operator delete on both exits
       jmp 0x1b6fd5                  ; enter stock functor loop (rel8 = +0x68) */
  static const uint8_t patch_cs_copy[27] = {
    0x4c,0x8b,0x7d,0x08,
    0x48,0x8b,0x45,0x10,
    0x49,0x39,0xc7,
    0x0f,0x84,0x98,0xff,0xff,0xff,
    0x41,0x89,0xdc,
    0x48,0x89,0xc3,
    0x31,0xed,
    0xeb,0x68
  };

  int ok = 0;

  if (opt_verify_bytes(DST_OFF_EM_FIND_ENT_COPY, p_fe_copy, sizeof(p_fe_copy), "find_ent_copy") &&
      opt_verify_bytes(DST_OFF_EM_FIND_ENT_POST_DEL, p_fe_post, sizeof(p_fe_post), "find_ent_post")) {
    /* Verify full 38B room by checking copy head (0x1be95c..0x1be9cf is 115B). */
    long pagesz = sysconf(_SC_PAGESIZE);
    uint8_t *site = (uint8_t *)(g_opt_pie + DST_OFF_EM_FIND_ENT_COPY);
    uintptr_t pstart = ((uintptr_t)site) & ~((uintptr_t)pagesz - 1);
    uintptr_t pend = (((uintptr_t)site + sizeof(patch_fe_copy)) + (uintptr_t)pagesz - 1) & ~((uintptr_t)pagesz - 1);
    if (mprotect((void *)pstart, pend - pstart, PROT_READ | PROT_WRITE | PROT_EXEC) == 0) {
      memcpy(site, patch_fe_copy, sizeof(patch_fe_copy));
      __builtin___clear_cache((char *)site, (char *)(site + sizeof(patch_fe_copy)));
      mprotect((void *)pstart, pend - pstart, PROT_READ | PROT_EXEC);
      ok = 1;
    }
  }

  if (opt_verify_bytes(DST_OFF_EM_SLEEP_CHECK_COPY, p_cs_copy, sizeof(p_cs_copy), "check_sleep_copy")) {
    long pagesz = sysconf(_SC_PAGESIZE);
    uint8_t *site = (uint8_t *)(g_opt_pie + DST_OFF_EM_SLEEP_CHECK_COPY);
    uintptr_t pstart = ((uintptr_t)site) & ~((uintptr_t)pagesz - 1);
    uintptr_t pend = (((uintptr_t)site + sizeof(patch_cs_copy)) + (uintptr_t)pagesz - 1) & ~((uintptr_t)pagesz - 1);
    if (mprotect((void *)pstart, pend - pstart, PROT_READ | PROT_WRITE | PROT_EXEC) == 0) {
      memcpy(site, patch_cs_copy, sizeof(patch_cs_copy));
      __builtin___clear_cache((char *)site, (char *)(site + sizeof(patch_cs_copy)));
      mprotect((void *)pstart, pend - pstart, PROT_READ | PROT_EXEC);
      ok = 1;
    }
  }

#ifndef STARVEJIT_OPT_UNIT_TEST
  {
    /* Opt 20B: patch at 0x1ce89e (before stock lua_createtable at 0x1ce8b4)
       so starvejit_table_gather_ints creates the result table once. */
    static const uint8_t p_sfe_create[16] = {
      0x48,0x8b,0x74,0x24,0x38,0x31,0xd2,0x48,0x89,0xef,0x48,0x2b,0x74,0x24,0x30,0x41
    };
    static const uint8_t p_sfe_after[12] = {
      0x48,0x89,0xef,0x44,0x89,0xe6,0xe8,0x83,0x18,0x25,0x00,0x48
    };
    if (opt_verify_bytes(DST_OFF_SIM_FIND_ENT_CREATE, p_sfe_create, sizeof(p_sfe_create), "sim_find_ent_create") &&
        opt_verify_bytes(DST_OFF_SIM_FIND_ENT_AFTER, p_sfe_after, sizeof(p_sfe_after), "sim_find_ent_after")) {
      uint8_t *stub = opt_tramp_alloc(48);
      if (stub) {
        uintptr_t fn_fill = (uintptr_t)sj_sim_find_entities_fill;
        intptr_t rel = (intptr_t)((g_opt_pie + DST_OFF_SIM_FIND_ENT_AFTER) - (uintptr_t)(stub + 35));
        if (rel >= INT32_MIN && rel <= INT32_MAX) {
          int32_t r32 = (int32_t)rel;
          /* Stub (35 bytes):
               mov r12d, eax; mov rdi, rbp; mov esi, eax;
               mov rdx, [rsp+0x30]; mov rcx, [rsp+0x38];
               movabs rax, sj_sim_find_entities_fill; call rax; jmp 0x1ce932 */
          memset(stub, 0x90, 48);
          stub[0]  = 0x41; stub[1]  = 0x89; stub[2]  = 0xc4;
          stub[3]  = 0x48; stub[4]  = 0x89; stub[5]  = 0xef;
          stub[6]  = 0x89; stub[7]  = 0xc6;
          stub[8]  = 0x48; stub[9]  = 0x8b; stub[10] = 0x54; stub[11] = 0x24; stub[12] = 0x30;
          stub[13] = 0x48; stub[14] = 0x8b; stub[15] = 0x4c; stub[16] = 0x24; stub[17] = 0x38;
          stub[18] = 0x48; stub[19] = 0xb8;
          memcpy(stub + 20, &fn_fill, sizeof(fn_fill));
          stub[28] = 0xff; stub[29] = 0xd0;
          stub[30] = 0xe9;
          memcpy(stub + 31, &r32, sizeof(r32));
          if (opt_patch_mid_jmp(DST_OFF_SIM_FIND_ENT_CREATE, p_sfe_create,
                                sizeof(p_sfe_create), stub, 7, "sim_find_ent_create"))
            ok = 1;
        }
      }
    }
  }
#endif

  return ok;
}

/* =========================================================================
** Opt 44: Zero-Copy SpatialHash::QueryTwoCircles & Fast CheckSleepers
**         (0x203a60 + 0x211923 + inlined ServerSleepCallback 0x274ba0)
** ========================================================================= */

static inline int sj_box_intersects_circle_f32(float x0, float x1,
                                               float z0, float z1,
                                               float cx, float cz, float r)
{
  float px = cx < x0 ? x0 : (cx > x1 ? x1 : cx);
  float pz = cz < z0 ? z0 : (cz > z1 ? z1 : cz);
  float dx = cx - px;
  float dz = cz - pz;
  return (dx * dx + dz * dz) <= (r * r);
}

static inline int sj_box_inside_circle_f32(float x0, float x1,
                                           float z0, float z1,
                                           float cx, float cz, float r)
{
  float dx0 = fabsf(cx - x0), dx1 = fabsf(cx - x1);
  float dz0 = fabsf(cz - z0), dz1 = fabsf(cz - z1);
  float dx = dx0 > dx1 ? dx0 : dx1;
  float dz = dz0 > dz1 ? dz0 : dz1;
  return (dx * dx + dz * dz) < (r * r);
}

/* Exact cell inclusion predicate matching stock QueryTwoCircles (0x203a60):
   cell is visited IFF it intersects (c1, r1+pad) OR (c2, r2+pad), AND is NOT
   strictly inside BOTH (c2, r1-pad) AND (c1, r2-pad). */
SJ_OPT_API int sj_spatial_cell_in_two_circles(int32_t cx, int32_t cz,
                                              float cell_size,
                                              float c1x, float c1z,
                                              float c2x, float c2z,
                                              float r1, float r2, float pad)
{
  float x0 = (float)cx * cell_size;
  float x1 = x0 + cell_size;
  float z0 = (float)cz * cell_size;
  float z1 = z0 + cell_size;
  float r1_out = r1 + pad;
  float r2_out = r2 + pad;
  float r1_in  = r1 - pad;
  float r2_in  = r2 - pad;

  if (!sj_box_intersects_circle_f32(x0, x1, z0, z1, c1x, c1z, r1_out) &&
      !sj_box_intersects_circle_f32(x0, x1, z0, z1, c2x, c2z, r2_out))
    return 0;

  if (sj_box_inside_circle_f32(x0, x1, z0, z1, c2x, c2z, r1_in) &&
      sj_box_inside_circle_f32(x0, x1, z0, z1, c1x, c1z, r2_in))
    return 0;

  return 1;
}

/* Opt 44B: Unchanged-state vector push skip decision for single-client ticks.
   Returns 1 IFF the entity's sleep state is unchanged and it cannot be visited
   again in the same CheckSleepers pass, so we can skip writing mSleepCheckState
   and pushing onto mProcessedEntities. */
SJ_OPT_API int sj_sleep_unchanged_skip_decide(int num_clients, int prev_state,
                                              int final_state,
                                              int cur_is_sleeping)
{
  int want_sleep;
  if (num_clients != 1 || prev_state != 0)
    return 0;
  want_sleep = (final_state == 1 || final_state == 4) ? 1 : 0;
  return (want_sleep == (cur_is_sleeping ? 1 : 0)) ? 1 : 0;
}

static inline uint8_t sj_should_ent_sleep_inline(uint8_t *ent,
                                                 const float *ref_pos,
                                                 uint8_t was_sleeping,
                                                 float sq_sleep,
                                                 float sq_awake)
{
  uint8_t *root = ent;
  for (;;) {
    uint8_t *next = *(uint8_t **)(root + 0xa8);
    if (next) { root = next; continue; }
    next = *(uint8_t **)(root + 0x88);
    if (next) { root = next; continue; }
    break;
  }
  {
    float thresh = was_sleeping ? sq_sleep : sq_awake;
    float dx = *(const float *)(root + 0x1e8) - ref_pos[0];
    float dz = *(const float *)(root + 0x1f0) - ref_pos[2];
    return ((dx * dx + dz * dz) > thresh) ? 1u : 0u;
  }
}

static inline void sj_sleep_cb_push_processed(uint8_t *cb, void *ent)
{
  typedef void (*vec_push_slow_fn)(void *vec, void **pos, void **elem_ptr);
  void **end = *(void ***)(cb + 0x20);
  void **cap = *(void ***)(cb + 0x28);
  if (end != cap) {
    *end = ent;
    *(void ***)(cb + 0x20) = end + 1;
  } else {
    void *tmp = ent;
    ((vec_push_slow_fn)(g_opt_pie + DST_OFF_VEC_ENT_PUSH_SLOW))(cb + 0x18, end, &tmp);
  }
}

/* Fully inlined ServerSleepCallback (0x274ba0) with 1-client unchanged-state skip. */
static inline uint8_t sj_server_sleep_cb_inline(uint8_t *cb, uint8_t *ent)
{
  typedef void (*net_set_bit_fn)(void *net, uint8_t val, uint64_t mask);
  int st = *(int *)(ent + 0x1f8);
  uint8_t *net;
  uint8_t **all_cli_vec = *(uint8_t ***)(cb + 0x30);
  ptrdiff_t num_clients = 0;
  float sq_sleep, sq_awake;

  if (st > 2)
    return 1;

  if (all_cli_vec) {
    void **cbeg = *(void ***)(all_cli_vec + 0);
    void **cend = *(void ***)(all_cli_vec + 1);
    num_clients = cend - cbeg;
  }

  sq_sleep = *(const float *)(g_opt_pie + DST_OFF_SLEEP_DIST_SQ_SLEEPING);
  sq_awake = *(const float *)(g_opt_pie + DST_OFF_SLEEP_DIST_SQ_AWAKE);
  net = *(uint8_t **)(ent + 0x1b8);

  /* Fast 1-client path when entity not yet visited: compute final state directly
     and skip pushing to mProcessedEntities if sleep state is unchanged! */
  if (num_clients == 1 && st == 0) {
    int final_st;
    if (ent[0x1ae] == 0 || ent[0x1b1] == 0) {
      final_st = 3;
      if (net && *(const uint64_t *)(net + 0x1c0) != 0) {
        ((net_set_bit_fn)(g_opt_pie + DST_OFF_NETCOMP_SET_ALL_BITS))(
            net, 0, UINT64_MAX);
      }
    } else if (net) {
      uint8_t *cli = *(uint8_t **)(cb + 0x10);
      uint8_t *p_ent = *(uint8_t **)(*(uint8_t **)(cli + 0x1b8) + 0x18);
      uint64_t cmask = *(const uint64_t *)(cli + 0x1b0);
      uint8_t *anc = ent;
      int is_desc = 0;
      while (anc) {
        if (anc == p_ent) { is_desc = 1; break; }
        anc = *(uint8_t **)(anc + 0x88);
      }
      if (is_desc) {
        if ((*(const uint64_t *)(net + 0x1c0) & cmask) != 0) {
          ((net_set_bit_fn)(g_opt_pie + DST_OFF_NETCOMP_SET_CLIENT_BIT))(
              net, 0, cmask);
        }
        final_st = 2;
      } else {
        uint8_t was_slp = ((*(const uint64_t *)(net + 0x1c0) & cmask) != 0) ? 1u : 0u;
        uint8_t now_slp = sj_should_ent_sleep_inline(
            ent, (const float *)(p_ent + 0x1e8), was_slp, sq_sleep, sq_awake);
        if (now_slp != was_slp) {
          ((net_set_bit_fn)(g_opt_pie + DST_OFF_NETCOMP_SET_CLIENT_BIT))(
              net, now_slp, cmask);
        }
        if (now_slp) {
          final_st = (*(const uint64_t *)(net + 0x1c0) == UINT64_MAX) ? 1 : 2;
        } else {
          final_st = 2;
        }
      }
    } else {
      uint8_t *cli = **(uint8_t ***)(all_cli_vec + 0);
      uint8_t *p_ent = *(uint8_t **)(*(uint8_t **)(cli + 0x1b8) + 0x18);
      uint8_t now_slp = sj_should_ent_sleep_inline(
          ent, (const float *)(p_ent + 0x1e8), ent[0x1ac], sq_sleep, sq_awake);
      final_st = now_slp ? 4 : 3;
    }

    if (sj_sleep_unchanged_skip_decide(1, 0, final_st, ent[0x1ac]))
      return 1;

    *(int *)(ent + 0x1f8) = final_st;
    sj_sleep_cb_push_processed(cb, ent);
    return 1;
  }

  /* General multi-client (or already-visited) exact state machine (matches 0x274ba0). */
  if (st == 0) {
    *(int *)(ent + 0x1f8) = 1;
    sj_sleep_cb_push_processed(cb, ent);
  }

  if (ent[0x1ae] == 0 || ent[0x1b1] == 0) {
    *(int *)(ent + 0x1f8) = 3;
    if (net && *(const uint64_t *)(net + 0x1c0) != 0) {
      ((net_set_bit_fn)(g_opt_pie + DST_OFF_NETCOMP_SET_ALL_BITS))(
          net, 0, UINT64_MAX);
    }
    return 1;
  }

  if (net) {
    uint8_t *cli = *(uint8_t **)(cb + 0x10);
    uint8_t *p_ent = *(uint8_t **)(*(uint8_t **)(cli + 0x1b8) + 0x18);
    uint64_t cmask = *(const uint64_t *)(cli + 0x1b0);
    uint8_t *anc = ent;
    while (anc) {
      if (anc == p_ent) {
        if ((*(const uint64_t *)(net + 0x1c0) & cmask) != 0) {
          ((net_set_bit_fn)(g_opt_pie + DST_OFF_NETCOMP_SET_CLIENT_BIT))(
              net, 0, cmask);
        }
        *(int *)(ent + 0x1f8) = 2;
        return 1;
      }
      anc = *(uint8_t **)(anc + 0x88);
    }
    {
      uint8_t was_slp = ((*(const uint64_t *)(net + 0x1c0) & cmask) != 0) ? 1u : 0u;
      uint8_t now_slp = sj_should_ent_sleep_inline(
          ent, (const float *)(p_ent + 0x1e8), was_slp, sq_sleep, sq_awake);
      if (now_slp != was_slp) {
        ((net_set_bit_fn)(g_opt_pie + DST_OFF_NETCOMP_SET_CLIENT_BIT))(
            net, now_slp, cmask);
      }
      if (!now_slp || *(const uint64_t *)(net + 0x1c0) != UINT64_MAX)
        *(int *)(ent + 0x1f8) = 2;
    }
    return 1;
  }

  /* net == NULL: check all clients. */
  if (all_cli_vec) {
    uint8_t **it = *(uint8_t ***)(all_cli_vec + 0);
    uint8_t **end = *(uint8_t ***)(all_cli_vec + 1);
    for (; it < end; it++) {
      uint8_t *cli = *it;
      uint8_t *p_ent = *(uint8_t **)(*(uint8_t **)(cli + 0x1b8) + 0x18);
      if (!sj_should_ent_sleep_inline(ent, (const float *)(p_ent + 0x1e8),
                                      ent[0x1ac], sq_sleep, sq_awake)) {
        *(int *)(ent + 0x1f8) = 3;
        return 1;
      }
    }
  }
  *(int *)(ent + 0x1f8) = 4;
  return 1;
}

static uint8_t sj_server_sleep_cb_hook(void *cb, void *ent)
{
  return sj_server_sleep_cb_inline((uint8_t *)cb, (uint8_t *)ent);
}

/* Drop-in zero-copy replacement for SpatialHash::QueryTwoCircles (0x203a60).
   Uses column-wise lower_bound + linear walk over existing cells only, zero
   heap allocations, and inlined ServerSleepCallback. */
static void sj_spatial_query_two_circles_fast(void *sh_ptr,
                                              const float c1[2],
                                              const float c2[2],
                                              void *cb_ptr,
                                              float r1, float r2, float pad)
{
  const uint8_t *sh = (const uint8_t *)sh_ptr;
  uint8_t *cb = (uint8_t *)cb_ptr;
  const SjSpatialCell *cells_begin = *(const SjSpatialCell *const *)(sh + 0x00);
  const SjSpatialCell *cells_end   = *(const SjSpatialCell *const *)(sh + 0x08);
  float cs = *(const float *)(sh + 0x48);
  float inv_cs;
  float r1_out = r1 + pad;
  float r2_out = r2 + pad;
  int32_t x1_lo, x1_hi, z1_lo, z1_hi;
  int32_t x2_lo, x2_hi, z2_lo, z2_hi;
  int32_t min_x, max_x, min_z, max_z, cx;

  if (!cells_begin || cells_begin >= cells_end || cs <= 0.0f)
    return;

  inv_cs = 1.0f / cs;
  x1_lo = (int32_t)floorf((c1[0] - r1_out) * inv_cs);
  x1_hi = (int32_t)floorf((c1[0] + r1_out) * inv_cs);
  z1_lo = (int32_t)floorf((c1[1] - r1_out) * inv_cs);
  z1_hi = (int32_t)floorf((c1[1] + r1_out) * inv_cs);

  x2_lo = (int32_t)floorf((c2[0] - r2_out) * inv_cs);
  x2_hi = (int32_t)floorf((c2[0] + r2_out) * inv_cs);
  z2_lo = (int32_t)floorf((c2[1] - r2_out) * inv_cs);
  z2_hi = (int32_t)floorf((c2[1] + r2_out) * inv_cs);

  min_x = (x1_lo < x2_lo) ? x1_lo : x2_lo;
  max_x = (x1_hi > x2_hi) ? x1_hi : x2_hi;
  min_z = (z1_lo < z2_lo) ? z1_lo : z2_lo;
  max_z = (z1_hi > z2_hi) ? z1_hi : z2_hi;

  for (cx = min_x; cx <= max_x; cx++) {
    int in_x1 = (cx >= x1_lo && cx <= x1_hi);
    int in_x2 = (cx >= x2_lo && cx <= x2_hi);
    int32_t col_z_lo, col_z_hi;
    const SjSpatialCell *cell;

    if (!in_x1 && !in_x2)
      continue;
    if (in_x1 && in_x2) {
      col_z_lo = min_z;
      col_z_hi = max_z;
    } else if (in_x1) {
      col_z_lo = z1_lo;
      col_z_hi = z1_hi;
    } else {
      col_z_lo = z2_lo;
      col_z_hi = z2_hi;
    }

    cell = sj_spatial_lower_bound(cells_begin, cells_end, cx, col_z_lo);
    for (; cell < cells_end && cell->cx == cx && cell->cz <= col_z_hi; cell++) {
      void **it, **end;
      if (cell->begin >= cell->end)
        continue;
      if (!sj_spatial_cell_in_two_circles(cell->cx, cell->cz, cs,
                                          c1[0], c1[1], c2[0], c2[1],
                                          r1, r2, pad))
        continue;
      it = cell->begin;
      end = cell->end;
      for (; it < end; it++) {
        if (!sj_server_sleep_cb_inline(cb, (uint8_t *)(*it)))
          return;
      }
    }
  }
}

static int install_opt_checksleepers(void)
{
  static const uint8_t p_q2c[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x0f,0x28,0xe0,0x0f,0x28,0xe8,0x49,0x89,0xff,0x41
  };
  static const uint8_t p_scb[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x56,0x41,0x55,0x41,0x54,0x55,0x48,0x89,0xf5,0x53,0x48
  };
  static const uint8_t p_cs1_copy[16] = {
    0x49,0x8b,0x44,0x24,0x10,0x49,0x8b,0x74,0x24,0x08,0x48,0x89,0xc7,0x48,0x29,0xf7
  };
  /* 0x211923 inline zero-copy replacement (37 bytes; room is 122B to 0x21199d):
       mov rax, [r12+0x08]           ; cell->begin
       mov r12, [r12+0x10]           ; cell->end
       cmp rax, r12
       je  0x2118be                  ; empty cell -> next cell (rel32 = -0x78)
       mov [rsp+0x5c], ebx           ; save cz
       mov rbx, rax                  ; cur ptr
       mov qword ptr [rsp+0x28], 0   ; NULL -> skip operator delete on both exits
       jmp 0x2119bd                  ; enter stock callback loop (rel8 = +0x75) */
  static const uint8_t patch_cs1_copy[37] = {
    0x49,0x8b,0x44,0x24,0x08,
    0x4d,0x8b,0x64,0x24,0x10,
    0x4c,0x39,0xe0,
    0x0f,0x84,0x88,0xff,0xff,0xff,
    0x89,0x5c,0x24,0x5c,
    0x48,0x89,0xc3,
    0x48,0xc7,0x44,0x24,0x28,0x00,0x00,0x00,0x00,
    0xeb,0x75
  };
  static const uint8_t endbr64[4] = { 0xf3,0x0f,0x1e,0xfa };
  int ok = 0;

  if (!opt_verify_bytes(DST_OFF_NETCOMP_SET_CLIENT_BIT, endbr64, 4, "net_set_cbit") ||
      !opt_verify_bytes(DST_OFF_NETCOMP_SET_ALL_BITS, endbr64, 4, "net_set_abits") ||
      !opt_verify_bytes(DST_OFF_VEC_ENT_PUSH_SLOW, endbr64, 4, "vec_ent_push"))
    return 0;

  if (opt_install_dropin(DST_OFF_SH_QUERY_TWO_CIRCLES, p_q2c, sizeof(p_q2c),
                         (void *)sj_spatial_query_two_circles_fast,
                         "sh_query_two_circles"))
    ok = 1;

  if (opt_install_dropin(DST_OFF_SERVER_SLEEP_CB, p_scb, sizeof(p_scb),
                         (void *)sj_server_sleep_cb_hook,
                         "server_sleep_cb"))
    ok = 1;

  if (opt_verify_bytes(DST_OFF_CHECKSLEEPERS_COPY_SITE, p_cs1_copy,
                       sizeof(p_cs1_copy), "checksleepers_copy")) {
    long pagesz = sysconf(_SC_PAGESIZE);
    uint8_t *site = (uint8_t *)(g_opt_pie + DST_OFF_CHECKSLEEPERS_COPY_SITE);
    uintptr_t pstart = ((uintptr_t)site) & ~((uintptr_t)pagesz - 1);
    uintptr_t pend = (((uintptr_t)site + sizeof(patch_cs1_copy)) + (uintptr_t)pagesz - 1) & ~((uintptr_t)pagesz - 1);
    if (mprotect((void *)pstart, pend - pstart, PROT_READ | PROT_WRITE | PROT_EXEC) == 0) {
      memcpy(site, patch_cs1_copy, sizeof(patch_cs1_copy));
      __builtin___clear_cache((char *)site, (char *)(site + sizeof(patch_cs1_copy)));
      mprotect((void *)pstart, pend - pstart, PROT_READ | PROT_EXEC);
      ok = 1;
    }
  }

  return ok;
}

/* =========================================================================
** Opt 18: cPhysicsComponent Deferred Broadphase Registration & Coalesced
**         SetCollisionMask / SetMass / SetCollisionGroup Re-Insert
** ========================================================================= */

#ifndef STARVEJIT_OPT_UNIT_TEST
typedef struct SjPhysDeferSlot {
  void *ptr;
  uint32_t idx;
  uint32_t pad;
} SjPhysDeferSlot;

typedef struct SjPhysDeferQueue {
  void **items;
  uint32_t cnt;
  uint32_t cap;
  SjPhysDeferSlot *map;
  uint32_t map_cap;
  uint32_t map_mask;
} SjPhysDeferQueue;
#endif

typedef void (*phys_void_hook_fn)(void *comp);
typedef void (*phys_update_active_fn)(void *comp, uint8_t notify_lua);
typedef void (*phys_world_update_fn)(void *world, float dt);

static SjPhysDeferQueue      g_phys_defer = { NULL, 0, 0, NULL, 0, 0 };
static int                   g_phys_flushing = 0;
static phys_void_hook_fn     g_orig_phys_add_to_world = NULL;
static phys_void_hook_fn     g_orig_phys_rem_from_world = NULL;
static phys_update_active_fn g_orig_phys_update_active = NULL;
static phys_void_hook_fn     g_orig_phys_dtor = NULL;
static phys_void_hook_fn     g_orig_phys_del_dtor = NULL;
static phys_world_update_fn  g_orig_phys_world_update = NULL;

static inline uint32_t sj_phys_ptr_hash(const void *p)
{
  uint64_t x = (uint64_t)(uintptr_t)p;
  x >>= 4;
  x ^= x >> 33;
  x *= 0xff51afd7ed558ccdULL;
  x ^= x >> 33;
  x *= 0xc4ceb9fe1a85ec53ULL;
  x ^= x >> 33;
  return (uint32_t)x;
}

#ifdef STARVEJIT_OPT_UNIT_TEST
SJ_OPT_API void sj_phys_defer_init(SjPhysDeferQueue *q)
{
  memset(q, 0, sizeof(*q));
}

SJ_OPT_API void sj_phys_defer_free(SjPhysDeferQueue *q)
{
  free(q->items);
  free(q->map);
  memset(q, 0, sizeof(*q));
}
#endif

static int sj_phys_defer_grow_map(SjPhysDeferQueue *q, uint32_t min_cap)
{
  uint32_t new_cap = q->map_cap ? (q->map_cap * 2u) : 256u;
  uint32_t new_mask, i;
  SjPhysDeferSlot *new_map;

  while (new_cap < min_cap) {
    if (new_cap > 0x40000000u) return 0;
    new_cap *= 2u;
  }
  new_map = (SjPhysDeferSlot *)calloc(new_cap, sizeof(SjPhysDeferSlot));
  if (!new_map) return 0;
  new_mask = new_cap - 1u;
  if (q->map) {
    for (i = 0; i < q->map_cap; i++) {
      if (q->map[i].ptr != NULL) {
        uint32_t pos = sj_phys_ptr_hash(q->map[i].ptr) & new_mask;
        while (new_map[pos].ptr != NULL) pos = (pos + 1u) & new_mask;
        new_map[pos] = q->map[i];
      }
    }
    free(q->map);
  }
  q->map = new_map;
  q->map_cap = new_cap;
  q->map_mask = new_mask;
  return 1;
}

SJ_OPT_API int sj_phys_defer_contains(const SjPhysDeferQueue *q,
                                      const void *phys)
{
  uint32_t mask, pos;
  if (!phys || !q->map || q->cnt == 0) return 0;
  mask = q->map_mask;
  pos = sj_phys_ptr_hash(phys) & mask;
  while (q->map[pos].ptr != NULL) {
    if (q->map[pos].ptr == phys) return 1;
    pos = (pos + 1u) & mask;
  }
  return 0;
}

SJ_OPT_API int sj_phys_defer_add(SjPhysDeferQueue *q, void *phys)
{
  uint32_t mask, pos, idx;
  if (!phys) return 0;

  if (q->map && q->cnt > 0) {
    mask = q->map_mask;
    pos = sj_phys_ptr_hash(phys) & mask;
    while (q->map[pos].ptr != NULL) {
      if (q->map[pos].ptr == phys) return 1;
      pos = (pos + 1u) & mask;
    }
  }
  if (q->cnt >= q->cap) {
    uint32_t new_cap = q->cap ? (q->cap * 2u) : 128u;
    void **ni;
    if (new_cap < q->cap) return 0;
    ni = (void **)realloc(q->items, (size_t)new_cap * sizeof(void *));
    if (!ni) return 0;
    q->items = ni;
    q->cap = new_cap;
  }
  if (!q->map ||
      (uint64_t)(q->cnt + 1u) * 4ULL >= (uint64_t)q->map_cap * 3ULL) {
    if (!sj_phys_defer_grow_map(q, q->map_cap ? (q->map_cap * 2u) : 256u))
      return 0;
  }
  mask = q->map_mask;
  pos = sj_phys_ptr_hash(phys) & mask;
  while (q->map[pos].ptr != NULL) pos = (pos + 1u) & mask;
  idx = q->cnt++;
  q->items[idx] = phys;
  q->map[pos].ptr = phys;
  q->map[pos].idx = idx;
  return 1;
}

static void sj_phys_defer_erase_pos(SjPhysDeferQueue *q, uint32_t pos)
{
  uint32_t mask = q->map_mask;
  uint32_t hole = pos;
  uint32_t cur = (hole + 1u) & mask;
  while (q->map[cur].ptr != NULL) {
    uint32_t home = sj_phys_ptr_hash(q->map[cur].ptr) & mask;
    if (((cur - home) & mask) >= ((cur - hole) & mask)) {
      q->map[hole] = q->map[cur];
      hole = cur;
    }
    cur = (cur + 1u) & mask;
  }
  q->map[hole].ptr = NULL;
  q->map[hole].idx = 0;
}

SJ_OPT_API int sj_phys_defer_remove(SjPhysDeferQueue *q, const void *phys)
{
  uint32_t mask, pos, idx, last_idx;
  if (!phys || !q->map || q->cnt == 0) return 0;
  mask = q->map_mask;
  pos = sj_phys_ptr_hash(phys) & mask;
  while (q->map[pos].ptr != NULL) {
    if (q->map[pos].ptr == phys) {
      idx = q->map[pos].idx;
      last_idx = --q->cnt;
      sj_phys_defer_erase_pos(q, pos);
      if (idx != last_idx) {
        void *moved = q->items[last_idx];
        uint32_t mpos = sj_phys_ptr_hash(moved) & mask;
        q->items[idx] = moved;
        while (q->map[mpos].ptr != NULL) {
          if (q->map[mpos].ptr == moved) {
            q->map[mpos].idx = idx;
            break;
          }
          mpos = (mpos + 1u) & mask;
        }
      }
      return 1;
    }
    pos = (pos + 1u) & mask;
  }
  return 0;
}

SJ_OPT_API void *sj_phys_defer_pop(SjPhysDeferQueue *q)
{
  void *phys;
  uint32_t mask, pos;
  if (q->cnt == 0) return NULL;
  phys = q->items[--q->cnt];
  if (q->map) {
    mask = q->map_mask;
    pos = sj_phys_ptr_hash(phys) & mask;
    while (q->map[pos].ptr != NULL) {
      if (q->map[pos].ptr == phys) {
        sj_phys_defer_erase_pos(q, pos);
        break;
      }
      pos = (pos + 1u) & mask;
    }
  }
  return phys;
}

/* Exact Linux Build 765779 active-state check (0x1294f6..0x12952b). */
SJ_OPT_API int sj_phys_should_be_active(const uint8_t *phys)
{
  const uint8_t *ent;
  if (phys[0xa4] == 0)
    return 0;
  ent = *(const uint8_t *const *)(phys + 0x18);
  if (!ent)
    return 0;
  if (*(const uint16_t *)(phys + 0xa6) == 0 &&
      ent[0x1ac] != 0 &&
      phys[0xa5] == 0)
    return 0;
  if (*(void *const *)(ent + 0x88) != NULL)
    return 0;
  return 1;
}

SJ_OPT_API int sj_phys_should_be_in_world(const uint8_t *phys)
{
  const uint8_t *body = *(const uint8_t *const *)(phys + 0x78);
  if (!body)
    return 0;
  if (*(void *const *)(body + 0xc0) != NULL)
    return 0; /* already has m_broadphaseHandle */
  return sj_phys_should_be_active(phys);
}

static void sj_phys_add_to_world_hook(void *comp)
{
  const uint8_t *p = (const uint8_t *)comp;
  const uint8_t *body = *(const uint8_t *const *)(p + 0x78);
  if (!body || *(void *const *)(body + 0xc0) != NULL)
    return;
  if (g_phys_flushing) {
    g_orig_phys_add_to_world(comp);
    return;
  }
  if (!sj_phys_defer_add(&g_phys_defer, comp))
    g_orig_phys_add_to_world(comp);
}

static void sj_phys_rem_from_world_hook(void *comp)
{
  sj_phys_defer_remove(&g_phys_defer, comp);
  g_orig_phys_rem_from_world(comp);
}

static void sj_phys_update_active_hook(void *comp, uint8_t notify_lua)
{
  const uint8_t *p = (const uint8_t *)comp;
  const uint8_t *body = *(const uint8_t *const *)(p + 0x78);
  int in_bullet, in_defer, want;

  if (!body) return;
  in_bullet = (*(void *const *)(body + 0xc0) != NULL);
  in_defer  = sj_phys_defer_contains(&g_phys_defer, comp);
  want      = sj_phys_should_be_active(p);

  if (want) {
    if (in_bullet || in_defer)
      return; /* already active (in Bullet or queued) -> avoid duplicate OnPhysicsWake */
    g_orig_phys_update_active(comp, notify_lua);
  } else {
    if (in_bullet) {
      g_orig_phys_update_active(comp, notify_lua);
    } else if (in_defer) {
      sj_phys_defer_remove(&g_phys_defer, comp);
#ifndef STARVEJIT_OPT_UNIT_TEST
      if (notify_lua) {
        typedef void (*sim_call_lua_fn)(void *sim, int nargs, int nres);
        const uint8_t *ent = *(const uint8_t *const *)(p + 0x18);
        if (ent) {
          uint8_t *sim = *(uint8_t **)(ent + 0xc8);
          if (sim) {
            lua_State *L = *(lua_State **)(sim + 0xd8);
            if (L) {
              lua_getfield(L, LUA_GLOBALSINDEX, "OnPhysicsSleep");
              lua_pushnumber(L, (lua_Number)(*(const uint32_t *)(ent + 0x08)));
              ((sim_call_lua_fn)(g_opt_pie + DST_OFF_SIM_CALL_LUA))(sim, 1, 0);
            }
          }
        }
      }
#else
      (void)notify_lua;
#endif
    }
  }
}

static void sj_phys_dtor_hook(void *comp)
{
  sj_phys_defer_remove(&g_phys_defer, comp);
  g_orig_phys_dtor(comp);
}

static void sj_phys_del_dtor_hook(void *comp)
{
  sj_phys_defer_remove(&g_phys_defer, comp);
  g_orig_phys_del_dtor(comp);
}

static int g_opt_bt_iters = 0;
static int g_opt_bt_max_substeps = 0;
static int g_phys_world_upd_hooked = 0;

SJ_OPT_API void sj_bt_compute_substep_params(float dt, int is_30hz,
                                             int cap_substeps,
                                             float dt_30hz, float dt_60hz,
                                             int *out_max_substeps,
                                             float *out_fixed_dt)
{
  int stock_max = is_30hz ? 2 : 4;
  float fixed_dt = is_30hz ? dt_30hz : dt_60hz;
  int max_sub = stock_max;

  if (cap_substeps > 0) {
    int eff_cap = cap_substeps;
    /* In 60 Hz physics mode (1/60 s) driven by a 30 Hz server tick (1/30 s),
       normal ticking needs 2 substeps; never cap below 2 so physics speed is
       never halved, while still eliminating 3-4x catch-up spikes! */
    if (!is_30hz && dt > dt_60hz * 1.5f && eff_cap < 2)
      eff_cap = 2;
    if (eff_cap < max_sub)
      max_sub = eff_cap;
  }
  if (out_max_substeps) *out_max_substeps = max_sub;
  if (out_fixed_dt) *out_fixed_dt = fixed_dt;
}

static void sj_phys_world_update_hook(void *world, float dt)
{
  typedef int (*step_sim_vfn)(void *dw, float timeStep, int maxSubSteps,
                              float fixedTimeStep);
  uint64_t phys_t0 = 0;

  if (__builtin_expect(g_opt_profile_cpp, 0)) {
    memset(&g_prof_phys, 0, sizeof(g_prof_phys));
    g_prof_phys.active = 1;
    phys_t0 = sj_prof_now_ns();
  }

  if (g_opt_bt_iters > 0 && world != NULL) {
    uint8_t *dw = *(uint8_t **)((uint8_t *)world + 0x30);
    if (dw != NULL && *(int32_t *)(dw + 0xa4) != g_opt_bt_iters)
      *(int32_t *)(dw + 0xa4) = g_opt_bt_iters;
  }
  if (g_phys_defer.cnt > 0) {
    void *comp;
    uint64_t dt0 = __builtin_expect(phys_t0 != 0, 0) ? sj_prof_now_ns() : 0;
    uint32_t dcnt = g_phys_defer.cnt;
    uint32_t dadd = 0;
    g_phys_flushing = 1;
    while ((comp = sj_phys_defer_pop(&g_phys_defer)) != NULL) {
      const uint8_t *p = (const uint8_t *)comp;
      if (sj_phys_should_be_in_world(p)) {
        g_orig_phys_add_to_world(comp);
        dadd++;
      }
    }
    g_phys_flushing = 0;
    if (__builtin_expect(dt0 != 0, 0)) {
      g_prof_phys.defer_cnt = dcnt;
      g_prof_phys.defer_added = dadd;
      g_prof_phys.ns_defer = sj_prof_now_ns() - dt0;
    }
  }

  /* Opt 48B: Cap Bullet catch-up substeps in cPhysicsWorld::Update (0x1bfa00). */
  {
    uint64_t st0 = __builtin_expect(phys_t0 != 0, 0) ? sj_prof_now_ns() : 0;
    int did_step = 0;
    if (g_opt_bt_max_substeps > 0 && world != NULL) {
      float zero_f = *(const float *)(g_opt_pie + DST_OFF_FLOAT_ZERO);
      uint8_t *sim, *sim_state, *dw;
      if (!(dt > zero_f)) {
        g_prof_phys.active = 0;
        return;
      }
      sim = *(uint8_t **)((uint8_t *)world + 0x68);
      sim_state = sim ? *(uint8_t **)(sim + 0xe0) : NULL;
      dw = *(uint8_t **)((uint8_t *)world + 0x30);
      if (sim_state && dw) {
        int is_30hz = (sim_state[0x1cc] != 0) ? 1 : 0;
        float dt_30hz = *(const float *)(g_opt_pie + DST_OFF_FLOAT_DT_30HZ);
        float dt_60hz = *(const float *)(g_opt_pie + DST_OFF_FLOAT_DT_60HZ);
        int max_sub = 2;
        float fixed_dt = dt_30hz;
        void *const *dw_vtbl = *(void *const *const *)dw;
        sj_bt_compute_substep_params(dt, is_30hz, g_opt_bt_max_substeps,
                                     dt_30hz, dt_60hz, &max_sub, &fixed_dt);
        ((step_sim_vfn)dw_vtbl[0x68 / sizeof(void *)])(dw, dt, max_sub, fixed_dt);
        did_step = 1;
      }
    }
    if (!did_step)
      g_orig_phys_world_update(world, dt);
    if (__builtin_expect(phys_t0 != 0, 0)) {
      uint64_t end = sj_prof_now_ns();
      uint64_t tot = end - phys_t0;
      g_prof_phys.ns_step = end - st0;
      g_prof_phys.active = 0;
      if (tot >= 400000ULL) {
        uint64_t bp_clean = (g_prof_phys.ns_bp_calc > g_prof_phys.ns_bp_collide)
            ? (g_prof_phys.ns_bp_calc - g_prof_phys.ns_bp_collide) : 0;
        uint64_t accounted = g_prof_phys.ns_aabb + g_prof_phys.ns_bp_calc +
                             g_prof_phys.ns_disp_total + g_prof_phys.ns_bpi_total +
                             g_prof_phys.ns_pred_c + g_prof_phys.ns_calc_isl +
                             g_prof_phys.ns_integ + g_prof_phys.ns_sync_m;
        uint64_t unacc = (g_prof_phys.ns_step > accounted) ? (g_prof_phys.ns_step - accounted) : 0;
        fprintf(stderr,
                "[SJ_PROF_PHYS] tot=%luus defer=%luus(%u/%u) step=%luus | "
                "aabb=%luus(c=%u act=%u esc=%u[n=%u s2=%u dg=%u ob=%u] mt=%u) | "
                "bp=%luus(col=%luus clean=%luus mt=%u wk=%u new=%u) | "
                "disp=%luus(p1=%lu p2=%lu p3=%lu tot=%u par=%u ser=%u[cf=%u nsh=%u av=%u(%lx) cc=%u cmp=%u s=%u/%u] nullP=%u nullStg=%u bvhP=%u) | "
                "bpi=%luus(bld=%lu srt=%lu isl=%u maxM=%u totM=%u giant=%u fb=%u nc=%u "
                "gSet=%lu gCol=%lu gIt=%lu gFin=%lu smMT=%u sm=%lu kin=%u/%lu) | "
                "sub(pred=%lu calcI=%lu integ=%lu syncM=%lu(%u/%u) oth=%luus)\n",
                (unsigned long)(tot / 1000ULL),
                (unsigned long)(g_prof_phys.ns_defer / 1000ULL),
                g_prof_phys.defer_added, g_prof_phys.defer_cnt,
                (unsigned long)(g_prof_phys.ns_step / 1000ULL),
                (unsigned long)(g_prof_phys.ns_aabb / 1000ULL),
                g_prof_phys.aabb_calls, g_prof_phys.aabb_active,
                g_prof_phys.aabb_escaped, g_prof_phys.aabb_esc_null,
                g_prof_phys.aabb_esc_st2, g_prof_phys.aabb_esc_diag,
                g_prof_phys.aabb_esc_oob, g_prof_phys.aabb_mt_fired,
                (unsigned long)(g_prof_phys.ns_bp_calc / 1000ULL),
                (unsigned long)(g_prof_phys.ns_bp_collide / 1000ULL),
                (unsigned long)(bp_clean / 1000ULL),
                g_prof_phys.bp_mt_fired, g_prof_phys.bp_work, g_prof_phys.bp_new_pairs,
                (unsigned long)(g_prof_phys.ns_disp_total / 1000ULL),
                (unsigned long)(g_prof_phys.ns_disp_p1 / 1000ULL),
                (unsigned long)(g_prof_phys.ns_disp_p2 / 1000ULL),
                (unsigned long)(g_prof_phys.ns_disp_p3 / 1000ULL),
                g_prof_phys.disp_total, g_prof_phys.disp_par, g_prof_phys.disp_ser,
                g_prof_phys.disp_ser_cf, g_prof_phys.disp_ser_nsh,
                g_prof_phys.disp_ser_av, (unsigned long)g_prof_phys.disp_ser_vt,
                g_prof_phys.disp_ser_cc, g_prof_phys.disp_ser_cmp,
                g_prof_phys.disp_ser_s0t, g_prof_phys.disp_ser_s1t,
                g_prof_phys.disp_null_par, g_prof_phys.disp_null_staged,
                g_prof_phys.disp_bvh_par,
                (unsigned long)(g_prof_phys.ns_bpi_total / 1000ULL),
                (unsigned long)(g_prof_phys.ns_bpi_build / 1000ULL),
                (unsigned long)(g_prof_phys.ns_bpi_sort / 1000ULL),
                g_prof_phys.bpi_n_isl, g_prof_phys.bpi_max_mans, g_prof_phys.bpi_total_mans,
                g_prof_phys.bpi_giant_fired, g_prof_phys.bpi_giant_fallback, g_prof_phys.bpi_giant_nc,
                (unsigned long)(g_prof_phys.ns_giant_setup / 1000ULL),
                (unsigned long)(g_prof_phys.ns_giant_color / 1000ULL),
                (unsigned long)(g_prof_phys.ns_giant_iters / 1000ULL),
                (unsigned long)(g_prof_phys.ns_giant_finish / 1000ULL),
                g_prof_phys.bpi_small_mt,
                (unsigned long)(g_prof_phys.ns_small_isl / 1000ULL),
                g_prof_phys.bpi_kin_isl,
                (unsigned long)(g_prof_phys.ns_kin_isl / 1000ULL),
                (unsigned long)(g_prof_phys.ns_pred_c / 1000ULL),
                (unsigned long)(g_prof_phys.ns_calc_isl / 1000ULL),
                (unsigned long)(g_prof_phys.ns_integ / 1000ULL),
                (unsigned long)(g_prof_phys.ns_sync_m / 1000ULL),
                g_prof_phys.sync_skipped, g_prof_phys.sync_total,
                (unsigned long)(unacc / 1000ULL));
      }
    }
  }
}

static int ensure_phys_world_update_hooked(void)
{
  static const uint8_t p_wupd[16] = {
    0xf3,0x0f,0x1e,0xfa,0x53,0x48,0x83,0xec,0x10,0x0f,0x2f,0x05,0x44,0x26,0x28,0x00
  };
  void *o_wupd = NULL;
  if (g_phys_world_upd_hooked)
    return 1;
  if (!opt_verify_bytes(DST_OFF_PHYS_WORLD_UPDATE, p_wupd, sizeof(p_wupd), "phys_world_upd"))
    return 0;
  if (!opt_install_callorig(DST_OFF_PHYS_WORLD_UPDATE, p_wupd, 5,
                            (void *)sj_phys_world_update_hook, &o_wupd,
                            "phys_world_upd"))
    return 0;
  g_orig_phys_world_update = (phys_world_update_fn)o_wupd;
  g_phys_world_upd_hooked = 1;
  return 1;
}

static int install_opt_phys_defer(void)
{
  static const uint8_t p_add[16] = {
    0xf3,0x0f,0x1e,0xfa,0x48,0x8b,0x77,0x78,0x48,0x85,0xf6,0x74,0x0a,0x48,0x83,0xbe
  };
  static const uint8_t p_rem[16] = {
    0xf3,0x0f,0x1e,0xfa,0x48,0x8b,0x77,0x78,0x48,0x85,0xf6,0x74,0x4b,0x48,0x83,0xbe
  };
  static const uint8_t p_upd[16] = {
    0xf3,0x0f,0x1e,0xfa,0x55,0x53,0x48,0x89,0xfb,0x48,0x83,0xec,0x08,0x48,0x8b,0x7f
  };
  void *o_add = NULL, *o_rem = NULL, *o_upd = NULL;
  void *o_d0 = NULL, *o_d1 = NULL;

  if (!opt_verify_bytes(DST_OFF_PHYS_ADD_TO_WORLD, p_add, sizeof(p_add), "phys_add_world") ||
      !opt_verify_bytes(DST_OFF_PHYS_REM_FROM_WORLD, p_rem, sizeof(p_rem), "phys_rem_world") ||
      !opt_verify_bytes(DST_OFF_PHYS_UPDATE_ACTIVE, p_upd, sizeof(p_upd), "phys_upd_active") ||
      !opt_verify_vtable_slot(DST_OFF_PHYS_VTBL + 0x00, DST_OFF_PHYS_DTOR, "phys_dtor") ||
      !opt_verify_vtable_slot(DST_OFF_PHYS_VTBL + 0x08, DST_OFF_PHYS_DEL_DTOR, "phys_del_dtor"))
    return 0;

  if (!ensure_phys_world_update_hooked())
    return 0;

  if (!opt_install_callorig(DST_OFF_PHYS_ADD_TO_WORLD, p_add, 7, (void *)sj_phys_add_to_world_hook, &o_add, "phys_add_world") ||
      !opt_install_callorig(DST_OFF_PHYS_REM_FROM_WORLD, p_rem, 7, (void *)sj_phys_rem_from_world_hook, &o_rem, "phys_rem_world") ||
      !opt_install_callorig(DST_OFF_PHYS_UPDATE_ACTIVE, p_upd, 5, (void *)sj_phys_update_active_hook, &o_upd, "phys_upd_active") ||
      !opt_patch_vtable_slot(DST_OFF_PHYS_VTBL + 0x00, DST_OFF_PHYS_DTOR, (void *)sj_phys_dtor_hook, &o_d0, "phys_dtor") ||
      !opt_patch_vtable_slot(DST_OFF_PHYS_VTBL + 0x08, DST_OFF_PHYS_DEL_DTOR, (void *)sj_phys_del_dtor_hook, &o_d1, "phys_del_dtor"))
    return 0;

  g_orig_phys_add_to_world   = (phys_void_hook_fn)o_add;
  g_orig_phys_rem_from_world = (phys_void_hook_fn)o_rem;
  g_orig_phys_update_active  = (phys_update_active_fn)o_upd;
  g_orig_phys_dtor           = (phys_void_hook_fn)o_d0;
  g_orig_phys_del_dtor       = (phys_void_hook_fn)o_d1;
  return 1;
}

/* =========================================================================
** Opt 23 (Core Helpers Declared Early for Opt 20C & Opt 23)
** SSE2 cTagSet::HasTag + 64-bit RakNet::BitStream::WriteBits
** ========================================================================= */

SJ_OPT_API uint8_t sj_tagset_has_tag_u32(const uint32_t *arr, uint32_t n,
                                         uint32_t target)
{
  if (n == 0 || !arr) return 0;

  if (n <= 24u) {
    __m128i vkey = _mm_set1_epi32((int)target);
    uint32_t i = 0;
    for (; i + 4u <= n; i += 4u) {
      __m128i v = _mm_loadu_si128((const __m128i *)(arr + i));
      if (_mm_movemask_epi8(_mm_cmpeq_epi32(v, vkey)) != 0)
        return 1;
    }
    for (; i < n; i++) {
      if (arr[i] == target) return 1;
    }
    return 0;
  }

  /* Branchless CMOV binary search over sorted ascending uint32_t array. */
  const uint32_t *base = arr;
  uint32_t len = n;
  while (len > 1u) {
    uint32_t half = len >> 1;
    const uint32_t *mid = base + half;
    base = (*mid <= target) ? mid : base;
    len -= half;
  }
  return (*base == target) ? 1u : 0u;
}

static uint8_t sj_tagset_has_tag_hook(const void *tagset,
                                      const uint32_t *hash_ptr)
{
  const uint8_t *ts = (const uint8_t *)tagset;
  uint32_t n = *(const uint32_t *)(ts + 0x40);
  const uint32_t *arr;
  if (n == 0) return 0;
  arr = *(const uint32_t *const *)(ts + 0x30);
  return sj_tagset_has_tag_u32(arr, n, *hash_ptr);
}

SJ_OPT_API void sj_bs_write_bits_raw(uint32_t *bits_used, uint8_t *data,
                                     const uint8_t *in, uint32_t num_bits,
                                     uint8_t right_aligned)
{
  uint32_t used = *bits_used;
  uint32_t bit_off = used & 7u;
  uint32_t byte_idx = used >> 3;
  uint32_t full_bytes = num_bits >> 3;
  uint32_t rem_bits = num_bits & 7u;
  uint32_t i = 0;

  if (num_bits == 0) return;

  if (bit_off == 0u) {
    if (full_bytes > 0u) {
      memcpy(data + byte_idx, in, full_bytes);
      byte_idx += full_bytes;
    }
    if (rem_bits > 0u) {
      uint8_t b = in[full_bytes];
      if (right_aligned)
        b = (uint8_t)(b << (8u - rem_bits));
      data[byte_idx] = b;
    }
    *bits_used = used + num_bits;
    return;
  }

  /* Unaligned (bit_off in 1..7): 64-bit bulk shifted writes for >= 8 full bytes. */
  {
    uint32_t inv_off = 8u - bit_off;
    while (i + 8u <= full_bytes) {
      uint64_t raw;
      uint64_t w, out64, out_le;
      memcpy(&raw, in + i, sizeof(raw));
      w = __builtin_bswap64(raw);
      out64 = ((uint64_t)data[byte_idx] << 56) | (w >> bit_off);
      out_le = __builtin_bswap64(out64);
      memcpy(data + byte_idx, &out_le, sizeof(out_le));
      data[byte_idx + 8u] = (uint8_t)(w << inv_off);
      byte_idx += 8u;
      i += 8u;
    }
    for (; i < full_bytes; i++) {
      uint8_t b = in[i];
      data[byte_idx] |= (uint8_t)(b >> bit_off);
      data[byte_idx + 1u] = (uint8_t)(b << inv_off);
      byte_idx++;
    }
    if (rem_bits > 0u) {
      uint8_t b = in[full_bytes];
      if (right_aligned)
        b = (uint8_t)(b << (8u - rem_bits));
      data[byte_idx] |= (uint8_t)(b >> bit_off);
      if (inv_off < rem_bits)
        data[byte_idx + 1u] = (uint8_t)(b << inv_off);
    }
  }
  *bits_used = used + num_bits;
}

static void sj_bs_write_bits_hook(void *bs, const uint8_t *in,
                                  uint32_t num_bits, uint8_t right_aligned)
{
  typedef void (*bs_realloc_fn)(void *bs, uint32_t add_bits);
  uint8_t *b = (uint8_t *)bs;
  uint32_t used = *(uint32_t *)(b + 0x00);
  uint32_t alloc = *(uint32_t *)(b + 0x04);
  uint8_t *data;

  if (num_bits == 0u) return;
  if ((uint64_t)used + (uint64_t)num_bits > (uint64_t)alloc) {
    ((bs_realloc_fn)(g_opt_pie + DST_OFF_BS_ADD_BITS_REALLOC))(bs, num_bits);
    used = *(uint32_t *)(b + 0x00);
    alloc = *(uint32_t *)(b + 0x04);
    if ((uint64_t)used + (uint64_t)num_bits > (uint64_t)alloc)
      return;
  }
  data = *(uint8_t **)(b + 0x10);
  sj_bs_write_bits_raw((uint32_t *)(b + 0x00), data, in, num_bits, right_aligned);
}

static int install_opt_tag_bitstream(void)
{
  /* 0x345fb0: endbr64; mov eax, [rdi+0x40]; xor r8d, r8d; test eax, eax; jne */
  static const uint8_t p_hastag[14] = {
    0xf3,0x0f,0x1e,0xfa, 0x8b,0x47,0x40, 0x45,0x31,0xc0, 0x85,0xc0, 0x75,0x0a
  };
  /* 0x2ed420: endbr64; push r13; mov r13d, ecx; push r12; mov r12, rsi */
  static const uint8_t p_wbits[14] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x55, 0x41,0x89,0xcd, 0x41,0x54, 0x49,0x89,0xf4
  };
  int ok = 0;

  if (opt_install_dropin(DST_OFF_TAGSET_HAS_TAG, p_hastag, sizeof(p_hastag),
                         (void *)sj_tagset_has_tag_hook, "tagset_has_tag"))
    ok = 1;
  if (opt_install_dropin(DST_OFF_BS_WRITE_BITS, p_wbits, sizeof(p_wbits),
                         (void *)sj_bs_write_bits_hook, "bs_write_bits"))
    ok = 1;
  return ok;
}

/* =========================================================================
** Opt 20A + Opt 46A: C-Level OnPhysicsWake Fast-Skip (0x1295c8) &
**                    Per-Flush Batch Cache + Component-MT Cache
** ========================================================================= */

#ifndef STARVEJIT_OPT_UNIT_TEST
#define SJ_PW_MT_CACHE_SIZE 256u

typedef struct SjPwMtSlot {
  const void *mt;
  uint32_t epoch;
  uint8_t status; /* 0 = empty, 1 = safe no-prop, 2 = safe class_idx, 3 = has wake/unknown */
  uint8_t pad[3];
} SjPwMtSlot;

typedef struct SjPwMtCache {
  uint32_t epoch;
  SjPwMtSlot slots[SJ_PW_MT_CACHE_SIZE];
} SjPwMtCache;
#endif

static SjPwMtCache g_pw_mt_cache = { 1u, { { NULL, 0u, 0u, { 0, 0, 0 } } } };

SJ_OPT_API void sj_pw_mt_cache_invalidate(SjPwMtCache *c)
{
  if (!c) return;
  c->epoch++;
  if (c->epoch == 0u) {
    memset(c->slots, 0, sizeof(c->slots));
    c->epoch = 1u;
  }
}

SJ_OPT_API uint8_t sj_pw_mt_cache_lookup(const SjPwMtCache *c, const void *mt)
{
  uintptr_t h;
  const SjPwMtSlot *sl;
  if (!c || !mt) return 0u;
  h = (uintptr_t)mt;
  h = (h >> 4) ^ (h >> 12);
  sl = &c->slots[h & (SJ_PW_MT_CACHE_SIZE - 1u)];
  if (sl->epoch == c->epoch && sl->mt == mt)
    return sl->status;
  return 0u;
}

SJ_OPT_API void sj_pw_mt_cache_store(SjPwMtCache *c, const void *mt, uint8_t status)
{
  uintptr_t h;
  SjPwMtSlot *sl;
  if (!c || !mt) return;
  if (c->epoch == 0u) c->epoch = 1u;
  h = (uintptr_t)mt;
  h = (h >> 4) ^ (h >> 12);
  sl = &c->slots[h & (SJ_PW_MT_CACHE_SIZE - 1u)];
  sl->mt = mt;
  sl->epoch = c->epoch;
  sl->status = status;
}

#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_R12_TABLE_HELPERS)
/* Opt 51A + Opt 54A: 256-slot direct-mapped MT caches for zero-stack GCtab*
   component checks (cleared once per FlushPendingEntities, NOT on exempt wakes). */
static const void *g_pw_r12_mt_ptrs[SJ_PW_MT_CACHE_SIZE];
static uint8_t     g_pw_r12_mt_states[SJ_PW_MT_CACHE_SIZE];
static const void *g_ew_r12_mt_ptrs[SJ_PW_MT_CACHE_SIZE];
static uint8_t     g_ew_r12_mt_states[SJ_PW_MT_CACHE_SIZE];
static const void *g_es_r12_mt_ptrs[SJ_PW_MT_CACHE_SIZE];
static uint8_t     g_es_r12_mt_states[SJ_PW_MT_CACHE_SIZE];
#endif

static void sj_pw_mt_cache_invalidate_global(void)
{
  sj_pw_mt_cache_invalidate(&g_pw_mt_cache);
#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_R12_TABLE_HELPERS)
  memset(g_pw_r12_mt_states, 0, sizeof(g_pw_r12_mt_states));
  memset(g_ew_r12_mt_states, 0, sizeof(g_ew_r12_mt_states));
  memset(g_es_r12_mt_states, 0, sizeof(g_es_r12_mt_states));
#endif
}

SJ_OPT_API int sj_wake_should_predefer_heavy(int fifo_active, int sim_playing,
                                             int is_exempt,
                                             uint64_t frame_elapsed_ns,
                                             uint64_t heavy_defer_ns)
{
  if (!fifo_active || !sim_playing || is_exempt)
    return 0;
  if (heavy_defer_ns == 0 || frame_elapsed_ns < heavy_defer_ns)
    return 0;
  return 1;
}

#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_TABLE_HELPERS)

static lua_State  *g_pw_L = NULL;
static const void *g_pw_stock_fn_ptr = NULL;
static int         g_pw_class_idx_found = 0;
static int         g_pw_class_idx_ref = LUA_NOREF;
static const void *g_pw_class_idx_ptr = NULL;
static int         g_pw_str_onpw_ref = LUA_NOREF;
static int         g_pw_str_comps_ref = LUA_NOREF;
static int         g_pw_str_index_ref = LUA_NOREF;
static int         g_pw_str_under_ref = LUA_NOREF;
static lua_State  *g_flush_ents_L = NULL;
static const void *g_flush_ents_ptr = NULL;
static int         g_flush_ents_ref = LUA_NOREF;

static void sj_pw_ensure_str_refs(lua_State *L)
{
  if (g_pw_str_onpw_ref == LUA_NOREF) {
    lua_pushliteral(L, "OnPhysicsWake");
    g_pw_str_onpw_ref = luaL_ref(L, LUA_REGISTRYINDEX);
  }
  if (g_pw_str_comps_ref == LUA_NOREF) {
    lua_pushliteral(L, "components");
    g_pw_str_comps_ref = luaL_ref(L, LUA_REGISTRYINDEX);
  }
  if (g_pw_str_index_ref == LUA_NOREF) {
    lua_pushliteral(L, "__index");
    g_pw_str_index_ref = luaL_ref(L, LUA_REGISTRYINDEX);
  }
  if (g_pw_str_under_ref == LUA_NOREF) {
    lua_pushliteral(L, "_");
    g_pw_str_under_ref = luaL_ref(L, LUA_REGISTRYINDEX);
  }
}

/* Opt 46A: Verify inst.components has no OnPhysicsWake using the per-component
   metatable cache (g_pw_mt_cache) so each component class metatable is checked
   ONCE per flush batch instead of 20,000+ times.
   Returns: 1 = proven absent (safe to skip), 0 = present/indeterminate (run Lua),
           -1 = fallback to starvejit_has_child_field_ex. */
static int sj_pw_check_components_cached(lua_State *L, int ents_idx,
                                         uint32_t guid, int class_idx)
{
  int top, comps_idx;

#ifdef STARVEJIT_HAS_R12_TABLE_HELPERS
  if (g_opt_empu_v2) {
    return starvejit_check_components_no_field(
        L, ents_idx, guid, "OnPhysicsWake", 13u,
        g_pw_class_idx_ptr,
        g_pw_r12_mt_ptrs, g_pw_r12_mt_states, SJ_PW_MT_CACHE_SIZE - 1u);
  }
#endif

  top = lua_gettop(L);

  sj_pw_ensure_str_refs(L);

  if (guid <= (uint32_t)INT32_MAX) {
    lua_rawgeti(L, ents_idx, (int)guid);
  } else {
    lua_pushnumber(L, (lua_Number)guid);
    lua_rawget(L, ents_idx);
  }
  if (!lua_istable(L, -1)) {
    lua_settop(L, top);
    return -1;
  }

  lua_rawgeti(L, LUA_REGISTRYINDEX, g_pw_str_comps_ref);
  lua_rawget(L, -2);
  if (lua_isnil(L, -1)) {
    lua_settop(L, top);
    return 1;
  }
  if (!lua_istable(L, -1) || lua_getmetatable(L, -1)) {
    lua_settop(L, top);
    return -1;
  }
  comps_idx = lua_gettop(L);

  lua_pushnil(L);
  while (lua_next(L, comps_idx) != 0) {
    int comp_idx = lua_gettop(L);
    if (!lua_istable(L, comp_idx)) {
      lua_settop(L, top);
      return 0;
    }
    /* Check per-instance comp.OnPhysicsWake directly. */
    lua_rawgeti(L, LUA_REGISTRYINDEX, g_pw_str_onpw_ref);
    lua_rawget(L, comp_idx);
    if (!lua_isnil(L, -1)) {
      lua_settop(L, top);
      return 0;
    }
    lua_pop(L, 1);

    if (lua_getmetatable(L, comp_idx)) {
      int mt_idx = lua_gettop(L);
      const void *mt_ptr = lua_topointer(L, mt_idx);
      uint8_t st = sj_pw_mt_cache_lookup(&g_pw_mt_cache, mt_ptr);
      if (st == 0u) {
        /* Classify component metatable ONCE per flush epoch. */
        st = 3u;
        if (lua_istable(L, mt_idx)) {
          lua_rawgeti(L, LUA_REGISTRYINDEX, g_pw_str_index_ref);
          lua_rawget(L, mt_idx);
          if (lua_rawequal(L, -1, mt_idx)) {
            lua_pop(L, 1);
            lua_rawgeti(L, LUA_REGISTRYINDEX, g_pw_str_onpw_ref);
            lua_rawget(L, mt_idx);
            st = lua_isnil(L, -1) ? 1u : 3u;
            lua_pop(L, 1);
          } else if (class_idx != 0 && lua_rawequal(L, -1, class_idx)) {
            lua_pop(L, 1);
            lua_rawgeti(L, LUA_REGISTRYINDEX, g_pw_str_onpw_ref);
            lua_rawget(L, mt_idx);
            st = lua_isnil(L, -1) ? 2u : 3u;
            lua_pop(L, 1);
          } else if (lua_isnil(L, -1)) {
            lua_pop(L, 1);
            st = 1u;
          } else {
            lua_pop(L, 1);
          }
        }
        sj_pw_mt_cache_store(&g_pw_mt_cache, mt_ptr, st);
      }
      lua_pop(L, 1); /* pop mt */

      if (st == 3u) {
        lua_settop(L, top);
        return 0;
      }
      if (st == 2u) {
        /* class.lua property store: verify comp._ has no OnPhysicsWake. */
        lua_rawgeti(L, LUA_REGISTRYINDEX, g_pw_str_under_ref);
        lua_rawget(L, comp_idx);
        if (lua_istable(L, -1)) {
          if (lua_getmetatable(L, -1)) {
            lua_settop(L, top);
            return 0;
          }
          lua_rawgeti(L, LUA_REGISTRYINDEX, g_pw_str_onpw_ref);
          lua_rawget(L, -2);
          if (!lua_isnil(L, -1)) {
            lua_settop(L, top);
            return 0;
          }
          lua_pop(L, 1);
        } else if (!lua_isnil(L, -1)) {
          lua_settop(L, top);
          return 0;
        }
        lua_pop(L, 1); /* pop comp._ */
      }
    }
    lua_pop(L, 1); /* pop value; keep key for lua_next */
  }

  lua_settop(L, top);
  return 1;
}

static void sj_flush_batch_invalidate_lua(void)
{
  if (g_opt_empu_v2) {
    /* Opt 51A: Do NOT blindly wipe component MT caches or Ents ref on every
       exempt entity wake (e.g. firefx). Mark cheap pointer re-verify instead! */
    if (g_flush_wake_batch) {
      g_flush_wake_batch->ew_recheck = 1;
      g_flush_wake_batch->pw_recheck = 1;
      g_flush_wake_batch->es_recheck = 1;
    }
    return;
  }
  if (g_flush_wake_batch) {
    g_flush_wake_batch->ew_verified = 0;
    g_flush_wake_batch->pw_verified = 0;
    g_flush_wake_batch->es_verified = 0;
    g_flush_wake_batch->ents_verified = 0;
  }
  sj_pw_mt_cache_invalidate_global();
}

/* Push _G.Ents onto L's stack (using per-FlushPendingEntities cached ref when
   active, eliminating thousands of lua_getfield(G, "Ents") calls). Returns 1
   with Ents on top of stack, or 0 (stack unchanged) if Ents is not a table. */
static int sj_flush_push_ents(lua_State *L)
{
  SjFlushWakeBatch *b = g_flush_wake_batch;
  if (L != g_flush_ents_L) {
    g_flush_ents_L = L;
    g_flush_ents_ptr = NULL;
    g_flush_ents_ref = LUA_NOREF;
  }
  if (b && b->L == (void *)L && b->ents_verified == 1 &&
      g_flush_ents_ref != LUA_NOREF) {
    lua_rawgeti(L, LUA_REGISTRYINDEX, g_flush_ents_ref);
    if (lua_istable(L, -1))
      return 1;
    lua_pop(L, 1);
    b->ents_verified = 0;
  }
  lua_getfield(L, LUA_GLOBALSINDEX, "Ents");
  if (!lua_istable(L, -1)) {
    lua_pop(L, 1);
    if (b && b->L == (void *)L) b->ents_verified = -1;
    return 0;
  }
  if (b) {
    const void *p = lua_topointer(L, -1);
    if (p != g_flush_ents_ptr || g_flush_ents_ref == LUA_NOREF) {
      if (g_flush_ents_ref != LUA_NOREF)
        luaL_unref(L, LUA_REGISTRYINDEX, g_flush_ents_ref);
      lua_pushvalue(L, -1);
      g_flush_ents_ref = luaL_ref(L, LUA_REGISTRYINDEX);
      g_flush_ents_ptr = p;
    }
    b->L = (void *)L;
    b->ents_verified = 1;
  }
  return 1;
}

static void sj_pw_discover_class_index(lua_State *L, int ents_idx, uint32_t guid)
{
  int base_top = lua_gettop(L);
  int comp_checked = 0;

  if (guid <= (uint32_t)INT32_MAX) {
    lua_rawgeti(L, ents_idx, (int)guid);
  } else {
    lua_pushnumber(L, (lua_Number)guid);
    lua_rawget(L, ents_idx);
  }
  if (!lua_istable(L, -1)) {
    lua_settop(L, base_top);
    return;
  }

  lua_getfield(L, -1, "components");
  if (!lua_istable(L, -1)) {
    lua_settop(L, base_top);
    return;
  }

  lua_pushnil(L);
  while (comp_checked < 32 && lua_next(L, -2) != 0) {
    comp_checked++;
    if (lua_istable(L, -1) && lua_getmetatable(L, -1)) {
      lua_getfield(L, -1, "__index");
      if (lua_isfunction(L, -1)) {
        lua_Debug ar;
        memset(&ar, 0, sizeof(ar));
        lua_pushvalue(L, -1);
        if (lua_getinfo(L, ">S", &ar) &&
            ar.source && strstr(ar.source, "class.lua") != NULL &&
            ar.linedefined == 28) {
          if (g_pw_class_idx_ref != LUA_NOREF)
            luaL_unref(L, LUA_REGISTRYINDEX, g_pw_class_idx_ref);
          g_pw_class_idx_ptr = lua_topointer(L, -1);
          lua_pushvalue(L, -1);
          g_pw_class_idx_ref = luaL_ref(L, LUA_REGISTRYINDEX);
          g_pw_class_idx_found = 1;
          lua_settop(L, base_top);
          return;
        }
      }
      lua_pop(L, 2); /* __index + mt */
    }
    lua_pop(L, 1); /* value; keep key for lua_next */
  }
  lua_settop(L, base_top);
}

static int sj_try_skip_on_physics_wake(void *phys_comp)
{
  const uint8_t *p = (const uint8_t *)phys_comp;
  const uint8_t *ent = *(const uint8_t *const *)(p + 0x18);
  const uint8_t *sim;
  lua_State *L;
  uint32_t guid;
  int top, ents_idx, rc;
  SjFlushWakeBatch *b = g_flush_wake_batch;
  uint64_t pw_t0 = __builtin_expect(g_opt_profile_cpp && g_prof_empu.active, 0) ? sj_prof_now_ns() : 0;

  if (__builtin_expect(pw_t0 != 0, 0)) g_prof_empu.pw_calls++;
  if (!ent) return 0;
  sim = *(const uint8_t *const *)(ent + 0xc8);
  if (!sim) return 0;
  L = *(lua_State *const *)(sim + 0xd8);
  if (!L) return 0;
  guid = *(const uint32_t *)(ent + 0x08);

  top = lua_gettop(L);

  if (L != g_pw_L) {
    g_pw_L = L;
    g_pw_stock_fn_ptr = NULL;
    g_pw_class_idx_found = 0;
    g_pw_class_idx_ref = LUA_NOREF;
    g_pw_class_idx_ptr = NULL;
    g_pw_str_onpw_ref = LUA_NOREF;
    g_pw_str_comps_ref = LUA_NOREF;
    g_pw_str_index_ref = LUA_NOREF;
    g_pw_str_under_ref = LUA_NOREF;
    sj_pw_mt_cache_invalidate_global();
  }

  /* Opt 46A + Opt 51A: Verify _G.OnPhysicsWake ONCE per FlushPendingEntities
     batch; after Lua runs, re-verify via single raw pointer check without
     wiping the component MT cache unless _G.OnPhysicsWake actually changed. */
  if (b && b->L == (void *)L && b->pw_verified != 0) {
    if (b->pw_verified < 0)
      return 0;
    if (b->pw_recheck) {
      lua_getfield(L, LUA_GLOBALSINDEX, "OnPhysicsWake");
      {
        const void *fn_ptr = lua_isfunction(L, -1) ? lua_topointer(L, -1) : NULL;
        lua_pop(L, 1);
        if (!g_pw_stock_fn_ptr || fn_ptr != g_pw_stock_fn_ptr) {
          b->pw_verified = -1;
          b->ents_verified = 0;
          sj_pw_mt_cache_invalidate_global();
          return 0;
        }
      }
      b->pw_recheck = 0;
    }
  } else {
    lua_getfield(L, LUA_GLOBALSINDEX, "OnPhysicsWake");
    if (!lua_isfunction(L, -1)) {
      lua_settop(L, top);
      if (b) { b->L = (void *)L; b->pw_verified = -1; }
      return 0;
    }
    {
      const void *fn_ptr = lua_topointer(L, -1);
      if (!g_pw_stock_fn_ptr) {
        lua_Debug ar;
        memset(&ar, 0, sizeof(ar));
        if (!lua_getinfo(L, ">S", &ar) ||
            !ar.source || strstr(ar.source, "mainfunctions.lua") == NULL) {
          lua_settop(L, top);
          if (b) { b->L = (void *)L; b->pw_verified = -1; }
          return 0;
        }
        g_pw_stock_fn_ptr = fn_ptr;
      } else {
        lua_pop(L, 1);
        if (fn_ptr != g_pw_stock_fn_ptr) {
          lua_settop(L, top);
          if (b) { b->L = (void *)L; b->pw_verified = -1; }
          return 0;
        }
      }
    }
    if (b) { b->L = (void *)L; b->pw_verified = 1; }
  }

  if (!sj_flush_push_ents(L)) {
    lua_settop(L, top);
    return 0;
  }
  ents_idx = lua_gettop(L);

#ifdef STARVEJIT_HAS_CHILD_FIELD_EX
  if (!g_pw_class_idx_found)
    sj_pw_discover_class_index(L, ents_idx, guid);
  {
    int class_idx = 0;
    if (g_pw_class_idx_found && g_pw_class_idx_ref != LUA_NOREF) {
      lua_rawgeti(L, LUA_REGISTRYINDEX, g_pw_class_idx_ref);
      if (lua_isfunction(L, -1))
        class_idx = lua_gettop(L);
      else
        lua_pop(L, 1);
    }
    if (g_opt_flush_fast) {
      /* Opt 46A: Check inst.OnPhysicsWake directly first, then check
         inst.components using per-component-metatable cache (g_pw_mt_cache). */
      rc = starvejit_has_child_field_ex(L, ents_idx, guid, "OnPhysicsWake",
                                        NULL, class_idx, "_");
      if (rc == 0) {
        int crc = sj_pw_check_components_cached(L, ents_idx, guid, class_idx);
        if (crc == 1)
          rc = 0;
        else if (crc == 0)
          rc = 1;
        else
          rc = starvejit_has_child_field_ex(L, ents_idx, guid, "OnPhysicsWake",
                                            "components", class_idx, "_");
      }
    } else {
      rc = starvejit_has_child_field_ex(L, ents_idx, guid, "OnPhysicsWake",
                                        "components", class_idx, "_");
    }
  }
#else
  (void)sj_pw_discover_class_index;
  (void)sj_pw_check_components_cached;
  rc = starvejit_has_child_field(L, ents_idx, guid, "OnPhysicsWake", "components");
#endif

  lua_settop(L, top);
  if (__builtin_expect(pw_t0 != 0, 0)) {
    g_prof_empu.ns_pw_skip += sj_prof_now_ns() - pw_t0;
    if (rc <= 0) g_prof_empu.pw_skip++;
    else g_prof_empu.pw_lua++;
  }
  if (rc <= 0)
    return 1;
  sj_flush_batch_invalidate_lua();
  return 0;
}

static int install_opt_phys_wake_skip(void)
{
  /* Exact 27 bytes at 0x1295c8..0x1295e2 in cPhysicsComponent::UpdateActiveState */
  static const uint8_t p_wake[27] = {
    0x48,0x8b,0x43,0x18,
    0x48,0x8d,0x15,0xe1,0xbe,0x31,0x00,
    0x48,0x8b,0xa8,0xc8,0x00,0x00,0x00,
    0x48,0x8b,0xbd,0xd8,0x00,0x00,0x00,
    0xeb,0x86
  };
  uint8_t *stub;
  uintptr_t fn_skip = (uintptr_t)sj_try_skip_on_physics_wake;
  uintptr_t str_addr = g_opt_pie + DST_OFF_STR_ON_PHYSICS_WAKE;
  intptr_t rel_skip, rel_cont;
  int32_t r32_skip, r32_cont;

  if (!opt_verify_bytes(DST_OFF_PHYS_WAKE_SITE, p_wake, sizeof(p_wake), "phys_wake_skip"))
    return 0;

  stub = opt_tramp_alloc(64);
  if (!stub) return 0;

  /* Stub (56 bytes):
       mov rdi, rbx
       movabs rax, sj_try_skip_on_physics_wake
       call rax
       test eax, eax
       jnz 0x12953f
       mov rax, [rbx+0x18]
       movabs rdx, g_opt_pie + 0x4454b4
       mov rbp, [rax+0xc8]
       mov rdi, [rbp+0xd8]
       jmp 0x129569 */
  rel_skip = (intptr_t)((g_opt_pie + DST_OFF_PHYS_WAKE_SKIP_RET) - (uintptr_t)(stub + 23));
  rel_cont = (intptr_t)((g_opt_pie + DST_OFF_PHYS_WAKE_CONT) - (uintptr_t)(stub + 56));
  if (rel_skip < INT32_MIN || rel_skip > INT32_MAX ||
      rel_cont < INT32_MIN || rel_cont > INT32_MAX)
    return 0;
  r32_skip = (int32_t)rel_skip;
  r32_cont = (int32_t)rel_cont;

  memset(stub, 0x90, 64);
  stub[0]  = 0x48; stub[1]  = 0x89; stub[2]  = 0xdf;
  stub[3]  = 0x48; stub[4]  = 0xb8;
  memcpy(stub + 5, &fn_skip, sizeof(fn_skip));
  stub[13] = 0xff; stub[14] = 0xd0;
  stub[15] = 0x85; stub[16] = 0xc0;
  stub[17] = 0x0f; stub[18] = 0x85;
  memcpy(stub + 19, &r32_skip, sizeof(r32_skip));
  stub[23] = 0x48; stub[24] = 0x8b; stub[25] = 0x43; stub[26] = 0x18;
  stub[27] = 0x48; stub[28] = 0xba;
  memcpy(stub + 29, &str_addr, sizeof(str_addr));
  stub[37] = 0x48; stub[38] = 0x8b; stub[39] = 0xa8;
  stub[40] = 0xc8; stub[41] = 0x00; stub[42] = 0x00; stub[43] = 0x00;
  stub[44] = 0x48; stub[45] = 0x8b; stub[46] = 0xbd;
  stub[47] = 0xd8; stub[48] = 0x00; stub[49] = 0x00; stub[50] = 0x00;
  stub[51] = 0xe9;
  memcpy(stub + 52, &r32_cont, sizeof(r32_cont));

  return opt_patch_mid_jmp(DST_OFF_PHYS_WAKE_SITE, p_wake, sizeof(p_wake),
                           stub, 11, "phys_wake_skip");
}

#else

static int install_opt_phys_wake_skip(void)
{
  return 0;
}

#endif /* !STARVEJIT_OPT_UNIT_TEST && STARVEJIT_HAS_TABLE_HELPERS */

/* =========================================================================
** Opt 20C: Lua-Only OnEntityWake FIFO Burst Pacing (64/60Hz frame + exempt)
** ========================================================================= */

#ifndef STARVEJIT_OPT_UNIT_TEST
typedef struct SjWakeFifoEntry {
  uint32_t guid;
  uint32_t gen;
} SjWakeFifoEntry;

typedef struct SjWakeHashSlot {
  uint32_t key;  /* 0 = empty, 0xffffffffu = tombstone, else guid */
  uint32_t gen;  /* active generation for this guid */
} SjWakeHashSlot;

typedef struct SjWakeFifo {
  void *owner_sim;
  SjWakeFifoEntry *ring;
  uint32_t ring_cap;
  uint32_t head;
  uint32_t tail;
  SjWakeHashSlot *map;
  uint32_t map_cap;
  uint32_t map_size;
  uint32_t map_used;
  uint32_t next_gen;
  int wakes_this_frame;
  int budget;
  int active;
} SjWakeFifo;
#endif

#define SJ_WAKE_KEY_EMPTY 0u
#define SJ_WAKE_KEY_TOMB  0xffffffffu

typedef void (*em_wall_update_fn)(void *mgr, float dt);
static em_wall_update_fn g_orig_em_wall_update = NULL;
static SjWakeFifo g_wake_fifo = { NULL, NULL, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 24, 0 };
static int g_wake_branch_hooked = 0;
static uint32_t g_wake_exempt_hashes[6];

static uint32_t sj_wake_hash_u32(uint32_t x)
{
  x ^= x >> 16;
  x *= 0x7feb352du;
  x ^= x >> 15;
  x *= 0x846ca68bu;
  x ^= x >> 16;
  return x;
}

static SjWakeHashSlot *sj_wake_map_find_slot(const SjWakeFifo *q, uint32_t guid)
{
  uint32_t mask, idx;
  if (!q->map || q->map_cap == 0 ||
      guid == SJ_WAKE_KEY_EMPTY || guid == SJ_WAKE_KEY_TOMB)
    return NULL;
  mask = q->map_cap - 1u;
  idx = sj_wake_hash_u32(guid) & mask;
  for (;;) {
    SjWakeHashSlot *s = &q->map[idx];
    if (s->key == guid)
      return s;
    if (s->key == SJ_WAKE_KEY_EMPTY)
      return NULL;
    idx = (idx + 1u) & mask;
  }
}

static int sj_wake_map_rehash(SjWakeFifo *q, uint32_t new_cap)
{
  SjWakeHashSlot *nmap;
  uint32_t mask, i;

  if (new_cap < 256u) new_cap = 256u;
  nmap = (SjWakeHashSlot *)calloc(new_cap, sizeof(SjWakeHashSlot));
  if (!nmap) return 0;

  mask = new_cap - 1u;
  if (q->map && q->map_cap > 0) {
    for (i = 0; i < q->map_cap; i++) {
      uint32_t k = q->map[i].key;
      if (k != SJ_WAKE_KEY_EMPTY && k != SJ_WAKE_KEY_TOMB) {
        uint32_t idx = sj_wake_hash_u32(k) & mask;
        while (nmap[idx].key != SJ_WAKE_KEY_EMPTY)
          idx = (idx + 1u) & mask;
        nmap[idx] = q->map[i];
      }
    }
    free(q->map);
  }
  q->map = nmap;
  q->map_cap = new_cap;
  q->map_used = q->map_size;
  return 1;
}

static int sj_wake_ring_grow_or_compact(SjWakeFifo *q)
{
  uint32_t new_cap = (q->ring_cap > 0) ? q->ring_cap : 256u;
  SjWakeFifoEntry *nring;
  uint32_t new_tail = 0;
  uint32_t p;

  /* Double capacity if live entries occupy >= half of current ring,
     otherwise compact in-place into a same-size ring to drop cancelled entries. */
  if (q->ring_cap == 0) {
    new_cap = 256u;
  } else if (q->map_size * 2u >= q->ring_cap) {
    if (q->ring_cap > (1u << 26)) return 0;
    new_cap = q->ring_cap * 2u;
  }

  nring = (SjWakeFifoEntry *)malloc((size_t)new_cap * sizeof(SjWakeFifoEntry));
  if (!nring) return 0;

  if (q->ring && q->ring_cap > 0) {
    uint32_t mask = q->ring_cap - 1u;
    for (p = q->head; p != q->tail; p++) {
      SjWakeFifoEntry e = q->ring[p & mask];
      SjWakeHashSlot *s = sj_wake_map_find_slot(q, e.guid);
      if (s && s->gen == e.gen) {
        nring[new_tail++] = e;
      }
    }
    free(q->ring);
  }
  q->ring = nring;
  q->ring_cap = new_cap;
  q->head = 0;
  q->tail = new_tail;
  return 1;
}

SJ_OPT_API void sj_wake_fifo_init(SjWakeFifo *q, int budget)
{
  memset(q, 0, sizeof(*q));
  q->budget = (budget > 0) ? budget : 24;
  q->active = 1;
}

#ifdef STARVEJIT_OPT_UNIT_TEST
SJ_OPT_API void sj_wake_fifo_free(SjWakeFifo *q)
{
  free(q->ring);
  free(q->map);
  memset(q, 0, sizeof(*q));
}
#endif

SJ_OPT_API void sj_wake_fifo_clear(SjWakeFifo *q)
{
  q->head = 0;
  q->tail = 0;
  if (q->map && q->map_cap > 0 && q->map_used > 0)
    memset(q->map, 0, (size_t)q->map_cap * sizeof(SjWakeHashSlot));
  q->map_size = 0;
  q->map_used = 0;
  q->wakes_this_frame = 0;
  q->owner_sim = NULL;
}

#ifdef STARVEJIT_OPT_UNIT_TEST
SJ_OPT_API int sj_wake_fifo_contains(const SjWakeFifo *q, uint32_t guid)
{
  return (sj_wake_map_find_slot(q, guid) != NULL) ? 1 : 0;
}
#endif

SJ_OPT_API int sj_wake_fifo_push(SjWakeFifo *q, uint32_t guid)
{
  uint32_t mask, idx, first_tomb = SJ_WAKE_KEY_TOMB, gen;

  if (guid == SJ_WAKE_KEY_EMPTY || guid == SJ_WAKE_KEY_TOMB)
    return 0;

  /* Deduplicate: if already queued, do not push a second copy. */
  if (sj_wake_map_find_slot(q, guid) != NULL)
    return 1;

  if (q->map_cap == 0 || (q->map_used + 1u) * 10u >= q->map_cap * 7u) {
    uint32_t target = (q->map_cap == 0) ? 256u : q->map_cap;
    while (target < q->map_size * 4u)
      target *= 2u;
    if (q->map_size * 10u >= target * 5u)
      target *= 2u;
    if (!sj_wake_map_rehash(q, target))
      return 0;
  }

  if (q->ring_cap == 0 || (uint32_t)(q->tail - q->head) >= q->ring_cap) {
    if (!sj_wake_ring_grow_or_compact(q))
      return 0;
  }

  gen = ++q->next_gen;
  if (gen == 0) gen = ++q->next_gen;

  mask = q->map_cap - 1u;
  idx = sj_wake_hash_u32(guid) & mask;
  for (;;) {
    uint32_t k = q->map[idx].key;
    if (k == SJ_WAKE_KEY_EMPTY) {
      if (first_tomb != SJ_WAKE_KEY_TOMB) {
        q->map[first_tomb].key = guid;
        q->map[first_tomb].gen = gen;
      } else {
        q->map[idx].key = guid;
        q->map[idx].gen = gen;
        q->map_used++;
      }
      q->map_size++;
      break;
    }
    if (k == SJ_WAKE_KEY_TOMB && first_tomb == SJ_WAKE_KEY_TOMB)
      first_tomb = idx;
    idx = (idx + 1u) & mask;
  }

  q->ring[q->tail & (q->ring_cap - 1u)].guid = guid;
  q->ring[q->tail & (q->ring_cap - 1u)].gen  = gen;
  q->tail++;
  return 1;
}

SJ_OPT_API int sj_wake_fifo_cancel(SjWakeFifo *q, uint32_t guid)
{
  SjWakeHashSlot *s = sj_wake_map_find_slot(q, guid);
  if (!s)
    return 0;
  s->key = SJ_WAKE_KEY_TOMB;
  s->gen = 0;
  q->map_size--;
  if (q->map_size == 0) {
    q->head = 0;
    q->tail = 0;
    if (q->map_used > (q->map_cap >> 1)) {
      memset(q->map, 0, (size_t)q->map_cap * sizeof(SjWakeHashSlot));
      q->map_used = 0;
    }
  }
  return 1;
}

SJ_OPT_API int sj_wake_fifo_pop(SjWakeFifo *q, uint32_t *out_guid)
{
  uint32_t mask;
  if (!q->ring || q->ring_cap == 0 || q->map_size == 0)
    return 0;
  mask = q->ring_cap - 1u;
  while (q->head != q->tail) {
    SjWakeFifoEntry e = q->ring[q->head & mask];
    SjWakeHashSlot *s;
    q->head++;
    s = sj_wake_map_find_slot(q, e.guid);
    if (s && s->gen == e.gen) {
      s->key = SJ_WAKE_KEY_TOMB;
      s->gen = 0;
      q->map_size--;
      if (q->map_size == 0) {
        q->head = 0;
        q->tail = 0;
        if (q->map_used > (q->map_cap >> 1)) {
          memset(q->map, 0, (size_t)q->map_cap * sizeof(SjWakeHashSlot));
          q->map_used = 0;
        }
      }
      if (out_guid) *out_guid = e.guid;
      return 1;
    }
  }
  return 0;
}

SJ_OPT_API void sj_wake_fifo_on_frame_begin(SjWakeFifo *q, void *sim)
{
  if (!q->active) return;
  if (sim != NULL && q->owner_sim != NULL && q->owner_sim != sim)
    sj_wake_fifo_clear(q);
  q->wakes_this_frame = 0;
}

/* Opt 33: Heavy-frame adaptive OnEntityWake deferral & drain frame-cap state */
static uint64_t g_wake_heavy_defer_ns     = 0;
static uint64_t g_wake_drain_frame_cap_ns = 0;
static int      g_sim_update_clock_hooked = 0;

SJ_OPT_API int sj_wake_fifo_on_wake_ex(SjWakeFifo *q, void *sim, uint32_t guid,
                                       int sim_playing, int is_exempt,
                                       uint64_t frame_elapsed_ns,
                                       uint64_t heavy_defer_ns)
{
  if (!q->active || q->budget <= 0 || !sim)
    return 0;

  if (q->owner_sim != NULL && q->owner_sim != sim)
    sj_wake_fifo_clear(q);

  /* World-gen / loading or exempt critical tags always run synchronously. */
  if (!sim_playing || is_exempt) {
    if (q->map_size > 0)
      sj_wake_fifo_cancel(q, guid);
    return 0;
  }

  q->owner_sim = sim;

  /* Opt 33: When the current frame has already spent >= heavy_defer_ns
     (e.g., 12ms in SpawnPrefab or Snowball), set effective remaining wake
     budget to 0 so non-exempt wakes defer cleanly to WallUpdate FIFO drain. */
  if (heavy_defer_ns > 0 && frame_elapsed_ns >= heavy_defer_ns)
    return sj_wake_fifo_push(q, guid);

  if (q->wakes_this_frame < q->budget) {
    if (q->map_size > 0)
      sj_wake_fifo_cancel(q, guid);
    q->wakes_this_frame++;
    return 0;
  }

  /* Burst excess: queue Lua OnEntityWake(guid) for 60Hz FIFO drain. */
  return sj_wake_fifo_push(q, guid);
}

#ifdef STARVEJIT_OPT_UNIT_TEST
SJ_OPT_API int sj_wake_fifo_on_wake(SjWakeFifo *q, void *sim, uint32_t guid,
                                    int sim_playing, int is_exempt)
{
  return sj_wake_fifo_on_wake_ex(q, sim, guid, sim_playing, is_exempt, 0ULL, 0ULL);
}
#endif

SJ_OPT_API int sj_wake_drain_should_stop(int drained,
                                         uint64_t drain_elapsed_ns,
                                         uint64_t drain_cap_ns,
                                         uint64_t frame_elapsed_ns,
                                         uint64_t frame_cap_ns)
{
  /* Always guarantee >= 1 entity drained per tick so queue can never starve. */
  if (drained <= 0)
    return 0;
  if (drain_cap_ns > 0 && drain_elapsed_ns >= drain_cap_ns)
    return 1;
  if (frame_cap_ns > 0 && frame_elapsed_ns >= frame_cap_ns)
    return 1;
  return 0;
}

static void sj_wake_on_em_clear(void *mgr)
{
  if (!mgr) return;
  {
    void *sim = *(void **)((uint8_t *)mgr + 0x10);
    if (g_wake_fifo.owner_sim == NULL || g_wake_fifo.owner_sim == sim)
      sj_wake_fifo_clear(&g_wake_fifo);
  }
}

static void sj_wake_on_em_destroy(void *mgr)
{
  if (!mgr) return;
  {
    void *sim = *(void **)((uint8_t *)mgr + 0x10);
    if (g_wake_fifo.owner_sim == NULL || g_wake_fifo.owner_sim == sim)
      sj_wake_fifo_clear(&g_wake_fifo);
  }
}

static int sj_ent_has_wake_exempt_tag(const uint8_t *ent)
{
  /* cEntity::mTags is at ent + 0x120; arr = mTags + 0x30 (0x150), n = mTags + 0x40 (0x160). */
  const uint8_t *tagset = ent + 0x120;
  uint32_t n = *(const uint32_t *)(tagset + 0x40);
  const uint32_t *arr;
  int i;
  if (n == 0) return 0;
  arr = *(const uint32_t *const *)(tagset + 0x30);
  if (!arr) return 0;
  for (i = 0; i < 6; i++) {
    if (sj_tagset_has_tag_u32(arr, n, g_wake_exempt_hashes[i]))
      return 1;
  }
  return 0;
}

#if defined(STARVEJIT_OPT_UNIT_TEST) || defined(STARVEJIT_HAS_ENTITY_SKIP_PROBES)
SJ_OPT_API int sj_entity_sleep_skip_decide(int stock_ok, int has_any_field,
                                           int has_sleep_listener,
                                           int comps_no_sleep)
{
  return (stock_ok && has_any_field == 0 &&
          has_sleep_listener == 0 && comps_no_sleep == 1) ? 1 : 0;
}
#endif

SJ_OPT_API int sj_wake_skip_clear_pending_decide(int stock_ok, int mt_no_newindex,
                                                 int has_any_field, int has_ev,
                                                 int comps_no_wake)
{
  return (stock_ok && mt_no_newindex && has_any_field == 0 &&
          has_ev == 0 && comps_no_wake == 1) ? 1 : 0;
}

#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_ENTITY_SKIP_PROBES)
enum {
  SJ_WKK_SG = 0,
  SJ_WKK_BRAIN,
  SJ_WKK_BRAINFN,
  SJ_WKK_BRAIN_DIS,
  SJ_WKK_EMITTER,
  SJ_WKK_ON_WAKE,
  SJ_WKK_ON_SLEEP,
  SJ_WKK_SLEEP_PEND,
  SJ_WKK_PUSH_EV,
  SJ_WKK_PUSH_EV_INT,
  SJ_WKK_EN_BRAIN,
  SJ_WKK_DIS_BRAIN,
  SJ_WKK_IN_LIMBO,
  SJ_WKK_EV_LISTENERS,
  SJ_WKK_ENTITYWAKE,
  SJ_WKK_ENTITYSLEEP,
  SJ_WKK_COMPONENTS,
  SJ_WKK_INDEX,
  SJ_WKK_UNDER,
  SJ_WKK_COUNT
};

static lua_State    *g_wk_keys_L = NULL;
static int           g_wk_key_refs[SJ_WKK_COUNT];
static const GCstr  *g_wk_key_gstrs[SJ_WKK_COUNT];
static int           g_wk_keys_ready = 0;

static void sj_wk_keys_ensure(lua_State *L)
{
  static const char *const k_names[SJ_WKK_COUNT] = {
    "sg", "brain", "brainfn", "_braindisabled", "emitter",
    "OnEntityWake", "OnEntitySleep", "sleepstatepending",
    "PushEvent", "PushEvent_Internal",
    "_EnableBrain_Internal", "_DisableBrain_Internal", "IsInLimbo",
    "event_listeners", "entitywake", "entitysleep",
    "components", "__index", "_"
  };
  int i;
  if (L != g_wk_keys_L) {
    g_wk_keys_L = L;
    g_wk_keys_ready = 0;
    for (i = 0; i < SJ_WKK_COUNT; i++) {
      g_wk_key_refs[i] = LUA_NOREF;
      g_wk_key_gstrs[i] = NULL;
    }
  }
  if (g_wk_keys_ready)
    return;
  for (i = 0; i < SJ_WKK_COUNT; i++) {
    lua_pushstring(L, k_names[i]);
    g_wk_key_gstrs[i] = tvisstr(L->top - 1) ? strV(L->top - 1) : NULL;
    g_wk_key_refs[i] = luaL_ref(L, LUA_REGISTRYINDEX);
  }
  g_wk_keys_ready = 1;
}

static int sj_wk_check_comp_no_method_gctab(const GCtab *comp,
                                            const GCstr *s_method,
                                            const void *class_idx_ptr,
                                            const void **mt_ptrs,
                                            uint8_t *mt_states)
{
  const GCstr *s_idx   = g_wk_key_gstrs[SJ_WKK_INDEX];
  const GCstr *s_under = g_wk_key_gstrs[SJ_WKK_UNDER];
  const GCtab *mt;
  cTValue *v;
  uint32_t slot;
  uint8_t st;

  /* 1. Direct raw field on component instance. */
  v = sj_lj_tab_getstr_fast(comp, s_method);
  if (v && !tvisnil(v))
    return 0;

  /* 2. Check metatable (with 256-slot per-flush MT cache). */
  mt = tabref(comp->metatable);
  if (!mt)
    return 1;

  slot = (uint32_t)((((uintptr_t)mt >> 4) ^ ((uintptr_t)mt >> 12)) &
                    (SJ_PW_MT_CACHE_SIZE - 1u));
  if (mt_ptrs[slot] == (const void *)mt && mt_states[slot] != 0u) {
    st = mt_states[slot];
    if (st == 1u) return 1;
    if (st == 2u) return 0;
    /* st == 3u: property class (__index == class_idx_ptr); check raw comp._[method]. */
    v = sj_lj_tab_getstr_fast(comp, s_under);
    if (v && tvistab(v)) {
      const GCtab *u = tabV(v);
      if (tabref(u->metatable) != NULL) return 0;
      v = sj_lj_tab_getstr_fast(u, s_method);
      if (v && !tvisnil(v)) return 0;
    }
    return 1;
  }

  /* Slow MT inspection (once per component class per FlushPendingEntities). */
  {
    const GCtab *cur_mt = mt;
    int depth;
    for (depth = 0; depth < 8 && cur_mt != NULL; depth++) {
      cTValue *idx_tv = sj_lj_tab_getstr_fast(cur_mt, s_idx);
      if (!idx_tv || tvisnil(idx_tv)) {
        mt_ptrs[slot] = (const void *)mt;
        mt_states[slot] = 1u;
        return 1;
      }
      if (tvistab(idx_tv)) {
        const GCtab *it = tabV(idx_tv);
        cTValue *mv = sj_lj_tab_getstr_fast(it, s_method);
        if (mv && !tvisnil(mv)) {
          mt_ptrs[slot] = (const void *)mt;
          mt_states[slot] = 2u;
          return 0;
        }
        if (it == cur_mt) {
          mt_ptrs[slot] = (const void *)mt;
          mt_states[slot] = 1u;
          return 1;
        }
        cur_mt = tabref(it->metatable);
        continue;
      }
      if (tvisfunc(idx_tv) && class_idx_ptr != NULL &&
          (const void *)funcV(idx_tv) == class_idx_ptr) {
        cTValue *mv = sj_lj_tab_getstr_fast(cur_mt, s_method);
        if (mv && !tvisnil(mv)) {
          mt_ptrs[slot] = (const void *)mt;
          mt_states[slot] = 2u;
          return 0;
        }
        mt_ptrs[slot] = (const void *)mt;
        mt_states[slot] = 3u;
        v = sj_lj_tab_getstr_fast(comp, s_under);
        if (v && tvistab(v)) {
          const GCtab *u = tabV(v);
          if (tabref(u->metatable) != NULL) return 0;
          v = sj_lj_tab_getstr_fast(u, s_method);
          if (v && !tvisnil(v)) return 0;
        }
        return 1;
      }
      /* Unknown __index function/type -> indeterminate (run Lua). */
      mt_ptrs[slot] = (const void *)mt;
      mt_states[slot] = 2u;
      return 0;
    }
  }
  mt_ptrs[slot] = (const void *)mt;
  mt_states[slot] = 2u;
  return 0;
}

static int sj_wk_check_components_table_gctab(const GCtab *comps,
                                              const GCstr *s_method,
                                              const void *class_idx_ptr,
                                              const void **mt_ptrs,
                                              uint8_t *mt_states)
{
  uint32_t i, asz, hm;
  if (!comps)
    return 1;
  if (tabref(comps->metatable) != NULL)
    return 0;
  asz = comps->asize;
  if (asz > 0) {
    const TValue *arr = tvref(comps->array);
    for (i = 0; i < asz; i++) {
      if (tvisnil(&arr[i])) continue;
      if (!tvistab(&arr[i])) return 0;
      if (!sj_wk_check_comp_no_method_gctab(tabV(&arr[i]), s_method,
                                            class_idx_ptr, mt_ptrs, mt_states))
        return 0;
    }
  }
  hm = comps->hmask;
  {
    const Node *nd = noderef(comps->node);
    for (i = 0; i <= hm; i++) {
      if (tvisnil(&nd[i].val)) continue;
      if (!tvistab(&nd[i].val)) return 0;
      if (!sj_wk_check_comp_no_method_gctab(tabV(&nd[i].val), s_method,
                                            class_idx_ptr, mt_ptrs, mt_states))
        return 0;
    }
  }
  return 1;
}

static const GCtab *sj_flush_get_ents_gctab(lua_State *L)
{
  SjFlushWakeBatch *b = g_flush_wake_batch;
  if (b && b->L == (void *)L && b->ents_verified == 1 &&
      g_flush_ents_L == L && g_flush_ents_ptr != NULL) {
    return (const GCtab *)g_flush_ents_ptr;
  }
  if (!sj_flush_push_ents(L))
    return NULL;
  {
    const GCtab *t = (const GCtab *)lua_topointer(L, -1);
    lua_pop(L, 1);
    return t;
  }
}
#endif

#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_ENTITY_SKIP_PROBES) && defined(STARVEJIT_HAS_R12_TABLE_HELPERS)
static lua_State  *g_es_stock_L = NULL;
static const void *g_es_stock_sleep_fn = NULL;
static const void *g_es_stock_push_ev_fn = NULL;
static const void *g_es_stock_push_ev_int_fn = NULL;
static const void *g_es_stock_disable_brain_fn = NULL;
static const void *g_es_stock_es_mt = NULL;

static int sj_verify_stock_entity_sleep(lua_State *L)
{
  int top = lua_gettop(L);
  int ok = 0;

  if (L != g_es_stock_L) {
    g_es_stock_L = L;
    g_es_stock_sleep_fn = NULL;
    g_es_stock_push_ev_fn = NULL;
    g_es_stock_push_ev_int_fn = NULL;
    g_es_stock_disable_brain_fn = NULL;
    g_es_stock_es_mt = NULL;
  }

  lua_getfield(L, LUA_GLOBALSINDEX, "OnEntitySleep");
  if (!sj_verify_fn_source(L, -1, "mainfunctions.lua", &g_es_stock_sleep_fn))
    goto done;

  lua_getfield(L, LUA_GLOBALSINDEX, "EntityScript");
  if (!lua_istable(L, -1))
    goto done;

  /* Verify EntityScript has no __newindex so clearing sleepstatepending in C is exact. */
  lua_getfield(L, -1, "__newindex");
  if (lua_isnil(L, -1))
    g_es_stock_es_mt = lua_topointer(L, -2);
  else
    g_es_stock_es_mt = NULL;
  lua_pop(L, 1);

  lua_getfield(L, -1, "OnEntitySleep");
  if (!lua_isnil(L, -1))
    goto done;
  lua_pop(L, 1);

  lua_getfield(L, -1, "PushEvent");
  if (!sj_verify_fn_source(L, -1, "entityscript.lua", &g_es_stock_push_ev_fn))
    goto done;
  lua_pop(L, 1);

  lua_getfield(L, -1, "PushEvent_Internal");
  if (!sj_verify_fn_source(L, -1, "entityscript.lua", &g_es_stock_push_ev_int_fn))
    goto done;
  lua_pop(L, 1);

  lua_getfield(L, -1, "_DisableBrain_Internal");
  if (!sj_verify_fn_source(L, -1, "entityscript.lua", &g_es_stock_disable_brain_fn))
    goto done;

  sj_wk_keys_ensure(L);
  ok = 1;
done:
  lua_settop(L, top);
  return ok;
}

/* Opt 54A + Opt 59B-2: C-level no-op OnEntitySleep fast-skip at 0x1aa750
   (handles sleepstatepending=true by clearing it directly on GCtab*!). */
static int sj_try_skip_on_entity_sleep(const uint8_t *sim, uint32_t guid)
{
  static const char *const k_sleep_fields[10] = {
    "sg", "brain", "brainfn", "_braindisabled",
    "emitter", "OnEntitySleep", "sleepstatepending",
    "PushEvent", "PushEvent_Internal", "_DisableBrain_Internal"
  };
  lua_State *L = *(lua_State *const *)(sim + 0xd8);
  SjFlushWakeBatch *b = g_flush_wake_batch;
  int top, skip = 0;
  if (!L) return 0;

  if (b && b->L == (void *)L && b->es_verified != 0) {
    if (b->es_verified < 0)
      return 0;
    if (b->es_recheck) {
      lua_getfield(L, LUA_GLOBALSINDEX, "OnEntitySleep");
      {
        const void *fn_ptr = lua_isfunction(L, -1) ? lua_topointer(L, -1) : NULL;
        lua_pop(L, 1);
        if (!g_es_stock_sleep_fn || fn_ptr != g_es_stock_sleep_fn) {
          b->es_verified = -1;
          b->ents_verified = 0;
          sj_pw_mt_cache_invalidate_global();
          return 0;
        }
      }
      b->es_recheck = 0;
    }
  } else {
    int ok = sj_verify_stock_entity_sleep(L);
    if (b) {
      b->L = (void *)L;
      b->es_verified = ok ? 1 : -1;
      b->es_recheck = 0;
    }
    if (!ok)
      return 0;
  }

  /* Opt 59B-2: Zero-interning direct GCtab* check + sleepstatepending clear. */
  if (g_opt_empu_v4 && g_es_stock_es_mt != NULL && g_wk_keys_ready &&
      g_wk_keys_L == L) {
    const GCtab *ents_tab = sj_flush_get_ents_gctab(L);
    if (ents_tab) {
      cTValue *inst_tv = sj_lj_tab_getu32_fast(ents_tab, guid);
      if (inst_tv && tvistab(inst_tv)) {
        GCtab *inst = tabV(inst_tv);
        if ((const void *)tabref(inst->metatable) == g_es_stock_es_mt) {
          static const int k_es_ids[9] = {
            SJ_WKK_SG, SJ_WKK_BRAIN, SJ_WKK_BRAINFN, SJ_WKK_BRAIN_DIS,
            SJ_WKK_EMITTER, SJ_WKK_ON_SLEEP, SJ_WKK_PUSH_EV,
            SJ_WKK_PUSH_EV_INT, SJ_WKK_DIS_BRAIN
          };
          int i, has_any = 0, has_ev = 0, no_sleep = 0;
          cTValue *tv;
          for (i = 0; i < 9; i++) {
            tv = sj_lj_tab_getstr_fast(inst, g_wk_key_gstrs[k_es_ids[i]]);
            if (tv && !tvisnil(tv)) { has_any = 1; break; }
          }
          if (!has_any) {
            tv = sj_lj_tab_getstr_fast(inst, g_wk_key_gstrs[SJ_WKK_EV_LISTENERS]);
            if (tv && tvistruecond(tv)) {
              if (!tvistab(tv) || tabref(tabV(tv)->metatable) != NULL) {
                has_ev = 1;
              } else {
                cTValue *ev = sj_lj_tab_getstr_fast(tabV(tv), g_wk_key_gstrs[SJ_WKK_ENTITYSLEEP]);
                if (ev && tvistruecond(ev)) has_ev = 1;
              }
            }
          }
          if (!has_any && !has_ev) {
            tv = sj_lj_tab_getstr_fast(inst, g_wk_key_gstrs[SJ_WKK_COMPONENTS]);
            if (!tv || !tvistruecond(tv)) {
              no_sleep = 1;
            } else if (tvistab(tv)) {
              const GCtab *comps = tabV(tv);
              if (tabref(comps->metatable) == NULL && sj_lj_tab_is_empty_fast(comps)) {
                no_sleep = 1;
              } else {
                if (L != g_pw_L) {
                  g_pw_L = L;
                  g_pw_stock_fn_ptr = NULL;
                  g_pw_class_idx_found = 0;
                  g_pw_class_idx_ref = LUA_NOREF;
                  g_pw_class_idx_ptr = NULL;
                  g_pw_str_onpw_ref = LUA_NOREF;
                  g_pw_str_comps_ref = LUA_NOREF;
                  g_pw_str_index_ref = LUA_NOREF;
                  g_pw_str_under_ref = LUA_NOREF;
                  sj_pw_mt_cache_invalidate_global();
                }
                if (!g_pw_class_idx_found && sj_flush_push_ents(L)) {
                  sj_pw_discover_class_index(L, lua_gettop(L), guid);
                  lua_pop(L, 1);
                }
                no_sleep = sj_wk_check_components_table_gctab(
                    comps, g_wk_key_gstrs[SJ_WKK_ON_SLEEP], g_pw_class_idx_ptr,
                    g_es_r12_mt_ptrs, g_es_r12_mt_states);
              }
            }
          }
          if (sj_wake_skip_clear_pending_decide(1, 1, has_any, has_ev, no_sleep)) {
            TValue *sp = (TValue *)sj_lj_tab_getstr_fast(inst, g_wk_key_gstrs[SJ_WKK_SLEEP_PEND]);
            if (sp && !tvisnil(sp))
              setnilV(sp);
            return 1;
          }
          return 0;
        }
      } else {
        return 0;
      }
    }
  }

  top = lua_gettop(L);
  if (sj_flush_push_ents(L)) {
    int ents_idx = lua_gettop(L);
    int has_any = starvejit_table_has_any_nonzero_field(
        L, ents_idx, guid, k_sleep_fields, 10);
    if (has_any == 0) {
      int has_ev = starvejit_table_nested_has_key(
          L, ents_idx, guid, "event_listeners", "entitysleep");
      if (has_ev == 0) {
        int no_sleep;
        if (L != g_pw_L) {
          g_pw_L = L;
          g_pw_stock_fn_ptr = NULL;
          g_pw_class_idx_found = 0;
          g_pw_class_idx_ref = LUA_NOREF;
          g_pw_class_idx_ptr = NULL;
          g_pw_str_onpw_ref = LUA_NOREF;
          g_pw_str_comps_ref = LUA_NOREF;
          g_pw_str_index_ref = LUA_NOREF;
          g_pw_str_under_ref = LUA_NOREF;
          sj_pw_mt_cache_invalidate_global();
        }
        if (!g_pw_class_idx_found)
          sj_pw_discover_class_index(L, ents_idx, guid);
        no_sleep = starvejit_check_components_no_field(
            L, ents_idx, guid, "OnEntitySleep", 13u,
            g_pw_class_idx_ptr,
            g_es_r12_mt_ptrs, g_es_r12_mt_states, SJ_PW_MT_CACHE_SIZE - 1u);
        skip = sj_entity_sleep_skip_decide(1, has_any, has_ev,
                                           (no_sleep == 1) ? 1 : 0);
      }
    }
  }
  lua_settop(L, top);
  return skip;
}
#endif

static int sj_on_entity_sleep_intercept(void *ent)
{
  const uint8_t *e = (const uint8_t *)ent;
  uint32_t guid;
  if (!e)
    return 0;
  guid = *(const uint32_t *)(e + 0x08);
  if (g_wake_fifo.active && g_wake_fifo.map_size > 0)
    sj_wake_fifo_cancel(&g_wake_fifo, guid);

#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_ENTITY_SKIP_PROBES) && defined(STARVEJIT_HAS_R12_TABLE_HELPERS)
  if (g_opt_spawn_entity_v2 && g_opt_event_wake_skip) {
    const uint8_t *sim = *(const uint8_t *const *)(e + 0xc8);
    if (sim && sj_try_skip_on_entity_sleep(sim, guid))
      return 1;
  }
#endif
#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_TABLE_HELPERS)
  sj_flush_batch_invalidate_lua();
#endif
  return 0;
}

#if defined(STARVEJIT_OPT_UNIT_TEST) || defined(STARVEJIT_HAS_ENTITY_SKIP_PROBES)
SJ_OPT_API int sj_entity_wake_skip_decide(int stock_ok, int has_any_field,
                                          int has_wake_listener, int comps_empty)
{
  return (stock_ok && has_any_field == 0 &&
          has_wake_listener == 0 && comps_empty == 1) ? 1 : 0;
}
#endif

#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_ENTITY_SKIP_PROBES)
static lua_State  *g_ew_stock_L = NULL;
static const void *g_ew_stock_wake_fn = NULL;
static const void *g_ew_stock_push_ev_fn = NULL;
static const void *g_ew_stock_push_ev_int_fn = NULL;
static const void *g_ew_stock_enable_brain_fn = NULL;
static const void *g_ew_stock_is_in_limbo_fn = NULL;
static const void *g_ew_stock_es_mt = NULL;

static int sj_verify_stock_entity_wake(lua_State *L)
{
  int top = lua_gettop(L);
  int ok = 0;

  if (L != g_ew_stock_L) {
    g_ew_stock_L = L;
    g_ew_stock_wake_fn = NULL;
    g_ew_stock_push_ev_fn = NULL;
    g_ew_stock_push_ev_int_fn = NULL;
    g_ew_stock_enable_brain_fn = NULL;
    g_ew_stock_is_in_limbo_fn = NULL;
    g_ew_stock_es_mt = NULL;
  }

  lua_getfield(L, LUA_GLOBALSINDEX, "OnEntityWake");
  if (!sj_verify_fn_source(L, -1, "mainfunctions.lua", &g_ew_stock_wake_fn))
    goto done;

  lua_getfield(L, LUA_GLOBALSINDEX, "EntityScript");
  if (!lua_istable(L, -1))
    goto done;

  /* Verify EntityScript has no __newindex so clearing sleepstatepending in C is exact. */
  lua_getfield(L, -1, "__newindex");
  if (lua_isnil(L, -1))
    g_ew_stock_es_mt = lua_topointer(L, -2);
  else
    g_ew_stock_es_mt = NULL;
  lua_pop(L, 1);

  /* Verify EntityScript itself does not define a class-level OnEntityWake. */
  lua_getfield(L, -1, "OnEntityWake");
  if (!lua_isnil(L, -1))
    goto done;
  lua_pop(L, 1);

  lua_getfield(L, -1, "PushEvent");
  if (!sj_verify_fn_source(L, -1, "entityscript.lua", &g_ew_stock_push_ev_fn))
    goto done;
  lua_pop(L, 1);

  lua_getfield(L, -1, "PushEvent_Internal");
  if (!sj_verify_fn_source(L, -1, "entityscript.lua", &g_ew_stock_push_ev_int_fn))
    goto done;
  lua_pop(L, 1);

  lua_getfield(L, -1, "_EnableBrain_Internal");
  if (!sj_verify_fn_source(L, -1, "entityscript.lua", &g_ew_stock_enable_brain_fn))
    goto done;
  lua_pop(L, 1);

  lua_getfield(L, -1, "IsInLimbo");
  if (!sj_verify_fn_source(L, -1, "entityscript.lua", &g_ew_stock_is_in_limbo_fn))
    goto done;

  sj_wk_keys_ensure(L);
  ok = 1;
done:
  lua_settop(L, top);
  return ok;
}

static int sj_try_skip_on_entity_wake(const uint8_t *sim, uint32_t guid)
{
  static const char *const k_wake_fields[11] = {
    "sg", "brain", "brainfn", "_braindisabled",
    "emitter", "OnEntityWake", "sleepstatepending",
    "PushEvent", "PushEvent_Internal", "_EnableBrain_Internal", "IsInLimbo"
  };
  lua_State *L = *(lua_State *const *)(sim + 0xd8);
  SjFlushWakeBatch *b = g_flush_wake_batch;
  int top, skip = 0;
  if (!L) return 0;

  /* Opt 46A + Opt 51A: Verify stock OnEntityWake + EntityScript ONCE per
     FlushPendingEntities call; after Lua runs, cheaply re-check _G.OnEntityWake
     pointer before doing full re-verification. */
  if (b && b->L == (void *)L && b->ew_verified != 0) {
    if (b->ew_verified < 0)
      return 0;
    if (b->ew_recheck) {
      lua_getfield(L, LUA_GLOBALSINDEX, "OnEntityWake");
      {
        const void *fn_ptr = lua_isfunction(L, -1) ? lua_topointer(L, -1) : NULL;
        lua_pop(L, 1);
        if (!g_ew_stock_wake_fn || fn_ptr != g_ew_stock_wake_fn) {
          b->ew_verified = -1;
          b->ents_verified = 0;
          sj_pw_mt_cache_invalidate_global();
          return 0;
        }
      }
      b->ew_recheck = 0;
    }
  } else {
    int ok = sj_verify_stock_entity_wake(L);
    if (b) {
      b->L = (void *)L;
      b->ew_verified = ok ? 1 : -1;
      b->ew_recheck = 0;
    }
    if (!ok)
      return 0;
  }

  /* Opt 59B-2: Zero-interning direct GCtab* check + sleepstatepending clear!
     Skips all newly spawned classified/FX/stateless entities (where the ONLY
     effect of stock OnEntityWake is `inst.sleepstatepending = nil`). */
  if (g_opt_empu_v4 && g_ew_stock_es_mt != NULL && g_wk_keys_ready &&
      g_wk_keys_L == L) {
    const GCtab *ents_tab = sj_flush_get_ents_gctab(L);
    if (ents_tab) {
      cTValue *inst_tv = sj_lj_tab_getu32_fast(ents_tab, guid);
      if (inst_tv && tvistab(inst_tv)) {
        GCtab *inst = tabV(inst_tv);
        if ((const void *)tabref(inst->metatable) == g_ew_stock_es_mt) {
          static const int k_ew_ids[10] = {
            SJ_WKK_SG, SJ_WKK_BRAIN, SJ_WKK_BRAINFN, SJ_WKK_BRAIN_DIS,
            SJ_WKK_EMITTER, SJ_WKK_ON_WAKE, SJ_WKK_PUSH_EV,
            SJ_WKK_PUSH_EV_INT, SJ_WKK_EN_BRAIN, SJ_WKK_IN_LIMBO
          };
          int i, has_any = 0, has_ev = 0, no_wake = 0;
          cTValue *tv;
          for (i = 0; i < 10; i++) {
            tv = sj_lj_tab_getstr_fast(inst, g_wk_key_gstrs[k_ew_ids[i]]);
            if (tv && !tvisnil(tv)) { has_any = 1; break; }
          }
          if (!has_any) {
            tv = sj_lj_tab_getstr_fast(inst, g_wk_key_gstrs[SJ_WKK_EV_LISTENERS]);
            if (tv && tvistruecond(tv)) {
              if (!tvistab(tv) || tabref(tabV(tv)->metatable) != NULL) {
                has_ev = 1;
              } else {
                cTValue *ev = sj_lj_tab_getstr_fast(tabV(tv), g_wk_key_gstrs[SJ_WKK_ENTITYWAKE]);
                if (ev && tvistruecond(ev)) has_ev = 1;
              }
            }
          }
          if (!has_any && !has_ev) {
            tv = sj_lj_tab_getstr_fast(inst, g_wk_key_gstrs[SJ_WKK_COMPONENTS]);
            if (!tv || !tvistruecond(tv)) {
              no_wake = 1;
            } else if (tvistab(tv)) {
              const GCtab *comps = tabV(tv);
              if (tabref(comps->metatable) == NULL && sj_lj_tab_is_empty_fast(comps)) {
                no_wake = 1;
              } else {
#ifdef STARVEJIT_HAS_R12_TABLE_HELPERS
                if (L != g_pw_L) {
                  g_pw_L = L;
                  g_pw_stock_fn_ptr = NULL;
                  g_pw_class_idx_found = 0;
                  g_pw_class_idx_ref = LUA_NOREF;
                  g_pw_class_idx_ptr = NULL;
                  g_pw_str_onpw_ref = LUA_NOREF;
                  g_pw_str_comps_ref = LUA_NOREF;
                  g_pw_str_index_ref = LUA_NOREF;
                  g_pw_str_under_ref = LUA_NOREF;
                  sj_pw_mt_cache_invalidate_global();
                }
                if (!g_pw_class_idx_found && sj_flush_push_ents(L)) {
                  sj_pw_discover_class_index(L, lua_gettop(L), guid);
                  lua_pop(L, 1);
                }
                no_wake = sj_wk_check_components_table_gctab(
                    comps, g_wk_key_gstrs[SJ_WKK_ON_WAKE], g_pw_class_idx_ptr,
                    g_ew_r12_mt_ptrs, g_ew_r12_mt_states);
#endif
              }
            }
          }
          if (sj_wake_skip_clear_pending_decide(1, 1, has_any, has_ev, no_wake)) {
            TValue *sp = (TValue *)sj_lj_tab_getstr_fast(inst, g_wk_key_gstrs[SJ_WKK_SLEEP_PEND]);
            if (sp && !tvisnil(sp))
              setnilV(sp);
            return 1;
          }
          return 0;
        }
      } else {
        return 0;
      }
    }
  }

  top = lua_gettop(L);
  if (sj_flush_push_ents(L)) {
    int ents_idx = lua_gettop(L);
    int has_any = starvejit_table_has_any_nonzero_field(
        L, ents_idx, guid, k_wake_fields, 11);
    if (has_any == 0) {
      int has_ev = starvejit_table_nested_has_key(
          L, ents_idx, guid, "event_listeners", "entitywake");
      if (has_ev == 0) {
#ifdef STARVEJIT_HAS_R12_TABLE_HELPERS
        if (g_opt_empu_v2) {
          int no_wake;
          if (L != g_pw_L) {
            g_pw_L = L;
            g_pw_stock_fn_ptr = NULL;
            g_pw_class_idx_found = 0;
            g_pw_class_idx_ref = LUA_NOREF;
            g_pw_class_idx_ptr = NULL;
            g_pw_str_onpw_ref = LUA_NOREF;
            g_pw_str_comps_ref = LUA_NOREF;
            g_pw_str_index_ref = LUA_NOREF;
            g_pw_str_under_ref = LUA_NOREF;
            sj_pw_mt_cache_invalidate_global();
          }
          if (!g_pw_class_idx_found)
            sj_pw_discover_class_index(L, ents_idx, guid);
          no_wake = starvejit_check_components_no_field(
              L, ents_idx, guid, "OnEntityWake", 12u,
              g_pw_class_idx_ptr,
              g_ew_r12_mt_ptrs, g_ew_r12_mt_states, SJ_PW_MT_CACHE_SIZE - 1u);
          skip = sj_entity_wake_skip_decide(1, has_any, has_ev,
                                            (no_wake == 1) ? 1 : 0);
        } else
#endif
        {
          int comps_empty = starvejit_table_subtable_empty(
              L, ents_idx, guid, "components");
          skip = sj_entity_wake_skip_decide(1, has_any, has_ev, comps_empty);
        }
      }
    }
  }
  lua_settop(L, top);
  return skip;
}
#endif

static int sj_on_entity_wake_intercept(void *ent)
{
  const uint8_t *e = (const uint8_t *)ent;
  uint8_t *sim;
  uint8_t *sim_state;
  uint32_t guid;
  int sim_playing, is_exempt;
  uint64_t frame_elapsed_ns = 0;
  int checked_sim_exempt = 0;
  uint64_t ew_t0 = __builtin_expect(g_opt_profile_cpp && g_prof_empu.active, 0) ? sj_prof_now_ns() : 0;

  if (__builtin_expect(ew_t0 != 0, 0)) g_prof_empu.ew_calls++;
  if (!e)
    return 0;

  guid = *(const uint32_t *)(e + 0x08);
  sim  = *(uint8_t **)(e + 0xc8);
  if (!sim)
    return 0;

  /* Opt 46A: On heavy frames (>g_wake_heavy_defer_ns), check exempt tags in pure C
     and defer non-exempt entities BEFORE running the 11-field Lua probe! */
#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_JIT_FRAME_BUDGET)
  if (g_opt_flush_fast && g_wake_fifo.active &&
      g_wake_heavy_defer_ns > 0 && g_sim_update_clock_hooked) {
    sim_state = *(uint8_t **)(sim + 0xe0);
    sim_playing = (sim_state != NULL && *(const int *)(sim_state + 0x38) == 0);
    is_exempt = sj_ent_has_wake_exempt_tag(e);
    checked_sim_exempt = 1;
    if (sim_playing && !is_exempt) {
      SjFlushWakeBatch *b = g_flush_wake_batch;
      if (b && b->heavy_frame_hit) {
        frame_elapsed_ns = g_wake_heavy_defer_ns;
      } else {
        lua_State *L = *(lua_State **)(sim + 0xd8);
        if (L)
          frame_elapsed_ns = starvejit_frame_elapsed_ns(L);
        if (b && frame_elapsed_ns >= g_wake_heavy_defer_ns)
          b->heavy_frame_hit = 1;
      }
      if (sj_wake_should_predefer_heavy(1, sim_playing, is_exempt,
                                        frame_elapsed_ns,
                                        g_wake_heavy_defer_ns)) {
        int drc = sj_wake_fifo_on_wake_ex(&g_wake_fifo, sim, guid, sim_playing,
                                          is_exempt, frame_elapsed_ns,
                                          g_wake_heavy_defer_ns);
        if (__builtin_expect(ew_t0 != 0, 0)) {
          g_prof_empu.ns_ew_skip += sj_prof_now_ns() - ew_t0;
          if (drc) g_prof_empu.ew_predefer++; else g_prof_empu.ew_lua++;
        }
        return drc;
      }
    }
  }
#endif

#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_ENTITY_SKIP_PROBES)
  /* Opt 26C: Skip mathematically proven no-op OnEntityWake BEFORE exempt-tag
     check or wake budget consumption (skips 580+ inventoryitem_classified). */
  if (g_opt_event_wake_skip && sj_try_skip_on_entity_wake(sim, guid)) {
    if (g_wake_fifo.active && g_wake_fifo.map_size > 0)
      sj_wake_fifo_cancel(&g_wake_fifo, guid);
    if (__builtin_expect(ew_t0 != 0, 0)) {
      g_prof_empu.ns_ew_skip += sj_prof_now_ns() - ew_t0;
      g_prof_empu.ew_skip++;
    }
    return 1;
  }
#endif

  if (!g_wake_fifo.active) {
#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_TABLE_HELPERS)
    sj_flush_batch_invalidate_lua();
#endif
    if (__builtin_expect(ew_t0 != 0, 0)) {
      g_prof_empu.ns_ew_skip += sj_prof_now_ns() - ew_t0;
      g_prof_empu.ew_lua++;
    }
    return 0;
  }

  if (!checked_sim_exempt) {
    sim_state = *(uint8_t **)(sim + 0xe0);
    sim_playing = (sim_state != NULL && *(const int *)(sim_state + 0x38) == 0);
    is_exempt = sj_ent_has_wake_exempt_tag(e);
#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_JIT_FRAME_BUDGET)
    if (g_wake_heavy_defer_ns > 0 && g_sim_update_clock_hooked &&
        sim_playing && !is_exempt) {
      lua_State *L = *(lua_State **)(sim + 0xd8);
      if (L)
        frame_elapsed_ns = starvejit_frame_elapsed_ns(L);
    }
#endif
  }

  {
    int defer = sj_wake_fifo_on_wake_ex(&g_wake_fifo, sim, guid, sim_playing,
                                        is_exempt, frame_elapsed_ns,
                                        g_wake_heavy_defer_ns);
#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_TABLE_HELPERS)
    if (!defer)
      sj_flush_batch_invalidate_lua();
#endif
    if (__builtin_expect(ew_t0 != 0, 0)) {
      g_prof_empu.ns_ew_skip += sj_prof_now_ns() - ew_t0;
      if (defer) g_prof_empu.ew_defer++; else g_prof_empu.ew_lua++;
    }
    return defer;
  }
}

#ifndef STARVEJIT_OPT_UNIT_TEST
static uint64_t sj_monotonic_ns(void)
{
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static void sj_wake_fifo_drain_live(void *mgr, uint8_t *sim)
{
  typedef void (*sim_call_lua_fn)(void *sim, int nargs, int nres);
  uint64_t start_ns = sj_monotonic_ns();
  const uint64_t max_ns = 3000000ULL; /* 3 ms soft drain-loop guard */
  int drained = 0;

  while (g_wake_fifo.active &&
         g_wake_fifo.owner_sim == sim &&
         g_wake_fifo.map_size > 0 &&
         g_wake_fifo.wakes_this_frame < g_wake_fifo.budget) {
    uint32_t guid = 0;
    uint8_t *ent;
    lua_State *L = *(lua_State **)(sim + 0xd8);

    if (!L)
      break;

    if (drained > 0) {
      uint64_t drain_elapsed = sj_monotonic_ns() - start_ns;
      uint64_t frame_elapsed = 0;
#ifdef STARVEJIT_HAS_JIT_FRAME_BUDGET
      if (g_wake_drain_frame_cap_ns > 0 && g_sim_update_clock_hooked)
        frame_elapsed = starvejit_frame_elapsed_ns(L);
#endif
      if (sj_wake_drain_should_stop(drained, drain_elapsed, max_ns,
                                    frame_elapsed, g_wake_drain_frame_cap_ns)) {
        g_wake_fifo.wakes_this_frame = g_wake_fifo.budget;
        break;
      }
    }

    if (!sj_wake_fifo_pop(&g_wake_fifo, &guid))
      break;

    ent = (uint8_t *)sj_get_entity_by_guid(mgr, guid);
    if (!ent)
      continue;
    if (ent[0x1ac] != 0 || *(uint8_t **)(ent + 0xc8) != sim)
      continue;

#ifdef STARVEJIT_HAS_ENTITY_SKIP_PROBES
    /* Opt 46A: If pre-deferred on a heavy frame, still skip no-op wakes on drain
       so they never consume wake budget or invoke Lua. */
    if (g_opt_flush_fast && g_opt_event_wake_skip &&
        sj_try_skip_on_entity_wake(sim, guid))
      continue;
#endif

    g_wake_fifo.wakes_this_frame++;
    drained++;

    lua_getfield(L, LUA_GLOBALSINDEX, "OnEntityWake");
    lua_pushnumber(L, (lua_Number)guid);
    ((sim_call_lua_fn)(g_opt_pie + DST_OFF_SIM_CALL_LUA))(sim, 1, 0);
  }
}
#endif

static void sj_em_wall_update_hook(void *mgr, float dt)
{
  if (g_wake_fifo.active && mgr) {
    uint8_t *m = (uint8_t *)mgr;
    uint8_t *sim = *(uint8_t **)(m + 0x10);
    sj_wake_fifo_on_frame_begin(&g_wake_fifo, sim);
#ifndef STARVEJIT_OPT_UNIT_TEST
    if (sim && g_wake_fifo.map_size > 0 && g_wake_fifo.owner_sim == sim) {
      uint8_t *sim_state = *(uint8_t **)(sim + 0xe0);
      int sim_playing = (sim_state != NULL && *(const int *)(sim_state + 0x38) == 0);
      if (sim_playing)
        sj_wake_fifo_drain_live(mgr, sim);
    }
#endif
  }
  g_orig_em_wall_update(mgr, dt);
}

static int install_opt_wake_pace(int budget)
{
  /* 0x1aa6e9: pop rbx; pop rbp; pop r12; ret (5B) */
  static const uint8_t p_ret[5] = {
    0x5b,0x5d,0x41,0x5c,0xc3
  };
  /* 0x1aa750: lea rdx, [rip+0x29e6f9] ("OnEntitySleep"); jmp 0x1aa78e (9B) */
  static const uint8_t p_sleep[9] = {
    0x48,0x8d,0x15,0xf9,0xe6,0x29,0x00, 0xeb,0x35
  };
  /* 0x1aa787: lea rdx, [rip+0x29e6d0] ("OnEntityWake"); ...; call lua_getfield (31B) */
  static const uint8_t p_wake[31] = {
    0x48,0x8d,0x15,0xd0,0xe6,0x29,0x00,
    0x48,0x8b,0x83,0xc8,0x00,0x00,0x00,
    0xbe,0xee,0xd8,0xff,0xff,
    0x48,0x8b,0xb8,0xd8,0x00,0x00,0x00,
    0xe8,0x7a,0x64,0x27,0x00
  };
  /* 0x1b7300: endbr64; push r15 (2B); mov ecx, 0x151 (5B) -> 7B stolen after endbr64 */
  static const uint8_t p_wall[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57, 0xb9,0x51,0x01,0x00,0x00, 0x48,0x8d,0x15,0x8e,0x21
  };
  static const uint8_t p_clear[12] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54
  };
  static const char *const k_exempt[6] = {
    "player", "CLASSIFIED", "FX", "INLIMBO", "NOCLICK", "world"
  };
  uint8_t *st_sleep, *st_wake;
  uintptr_t fn_sleep  = (uintptr_t)sj_on_entity_sleep_intercept;
  uintptr_t fn_wake   = (uintptr_t)sj_on_entity_wake_intercept;
  uintptr_t str_sleep = g_opt_pie + DST_OFF_STR_ON_ENTITY_SLEEP;
  uintptr_t str_wake  = g_opt_pie + DST_OFF_STR_ON_ENTITY_WAKE;
  intptr_t rel_sleep_tail, rel_wake_ret, rel_wake_tail;
  int32_t r32_sleep_tail, r32_wake_ret, r32_wake_tail;
  void *orig_wall = NULL;
  int i;

  if (budget <= 0) return 0;

  /* Verify all target sites before patching anything. */
  if (!opt_verify_bytes(DST_OFF_ENT_SETSLEEP_RET, p_ret, sizeof(p_ret), "ent_setsleep_ret") ||
      !opt_verify_bytes(DST_OFF_ENT_SLEEP_BRANCH, p_sleep, sizeof(p_sleep), "ent_sleep_branch") ||
      !opt_verify_bytes(DST_OFF_ENT_WAKE_BRANCH, p_wake, sizeof(p_wake), "ent_wake_branch") ||
      !opt_verify_bytes(DST_OFF_EM_WALL_UPDATE, p_wall, sizeof(p_wall), "em_wall_update") ||
      (!g_em_clear_hooked &&
       !opt_verify_bytes(DST_OFF_EM_CLEAR, p_clear, sizeof(p_clear), "em_clear")))
    return 0;
  if (!g_em_dtor_hooked &&
      (!opt_verify_vtable_slot(DST_OFF_EM_VTBL + 0x00, DST_OFF_EM_DTOR, "em_dtor") ||
       !opt_verify_vtable_slot(DST_OFF_EM_VTBL + 0x08, DST_OFF_EM_DEL_DTOR, "em_del_dtor")))
    return 0;

  st_sleep = opt_tramp_alloc(48);
  st_wake  = opt_tramp_alloc(48);
  if (!st_sleep || !st_wake)
    return 0;

  /* Sleep-cancel + Opt 54A no-op skip stub (38 bytes):
       mov rdi, rbx
       movabs rax, sj_on_entity_sleep_intercept
       call rax
       test eax, eax
       jnz 0x1aa6e9 (pop rbx; pop rbp; pop r12; ret)
       movabs rdx, g_opt_pie + 0x448e50 ("OnEntitySleep")
       jmp 0x1aa78e */
  {
    intptr_t rel_sleep_ret = (intptr_t)((g_opt_pie + DST_OFF_ENT_SETSLEEP_RET) - (uintptr_t)(st_sleep + 23));
    int32_t r32_sleep_ret;
    rel_sleep_tail = (intptr_t)((g_opt_pie + DST_OFF_ENT_LUA_CALL_TAIL) - (uintptr_t)(st_sleep + 38));
    /* Wake-pace stub (38 bytes):
         mov rdi, rbx
         movabs rax, sj_on_entity_wake_intercept
         call rax
         test eax, eax
         jnz 0x1aa6e9 (pop rbx; pop rbp; pop r12; ret)
         movabs rdx, g_opt_pie + 0x448e5e ("OnEntityWake")
         jmp 0x1aa78e */
    rel_wake_ret  = (intptr_t)((g_opt_pie + DST_OFF_ENT_SETSLEEP_RET)  - (uintptr_t)(st_wake + 23));
    rel_wake_tail = (intptr_t)((g_opt_pie + DST_OFF_ENT_LUA_CALL_TAIL) - (uintptr_t)(st_wake + 38));
    if (rel_sleep_ret  < INT32_MIN || rel_sleep_ret  > INT32_MAX ||
        rel_sleep_tail < INT32_MIN || rel_sleep_tail > INT32_MAX ||
        rel_wake_ret   < INT32_MIN || rel_wake_ret   > INT32_MAX ||
        rel_wake_tail  < INT32_MIN || rel_wake_tail  > INT32_MAX)
      return 0;
    r32_sleep_ret  = (int32_t)rel_sleep_ret;
    r32_sleep_tail = (int32_t)rel_sleep_tail;
    r32_wake_ret   = (int32_t)rel_wake_ret;
    r32_wake_tail  = (int32_t)rel_wake_tail;

    memset(st_sleep, 0x90, 48);
    st_sleep[0]  = 0x48; st_sleep[1]  = 0x89; st_sleep[2]  = 0xdf;
    st_sleep[3]  = 0x48; st_sleep[4]  = 0xb8;
    memcpy(st_sleep + 5, &fn_sleep, sizeof(fn_sleep));
    st_sleep[13] = 0xff; st_sleep[14] = 0xd0;
    st_sleep[15] = 0x85; st_sleep[16] = 0xc0;
    st_sleep[17] = 0x0f; st_sleep[18] = 0x85;
    memcpy(st_sleep + 19, &r32_sleep_ret, sizeof(r32_sleep_ret));
    st_sleep[23] = 0x48; st_sleep[24] = 0xba;
    memcpy(st_sleep + 25, &str_sleep, sizeof(str_sleep));
    st_sleep[33] = 0xe9;
    memcpy(st_sleep + 34, &r32_sleep_tail, sizeof(r32_sleep_tail));
  }

  memset(st_wake, 0x90, 48);
  st_wake[0]  = 0x48; st_wake[1]  = 0x89; st_wake[2]  = 0xdf;
  st_wake[3]  = 0x48; st_wake[4]  = 0xb8;
  memcpy(st_wake + 5, &fn_wake, sizeof(fn_wake));
  st_wake[13] = 0xff; st_wake[14] = 0xd0;
  st_wake[15] = 0x85; st_wake[16] = 0xc0;
  st_wake[17] = 0x0f; st_wake[18] = 0x85;
  memcpy(st_wake + 19, &r32_wake_ret, sizeof(r32_wake_ret));
  st_wake[23] = 0x48; st_wake[24] = 0xba;
  memcpy(st_wake + 25, &str_wake, sizeof(str_wake));
  st_wake[33] = 0xe9;
  memcpy(st_wake + 34, &r32_wake_tail, sizeof(r32_wake_tail));

  for (i = 0; i < 6; i++)
    g_wake_exempt_hashes[i] = sj_dst_string_hash(k_exempt[i], strlen(k_exempt[i]));

  sj_wake_fifo_init(&g_wake_fifo, budget);

  if (!ensure_em_dtor_hooked() ||
      !ensure_em_clear_hooked() ||
      !opt_install_callorig(DST_OFF_EM_WALL_UPDATE, p_wall, 7,
                            (void *)sj_em_wall_update_hook, &orig_wall,
                            "em_wall_update") ||
      !opt_patch_mid_jmp(DST_OFF_ENT_SLEEP_BRANCH, p_sleep, sizeof(p_sleep),
                         st_sleep, 9, "ent_sleep_cancel") ||
      !opt_patch_mid_jmp(DST_OFF_ENT_WAKE_BRANCH, p_wake, sizeof(p_wake),
                         st_wake, 7, "ent_wake_pace")) {
    g_wake_fifo.active = 0;
    return 0;
  }

  g_orig_em_wall_update = (em_wall_update_fn)orig_wall;
  g_wake_branch_hooked = 1;
  return 1;
}

/* =========================================================================
** Opt 21: Bullet Physics Overhaul (21A, 21B, 21C, 21D)
** ========================================================================= */

typedef void (*bt_algo_dtor_fn)(void *algo);
typedef void (*bt_algo_process_fn)(void *algo, const void *body0Wrap,
                                   const void *body1Wrap,
                                   const void *dispatchInfo, void *resultOut);
typedef void (*bt_algo_get_manifolds_fn)(void *algo, void *manifoldArray);
typedef void (*bt_upd_single_aabb_fn)(void *world, void *colObj);

static bt_algo_dtor_fn          g_orig_bt_cc_dtor          = NULL;
static bt_algo_dtor_fn          g_orig_bt_cc_del_dtor      = NULL;
static bt_algo_process_fn       g_orig_bt_cc_process       = NULL;
static bt_algo_get_manifolds_fn g_orig_bt_cc_get_manifolds = NULL;

static bt_algo_dtor_fn          g_orig_bt_comp_dtor          = NULL;
static bt_algo_dtor_fn          g_orig_bt_comp_del_dtor      = NULL;
static bt_algo_process_fn       g_orig_bt_comp_process       = NULL;
static bt_algo_get_manifolds_fn g_orig_bt_comp_get_manifolds = NULL;

static bt_upd_single_aabb_fn    g_orig_bt_upd_single_aabb  = NULL;

/* Pure analytical closest-point contact between two 3D capsules/spheres.
   c0, u0 (unit axis), h0 (half-height; 0 for sphere), r0 (outer radius).
   normalOnB points from body1 (B) toward body0 (A); pointOnB lies on B. */
SJ_OPT_API void sj_bt_capsule_capsule_contact(const float c0[3], const float u0[3],
                                              float h0, float r0,
                                              const float c1[3], const float u1[3],
                                              float h1, float r1,
                                              float normalOnB[3], float pointOnB[3],
                                              float *out_depth)
{
  float p0[3], p1[3];

  if (h0 <= 0.0f && h1 <= 0.0f) {
    /* Sphere vs Sphere */
    p0[0] = c0[0]; p0[1] = c0[1]; p0[2] = c0[2];
    p1[0] = c1[0]; p1[1] = c1[1]; p1[2] = c1[2];
  } else if (u0[0] == 0.0f && u0[2] == 0.0f && u1[0] == 0.0f && u1[2] == 0.0f &&
             fabsf(u0[1]) > 0.99999f && fabsf(u1[1]) > 0.99999f) {
    /* Fast-path: vertical parallel Y-capsules (99.9% of DST server entities). */
    float a0 = c0[1] - h0, b0 = c0[1] + h0;
    float a1 = c1[1] - h1, b1 = c1[1] + h1;
    float y0, y1;
    if (b0 < a1) {
      y0 = b0; y1 = a1;
    } else if (b1 < a0) {
      y0 = a0; y1 = b1;
    } else {
      float lo = (a0 > a1) ? a0 : a1;
      float hi = (b0 < b1) ? b0 : b1;
      y0 = y1 = 0.5f * (lo + hi);
    }
    p0[0] = c0[0]; p0[1] = y0; p0[2] = c0[2];
    p1[0] = c1[0]; p1[1] = y1; p1[2] = c1[2];
  } else {
    /* General 3D segment-segment closest points (Ericson RTCD 5.1.9).
       Segment 0: [c0 - h0*u0, c0 + h0*u0], parameter s in [-h0, +h0].
       Segment 1: [c1 - h1*u1, c1 + h1*u1], parameter t in [-h1, +h1]. */
    float rx = c0[0] - c1[0];
    float ry = c0[1] - c1[1];
    float rz = c0[2] - c1[2];
    float b = u0[0]*u1[0] + u0[1]*u1[1] + u0[2]*u1[2];
    float c = u0[0]*rx + u0[1]*ry + u0[2]*rz;
    float f = u1[0]*rx + u1[1]*ry + u1[2]*rz;
    float s = 0.0f, t = 0.0f;

    if (h0 <= 0.0f) {
      s = 0.0f;
      t = f;
      if (t < -h1) t = -h1;
      else if (t > h1) t = h1;
    } else if (h1 <= 0.0f) {
      t = 0.0f;
      s = -c;
      if (s < -h0) s = -h0;
      else if (s > h0) s = h0;
    } else {
      float denom = 1.0f - b * b;
      if (denom > 1e-6f) {
        s = (b * f - c) / denom;
        if (s < -h0) s = -h0;
        else if (s > h0) s = h0;
      } else {
        /* Nearly parallel: pick midpoint of projected overlap on segment 0. */
        float q_lo = -c - fabsf(b) * h1;
        float q_hi = -c + fabsf(b) * h1;
        if (q_lo < -h0) q_lo = -h0;
        if (q_hi > h0)  q_hi = h0;
        s = (q_lo <= q_hi) ? (0.5f * (q_lo + q_hi)) : ((q_lo > h0) ? h0 : -h0);
      }
      t = b * s + f;
      if (t < -h1) {
        t = -h1;
        s = -b * h1 - c;
        if (s < -h0) s = -h0;
        else if (s > h0) s = h0;
      } else if (t > h1) {
        t = h1;
        s = b * h1 - c;
        if (s < -h0) s = -h0;
        else if (s > h0) s = h0;
      }
    }
    p0[0] = c0[0] + s * u0[0];
    p0[1] = c0[1] + s * u0[1];
    p0[2] = c0[2] + s * u0[2];
    p1[0] = c1[0] + t * u1[0];
    p1[1] = c1[1] + t * u1[1];
    p1[2] = c1[2] + t * u1[2];
  }

  {
    float dx = p0[0] - p1[0];
    float dy = p0[1] - p1[1];
    float dz = p0[2] - p1[2];
    float dist_sq = dx*dx + dy*dy + dz*dz;
    float dist = sqrtf(dist_sq);
    float nx, ny, nz;

    if (dist > 1e-6f) {
      float inv = 1.0f / dist;
      nx = dx * inv;
      ny = dy * inv;
      nz = dz * inv;
    } else {
      /* Matches Bullet btSphereSphereCollisionAlgorithm fallback (1, 0, 0). */
      nx = 1.0f; ny = 0.0f; nz = 0.0f;
    }
    normalOnB[0] = nx;
    normalOnB[1] = ny;
    normalOnB[2] = nz;
    pointOnB[0] = p1[0] + nx * r1;
    pointOnB[1] = p1[1] + ny * r1;
    pointOnB[2] = p1[2] + nz * r1;
    *out_depth = dist - (r0 + r1);
  }
}

/* Pure analytical contact between Capsule/Sphere and StaticPlane (dot(N, X) = planeD).
   If is_swapped == 0: body0 = Capsule/Sphere, body1 = Plane (normalOnB = +N).
   If is_swapped != 0: body0 = Plane, body1 = Capsule/Sphere (normalOnB = -N). */
SJ_OPT_API void sj_bt_capsule_plane_contact(const float c[3], const float u[3],
                                            float h, float r,
                                            const float planeN[3], float planeD,
                                            int is_swapped,
                                            float normalOnB[3], float pointOnB[3],
                                            float *out_depth)
{
  float pe[3];
  float signed_dist;

  if (h > 0.0f) {
    float un = u[0]*planeN[0] + u[1]*planeN[1] + u[2]*planeN[2];
    float sign = (un >= 0.0f) ? -h : h;
    pe[0] = c[0] + sign * u[0];
    pe[1] = c[1] + sign * u[1];
    pe[2] = c[2] + sign * u[2];
  } else {
    pe[0] = c[0]; pe[1] = c[1]; pe[2] = c[2];
  }

  signed_dist = (pe[0]*planeN[0] + pe[1]*planeN[1] + pe[2]*planeN[2]) - planeD;
  *out_depth = signed_dist - r;

  if (!is_swapped) {
    normalOnB[0] = planeN[0];
    normalOnB[1] = planeN[1];
    normalOnB[2] = planeN[2];
    pointOnB[0] = pe[0] - signed_dist * planeN[0];
    pointOnB[1] = pe[1] - signed_dist * planeN[1];
    pointOnB[2] = pe[2] - signed_dist * planeN[2];
  } else {
    normalOnB[0] = -planeN[0];
    normalOnB[1] = -planeN[1];
    normalOnB[2] = -planeN[2];
    pointOnB[0] = pe[0] - r * planeN[0];
    pointOnB[1] = pe[1] - r * planeN[1];
    pointOnB[2] = pe[2] - r * planeN[2];
  }
}

/* Compute world center and world Y-axis of (parentTr * childTr).
   Bullet btTransform layout: 3 rows of 4 floats (basis 0..11) + origin (12..15). */
static inline void sj_bt_compose_center_yaxis(const float *pTr, const float *cTr,
                                              float out_center[3], float out_yaxis[3])
{
  /* center = pR * cT + pT */
  float cx = cTr[12], cy = cTr[13], cz = cTr[14];
  out_center[0] = pTr[0]*cx + pTr[1]*cy + pTr[2]*cz + pTr[12];
  out_center[1] = pTr[4]*cx + pTr[5]*cy + pTr[6]*cz + pTr[13];
  out_center[2] = pTr[8]*cx + pTr[9]*cy + pTr[10]*cz + pTr[14];

  /* yaxis = pR * (cR * (0,1,0)) = pR * (cTr[1], cTr[5], cTr[9]) */
  float ux = cTr[1], uy = cTr[5], uz = cTr[9];
  out_yaxis[0] = pTr[0]*ux + pTr[1]*uy + pTr[2]*uz;
  out_yaxis[1] = pTr[4]*ux + pTr[5]*uy + pTr[6]*uz;
  out_yaxis[2] = pTr[8]*ux + pTr[9]*uy + pTr[10]*uz;
}

static inline int sj_bt_extract_single_cap_or_sphere(const uint8_t *comp_shape,
                                                     const float *parent_tr,
                                                     float out_c[3], float out_u[3],
                                                     float *out_h, float *out_r)
{
  const uint8_t *child;
  const uint8_t *cs;
  int stype;
  const float *scale, *dims;

  if (*(const int *)(comp_shape + 0x08) != 31) /* COMPOUND_SHAPE_PROXYTYPE */
    return 0;
  if (*(const int *)(comp_shape + 0x1c) != 1)  /* m_children.m_size == 1 */
    return 0;
  child = *(const uint8_t *const *)(comp_shape + 0x28);
  if (!child) return 0;
  cs = *(const uint8_t *const *)(child + 0x40);
  if (!cs) return 0;
  stype = *(const int *)(cs + 0x08);
  if (stype != 8 && stype != 10) /* SPHERE=8, CAPSULE=10 */
    return 0;
  if (stype == 10 && *(const int *)(cs + 0x40) != 1) /* Y-capsule only */
    return 0;
  scale = (const float *)(cs + 0x18);
  if (scale[0] != 1.0f || scale[1] != 1.0f || scale[2] != 1.0f)
    return 0;

  dims = (const float *)(cs + 0x28);
  sj_bt_compose_center_yaxis(parent_tr, (const float *)child, out_c, out_u);
  *out_r = dims[0];
  *out_h = (stype == 10) ? dims[1] : 0.0f;
  return 1;
}

static void sj_bt_release_owned_manifold(uint8_t *algo)
{
  typedef void (*disp_release_fn)(void *disp, void *manifold);
  if (algo[0x40] != 0) {
    void *m = *(void **)(algo + 0x38);
    algo[0x40] = 0;
    *(void **)(algo + 0x38) = NULL;
    if (m) {
      void *disp = *(void **)(algo + 0x08);
      if (disp) {
        void *const *vtbl = *(void *const *const *)disp;
        ((disp_release_fn)vtbl[0x20 / sizeof(void *)])(disp, m);
      }
    }
  }
}

static void sj_bt_manifold_array_push(void *manifoldArray, void *m)
{
  typedef void *(*bt_alloc_fn)(size_t sz, int align);
  typedef void  (*bt_free_fn)(void *ptr);
  uint8_t *arr = (uint8_t *)manifoldArray;
  int sz = *(int *)(arr + 0x04);
  int cap = *(int *)(arr + 0x08);
  void **data = *(void ***)(arr + 0x10);

  if (sz >= cap) {
    int new_cap = (cap > 0) ? (cap * 2) : 4;
    void **ndata = (void **)((bt_alloc_fn)(g_opt_pie + DST_OFF_BT_ALIGNED_ALLOC))(
        (size_t)new_cap * sizeof(void *), 16);
    if (!ndata) return;
    if (sz > 0 && data)
      memcpy(ndata, data, (size_t)sz * sizeof(void *));
    if (data && arr[0x18] != 0)
      ((bt_free_fn)(g_opt_pie + DST_OFF_BT_ALIGNED_FREE))(data);
    *(void ***)(arr + 0x10) = ndata;
    *(int *)(arr + 0x08) = new_cap;
    arr[0x18] = 1;
    data = ndata;
  }
  data[sz] = m;
  *(int *)(arr + 0x04) = sz + 1;
}

static void sj_bt_emit_contact_and_refresh(uint8_t *algo,
                                           const uint8_t *body0Wrap,
                                           const uint8_t *body1Wrap,
                                           uint8_t *resultOut,
                                           const float normalOnB[3],
                                           const float pointOnB[3],
                                           float depth, float skip_thresh)
{
  typedef void *(*disp_new_manifold_fn)(void *disp, const void *b0, const void *b1);
  typedef void  (*add_contact_fn)(void *res, const float *n, const float *p, float d);
  typedef void  (*refresh_fn)(void *manifold, const void *trA, const void *trB);
  void *m = *(void **)(algo + 0x38);
  float n4[4], p4[4];

  if (!m) {
    if (depth > skip_thresh)
      return;
    {
      void *disp = *(void **)(algo + 0x08);
      void *const *dvtbl = *(void *const *const *)disp;
      const void *obj0 = *(const void *const *)(body0Wrap + 0x10);
      const void *obj1 = *(const void *const *)(body1Wrap + 0x10);
      m = ((disp_new_manifold_fn)dvtbl[0x18 / sizeof(void *)])(disp, obj0, obj1);
      if (!m) return;
      *(void **)(algo + 0x38) = m;
      algo[0x40] = 1;
    }
  }

  *(void **)(resultOut + 0x08) = m;
  *(int *)(resultOut + 0x20) = -1;
  *(int *)(resultOut + 0x24) = -1;
  *(int *)(resultOut + 0x28) = 0;
  *(int *)(resultOut + 0x2c) = 0;

  n4[0] = normalOnB[0]; n4[1] = normalOnB[1]; n4[2] = normalOnB[2]; n4[3] = 0.0f;
  p4[0] = pointOnB[0];  p4[1] = pointOnB[1];  p4[2] = pointOnB[2];  p4[3] = 0.0f;
  {
    void *const *rvtbl = *(void *const *const *)resultOut;
    ((add_contact_fn)rvtbl[0x20 / sizeof(void *)])(resultOut, n4, p4, depth);
  }

  if (algo[0x40] != 0 && *(const int *)((const uint8_t *)m + 0x318) > 0) {
    const uint8_t *w0 = *(const uint8_t *const *)(resultOut + 0x10);
    const uint8_t *w1 = *(const uint8_t *const *)(resultOut + 0x18);
    const uint8_t *o0 = *(const uint8_t *const *)(w0 + 0x10);
    const uint8_t *o1 = *(const uint8_t *const *)(w1 + 0x10);
    const void *trA = (*(const void *const *)((const uint8_t *)m + 0x308) == (const void *)o0)
                          ? (const void *)(o0 + 0x08)
                          : (const void *)(o1 + 0x08);
    const void *trB = (*(const void *const *)((const uint8_t *)m + 0x308) == (const void *)o0)
                          ? (const void *)(o1 + 0x08)
                          : (const void *)(o0 + 0x08);
    ((refresh_fn)(g_opt_pie + DST_OFF_BT_MANIFOLD_REFRESH))(m, trA, trB);
  }
}

/* Opt 21A hooks on btCompoundCompoundCollisionAlgorithm */
static void sj_bt_cc_dtor_hook(void *algo)
{
  sj_bt_release_owned_manifold((uint8_t *)algo);
  g_orig_bt_cc_dtor(algo);
}

static void sj_bt_cc_del_dtor_hook(void *algo)
{
  sj_bt_release_owned_manifold((uint8_t *)algo);
  g_orig_bt_cc_del_dtor(algo);
}

static void sj_bt_cc_get_manifolds_hook(void *algo, void *manifoldArray)
{
  uint8_t *a = (uint8_t *)algo;
  if (a[0x40] != 0 && *(void **)(a + 0x38) != NULL)
    sj_bt_manifold_array_push(manifoldArray, *(void **)(a + 0x38));
  g_orig_bt_cc_get_manifolds(algo, manifoldArray);
}

static int g_opt_spawn_bullet_dbvt = 0;

SJ_OPT_API int sj_bt_compound_needs_dbvt(const void *compound_shape)
{
  const uint8_t *s = (const uint8_t *)compound_shape;
  if (!s) return 0;
  return (*(void *const *)(s + 0x58) == NULL) ? 1 : 0;
}

/* Lazy on-demand btDbvt construction when Opt 28A skips btDbvt in SetShape
   and a Compound-vs-Compound pair later falls through to stock 0x3c7d70. */
static void sj_bt_compound_ensure_dbvt(uint8_t *shape)
{
  typedef void *(*bt_alloc_fn)(size_t sz, int align);
  typedef void (*bt_dbvt_ctor_fn)(void *dbvt);
  typedef void *(*bt_dbvt_ins_fn)(void *dbvt, const float vol[8], void *data);
  typedef void (*bt_get_aabb_fn)(const void *sh, const float *tr,
                                 float *aabbMin, float *aabbMax);
  void *dbvt;
  int32_t i, n;
  uint8_t *children;

  if (!shape || *(void **)(shape + 0x58) != NULL)
    return;

  dbvt = ((bt_alloc_fn)(g_opt_pie + DST_OFF_BT_ALIGNED_ALLOC))(0x60u, 16);
  if (!dbvt) return;
  ((bt_dbvt_ctor_fn)(g_opt_pie + DST_OFF_BT_DBVT_CTOR))(dbvt);
  *(void **)(shape + 0x58) = dbvt;

  n = *(const int32_t *)(shape + 0x1c);
  children = *(uint8_t **)(shape + 0x28);
  if (n <= 0 || !children)
    return;

  for (i = 0; i < n; i++) {
    uint8_t *child = children + (size_t)i * 0x58u;
    const void *child_shape = *(const void *const *)(child + 0x40);
    float vol[8];
    if (!child_shape) continue;
    {
      bt_get_aabb_fn get_aabb =
          (bt_get_aabb_fn)(*(void *const *const *)child_shape)[2];
      get_aabb(child_shape, (const float *)child, &vol[0], &vol[4]);
    }
    *(void **)(child + 0x50) =
        ((bt_dbvt_ins_fn)(g_opt_pie + DST_OFF_BT_DBVT_INSERT))(
            dbvt, vol, (void *)(intptr_t)i);
  }
}

static int g_bt_cc_rem_children_ok = 0;

SJ_OPT_API int sj_bt_cc_cache_can_recover(int cache_size, int rem_children_ok,
                                          int sh0_single, int sh1_single)
{
  if (!sh0_single || !sh1_single)
    return 0;
  if (cache_size == 0)
    return 1;
  if (cache_size > 0 && rem_children_ok)
    return 2;
  return 0;
}

static void sj_bt_cc_process_hook(void *algo, const void *body0Wrap,
                                  const void *body1Wrap,
                                  const void *dispatchInfo, void *resultOut)
{
  typedef void (*bt_cc_rem_children_fn)(void *algo);
  uint8_t *a = (uint8_t *)algo;
  const uint8_t *w0 = (const uint8_t *)body0Wrap;
  const uint8_t *w1 = (const uint8_t *)body1Wrap;
  const uint8_t *s0 = *(const uint8_t *const *)(w0 + 0x08);
  const uint8_t *s1 = *(const uint8_t *const *)(w1 + 0x08);
  const uint8_t *cache = *(const uint8_t *const *)(a + 0x10);
  float c0[3], u0[3], h0, r0, c1[3], u1[3], h1, r1;

  if (s0 && s1 && cache &&
      sj_bt_extract_single_cap_or_sphere(s0, *(const float *const *)(w0 + 0x18), c0, u0, &h0, &r0) &&
      sj_bt_extract_single_cap_or_sphere(s1, *(const float *const *)(w1 + 0x18), c1, u1, &h1, &r1)) {
    int csz = *(const int *)(cache + 0x0c);
    int rec = sj_bt_cc_cache_can_recover(csz, g_bt_cc_rem_children_ok, 1, 1);
    if (rec == 2) {
      /* Opt 48A: Clear stale child algorithm(s) & their manifolds via
         btCompoundCompoundCollisionAlgorithm::removeChildAlgorithms (0x3c7c70)
         so 1-child Capsule/Sphere pairs never stay permanently disqualified! */
      ((bt_cc_rem_children_fn)(g_opt_pie + DST_OFF_BT_CC_REMOVE_CHILDREN))(a);
      csz = *(const int *)(cache + 0x0c);
    }
    if (csz == 0) {
      float normalOnB[3], pointOnB[3], depth;
      *(int *)(a + 0x44) = *(const int *)(s0 + 0x60);
      *(int *)(a + 0x48) = *(const int *)(s1 + 0x60);
      sj_bt_capsule_capsule_contact(c0, u0, h0, r0, c1, u1, h1, r1,
                                    normalOnB, pointOnB, &depth);
      sj_bt_emit_contact_and_refresh(a, w0, w1, (uint8_t *)resultOut,
                                     normalOnB, pointOnB, depth,
                                     (r0 + r1) * 0.05f + 0.05f);
      return;
    }
  }

  sj_bt_release_owned_manifold(a);
  if (g_opt_spawn_bullet_dbvt) {
    if (sj_bt_compound_needs_dbvt(s0))
      sj_bt_compound_ensure_dbvt((uint8_t *)(uintptr_t)s0);
    if (sj_bt_compound_needs_dbvt(s1))
      sj_bt_compound_ensure_dbvt((uint8_t *)(uintptr_t)s1);
  }
  g_orig_bt_cc_process(algo, body0Wrap, body1Wrap, dispatchInfo, resultOut);
}

/* Opt 21B hooks on btCompoundCollisionAlgorithm (Capsule/Sphere vs StaticPlane) */
static void sj_bt_comp_dtor_hook(void *algo)
{
  sj_bt_release_owned_manifold((uint8_t *)algo);
  g_orig_bt_comp_dtor(algo);
}

static void sj_bt_comp_del_dtor_hook(void *algo)
{
  sj_bt_release_owned_manifold((uint8_t *)algo);
  g_orig_bt_comp_del_dtor(algo);
}

static void sj_bt_comp_get_manifolds_hook(void *algo, void *manifoldArray)
{
  uint8_t *a = (uint8_t *)algo;
  if (a[0x40] != 0 && *(void **)(a + 0x38) != NULL)
    sj_bt_manifold_array_push(manifoldArray, *(void **)(a + 0x38));
  g_orig_bt_comp_get_manifolds(algo, manifoldArray);
}

static void sj_bt_comp_process_hook(void *algo, const void *body0Wrap,
                                    const void *body1Wrap,
                                    const void *dispatchInfo, void *resultOut)
{
  uint8_t *a = (uint8_t *)algo;
  const uint8_t *w0 = (const uint8_t *)body0Wrap;
  const uint8_t *w1 = (const uint8_t *)body1Wrap;
  int swapped = (a[0x30] != 0);
  const uint8_t *compWrap  = swapped ? w1 : w0;
  const uint8_t *otherWrap = swapped ? w0 : w1;
  const uint8_t *compShape = *(const uint8_t *const *)(compWrap + 0x08);
  const uint8_t *otherShape = *(const uint8_t *const *)(otherWrap + 0x08);
  float c[3], u[3], h, r;

  if (compShape && otherShape &&
      *(const int *)(otherShape + 0x08) == 28 && /* STATIC_PLANE_PROXYTYPE */
      *(const int *)(compShape + 0x60) == *(const int *)(a + 0x44) &&
      sj_bt_extract_single_cap_or_sphere(compShape, *(const float *const *)(compWrap + 0x18),
                                         c, u, &h, &r)) {
    const float *pTr = *(const float *const *)(otherWrap + 0x18);
    float lnx = *(const float *)(otherShape + 0x3c);
    float lny = *(const float *)(otherShape + 0x40);
    float lnz = *(const float *)(otherShape + 0x44);
    float lconst = *(const float *)(otherShape + 0x4c);
    float wn[3], wd;
    float normalOnB[3], pointOnB[3], depth;

    wn[0] = pTr[0]*lnx + pTr[1]*lny + pTr[2]*lnz;
    wn[1] = pTr[4]*lnx + pTr[5]*lny + pTr[6]*lnz;
    wn[2] = pTr[8]*lnx + pTr[9]*lny + pTr[10]*lnz;
    wd = (wn[0]*pTr[12] + wn[1]*pTr[13] + wn[2]*pTr[14]) + lconst;

    sj_bt_capsule_plane_contact(c, u, h, r, wn, wd, swapped,
                                normalOnB, pointOnB, &depth);
    sj_bt_emit_contact_and_refresh(a, w0, w1, (uint8_t *)resultOut,
                                   normalOnB, pointOnB, depth,
                                   r * 0.05f + 0.05f);
    return;
  }

  sj_bt_release_owned_manifold(a);
  g_orig_bt_comp_process(algo, body0Wrap, body1Wrap, dispatchInfo, resultOut);
}

/* Opt 21C: SSE2 btDbvtBroadphase::collideTT + inline collision filter check */
SJ_OPT_API int sj_bt_aabb_overlap_sse2(const float min0[4], const float max0[4],
                                       const float min1[4], const float max1[4])
{
  __m128 mn0 = _mm_loadu_ps(min0);
  __m128 mx0 = _mm_loadu_ps(max0);
  __m128 mn1 = _mm_loadu_ps(min1);
  __m128 mx1 = _mm_loadu_ps(max1);
  __m128 sep = _mm_or_ps(_mm_cmpnle_ps(mn0, mx1), _mm_cmpnle_ps(mn1, mx0));
  return (_mm_movemask_ps(sep) & 0x7) == 0;
}

SJ_OPT_API int sj_bt_aabb_contains_sse2(const float outerMin[4], const float outerMax[4],
                                        const float innerMin[4], const float innerMax[4])
{
  __m128 omn = _mm_loadu_ps(outerMin);
  __m128 omx = _mm_loadu_ps(outerMax);
  __m128 imn = _mm_loadu_ps(innerMin);
  __m128 imx = _mm_loadu_ps(innerMax);
  __m128 out = _mm_or_ps(_mm_cmpnle_ps(omn, imn), _mm_cmpnle_ps(imx, omx));
  return (_mm_movemask_ps(out) & 0x7) == 0;
}

typedef struct SjDbvtNode {
  float mins[4];
  float maxs[4];
  struct SjDbvtNode *parent;
  struct SjDbvtNode *child0; /* or btDbvtProxy* when child1 == NULL */
  struct SjDbvtNode *child1;
} SjDbvtNode;

typedef struct SjDbvtStackPair {
  const SjDbvtNode *a;
  const SjDbvtNode *b;
} SjDbvtStackPair;

static void sj_dbvt_collide_pair(const SjDbvtNode *rootA, const SjDbvtNode *rootB,
                                 uint8_t *bp, uint8_t *pairCache,
                                 void *(*add_pair_fn)(void *, void *, void *),
                                 int has_filter_cb)
{
  SjDbvtStackPair inline_stk[2048];
  SjDbvtStackPair *stk = inline_stk;
  size_t cap = 2048;
  size_t sp = 0;

  stk[sp].a = rootA;
  stk[sp].b = rootB;
  sp++;

  while (sp > 0) {
    const SjDbvtNode *a = stk[--sp].a;
    const SjDbvtNode *b = stk[sp].b;

    if (sp + 4u > cap) {
      size_t ncap = cap * 2u;
      SjDbvtStackPair *nstk;
      if (stk == inline_stk) {
        nstk = (SjDbvtStackPair *)malloc(ncap * sizeof(SjDbvtStackPair));
        if (nstk) memcpy(nstk, inline_stk, sp * sizeof(SjDbvtStackPair));
      } else {
        nstk = (SjDbvtStackPair *)realloc(stk, ncap * sizeof(SjDbvtStackPair));
      }
      if (!nstk) break;
      stk = nstk;
      cap = ncap;
    }

    if (a == b) {
      if (a->child1 != NULL) {
        stk[sp].a = a->child0; stk[sp].b = a->child0; sp++;
        stk[sp].a = a->child1; stk[sp].b = a->child1; sp++;
        stk[sp].a = a->child0; stk[sp].b = a->child1; sp++;
      }
      continue;
    }

    if (!sj_bt_aabb_overlap_sse2(a->mins, a->maxs, b->mins, b->maxs))
      continue;

    if (a->child1 != NULL) {
      if (b->child1 != NULL) {
        stk[sp].a = a->child0; stk[sp].b = b->child0; sp++;
        stk[sp].a = a->child1; stk[sp].b = b->child0; sp++;
        stk[sp].a = a->child0; stk[sp].b = b->child1; sp++;
        stk[sp].a = a->child1; stk[sp].b = b->child1; sp++;
      } else {
        stk[sp].a = a->child0; stk[sp].b = b; sp++;
        stk[sp].a = a->child1; stk[sp].b = b; sp++;
      }
    } else if (b->child1 != NULL) {
      stk[sp].a = a; stk[sp].b = b->child0; sp++;
      stk[sp].a = a; stk[sp].b = b->child1; sp++;
    } else {
      uint8_t *p0 = (uint8_t *)a->child0;
      uint8_t *p1 = (uint8_t *)b->child0;
      if (!has_filter_cb) {
        int16_t g0 = *(const int16_t *)(p0 + 0x08);
        int16_t m0 = *(const int16_t *)(p0 + 0x0a);
        int16_t g1 = *(const int16_t *)(p1 + 0x08);
        int16_t m1 = *(const int16_t *)(p1 + 0x0a);
        if ((g0 & m1) == 0 || (g1 & m0) == 0)
          continue;
      }
      add_pair_fn(pairCache, p0, p1);
      *(int *)(bp + 0xfc) += 1;
    }
  }

  if (stk != inline_stk)
    free(stk);
}

/* Opt 55A: Lock-free read-only btHashedOverlappingPairCache probe (0x3969c0). */
static inline int32_t sj_asr32(int32_t v, int shift)
{
  return (v < 0) ? ~(~v >> shift) : (v >> shift);
}

SJ_OPT_API uint32_t sj_bt_pair_hash_raw(int32_t id0, int32_t id1)
{
  int32_t lo = (id0 <= id1) ? id0 : id1;
  int32_t hi = (id0 <= id1) ? id1 : id0;
  uint32_t k = ((uint32_t)hi << 16) | (uint32_t)lo;
  int32_t key;
  k = k + ~(k << 15);
  key = (int32_t)k;
  k = (uint32_t)(key ^ sj_asr32(key, 10));
  k = k + (k << 3);
  key = (int32_t)k;
  k = (uint32_t)(key ^ sj_asr32(key, 6));
  k = k + ~(k << 11);
  key = (int32_t)k;
  return (uint32_t)(key ^ sj_asr32(key, 16));
}

SJ_OPT_API int sj_bt_paircache_contains_raw(const void *pairCache,
                                            const void *p0, const void *p1)
{
  const uint8_t *pc = (const uint8_t *)pairCache;
  int32_t id0, id1, lo, hi, cap, ht_size, bucket, idx;
  const int32_t *ht_data, *next_data;
  const uint8_t *pairs;

  if (!pc || !p0 || !p1)
    return 0;
  cap = *(const int32_t *)(pc + 0x10);
  ht_size = *(const int32_t *)(pc + 0x3c);
  if (cap <= 0 || ht_size <= 0)
    return 0;
  id0 = *(const int32_t *)((const uint8_t *)p0 + 0x18);
  id1 = *(const int32_t *)((const uint8_t *)p1 + 0x18);
  lo = (id0 <= id1) ? id0 : id1;
  hi = (id0 <= id1) ? id1 : id0;
  bucket = (int32_t)(sj_bt_pair_hash_raw(lo, hi) & (uint32_t)(cap - 1));
  if (bucket < 0 || bucket >= ht_size)
    return 0;
  ht_data = *(const int32_t *const *)(pc + 0x48);
  if (!ht_data)
    return 0;
  idx = ht_data[bucket];
  if (idx == -1)
    return 0;
  pairs = *(const uint8_t *const *)(pc + 0x18);
  next_data = *(const int32_t *const *)(pc + 0x68);
  while (idx != -1) {
    const uint8_t *pair = pairs + (size_t)idx * 0x20u;
    const uint8_t *pr0 = *(const uint8_t *const *)(pair + 0x00);
    const uint8_t *pr1 = *(const uint8_t *const *)(pair + 0x08);
    if (*(const int32_t *)(pr0 + 0x18) == lo &&
        *(const int32_t *)(pr1 + 0x18) == hi)
      return 1;
    idx = next_data[idx];
  }
  return 0;
}

static int sj_dbvt_collide_trees_mt(const SjDbvtNode *root0,
                                    const SjDbvtNode *root1,
                                    uint8_t *bp, uint8_t *pairCache,
                                    void *(*add_pair_fn)(void *, void *, void *));

static void sj_dbvt_collide_trees(void *broadphase)
{
  typedef void *(*add_pair_fn_t)(void *, void *, void *);
  uint8_t *bp = (uint8_t *)broadphase;
  const SjDbvtNode *root0 = *(const SjDbvtNode *const *)(bp + 0x08);
  const SjDbvtNode *root1 = *(const SjDbvtNode *const *)(bp + 0x68);
  uint8_t *pairCache;
  void *const *pc_vtbl;
  add_pair_fn_t add_pair_fn;
  int has_filter_cb;

  if (!root0) return;
  pairCache = *(uint8_t **)(bp + 0xe0);
  if (!pairCache) return;
  pc_vtbl = *(void *const *const *)pairCache;
  add_pair_fn = (add_pair_fn_t)pc_vtbl[0x10 / sizeof(void *)];
  has_filter_cb = (*(void *const *)(pairCache + 0x28) != NULL);

  if (g_opt_bullet_mt_v3 && !has_filter_cb &&
      *(void **)pairCache == (void *)(g_opt_pie + DST_OFF_BT_PAIRCACHE_VTBL)) {
    uint64_t bt0 = __builtin_expect(g_opt_profile_cpp && g_prof_phys.active, 0) ? sj_prof_now_ns() : 0;
    if (__builtin_expect(bt0 != 0, 0)) g_prof_phys.bp_collide_calls++;
    if (sj_dbvt_collide_trees_mt(root0, root1, bp, pairCache, add_pair_fn)) {
      if (__builtin_expect(bt0 != 0, 0)) {
        g_prof_phys.bp_mt_fired++;
        g_prof_phys.ns_bp_collide += sj_prof_now_ns() - bt0;
      }
      return;
    }
    if (__builtin_expect(bt0 != 0, 0)) {
      if (root1)
        sj_dbvt_collide_pair(root0, root1, bp, pairCache, add_pair_fn, has_filter_cb);
      sj_dbvt_collide_pair(root0, root0, bp, pairCache, add_pair_fn, has_filter_cb);
      g_prof_phys.ns_bp_collide += sj_prof_now_ns() - bt0;
      return;
    }
  }

  {
    uint64_t bt0 = __builtin_expect(g_opt_profile_cpp && g_prof_phys.active, 0) ? sj_prof_now_ns() : 0;
    if (__builtin_expect(bt0 != 0, 0)) g_prof_phys.bp_collide_calls++;
    if (root1)
      sj_dbvt_collide_pair(root0, root1, bp, pairCache, add_pair_fn, has_filter_cb);
    sj_dbvt_collide_pair(root0, root0, bp, pairCache, add_pair_fn, has_filter_cb);
    if (__builtin_expect(bt0 != 0, 0))
      g_prof_phys.ns_bp_collide += sj_prof_now_ns() - bt0;
  }
}

/* Opt 21D: SSE2 btCapsuleShape::getAabb + btTriangleMeshShape::getAabb + Fat-AABB skip */
SJ_OPT_API void sj_bt_capsule_get_aabb_raw(const float dims[3], int up_axis,
                                           float margin, const float trans[16],
                                           float aabbMin[4], float aabbMax[4])
{
  int rad_axis = (up_axis + 2) % 3;
  float r = dims[rad_axis];
  float hx = r, hy = r, hz = r;
  if (up_axis == 0) hx += dims[0];
  else if (up_axis == 1) hy += dims[1];
  else hz += dims[2];
  hx += margin;
  hy += margin;
  hz += margin;

  {
    __m128 abs_mask = _mm_castsi128_ps(_mm_set1_epi32(0x7fffffff));
    __m128 r0 = _mm_and_ps(_mm_loadu_ps(trans + 0), abs_mask);
    __m128 r1 = _mm_and_ps(_mm_loadu_ps(trans + 4), abs_mask);
    __m128 r2 = _mm_and_ps(_mm_loadu_ps(trans + 8), abs_mask);
    __m128 he = _mm_set_ps(0.0f, hz, hy, hx);
    __m128 p0 = _mm_mul_ps(r0, he);
    __m128 p1 = _mm_mul_ps(r1, he);
    __m128 p2 = _mm_mul_ps(r2, he);
    /* Transpose 3x3 sums to compute [dot(r0,he), dot(r1,he), dot(r2,he), 0] */
    __m128 t0 = _mm_unpacklo_ps(p0, p1);
    __m128 t1 = _mm_unpackhi_ps(p0, p1);
    __m128 t2 = _mm_unpacklo_ps(p2, _mm_setzero_ps());
    __m128 t3 = _mm_unpackhi_ps(p2, _mm_setzero_ps());
    __m128 c0 = _mm_movelh_ps(t0, t2);
    __m128 c1 = _mm_movehl_ps(t2, t0);
    __m128 c2 = _mm_movelh_ps(t1, t3);
    __m128 ext = _mm_add_ps(_mm_add_ps(c0, c1), c2);
    __m128 org = _mm_loadu_ps(trans + 12);
    __m128 mn = _mm_sub_ps(org, ext);
    __m128 mx = _mm_add_ps(org, ext);
    _mm_storeu_ps(aabbMin, mn);
    _mm_storeu_ps(aabbMax, mx);
    aabbMin[3] = 0.0f;
    aabbMax[3] = 0.0f;
  }
}

static void sj_bt_capsule_get_aabb_hook(const void *shape, const float *trans,
                                        float *aabbMin, float *aabbMax)
{
  typedef float (*get_margin_fn)(const void *);
  const uint8_t *s = (const uint8_t *)shape;
  void *const *vtbl = *(void *const *const *)s;
  void *gm = vtbl[0x60 / sizeof(void *)];
  float margin = (gm == (void *)(g_opt_pie + DST_OFF_BT_CONVEX_GET_MARGIN))
                     ? *(const float *)(s + 0x38)
                     : ((get_margin_fn)gm)(shape);
  sj_bt_capsule_get_aabb_raw((const float *)(s + 0x28), *(const int *)(s + 0x40),
                             margin, trans, aabbMin, aabbMax);
}

SJ_OPT_API void sj_bt_trimesh_get_aabb_raw(const float localMin[3],
                                           const float localMax[3],
                                           float margin, const float trans[16],
                                           float aabbMin[4], float aabbMax[4])
{
  float hx = 0.5f * (localMax[0] - localMin[0]) + margin;
  float hy = 0.5f * (localMax[1] - localMin[1]) + margin;
  float hz = 0.5f * (localMax[2] - localMin[2]) + margin;
  float cx = 0.5f * (localMax[0] + localMin[0]);
  float cy = 0.5f * (localMax[1] + localMin[1]);
  float cz = 0.5f * (localMax[2] + localMin[2]);

  __m128 abs_mask = _mm_castsi128_ps(_mm_set1_epi32(0x7fffffff));
  __m128 m0 = _mm_loadu_ps(trans + 0);
  __m128 m1 = _mm_loadu_ps(trans + 4);
  __m128 m2 = _mm_loadu_ps(trans + 8);
  __m128 org = _mm_loadu_ps(trans + 12);

  /* World center = R * localCenter + T */
  __m128 lc = _mm_set_ps(0.0f, cz, cy, cx);
  __m128 d0 = _mm_mul_ps(m0, lc);
  __m128 d1 = _mm_mul_ps(m1, lc);
  __m128 d2 = _mm_mul_ps(m2, lc);
  __m128 z = _mm_setzero_ps();
  __m128 u0 = _mm_unpacklo_ps(d0, d1);
  __m128 u1 = _mm_unpackhi_ps(d0, d1);
  __m128 u2 = _mm_unpacklo_ps(d2, z);
  __m128 u3 = _mm_unpackhi_ps(d2, z);
  __m128 ctr = _mm_add_ps(org, _mm_add_ps(_mm_add_ps(_mm_movelh_ps(u0, u2),
                                                     _mm_movehl_ps(u2, u0)),
                                          _mm_movelh_ps(u1, u3)));

  /* World half-extents = |R| * localHalfExtents */
  __m128 he = _mm_set_ps(0.0f, hz, hy, hx);
  __m128 p0 = _mm_mul_ps(_mm_and_ps(m0, abs_mask), he);
  __m128 p1 = _mm_mul_ps(_mm_and_ps(m1, abs_mask), he);
  __m128 p2 = _mm_mul_ps(_mm_and_ps(m2, abs_mask), he);
  __m128 t0 = _mm_unpacklo_ps(p0, p1);
  __m128 t1 = _mm_unpackhi_ps(p0, p1);
  __m128 t2 = _mm_unpacklo_ps(p2, z);
  __m128 t3 = _mm_unpackhi_ps(p2, z);
  __m128 ext = _mm_add_ps(_mm_add_ps(_mm_movelh_ps(t0, t2),
                                     _mm_movehl_ps(t2, t0)),
                          _mm_movelh_ps(t1, t3));

  _mm_storeu_ps(aabbMin, _mm_sub_ps(ctr, ext));
  _mm_storeu_ps(aabbMax, _mm_add_ps(ctr, ext));
  aabbMin[3] = 0.0f;
  aabbMax[3] = 0.0f;
}

static void sj_bt_trimesh_get_aabb_hook(const void *shape, const float *trans,
                                        float *aabbMin, float *aabbMax)
{
  typedef float (*get_margin_fn)(const void *);
  const uint8_t *s = (const uint8_t *)shape;
  void *const *vtbl = *(void *const *const *)s;
  void *gm = vtbl[0x60 / sizeof(void *)];
  float margin = (gm == (void *)(g_opt_pie + DST_OFF_BT_CONCAVE_GET_MARGIN))
                     ? *(const float *)(s + 0x18)
                     : ((get_margin_fn)gm)(shape);
  sj_bt_trimesh_get_aabb_raw((const float *)(s + 0x1c), (const float *)(s + 0x2c),
                             margin, trans, aabbMin, aabbMax);
}

/* Opt 59C-1: SSE2 continuous AABB merge (m_worldTransform + m_interpolationWorldTransform). */
SJ_OPT_API void sj_bt_merge_aabb_sse2(float mn[4], float mx[4],
                                      const float mn2[4], const float mx2[4])
{
  __m128 a_mn = _mm_loadu_ps(mn);
  __m128 a_mx = _mm_loadu_ps(mx);
  __m128 b_mn = _mm_loadu_ps(mn2);
  __m128 b_mx = _mm_loadu_ps(mx2);
  _mm_storeu_ps(mn, _mm_min_ps(a_mn, b_mn));
  _mm_storeu_ps(mx, _mm_max_ps(a_mx, b_mx));
  mn[3] = 0.0f;
  mx[3] = 0.0f;
}

static inline void sj_bt_compute_body_aabb_ex(const uint8_t *co,
                                              const uint8_t *shape,
                                              uint8_t w_flag40,
                                              float thresh,
                                              float mn[4], float mx[4])
{
  typedef void (*get_aabb_fn)(const void *shape, const void *tr, float *mn, float *mx);
  void *const *svtbl = *(void *const *const *)shape;
  get_aabb_fn ga = (get_aabb_fn)svtbl[0x10 / sizeof(void *)];
  ga(shape, co + 0x08, mn, mx);
  /* Exact match to stock 0x388350..0x3883f0: when m_useContinuous (w+0x40) != 0
     and co->m_internalType (co+0x100) == CO_RIGID_BODY (2) and dynamic
     ((co->m_collisionFlags & 3) == 0), merge interpolation transform AABB. */
  if (w_flag40 != 0 && *(const int *)(co + 0x100) == 2 &&
      (*(const int *)(co + 0xe0) & 3) == 0 &&
      memcmp(co + 0x08, co + 0x48, 64) != 0) {
    float mn2[4], mx2[4];
    ga(shape, co + 0x48, mn2, mx2);
    sj_bt_merge_aabb_sse2(mn, mx, mn2, mx2);
  }
  mn[0] -= thresh; mn[1] -= thresh; mn[2] -= thresh; mn[3] = 0.0f;
  mx[0] += thresh; mx[1] += thresh; mx[2] += thresh; mx[3] = 0.0f;
}

static void sj_bt_upd_single_aabb_hook(void *world, void *colObj)
{
  uint8_t *w = (uint8_t *)world;
  uint8_t *co = (uint8_t *)colObj;
  uint8_t *bp = *(uint8_t **)(w + 0x60);
  uint8_t *proxy = *(uint8_t **)(co + 0xc0);
  uint8_t *shape = *(uint8_t **)(co + 0xc8);

  if (bp && proxy && shape &&
      *(void **)bp == (void *)(g_opt_pie + DST_OFF_BT_DBVT_VTBL) &&
      (g_opt_bullet_v4 || w[0x40] == 0 || *(const int *)(co + 0x100) != 2)) {
    uint8_t *leaf = *(uint8_t **)(proxy + 0x40);
    int stage = *(int *)(proxy + 0x58);
    if (leaf && stage != 2) {
      float mn[4], mx[4];
      float thresh = *(const float *)(g_opt_pie + DST_OFF_BT_CONTACT_THRESH_F32);
      sj_bt_compute_body_aabb_ex(co, shape, w[0x40], thresh, mn, mx);

      if ((*(const int *)(co + 0xe0) & 1) == 0) {
        float dx = mx[0] - mn[0], dy = mx[1] - mn[1], dz = mx[2] - mn[2];
        float diag_sq = dx*dx + dy*dy + dz*dz;
        if (!(diag_sq < *(const float *)(g_opt_pie + DST_OFF_BT_MAX_DIAG_SQ_F32))) {
          g_orig_bt_upd_single_aabb(world, colObj);
          return;
        }
      }

      if (sj_bt_aabb_contains_sse2((const float *)(leaf + 0x00),
                                   (const float *)(leaf + 0x10), mn, mx)) {
        int cur_stage = *(int *)(bp + 0xec);
        *(uint32_t *)(bp + 0x104) += 1u;
        memcpy(proxy + 0x1c, mn, 16);
        memcpy(proxy + 0x2c, mx, 16);
        if (stage != cur_stage) {
          void *prev = *(void **)(proxy + 0x48);
          void *next = *(void **)(proxy + 0x50);
          void *head;
          if (prev) *(void **)((uint8_t *)prev + 0x50) = next;
          else      *(void **)(bp + 0xc8 + (size_t)stage * 8u) = next;
          if (next) *(void **)((uint8_t *)next + 0x48) = prev;
          head = *(void **)(bp + 0xc8 + (size_t)cur_stage * 8u);
          *(void **)(proxy + 0x48) = NULL;
          *(void **)(proxy + 0x50) = head;
          *(int *)(proxy + 0x58) = cur_stage;
          if (head) *(void **)((uint8_t *)head + 0x48) = proxy;
          *(void **)(bp + 0xc8 + (size_t)cur_stage * 8u) = proxy;
        }
        return;
      }
    }
  }
  g_orig_bt_upd_single_aabb(world, colObj);
}

static int install_opt_bullet_narrow(void)
{
  int ok = 0;

  /* 21A: btCompoundCompoundCollisionAlgorithm */
  if (opt_verify_vtable_slot(DST_OFF_BT_CC_VTBL + 0x00, DST_OFF_BT_CC_DTOR, "bt_cc_dtor") &&
      opt_verify_vtable_slot(DST_OFF_BT_CC_VTBL + 0x08, DST_OFF_BT_CC_DEL_DTOR, "bt_cc_del_dtor") &&
      opt_verify_vtable_slot(DST_OFF_BT_CC_VTBL + 0x10, DST_OFF_BT_CC_PROCESS, "bt_cc_process") &&
      opt_verify_vtable_slot(DST_OFF_BT_CC_VTBL + 0x20, DST_OFF_BT_CC_GET_MANIFOLDS, "bt_cc_get_man")) {
    void *o0 = NULL, *o1 = NULL, *o2 = NULL, *o3 = NULL;
    if (opt_patch_vtable_slot(DST_OFF_BT_CC_VTBL + 0x00, DST_OFF_BT_CC_DTOR, (void *)sj_bt_cc_dtor_hook, &o0, "bt_cc_dtor") &&
        opt_patch_vtable_slot(DST_OFF_BT_CC_VTBL + 0x08, DST_OFF_BT_CC_DEL_DTOR, (void *)sj_bt_cc_del_dtor_hook, &o1, "bt_cc_del_dtor") &&
        opt_patch_vtable_slot(DST_OFF_BT_CC_VTBL + 0x10, DST_OFF_BT_CC_PROCESS, (void *)sj_bt_cc_process_hook, &o2, "bt_cc_process") &&
        opt_patch_vtable_slot(DST_OFF_BT_CC_VTBL + 0x20, DST_OFF_BT_CC_GET_MANIFOLDS, (void *)sj_bt_cc_get_manifolds_hook, &o3, "bt_cc_get_man")) {
      g_orig_bt_cc_dtor          = (bt_algo_dtor_fn)o0;
      g_orig_bt_cc_del_dtor      = (bt_algo_dtor_fn)o1;
      g_orig_bt_cc_process       = (bt_algo_process_fn)o2;
      g_orig_bt_cc_get_manifolds = (bt_algo_get_manifolds_fn)o3;
      ok |= 1;
    }
  }

  /* 21B: btCompoundCollisionAlgorithm (Capsule/Sphere vs StaticPlane) */
  if (opt_verify_vtable_slot(DST_OFF_BT_COMP_VTBL + 0x00, DST_OFF_BT_COMP_DTOR, "bt_comp_dtor") &&
      opt_verify_vtable_slot(DST_OFF_BT_COMP_VTBL + 0x08, DST_OFF_BT_COMP_DEL_DTOR, "bt_comp_del_dtor") &&
      opt_verify_vtable_slot(DST_OFF_BT_COMP_VTBL + 0x10, DST_OFF_BT_COMP_PROCESS, "bt_comp_process") &&
      opt_verify_vtable_slot(DST_OFF_BT_COMP_VTBL + 0x20, DST_OFF_BT_COMP_GET_MANIFOLDS, "bt_comp_get_man")) {
    void *o0 = NULL, *o1 = NULL, *o2 = NULL, *o3 = NULL;
    if (opt_patch_vtable_slot(DST_OFF_BT_COMP_VTBL + 0x00, DST_OFF_BT_COMP_DTOR, (void *)sj_bt_comp_dtor_hook, &o0, "bt_comp_dtor") &&
        opt_patch_vtable_slot(DST_OFF_BT_COMP_VTBL + 0x08, DST_OFF_BT_COMP_DEL_DTOR, (void *)sj_bt_comp_del_dtor_hook, &o1, "bt_comp_del_dtor") &&
        opt_patch_vtable_slot(DST_OFF_BT_COMP_VTBL + 0x10, DST_OFF_BT_COMP_PROCESS, (void *)sj_bt_comp_process_hook, &o2, "bt_comp_process") &&
        opt_patch_vtable_slot(DST_OFF_BT_COMP_VTBL + 0x20, DST_OFF_BT_COMP_GET_MANIFOLDS, (void *)sj_bt_comp_get_manifolds_hook, &o3, "bt_comp_get_man")) {
      g_orig_bt_comp_dtor          = (bt_algo_dtor_fn)o0;
      g_orig_bt_comp_del_dtor      = (bt_algo_dtor_fn)o1;
      g_orig_bt_comp_process       = (bt_algo_process_fn)o2;
      g_orig_bt_comp_get_manifolds = (bt_algo_get_manifolds_fn)o3;
      ok |= 2;
    }
  }

  /* 21C: SSE2 btDbvtBroadphase::collideTT at 0x394b18 */
  {
    static const uint8_t p_dbvt[16] = {
      0x48,0x8b,0x5d,0x08, 0x4c,0x8b,0x65,0x68, 0x48,0x85,0xdb, 0x0f,0x84,0x44,0xfe,0xff
    };
    if (opt_verify_bytes(DST_OFF_BT_DBVT_COLLIDE_SITE, p_dbvt, sizeof(p_dbvt), "bt_dbvt_collide")) {
      uint8_t *stub = opt_tramp_alloc(32);
      if (stub) {
        uintptr_t fn_col = (uintptr_t)sj_dbvt_collide_trees;
        intptr_t rel = (intptr_t)((g_opt_pie + DST_OFF_BT_DBVT_COLLIDE_DONE) - (uintptr_t)(stub + 20));
        if (rel >= INT32_MIN && rel <= INT32_MAX) {
          int32_t r32 = (int32_t)rel;
          memset(stub, 0x90, 32);
          stub[0]  = 0x48; stub[1]  = 0x89; stub[2]  = 0xef;
          stub[3]  = 0x48; stub[4]  = 0xb8;
          memcpy(stub + 5, &fn_col, sizeof(fn_col));
          stub[13] = 0xff; stub[14] = 0xd0;
          stub[15] = 0xe9;
          memcpy(stub + 16, &r32, sizeof(r32));
          if (opt_patch_mid_jmp(DST_OFF_BT_DBVT_COLLIDE_SITE, p_dbvt,
                                sizeof(p_dbvt), stub, 8, "bt_dbvt_collide"))
            ok |= 4;
        }
      }
    }
  }

  /* 21D: SSE2 Capsule/TriMesh getAabb + updateSingleAabb fat-AABB containment skip */
  if (opt_patch_vtable_slot(DST_OFF_BT_CAPSULE_GET_AABB_SL, DST_OFF_BT_CAPSULE_GET_AABB_FN,
                            (void *)sj_bt_capsule_get_aabb_hook, NULL, "bt_capsule_aabb"))
    ok |= 8;
  if (opt_patch_vtable_slot(DST_OFF_BT_TRIMESH_GET_AABB_S1, DST_OFF_BT_TRIMESH_GET_AABB_FN,
                            (void *)sj_bt_trimesh_get_aabb_hook, NULL, "bt_trimesh_aabb1"))
    ok |= 8;
  if (opt_patch_vtable_slot(DST_OFF_BT_TRIMESH_GET_AABB_S2, DST_OFF_BT_TRIMESH_GET_AABB_FN,
                            (void *)sj_bt_trimesh_get_aabb_hook, NULL, "bt_trimesh_aabb2"))
    ok |= 8;
  {
    /* 0x388200: endbr64; push r13; push r12; push rbp (5B stolen) */
    static const uint8_t p_usa[12] = {
      0xf3,0x0f,0x1e,0xfa, 0x41,0x55,0x41,0x54,0x55, 0x48,0x89,0xf5
    };
    void *orig_usa = NULL;
    if (opt_install_callorig(DST_OFF_BT_UPD_SINGLE_AABB, p_usa, 5,
                             (void *)sj_bt_upd_single_aabb_hook, &orig_usa,
                             "bt_upd_single_aabb")) {
      g_orig_bt_upd_single_aabb = (bt_upd_single_aabb_fn)orig_usa;
      ok |= 8;
    }
  }

  return ok;
}

/* =========================================================================
** Opt 42: Multi-Threaded Bullet Physics (Persistent Worker Pool +
**         Deterministic Parallel Narrowphase + Parallel Island Solver)
** ========================================================================= */

#ifndef STARVEJIT_OPT_UNIT_TEST
#define SJ_BT_POOL_MAX_THREADS 8
typedef void (*sj_bt_job_fn)(int tid, int nthreads, void *ctx);
typedef struct SjBtPool SjBtPool;
#endif

typedef struct SjBtWorkerArg {
  struct SjBtPool *pool;
  int tid;
} SjBtWorkerArg;

struct SjBtPool {
  __attribute__((aligned(64))) atomic_uint gen;
  __attribute__((aligned(64))) atomic_int  shutdown;
  __attribute__((aligned(64))) atomic_int  sleeping;
  __attribute__((aligned(64))) atomic_int  done;
  sj_bt_job_fn job_fn;
  void *job_ctx;
  int num_threads;
  int num_helpers;
  pthread_t threads[SJ_BT_POOL_MAX_THREADS];
  SjBtWorkerArg wargs[SJ_BT_POOL_MAX_THREADS];
};

static void *sj_bt_pool_worker_main(void *arg)
{
  SjBtWorkerArg *wa = (SjBtWorkerArg *)arg;
  struct SjBtPool *pool = wa->pool;
  int tid = wa->tid;
  uint32_t seen_gen = 0;

  for (;;) {
    uint32_t cur_gen = atomic_load_explicit(&pool->gen, memory_order_acquire);
    if (cur_gen == seen_gen) {
      /* Spin with _mm_pause for ~40us before sleeping on futex. */
      uint64_t t0 = sj_mono_ns();
      int iters = 0;
      while ((cur_gen = atomic_load_explicit(&pool->gen, memory_order_acquire)) == seen_gen) {
        _mm_pause();
        if ((++iters & 63) == 0) {
          if (sj_mono_ns() - t0 >= 40000ULL)
            break;
        }
      }
      if (cur_gen == seen_gen) {
        atomic_fetch_add_explicit(&pool->sleeping, 1, memory_order_acq_rel);
        atomic_thread_fence(memory_order_seq_cst);
        cur_gen = atomic_load_explicit(&pool->gen, memory_order_acquire);
        if (cur_gen == seen_gen) {
          (void)syscall(SYS_futex, (uint32_t *)&pool->gen, FUTEX_WAIT_PRIVATE,
                        seen_gen, NULL, NULL, 0);
        }
        atomic_fetch_sub_explicit(&pool->sleeping, 1, memory_order_acq_rel);
        continue;
      }
    }

    seen_gen = cur_gen;
    if (atomic_load_explicit(&pool->shutdown, memory_order_acquire))
      break;

    pool->job_fn(tid, pool->num_threads, pool->job_ctx);
    atomic_fetch_add_explicit(&pool->done, 1, memory_order_release);
  }
  return NULL;
}

SJ_OPT_API SjBtPool *sj_bt_pool_create(int num_threads)
{
  struct SjBtPool *pool;
  int i;

  if (num_threads < 1) num_threads = 1;
  if (num_threads > SJ_BT_POOL_MAX_THREADS) num_threads = SJ_BT_POOL_MAX_THREADS;

  pool = NULL;
  if (posix_memalign((void **)&pool, 64, sizeof(*pool)) != 0 || !pool)
    return NULL;
  memset(pool, 0, sizeof(*pool));
  atomic_init(&pool->gen, 0u);
  atomic_init(&pool->shutdown, 0);
  atomic_init(&pool->sleeping, 0);
  atomic_init(&pool->done, 0);
  pool->num_threads = num_threads;
  pool->num_helpers = num_threads - 1;

  for (i = 1; i < num_threads; i++) {
    pool->wargs[i].pool = pool;
    pool->wargs[i].tid = i;
    if (pthread_create(&pool->threads[i], NULL, sj_bt_pool_worker_main,
                       &pool->wargs[i]) != 0) {
      /* Roll back already-created helpers cleanly. */
      pool->num_threads = i;
      pool->num_helpers = i - 1;
      break;
    }
  }
  return pool;
}

SJ_OPT_API int sj_bt_pool_num_threads(const SjBtPool *pool)
{
  return pool ? pool->num_threads : 0;
}

SJ_OPT_API void sj_bt_pool_run(SjBtPool *pool, sj_bt_job_fn fn, void *ctx)
{
  int helpers;
  if (!fn) return;
  if (!pool || pool->num_threads <= 1) {
    fn(0, 1, ctx);
    return;
  }

  helpers = pool->num_helpers;
  pool->job_fn = fn;
  pool->job_ctx = ctx;
  atomic_store_explicit(&pool->done, 0, memory_order_relaxed);
  atomic_fetch_add_explicit(&pool->gen, 1u, memory_order_release);
  atomic_thread_fence(memory_order_seq_cst);
  if (atomic_load_explicit(&pool->sleeping, memory_order_acquire) > 0) {
    (void)syscall(SYS_futex, (uint32_t *)&pool->gen, FUTEX_WAKE_PRIVATE,
                  INT_MAX, NULL, NULL, 0);
  }

  /* Main thread executes worker 0 slice directly. */
  fn(0, pool->num_threads, ctx);

  /* Wait for helper threads to finish. */
  if (atomic_load_explicit(&pool->done, memory_order_acquire) < helpers) {
    int spins = 0;
    while (atomic_load_explicit(&pool->done, memory_order_acquire) < helpers) {
      _mm_pause();
      if ((++spins & 4095) == 0)
        sched_yield();
    }
  }
  atomic_thread_fence(memory_order_acquire);
}

SJ_OPT_API void sj_bt_pool_destroy(SjBtPool *pool)
{
  int i;
  if (!pool) return;
  if (pool->num_helpers > 0) {
    atomic_store_explicit(&pool->shutdown, 1, memory_order_release);
    atomic_fetch_add_explicit(&pool->gen, 1u, memory_order_release);
    atomic_thread_fence(memory_order_seq_cst);
    (void)syscall(SYS_futex, (uint32_t *)&pool->gen, FUTEX_WAKE_PRIVATE,
                  INT_MAX, NULL, NULL, 0);
    for (i = 1; i < pool->num_threads; i++)
      (void)pthread_join(pool->threads[i], NULL);
  }
  free(pool);
}

/* Deterministic LPT (largest manifold count first) island-to-worker assignment. */
typedef struct SjIslandRank {
  int man_cnt;
  int orig_idx;
} SjIslandRank;

static int sj_island_rank_cmp(const void *pa, const void *pb)
{
  const SjIslandRank *a = (const SjIslandRank *)pa;
  const SjIslandRank *b = (const SjIslandRank *)pb;
  if (a->man_cnt != b->man_cnt)
    return (b->man_cnt > a->man_cnt) ? 1 : -1;
  return (a->orig_idx < b->orig_idx) ? -1 : ((a->orig_idx > b->orig_idx) ? 1 : 0);
}

SJ_OPT_API void sj_bt_partition_islands_lpt(const int *man_counts, int n_islands,
                                            int n_workers,
                                            int *out_worker_of_island)
{
  SjIslandRank stk[256];
  SjIslandRank *ranks = stk;
  int loads[SJ_BT_POOL_MAX_THREADS];
  int i, w;

  if (n_islands <= 0) return;
  if (n_workers < 1) n_workers = 1;
  if (n_workers > SJ_BT_POOL_MAX_THREADS) n_workers = SJ_BT_POOL_MAX_THREADS;

  if (n_islands > 256) {
    ranks = (SjIslandRank *)malloc((size_t)n_islands * sizeof(SjIslandRank));
    if (!ranks) {
      for (i = 0; i < n_islands; i++)
        out_worker_of_island[i] = i % n_workers;
      return;
    }
  }
  for (i = 0; i < n_islands; i++) {
    ranks[i].man_cnt = man_counts[i];
    ranks[i].orig_idx = i;
  }
  if (n_islands > 1)
    qsort(ranks, (size_t)n_islands, sizeof(SjIslandRank), sj_island_rank_cmp);

  for (w = 0; w < n_workers; w++)
    loads[w] = 0;

  for (i = 0; i < n_islands; i++) {
    int best_w = 0;
    for (w = 1; w < n_workers; w++) {
      if (loads[w] < loads[best_w])
        best_w = w;
    }
    out_worker_of_island[ranks[i].orig_idx] = best_w;
    loads[best_w] += (ranks[i].man_cnt > 0 ? ranks[i].man_cnt : 1);
  }

  if (ranks != stk)
    free(ranks);
}

#ifdef STARVEJIT_OPT_UNIT_TEST
/* Deterministic 2-way merge of ascending staged_idxs and ascending serial_idxs. */
SJ_OPT_API size_t sj_bt_merge_staged_and_serial_order(const uint32_t *staged_idxs,
                                                      size_t n_staged,
                                                      const uint32_t *serial_idxs,
                                                      size_t n_serial,
                                                      uint32_t *out_idxs,
                                                      uint8_t *out_is_serial)
{
  size_t is = 0, ir = 0, o = 0;
  while (is < n_staged && ir < n_serial) {
    if (staged_idxs[is] < serial_idxs[ir]) {
      out_idxs[o] = staged_idxs[is++];
      out_is_serial[o++] = 0;
    } else {
      out_idxs[o] = serial_idxs[ir++];
      out_is_serial[o++] = 1;
    }
  }
  while (is < n_staged) {
    out_idxs[o] = staged_idxs[is++];
    out_is_serial[o++] = 0;
  }
  while (ir < n_serial) {
    out_idxs[o] = serial_idxs[ir++];
    out_is_serial[o++] = 1;
  }
  return o;
}
#endif

typedef void (*bt_dispatch_all_pairs_fn)(void *disp, void *pairCache,
                                         const void *dispatchInfo, void *dispArg);
typedef void (*bt_build_process_islands_fn)(void *mgr, void *disp,
                                            void *colWorld, void *callback);

static SjBtPool                   *g_bt_mt_pool = NULL;
static atomic_int                  g_bt_mt_shutdown_done = 0;
static int                         g_bt_mt_narrow_on = 0;
static int                         g_bt_mt_island_on = 0;
static int                         g_bt_mt_min_pairs = 64;
static bt_dispatch_all_pairs_fn    g_orig_bt_dispatch_all_pairs = NULL;
static bt_build_process_islands_fn g_orig_bt_build_process_islands = NULL;

/* Persistent per-worker Bullet solvers for Opt 42D (0x138B each, 16B aligned). */
static void *g_bt_worker_solvers[SJ_BT_POOL_MAX_THREADS];

/* Opt 55A: Per-worker new-pair staging buffers for parallel btDbvtBroadphase. */
typedef struct SjBtNewPair {
  void *p0;
  void *p1;
} SjBtNewPair;

typedef struct SjBtBpWorkerOut {
  SjBtNewPair *items;
  size_t cnt;
  size_t cap;
  int updates;
  int pad;
} SjBtBpWorkerOut;

static SjBtBpWorkerOut g_bt_bp_new[SJ_BT_POOL_MAX_THREADS];

/* Opt 55C: Scratch buffers for parallel btCollisionWorld::updateAabbs. */
typedef void (*bt_update_aabbs_fn)(void *world);
static bt_update_aabbs_fn g_orig_bt_update_aabbs = NULL;
static void **g_bt_aabb_objs = NULL;
static uint8_t *g_bt_aabb_status = NULL;
static size_t g_bt_aabb_cap = 0;

/* Opt 55D: Giant-island graph-colored parallel Bullet constraint solver scratch. */
static int      g_bt_solver_mt_ok   = 0;
static uint8_t *g_bt_col_dyn        = NULL;
static size_t   g_bt_col_dyn_cap    = 0;
static int32_t *g_bt_col_a          = NULL;
static int32_t *g_bt_col_b          = NULL;
static int32_t *g_bt_col_c_ord      = NULL;
static int32_t *g_bt_col_c_f0       = NULL;
static int32_t *g_bt_col_c_f1       = NULL;
static size_t   g_bt_col_c_cap      = 0;
static int32_t *g_bt_col_f_ci       = NULL;
static int32_t *g_bt_col_f_ovf      = NULL;
static size_t   g_bt_col_f_cap      = 0;

#ifndef STARVEJIT_OPT_UNIT_TEST
#define SJ_BT_SOLVER_MAX_COLORS 64u

typedef struct SjBtColorPlan {
  int32_t  color_off[SJ_BT_SOLVER_MAX_COLORS + 1u];
  int32_t  n_colors;
  int32_t  overflow_off;
  int32_t  overflow_cnt;
  int32_t  fric_overflow_cnt;
} SjBtColorPlan;
#endif
static void sj_bt_update_aabbs_hook(void *world);

/* Scratch buffers for Opt 42C (narrowphase) — reused across frames, main thread owned. */
typedef struct SjBtParPair {
  uint32_t pair_idx;
  uint8_t  kind;     /* 1 = CC cap/sph vs cap/sph, 2 = Comp cap/sph vs plane */
  uint8_t  swapped;
  uint16_t pad;
  uint8_t *algo;
  uint8_t *co0;
  uint8_t *co1;
} SjBtParPair;

typedef struct SjBtStagedContact {
  uint32_t pair_idx;
  uint8_t *algo;
  uint8_t *co0;
  uint8_t *co1;
  float normalOnB[3];
  float pointOnB[3];
  float depth;
  float skip_thresh;
} SjBtStagedContact;

typedef struct SjBtWorkerStage {
  SjBtStagedContact *items;
  size_t cnt;
  size_t cap;
} SjBtWorkerStage;

static SjBtParPair     *g_bt_par_pairs = NULL;
static size_t           g_bt_par_pairs_cap = 0;
static uint32_t        *g_bt_ser_pairs = NULL;
static size_t           g_bt_ser_pairs_cap = 0;
static SjBtWorkerStage  g_bt_stages[SJ_BT_POOL_MAX_THREADS];

/* Scratch buffers for Opt 42D (island solver) — reused across frames. */
typedef struct SjBtIslandDesc {
  int body_off;
  int body_cnt;
  int man_off;
  int man_cnt;
  int island_id;
  int has_kinematic;
} SjBtIslandDesc;

static void           **g_bt_isl_bodies = NULL;
static size_t           g_bt_isl_bodies_cap = 0;
static SjBtIslandDesc  *g_bt_isl_descs = NULL;
static size_t           g_bt_isl_descs_cap = 0;
static int             *g_bt_isl_man_cnts = NULL;
static int             *g_bt_isl_workers = NULL;
static int             *g_bt_isl_par_idx = NULL;
static size_t           g_bt_isl_par_cap = 0;

/* Opt 59C-2: Counting-sort scratch buffers for island manifolds. */
static int32_t         *g_bt_man_ids = NULL;
static void           **g_bt_man_tmp = NULL;
static size_t           g_bt_man_sort_cap = 0;
static uint32_t        *g_bt_man_counts = NULL;
static size_t           g_bt_man_counts_cap = 0;

static void sj_bt_mt_cleanup(void)
{
  typedef void (*bt_solver_dtor_fn)(void *solver);
  int expected = 0;
  int i;
  if (!atomic_compare_exchange_strong(&g_bt_mt_shutdown_done, &expected, 1))
    return;

  if (g_bt_mt_pool) {
    sj_bt_pool_destroy(g_bt_mt_pool);
    g_bt_mt_pool = NULL;
  }

  for (i = 0; i < SJ_BT_POOL_MAX_THREADS; i++) {
    if (g_bt_worker_solvers[i]) {
      if (g_opt_pie)
        ((bt_solver_dtor_fn)(g_opt_pie + DST_OFF_BT_SOLVER_DTOR))(g_bt_worker_solvers[i]);
      free(g_bt_worker_solvers[i]);
      g_bt_worker_solvers[i] = NULL;
    }
    free(g_bt_stages[i].items);
    g_bt_stages[i].items = NULL;
    g_bt_stages[i].cnt = 0;
    g_bt_stages[i].cap = 0;
  }

  free(g_bt_par_pairs);   g_bt_par_pairs = NULL;   g_bt_par_pairs_cap = 0;
  free(g_bt_ser_pairs);   g_bt_ser_pairs = NULL;   g_bt_ser_pairs_cap = 0;
  free(g_bt_isl_bodies);  g_bt_isl_bodies = NULL;  g_bt_isl_bodies_cap = 0;
  free(g_bt_isl_descs);   g_bt_isl_descs = NULL;   g_bt_isl_descs_cap = 0;
  free(g_bt_isl_man_cnts); g_bt_isl_man_cnts = NULL;
  free(g_bt_isl_workers);  g_bt_isl_workers = NULL;
  free(g_bt_isl_par_idx);  g_bt_isl_par_idx = NULL;
  g_bt_isl_par_cap = 0;
  /* Opt 55A/C worker buffers */
  {
    int wi;
    for (wi = 0; wi < SJ_BT_POOL_MAX_THREADS; wi++) {
      free(g_bt_bp_new[wi].items);
      g_bt_bp_new[wi].items = NULL;
      g_bt_bp_new[wi].cnt = 0;
      g_bt_bp_new[wi].cap = 0;
    }
  }
  free(g_bt_aabb_objs);    g_bt_aabb_objs = NULL;
  free(g_bt_aabb_status);  g_bt_aabb_status = NULL;
  g_bt_aabb_cap = 0;
  free(g_bt_col_dyn);      g_bt_col_dyn = NULL;    g_bt_col_dyn_cap = 0;
  free(g_bt_col_a);        g_bt_col_a = NULL;
  free(g_bt_col_b);        g_bt_col_b = NULL;
  free(g_bt_col_c_ord);    g_bt_col_c_ord = NULL;
  free(g_bt_col_c_f0);     g_bt_col_c_f0 = NULL;
  free(g_bt_col_c_f1);     g_bt_col_c_f1 = NULL;   g_bt_col_c_cap = 0;
  free(g_bt_col_f_ci);     g_bt_col_f_ci = NULL;
  free(g_bt_col_f_ovf);    g_bt_col_f_ovf = NULL;  g_bt_col_f_cap = 0;
  free(g_bt_man_ids);      g_bt_man_ids = NULL;
  free(g_bt_man_tmp);      g_bt_man_tmp = NULL;    g_bt_man_sort_cap = 0;
  free(g_bt_man_counts);   g_bt_man_counts = NULL; g_bt_man_counts_cap = 0;
}

__attribute__((destructor))
static void sj_bt_mt_dso_destructor(void)
{
  sj_bt_mt_cleanup();
}

static inline int sj_bt_shape_is_single_cap_or_sphere(const uint8_t *comp_shape)
{
  const uint8_t *child, *cs;
  int stype;
  const float *scale;
  if (!comp_shape) return 0;
  if (*(const int *)(comp_shape + 0x08) != 31) return 0;
  if (*(const int *)(comp_shape + 0x1c) != 1)  return 0;
  child = *(const uint8_t *const *)(comp_shape + 0x28);
  if (!child) return 0;
  cs = *(const uint8_t *const *)(child + 0x40);
  if (!cs) return 0;
  stype = *(const int *)(cs + 0x08);
  if (stype != 8 && stype != 10) return 0;
  if (stype == 10 && *(const int *)(cs + 0x40) != 1) return 0;
  scale = (const float *)(cs + 0x18);
  if (scale[0] != 1.0f || scale[1] != 1.0f || scale[2] != 1.0f) return 0;
  return 1;
}

/* Stack-local btCollisionObjectWrapper matching Bullet 2.8x (40B, 0x38d49a). */
typedef struct SjBtObjWrap {
  const void *parent;
  const void *shape;
  const void *colObj;
  const void *worldTrans;
  int32_t partId;
  int32_t index;
} SjBtObjWrap;

static inline void sj_bt_emit_existing_manifold_worker(uint8_t *algo,
                                                       uint8_t *co0,
                                                       uint8_t *co1,
                                                       void *m,
                                                       const float normalOnB[3],
                                                       const float pointOnB[3],
                                                       float depth)
{
  typedef void (*res_ctor_fn)(void *res, const void *w0, const void *w1);
  typedef void (*add_cp_fn)(void *res, const float *n, const float *p, float d);
  typedef void (*refresh_fn)(void *manifold, const void *trA, const void *trB);
  SjBtObjWrap w0, w1;
  __attribute__((aligned(16))) uint8_t res[64];
  float n4[4], p4[4];

  w0.parent = NULL; w0.shape = *(const void *const *)(co0 + 0xc8);
  w0.colObj = co0;  w0.worldTrans = co0 + 0x08;
  w0.partId = -1;   w0.index = -1;
  w1.parent = NULL; w1.shape = *(const void *const *)(co1 + 0xc8);
  w1.colObj = co1;  w1.worldTrans = co1 + 0x08;
  w1.partId = -1;   w1.index = -1;

  ((res_ctor_fn)(g_opt_pie + DST_OFF_BT_MANIFOLD_RES_CTOR))(res, &w0, &w1);
  *(void **)(res + 0x08) = m;
  *(int *)(res + 0x20) = -1;
  *(int *)(res + 0x24) = -1;
  *(int *)(res + 0x28) = 0;
  *(int *)(res + 0x2c) = 0;

  n4[0] = normalOnB[0]; n4[1] = normalOnB[1]; n4[2] = normalOnB[2]; n4[3] = 0.0f;
  p4[0] = pointOnB[0];  p4[1] = pointOnB[1];  p4[2] = pointOnB[2];  p4[3] = 0.0f;
  ((add_cp_fn)(g_opt_pie + DST_OFF_BT_MANIFOLD_ADD_CP))(res, n4, p4, depth);

  if (algo[0x40] != 0 && *(const int *)((const uint8_t *)m + 0x318) > 0) {
    const void *trA = (*(const void *const *)((const uint8_t *)m + 0x308) == (const void *)co0)
                          ? (const void *)(co0 + 0x08)
                          : (const void *)(co1 + 0x08);
    const void *trB = (*(const void *const *)((const uint8_t *)m + 0x308) == (const void *)co0)
                          ? (const void *)(co1 + 0x08)
                          : (const void *)(co0 + 0x08);
    ((refresh_fn)(g_opt_pie + DST_OFF_BT_MANIFOLD_REFRESH))(m, trA, trB);
  }
}

/* Opt 59D-1: Bit-exact stationary motion-state SetPosition skip decision.
   Returns 1 ONLY when cTransformComponent::SetPosition(tr, {nx,ny,nz}) is
   guaranteed to leave local pos, world pos, dirty flags, scene node, children,
   and follower listeners bit-for-bit unchanged. */
SJ_OPT_API int sj_bt_sync_motion_can_skip_pos(float nx, float ny, float nz,
                                              const float tr_lpos[3],
                                              const float tr_wpos[3],
                                              uint16_t dirty_flags,
                                              const void *parent,
                                              const void *foll_beg,
                                              const void *foll_end)
{
  if (!tr_lpos || !tr_wpos)
    return 0;
  if (parent != NULL)
    return 0;
  if (foll_beg != foll_end)
    return 0;
  if ((dirty_flags & 0x0eu) != 0)
    return 0;
  if (!(nx == tr_lpos[0] && ny == tr_lpos[1] && nz == tr_lpos[2]))
    return 0;
  if (!(nx == tr_wpos[0] && ny == tr_wpos[1] && nz == tr_wpos[2]))
    return 0;
  return 1;
}

/* Opt 59D-2: Read-only stackless btQuantizedBvh leaf-overlap query matching
   0x3d4e30 + 0x3d4c10 exact quantization & node layout.
   Returns 0 iff mathematically ZERO leaves overlap [aabb_min, aabb_max];
   returns 1 if any leaf overlaps OR if the BVH is unquantized/non-stackless. */
SJ_OPT_API int sj_bt_quantized_bvh_has_overlap(const uint8_t *bvh,
                                               const float aabb_min[3],
                                               const float aabb_max[3])
{
  const float *bmin, *bmax, *bquant;
  const uint8_t *nodes;
  int32_t cur_node_idx, idx;
  uint16_t qmin[3], qmax[3];
  int axis;

  if (!bvh || !aabb_min || !aabb_max)
    return 1;
  if (bvh[0x40] == 0)
    return 1;
  if (*(const int32_t *)(bvh + 0xc8) != 0)
    return 1;
  cur_node_idx = *(const int32_t *)(bvh + 0x3c);
  nodes = *(const uint8_t *const *)(bvh + 0xb8);
  if (cur_node_idx <= 0 || !nodes)
    return 0;

  bmin   = (const float *)(bvh + 0x08);
  bmax   = (const float *)(bvh + 0x18);
  bquant = (const float *)(bvh + 0x28);

  if (aabb_max[0] < bmin[0] || aabb_min[0] > bmax[0] ||
      aabb_max[1] < bmin[1] || aabb_min[1] > bmax[1] ||
      aabb_max[2] < bmin[2] || aabb_min[2] > bmax[2]) {
    return 0;
  }

  for (axis = 0; axis < 3; axis++) {
    float v0 = aabb_min[axis];
    float v1 = aabb_max[axis];
    int32_t i0, i1;
    if (v0 < bmin[axis]) v0 = bmin[axis];
    if (v0 > bmax[axis]) v0 = bmax[axis];
    if (v1 < bmin[axis]) v1 = bmin[axis];
    if (v1 > bmax[axis]) v1 = bmax[axis];
    i0 = (int32_t)((v0 - bmin[axis]) * bquant[axis]);
    i1 = (int32_t)((v1 - bmin[axis]) * bquant[axis] + 1.0f);
    if (i0 < 0) i0 = 0;
    if (i0 > 65534) i0 = 65534;
    if (i1 < 1) i1 = 1;
    if (i1 > 65535) i1 = 65535;
    qmin[axis] = (uint16_t)(i0 & ~1);
    qmax[axis] = (uint16_t)(i1 | 1);
  }

  idx = 0;
  while (idx < cur_node_idx) {
    const uint8_t *nd = nodes + (size_t)idx * 16u;
    const uint16_t *nmin = (const uint16_t *)(nd + 0x00);
    const uint16_t *nmax = (const uint16_t *)(nd + 0x06);
    int32_t esc = *(const int32_t *)(nd + 0x0c);
    int overlap = (qmin[0] <= nmax[0] && qmax[0] >= nmin[0] &&
                   qmin[1] <= nmax[1] && qmax[1] >= nmin[1] &&
                   qmin[2] <= nmax[2] && qmax[2] >= nmin[2]);
    if (overlap) {
      if (esc >= 0)
        return 1;
      idx++;
    } else {
      idx += (esc >= 0) ? 1 : (-esc);
    }
  }
  return 0;
}

typedef struct SjBtNarrowJob {
  const SjBtParPair *pairs;
  size_t n_pairs;
} SjBtNarrowJob;

static void sj_bt_narrow_worker_fn(int tid, int nthreads, void *ctx)
{
  const SjBtNarrowJob *job = (const SjBtNarrowJob *)ctx;
  size_t n = job->n_pairs;
  size_t start = (n * (size_t)tid) / (size_t)nthreads;
  size_t end   = (n * (size_t)(tid + 1)) / (size_t)nthreads;
  SjBtWorkerStage *st = &g_bt_stages[tid];
  size_t k;

  st->cnt = 0;

  for (k = start; k < end; k++) {
    const SjBtParPair *pp = &job->pairs[k];
    uint8_t *algo = pp->algo;
    uint8_t *co0 = pp->co0;
    uint8_t *co1 = pp->co1;
    float normalOnB[3], pointOnB[3], depth = 0.0f, skip_thresh = 0.0f;

    if (k + 4u < end) {
      const SjBtParPair *pp4 = &job->pairs[k + 4u];
      __builtin_prefetch(pp4->co0, 0, 1);
      __builtin_prefetch(pp4->co1, 0, 1);
      if (pp4->algo) __builtin_prefetch(pp4->algo, 0, 1);
    }

    if (pp->kind == 5) {
      int swapped = pp->swapped;
      const uint8_t *compCo  = swapped ? co1 : co0;
      const uint8_t *triCo   = swapped ? co0 : co1;
      const uint8_t *compShape = *(const uint8_t *const *)(compCo + 0xc8);
      const uint8_t *triShape  = *(const uint8_t *const *)(triCo + 0xc8);
      const uint8_t *bvh = *(const uint8_t *const *)(triShape + 0x48);
      float c[3], u[3], h, r;
      int has_overlap = 1;
      if (sj_bt_extract_single_cap_or_sphere(compShape, (const float *)(compCo + 0x08),
                                             c, u, &h, &r)) {
        const float *triTr = (const float *)(triCo + 0x08);
        float dx = c[0] - triTr[12];
        float dy = c[1] - triTr[13];
        float dz = c[2] - triTr[14];
        float lc0 = triTr[0]*dx + triTr[4]*dy + triTr[8]*dz;
        float lc1 = triTr[1]*dx + triTr[5]*dy + triTr[9]*dz;
        float lc2 = triTr[2]*dx + triTr[6]*dy + triTr[10]*dz;
        float lu0 = triTr[0]*u[0] + triTr[4]*u[1] + triTr[8]*u[2];
        float lu1 = triTr[1]*u[0] + triTr[5]*u[1] + triTr[9]*u[2];
        float lu2 = triTr[2]*u[0] + triTr[6]*u[1] + triTr[10]*u[2];
        float pad = r + *(const float *)(triShape + 0x18) + 0.12f;
        float ex0 = fabsf(lu0) * h + pad;
        float ex1 = fabsf(lu1) * h + pad;
        float ex2 = fabsf(lu2) * h + pad;
        float lmin[3], lmax[3];
        lmin[0] = lc0 - ex0; lmax[0] = lc0 + ex0;
        lmin[1] = lc1 - ex1; lmax[1] = lc1 + ex1;
        lmin[2] = lc2 - ex2; lmax[2] = lc2 + ex2;
        has_overlap = sj_bt_quantized_bvh_has_overlap(bvh, lmin, lmax);
      }
      if (!has_overlap)
        continue;
      if (st->cnt == st->cap) {
        size_t ncap = (st->cap > 0) ? (st->cap * 2u) : 64u;
        SjBtStagedContact *nitems = (SjBtStagedContact *)realloc(
            st->items, ncap * sizeof(SjBtStagedContact));
        if (!nitems) continue;
        st->items = nitems;
        st->cap = ncap;
      }
      {
        SjBtStagedContact *sc = &st->items[st->cnt++];
        sc->pair_idx = pp->pair_idx;
        sc->algo = NULL;
        sc->co0 = co0;
        sc->co1 = co1;
        sc->normalOnB[0] = 0.0f; sc->normalOnB[1] = 0.0f; sc->normalOnB[2] = 0.0f;
        sc->pointOnB[0] = 0.0f;  sc->pointOnB[1] = 0.0f;  sc->pointOnB[2] = 0.0f;
        sc->depth = 0.0f;
        sc->skip_thresh = 0.0f;
      }
      continue;
    }

    if (pp->kind == 1 || pp->kind == 3) {
      const uint8_t *s0 = *(const uint8_t *const *)(co0 + 0xc8);
      const uint8_t *s1 = *(const uint8_t *const *)(co1 + 0xc8);
      float c0[3], u0[3], h0, r0, c1[3], u1[3], h1, r1;
      if (!sj_bt_extract_single_cap_or_sphere(s0, (const float *)(co0 + 0x08), c0, u0, &h0, &r0) ||
          !sj_bt_extract_single_cap_or_sphere(s1, (const float *)(co1 + 0x08), c1, u1, &h1, &r1))
        continue;
      if (algo) {
        *(int *)(algo + 0x44) = *(const int *)(s0 + 0x60);
        *(int *)(algo + 0x48) = *(const int *)(s1 + 0x60);
      }
      sj_bt_capsule_capsule_contact(c0, u0, h0, r0, c1, u1, h1, r1,
                                    normalOnB, pointOnB, &depth);
      skip_thresh = (r0 + r1) * 0.05f + 0.05f;
    } else {
      int swapped = pp->swapped;
      const uint8_t *compCo  = swapped ? co1 : co0;
      const uint8_t *otherCo = swapped ? co0 : co1;
      const uint8_t *compShape  = *(const uint8_t *const *)(compCo + 0xc8);
      const uint8_t *otherShape = *(const uint8_t *const *)(otherCo + 0xc8);
      const float *pTr = (const float *)(otherCo + 0x08);
      float c[3], u[3], h, r;
      float lnx = *(const float *)(otherShape + 0x3c);
      float lny = *(const float *)(otherShape + 0x40);
      float lnz = *(const float *)(otherShape + 0x44);
      float lconst = *(const float *)(otherShape + 0x4c);
      float wn[3], wd;

      if (!sj_bt_extract_single_cap_or_sphere(compShape, (const float *)(compCo + 0x08),
                                              c, u, &h, &r))
        continue;
      wn[0] = pTr[0]*lnx + pTr[1]*lny + pTr[2]*lnz;
      wn[1] = pTr[4]*lnx + pTr[5]*lny + pTr[6]*lnz;
      wn[2] = pTr[8]*lnx + pTr[9]*lny + pTr[10]*lnz;
      wd = (wn[0]*pTr[12] + wn[1]*pTr[13] + wn[2]*pTr[14]) + lconst;

      sj_bt_capsule_plane_contact(c, u, h, r, wn, wd, swapped,
                                  normalOnB, pointOnB, &depth);
      skip_thresh = r * 0.05f + 0.05f;
    }

    {
      void *m = algo ? *(void **)(algo + 0x38) : NULL;
      if (m) {
        if (!g_opt_bullet_v4 || depth <= skip_thresh ||
            *(const int *)((const uint8_t *)m + 0x318) > 0) {
          sj_bt_emit_existing_manifold_worker(algo, co0, co1, m,
                                              normalOnB, pointOnB, depth);
        }
      } else if (depth <= skip_thresh) {
        if (st->cnt == st->cap) {
          size_t ncap = (st->cap > 0) ? (st->cap * 2u) : 64u;
          SjBtStagedContact *nitems = (SjBtStagedContact *)realloc(
              st->items, ncap * sizeof(SjBtStagedContact));
          if (!nitems) continue;
          st->items = nitems;
          st->cap = ncap;
        }
        {
          SjBtStagedContact *sc = &st->items[st->cnt++];
          sc->pair_idx = pp->pair_idx;
          sc->algo = algo;
          sc->co0 = co0;
          sc->co1 = co1;
          sc->normalOnB[0] = normalOnB[0];
          sc->normalOnB[1] = normalOnB[1];
          sc->normalOnB[2] = normalOnB[2];
          sc->pointOnB[0] = pointOnB[0];
          sc->pointOnB[1] = pointOnB[1];
          sc->pointOnB[2] = pointOnB[2];
          sc->depth = depth;
          sc->skip_thresh = skip_thresh;
        }
      }
    }
  }
}

/* Opt 42C: Deterministic parallel btCollisionDispatcher::dispatchAllCollisionPairs (0x38d830). */
static void sj_bt_dispatch_all_pairs_hook(void *dispatcher, void *pairCache,
                                          const void *dispatchInfo, void *dispArg)
{
  typedef uint8_t (*needs_coll_fn)(void *disp, const void *b0, const void *b1);
  typedef void (*near_cb_fn)(void *pair, void *disp, const void *dispatchInfo);
  typedef void *(*disp_new_manifold_fn)(void *disp, const void *b0, const void *b1);

  uint8_t *disp = (uint8_t *)dispatcher;
  uint8_t *pc = (uint8_t *)pairCache;
  int pair_count;
  uint8_t *pairs_base;
  void *proc_cb, *dest_cb, *add_cb;
  void *cc_vtbl, *comp_vtbl;
  size_t n_par = 0, n_ser = 0;
  int i;

  if (!g_bt_mt_narrow_on || !g_bt_mt_pool || g_bt_mt_pool->num_threads < 2 ||
      !pc || !disp || !dispatchInfo ||
      *(void **)pc != (void *)(g_opt_pie + DST_OFF_BT_PAIRCACHE_VTBL) ||
      *(void **)(disp + 0x60) != (void *)(g_opt_pie + DST_OFF_BT_DEFAULT_NEAR_CB) ||
      *(const int *)((const uint8_t *)dispatchInfo + 0x08) != 1) {
    g_orig_bt_dispatch_all_pairs(dispatcher, pairCache, dispatchInfo, dispArg);
    return;
  }

  /* Verify global contact callbacks are read-only / NULL before parallelizing. */
  proc_cb = *(void **)(g_opt_pie + DST_OFF_BT_CONTACT_PROC_CB_PTR);
  dest_cb = *(void **)(g_opt_pie + DST_OFF_BT_CONTACT_DEST_CB_PTR);
  add_cb  = *(void **)(g_opt_pie + DST_OFF_BT_CONTACT_ADD_CB_PTR);
  if ((proc_cb != NULL && proc_cb != (void *)(g_opt_pie + DST_OFF_CONTACT_CB)) ||
      dest_cb != NULL || add_cb != NULL) {
    g_orig_bt_dispatch_all_pairs(dispatcher, pairCache, dispatchInfo, dispArg);
    return;
  }

  pair_count = *(const int *)(pc + 0x0c);
  if (pair_count < g_bt_mt_min_pairs) {
    g_orig_bt_dispatch_all_pairs(dispatcher, pairCache, dispatchInfo, dispArg);
    return;
  }

  pairs_base = *(uint8_t **)(pc + 0x18);
  if (!pairs_base) {
    g_orig_bt_dispatch_all_pairs(dispatcher, pairCache, dispatchInfo, dispArg);
    return;
  }

  if ((size_t)pair_count > g_bt_par_pairs_cap) {
    size_t ncap = (size_t)pair_count + 256u;
    SjBtParPair *np = (SjBtParPair *)realloc(g_bt_par_pairs, ncap * sizeof(SjBtParPair));
    if (!np) {
      g_orig_bt_dispatch_all_pairs(dispatcher, pairCache, dispatchInfo, dispArg);
      return;
    }
    g_bt_par_pairs = np;
    g_bt_par_pairs_cap = ncap;
  }
  if ((size_t)pair_count > g_bt_ser_pairs_cap) {
    size_t ncap = (size_t)pair_count + 256u;
    uint32_t *ns = (uint32_t *)realloc(g_bt_ser_pairs, ncap * sizeof(uint32_t));
    if (!ns) {
      g_orig_bt_dispatch_all_pairs(dispatcher, pairCache, dispatchInfo, dispArg);
      return;
    }
    g_bt_ser_pairs = ns;
    g_bt_ser_pairs_cap = ncap;
  }

  cc_vtbl   = (void *)(g_opt_pie + DST_OFF_BT_CC_VTBL);
  comp_vtbl = (void *)(g_opt_pie + DST_OFF_BT_COMP_VTBL);
  void *trimesh_vtbl    = (void *)(g_opt_pie + DST_OFF_BT_TRIMESH_VTBL);
  void *cc_concave_vtbl = (void *)(g_opt_pie + DST_OFF_BT_CONVEX_CONCAVE_VTBL);

  /* Phase 1 (Main thread): Filter sleeping pairs and classify parallel vs serial. */
  uint64_t disp_t0 = __builtin_expect(g_opt_profile_cpp && g_prof_phys.active, 0) ? sj_prof_now_ns() : 0;
  uint32_t null_par = 0, bvh_par = 0;
  for (i = 0; i < pair_count; i++) {
    uint8_t *pair = pairs_base + (size_t)i * 0x20u;
    if (g_opt_bullet_v4 && i + 8 < pair_count) {
      uint8_t *pr8 = pairs_base + (size_t)(i + 8) * 0x20u;
      __builtin_prefetch(pr8, 0, 1);
      __builtin_prefetch(*(void *const *)(pr8 + 0x00), 0, 1);
      __builtin_prefetch(*(void *const *)(pr8 + 0x08), 0, 1);
    }
    if (g_opt_bullet_v4 && i + 4 < pair_count) {
      uint8_t *pr4 = pairs_base + (size_t)(i + 4) * 0x20u;
      uint8_t *q0 = *(uint8_t **)(pr4 + 0x00);
      uint8_t *q1 = *(uint8_t **)(pr4 + 0x08);
      if (q0) __builtin_prefetch(*(void *const *)q0, 0, 1);
      if (q1) __builtin_prefetch(*(void *const *)q1, 0, 1);
      if (*(void *const *)(pr4 + 0x10))
        __builtin_prefetch(*(void *const *)(pr4 + 0x10), 0, 1);
    }
    uint8_t *p0 = *(uint8_t **)(pair + 0x00);
    uint8_t *p1 = *(uint8_t **)(pair + 0x08);
    uint8_t *co0 = *(uint8_t **)p0;
    uint8_t *co1 = *(uint8_t **)p1;
    int s0_act = *(const int *)(co0 + 0xec);
    int s1_act = *(const int *)(co1 + 0xec);
    uint8_t *algo;
    uint32_t cflags;

    if ((s0_act == 2 || s0_act == 5) && (s1_act == 2 || s1_act == 5))
      continue;
    if (*(const int *)(co0 + 0x11c) != 0 || *(const int *)(co1 + 0x11c) != 0) {
      void *const *dvtbl = *(void *const *const *)disp;
      if (!((needs_coll_fn)dvtbl[0x30 / sizeof(void *)])(disp, co0, co1))
        continue;
    }

    cflags = *(const uint32_t *)(co0 + 0xe0) | *(const uint32_t *)(co1 + 0xe0);
    algo = *(uint8_t **)(pair + 0x10);
    if ((cflags & 0x8u) == 0 && algo == NULL && g_opt_bullet_mt_v3) {
      /* Opt 55B: Parallel analytical narrowphase for brand-new (algo == NULL)
         pairs — ~85% of fat-AABB pairs separate cleanly with ZERO findAlgorithm
         or btCompoundCompoundCollisionAlgorithm allocation! */
      const uint8_t *sh0 = *(const uint8_t *const *)(co0 + 0xc8);
      const uint8_t *sh1 = *(const uint8_t *const *)(co1 + 0xc8);
      if (sh0 && sh1) {
        int s0_cap = sj_bt_shape_is_single_cap_or_sphere(sh0);
        int s1_cap = sj_bt_shape_is_single_cap_or_sphere(sh1);
        if (s0_cap && s1_cap) {
          SjBtParPair *pp = &g_bt_par_pairs[n_par++];
          pp->pair_idx = (uint32_t)i;
          pp->kind = 3;
          pp->swapped = 0;
          pp->pad = 0;
          pp->algo = NULL;
          pp->co0 = co0;
          pp->co1 = co1;
          null_par++;
          continue;
        } else if (s0_cap && *(const int *)(sh1 + 0x08) == 28) {
          SjBtParPair *pp = &g_bt_par_pairs[n_par++];
          pp->pair_idx = (uint32_t)i;
          pp->kind = 4;
          pp->swapped = 0;
          pp->pad = 0;
          pp->algo = NULL;
          pp->co0 = co0;
          pp->co1 = co1;
          null_par++;
          continue;
        } else if (s1_cap && *(const int *)(sh0 + 0x08) == 28) {
          SjBtParPair *pp = &g_bt_par_pairs[n_par++];
          pp->pair_idx = (uint32_t)i;
          pp->kind = 4;
          pp->swapped = 1;
          pp->pad = 0;
          pp->algo = NULL;
          pp->co0 = co0;
          pp->co1 = co1;
          null_par++;
          continue;
        } else if (g_opt_bullet_v4 && s0_cap && *(const int *)(sh1 + 0x08) == 21 &&
                   *(void *const *)sh1 == trimesh_vtbl &&
                   *(const void *const *)(sh1 + 0x48) != NULL) {
          SjBtParPair *pp = &g_bt_par_pairs[n_par++];
          pp->pair_idx = (uint32_t)i;
          pp->kind = 5;
          pp->swapped = 0;
          pp->pad = 0;
          pp->algo = NULL;
          pp->co0 = co0;
          pp->co1 = co1;
          bvh_par++;
          continue;
        } else if (g_opt_bullet_v4 && s1_cap && *(const int *)(sh0 + 0x08) == 21 &&
                   *(void *const *)sh0 == trimesh_vtbl &&
                   *(const void *const *)(sh0 + 0x48) != NULL) {
          SjBtParPair *pp = &g_bt_par_pairs[n_par++];
          pp->pair_idx = (uint32_t)i;
          pp->kind = 5;
          pp->swapped = 1;
          pp->pad = 0;
          pp->algo = NULL;
          pp->co0 = co0;
          pp->co1 = co1;
          bvh_par++;
          continue;
        }
      }
    } else if ((cflags & 0x8u) == 0 && algo != NULL) {
      void *avtbl = *(void **)algo;
      if (avtbl == cc_vtbl) {
        typedef void (*bt_cc_rem_children_fn)(void *algo);
        const uint8_t *cache = *(const uint8_t *const *)(algo + 0x10);
        const uint8_t *sh0 = *(const uint8_t *const *)(co0 + 0xc8);
        const uint8_t *sh1 = *(const uint8_t *const *)(co1 + 0xc8);
        if (cache &&
            sj_bt_shape_is_single_cap_or_sphere(sh0) &&
            sj_bt_shape_is_single_cap_or_sphere(sh1)) {
          int csz = *(const int *)(cache + 0x0c);
          if (csz > 0 && g_bt_cc_rem_children_ok) {
            ((bt_cc_rem_children_fn)(g_opt_pie + DST_OFF_BT_CC_REMOVE_CHILDREN))(algo);
            csz = *(const int *)(cache + 0x0c);
          }
          if (csz == 0) {
            SjBtParPair *pp = &g_bt_par_pairs[n_par++];
            pp->pair_idx = (uint32_t)i;
            pp->kind = 1;
            pp->swapped = 0;
            pp->pad = 0;
            pp->algo = algo;
            pp->co0 = co0;
            pp->co1 = co1;
            continue;
          }
        }
      } else if (avtbl == comp_vtbl) {
        uint8_t swapped = (algo[0x30] != 0) ? 1u : 0u;
        const uint8_t *compCo  = swapped ? co1 : co0;
        const uint8_t *otherCo = swapped ? co0 : co1;
        const uint8_t *compShape  = *(const uint8_t *const *)(compCo + 0xc8);
        const uint8_t *otherShape = *(const uint8_t *const *)(otherCo + 0xc8);
        if (compShape && otherShape &&
            *(const int *)(compShape + 0x60) == *(const int *)(algo + 0x44) &&
            sj_bt_shape_is_single_cap_or_sphere(compShape)) {
          int otype = *(const int *)(otherShape + 0x08);
          if (otype == 28) {
            SjBtParPair *pp = &g_bt_par_pairs[n_par++];
            pp->pair_idx = (uint32_t)i;
            pp->kind = 2;
            pp->swapped = swapped;
            pp->pad = 0;
            pp->algo = algo;
            pp->co0 = co0;
            pp->co1 = co1;
            continue;
          } else if (g_opt_bullet_v4 && otype == 21 &&
                     *(void *const *)otherShape == trimesh_vtbl &&
                     *(const void *const *)(otherShape + 0x48) != NULL &&
                     *(const int *)(algo + 0x14) == 1) {
            uint8_t *const *carr = *(uint8_t *const *const *)(algo + 0x20);
            const uint8_t *calgo = carr ? carr[0] : NULL;
            if (calgo && *(void *const *)calgo == cc_concave_vtbl) {
              const uint8_t *cman = *(const uint8_t *const *)(calgo + 0x70);
              if (!cman || *(const int *)(cman + 0x318) == 0) {
                SjBtParPair *pp = &g_bt_par_pairs[n_par++];
                pp->pair_idx = (uint32_t)i;
                pp->kind = 5;
                pp->swapped = swapped;
                pp->pad = 0;
                pp->algo = NULL;
                pp->co0 = co0;
                pp->co1 = co1;
                bvh_par++;
                continue;
              }
            }
          }
        }
      }
    }

    if (__builtin_expect(disp_t0 != 0, 0)) {
      if ((cflags & 0x8u) != 0) g_prof_phys.disp_ser_cf++;
      else if (algo == NULL) {
        const uint8_t *sh0 = *(const uint8_t *const *)(co0 + 0xc8);
        const uint8_t *sh1 = *(const uint8_t *const *)(co1 + 0xc8);
        g_prof_phys.disp_ser_nsh++;
        if (sh0 && sh1) {
          g_prof_phys.disp_ser_s0t = (uint32_t)*(const int *)(sh0 + 0x08);
          g_prof_phys.disp_ser_s1t = (uint32_t)*(const int *)(sh1 + 0x08);
        }
      } else {
        void *av = *(void **)algo;
        if (av == cc_vtbl) g_prof_phys.disp_ser_cc++;
        else if (av == comp_vtbl) g_prof_phys.disp_ser_cmp++;
        else {
          g_prof_phys.disp_ser_av++;
          g_prof_phys.disp_ser_vt = (uintptr_t)av - g_opt_pie;
        }
      }
    }
    g_bt_ser_pairs[n_ser++] = (uint32_t)i;
  }

  if (n_par < (size_t)g_bt_mt_min_pairs) {
    /* Not enough parallel pairs after sleeping filter: run serial directly. */
    g_orig_bt_dispatch_all_pairs(dispatcher, pairCache, dispatchInfo, dispArg);
    if (__builtin_expect(disp_t0 != 0, 0)) {
      g_prof_phys.disp_calls++;
      g_prof_phys.disp_total += (uint32_t)pair_count;
      g_prof_phys.disp_ser += (uint32_t)(n_par + n_ser);
      g_prof_phys.ns_disp_total += sj_prof_now_ns() - disp_t0;
    }
    return;
  }

  /* Phase 2 (Parallel): Static disjoint slices across workers. */
  uint64_t disp_t1 = __builtin_expect(disp_t0 != 0, 0) ? sj_prof_now_ns() : 0;
  {
    SjBtNarrowJob job;
    job.pairs = g_bt_par_pairs;
    job.n_pairs = n_par;
    sj_bt_pool_run(g_bt_mt_pool, sj_bt_narrow_worker_fn, &job);
  }
  uint64_t disp_t2 = __builtin_expect(disp_t0 != 0, 0) ? sj_prof_now_ns() : 0;

  /* Phase 3 (Main thread): Deterministic ascending pair_idx commit of new manifolds
     interleaved in exact pair_idx order with serial pairs -> bit-identical m_manifoldsPtr! */
  {
    near_cb_fn near_cb = (near_cb_fn)(g_opt_pie + DST_OFF_BT_DEFAULT_NEAR_CB);
    int nw = g_bt_mt_pool->num_threads;
    int w = 0;
    size_t sw = 0, iser = 0;
    uint32_t null_staged = 0;

    while (w < nw && sw >= g_bt_stages[w].cnt) { w++; sw = 0; }

    while (w < nw || iser < n_ser) {
      int take_staged = 0;
      if (w < nw && iser < n_ser) {
        if (g_bt_stages[w].items[sw].pair_idx < g_bt_ser_pairs[iser])
          take_staged = 1;
      } else if (w < nw) {
        take_staged = 1;
      }

      if (take_staged) {
        const SjBtStagedContact *sc = &g_bt_stages[w].items[sw];
        uint8_t *algo = sc->algo;
        if (!algo) {
          /* Opt 55B: Only the ~15% of algo==NULL pairs that actually penetrate
             invoke near_cb (findAlgorithm + analytical hook) in ascending order! */
          uint8_t *pair = pairs_base + (size_t)sc->pair_idx * 0x20u;
          null_staged++;
          near_cb(pair, dispatcher, dispatchInfo);
        } else {
          void *m = *(void **)(algo + 0x38);
          if (!m) {
            void *adisp = *(void **)(algo + 0x08);
            void *const *dvtbl = *(void *const *const *)adisp;
            m = ((disp_new_manifold_fn)dvtbl[0x18 / sizeof(void *)])(
                adisp, sc->co0, sc->co1);
            if (m) {
              *(void **)(algo + 0x38) = m;
              algo[0x40] = 1;
            }
          }
          if (m) {
            sj_bt_emit_existing_manifold_worker(algo, sc->co0, sc->co1, m,
                                                sc->normalOnB, sc->pointOnB,
                                                sc->depth);
          }
        }
        sw++;
        while (w < nw && sw >= g_bt_stages[w].cnt) { w++; sw = 0; }
      } else {
        uint32_t pidx = g_bt_ser_pairs[iser++];
        uint8_t *pair = pairs_base + (size_t)pidx * 0x20u;
        near_cb(pair, dispatcher, dispatchInfo);
      }
    }
    if (__builtin_expect(disp_t0 != 0, 0)) {
      uint64_t disp_t3 = sj_prof_now_ns();
      g_prof_phys.disp_calls++;
      g_prof_phys.disp_total += (uint32_t)pair_count;
      g_prof_phys.disp_par += (uint32_t)n_par;
      g_prof_phys.disp_ser += (uint32_t)n_ser;
      g_prof_phys.disp_null_par += null_par;
      g_prof_phys.disp_null_staged += null_staged;
      g_prof_phys.disp_bvh_par += bvh_par;
      g_prof_phys.ns_disp_p1 += disp_t1 - disp_t0;
      g_prof_phys.ns_disp_p2 += disp_t2 - disp_t1;
      g_prof_phys.ns_disp_p3 += disp_t3 - disp_t2;
      g_prof_phys.ns_disp_total += disp_t3 - disp_t0;
    }
  }
}

/* Opt 42D: Deterministic Parallel Island Solver (0x3829b0). */
static inline int sj_bt_manifold_island_id(const void *m)
{
  const uint8_t *b0 = *(const uint8_t *const *)((const uint8_t *)m + 0x308);
  int id = *(const int *)(b0 + 0xe4);
  if (id >= 0) return id;
  {
    const uint8_t *b1 = *(const uint8_t *const *)((const uint8_t *)m + 0x310);
    return *(const int *)(b1 + 0xe4);
  }
}

static int sj_bt_manifold_id_cmp(const void *pa, const void *pb)
{
  int ia = sj_bt_manifold_island_id(*(const void *const *)pa);
  int ib = sj_bt_manifold_island_id(*(const void *const *)pb);
  return (ia < ib) ? -1 : ((ia > ib) ? 1 : 0);
}

typedef struct SjBtIslandJob {
  void **bodies_flat;
  void **manifolds;
  const SjBtIslandDesc *descs;
  const int *par_indices;
  const int *worker_of_par;
  int n_par;
  const void *solver_info;
  void *debug_drawer;
  void *dispatcher;
} SjBtIslandJob;

static void sj_bt_island_worker_fn(int tid, int nthreads, void *ctx)
{
  typedef float (*solve_group_fn)(void *solver, void **bodies, int numBodies,
                                  void **manifolds, int numManifolds,
                                  void **constraints, int numConstraints,
                                  const void *solverInfo, void *debugDrawer,
                                  void *dispatcher);
  typedef void (*solver_ctor_fn)(void *solver);
  const SjBtIslandJob *job = (const SjBtIslandJob *)ctx;
  void *solver = g_bt_worker_solvers[tid];
  solve_group_fn solve_group =
      (solve_group_fn)(g_opt_pie + DST_OFF_BT_SOLVER_SOLVE_GROUP);
  int p;
  (void)nthreads;

  if (!solver) {
    if (posix_memalign(&solver, 16, 0x140u) != 0 || !solver)
      return;
    memset(solver, 0, 0x140u);
    ((solver_ctor_fn)(g_opt_pie + DST_OFF_BT_SOLVER_CTOR))(solver);
    g_bt_worker_solvers[tid] = solver;
  }

  for (p = 0; p < job->n_par; p++) {
    const SjBtIslandDesc *d;
    void **bptr, **mptr;
    if (job->worker_of_par[p] != tid)
      continue;
    d = &job->descs[job->par_indices[p]];
    bptr = (d->body_cnt > 0) ? (job->bodies_flat + d->body_off) : NULL;
    mptr = (d->man_cnt > 0)  ? (job->manifolds + d->man_off) : NULL;
    solve_group(solver, bptr, d->body_cnt, mptr, d->man_cnt,
                NULL, 0, job->solver_info, job->debug_drawer, job->dispatcher);
  }
}

SJ_OPT_API int sj_bt_should_parallel_islands(int n_par, int total_par_mans)
{
  return (n_par >= 2 && total_par_mans >= 24) ? 1 : 0;
}

/* Opt 55D: Giant-island graph-colored parallel Bullet constraint solver. */
SJ_OPT_API int sj_bt_should_parallel_giant_island(int man_cnt, int has_kinematic,
                                                  int num_threads)
{
  return (!has_kinematic && man_cnt >= 96 && num_threads >= 2) ? 1 : 0;
}

/* Opt 59C-3: Only engage giant-island colored barrier solver when a single
   island truly dominates >50% of all parallel manifolds (>= 512 manifolds).
   Otherwise, 4-thread LPT solves ALL islands (including setup + finish!) in
   parallel with zero barrier overhead! */
SJ_OPT_API int sj_bt_should_parallel_giant_island_v2(int man_cnt,
                                                     int has_kinematic,
                                                     int num_threads,
                                                     int total_par_mans)
{
  if (has_kinematic || num_threads < 2)
    return 0;
  if (man_cnt < 512)
    return 0;
  return (man_cnt * 2 > total_par_mans) ? 1 : 0;
}

/* Opt 59C-2: O(M + R) stable counting sort of manifolds by islandId ascending
   (eliminates 200-460us/frame qsort comparator + pointer-chase overhead).
   Returns 1 on success, 0 if range exceeds counts_cap (caller falls back to qsort). */
SJ_OPT_API int sj_bt_counting_sort_manifolds(void **mans, int n,
                                             const int32_t *ids,
                                             void **tmp, uint32_t *counts,
                                             size_t counts_cap)
{
  int32_t mn, mx;
  size_t range, r;
  uint32_t sum;
  int i;

  if (!mans || !ids || !tmp || !counts || n <= 1)
    return 1;

  mn = ids[0];
  mx = ids[0];
  for (i = 1; i < n; i++) {
    int32_t v = ids[i];
    if (v < mn) mn = v;
    if (v > mx) mx = v;
  }
  if (mn == mx)
    return 1;
  if (mx < mn)
    return 0;
  range = (size_t)((int64_t)mx - (int64_t)mn + 1);
  if (range > counts_cap)
    return 0;

  memset(counts, 0, range * sizeof(uint32_t));
  for (i = 0; i < n; i++)
    counts[(size_t)((int64_t)ids[i] - (int64_t)mn)]++;

  sum = 0;
  for (r = 0; r < range; r++) {
    uint32_t c = counts[r];
    counts[r] = sum;
    sum += c;
  }

  for (i = 0; i < n; i++) {
    size_t b = (size_t)((int64_t)ids[i] - (int64_t)mn);
    tmp[counts[b]++] = mans[i];
  }
  memcpy(mans, tmp, (size_t)n * sizeof(void *));
  return 1;
}

SJ_OPT_API int sj_bt_color_constraints(int32_t n_bodies, const uint8_t *body_is_dyn,
                                       int32_t n_contacts, const int32_t *c_body_a,
                                       const int32_t *c_body_b,
                                       int32_t n_frics, const int32_t *f_contact_idx,
                                       int32_t *out_contact_order,
                                       int32_t *out_c_fric0,
                                       int32_t *out_c_fric1,
                                       int32_t *out_fric_overflow,
                                       SjBtColorPlan *out_plan)
{
  uint64_t stack_masks[512];
  uint8_t  stack_ccol[2048];
  uint64_t *used_masks = stack_masks;
  uint8_t  *c_color = stack_ccol;
  int heap_masks = 0, heap_ccol = 0;
  int32_t c_counts[SJ_BT_SOLVER_MAX_COLORS + 1u];
  int32_t c_cursor[SJ_BT_SOLVER_MAX_COLORS + 1u];
  int32_t n_colors = 0;
  int32_t fric_ovf_cnt = 0;
  int32_t i, c, off;

  if (!body_is_dyn || !c_body_a || !c_body_b || !out_contact_order || !out_plan ||
      n_bodies <= 0 || n_contacts <= 0 || n_frics < 0)
    return 0;
  if (n_frics > 0 && (!f_contact_idx || !out_c_fric0 || !out_c_fric1 || !out_fric_overflow))
    return 0;

  if ((size_t)n_bodies > 512u) {
    used_masks = (uint64_t *)calloc((size_t)n_bodies, sizeof(uint64_t));
    if (!used_masks)
      return 0;
    heap_masks = 1;
  } else {
    memset(used_masks, 0, (size_t)n_bodies * sizeof(uint64_t));
  }

  if ((size_t)n_contacts > 2048u) {
    c_color = (uint8_t *)malloc((size_t)n_contacts * sizeof(uint8_t));
    if (!c_color) {
      if (heap_masks) free(used_masks);
      return 0;
    }
    heap_ccol = 1;
  }

  memset(c_counts, 0, sizeof(c_counts));

  for (i = 0; i < n_contacts; i++) {
    int32_t idA = c_body_a[i];
    int32_t idB = c_body_b[i];
    uint64_t conflict = 0ULL;
    uint8_t dynA, dynB;
    int32_t col;

    if (idA < 0 || idA >= n_bodies || idB < 0 || idB >= n_bodies) {
      if (heap_masks) free(used_masks);
      if (heap_ccol) free(c_color);
      return 0;
    }
    dynA = body_is_dyn[idA];
    dynB = body_is_dyn[idB];
    if (dynA) conflict |= used_masks[idA];
    if (dynB) conflict |= used_masks[idB];

    if (~conflict != 0ULL) {
      col = (int32_t)__builtin_ctzll(~conflict);
      if (dynA) used_masks[idA] |= (1ULL << col);
      if (dynB) used_masks[idB] |= (1ULL << col);
      if (col + 1 > n_colors) n_colors = col + 1;
    } else {
      col = (int32_t)SJ_BT_SOLVER_MAX_COLORS; /* overflow */
    }
    c_color[i] = (uint8_t)col;
    c_counts[col]++;
  }

  if (out_c_fric0 && out_c_fric1) {
    for (i = 0; i < n_contacts; i++) {
      out_c_fric0[i] = -1;
      out_c_fric1[i] = -1;
    }
  }

  /* Bind each friction constraint (up to 2 directions per contact) directly to
     its parent contact so BOTH friction directions of contact ci run on the
     SAME thread — guaranteeing ZERO data races across threads! */
  for (i = 0; i < n_frics; i++) {
    int32_t ci = f_contact_idx[i];
    if (ci >= 0 && ci < n_contacts && c_color[ci] < SJ_BT_SOLVER_MAX_COLORS) {
      if (out_c_fric0[ci] < 0)
        out_c_fric0[ci] = i;
      else if (out_c_fric1[ci] < 0)
        out_c_fric1[ci] = i;
      else
        out_fric_overflow[fric_ovf_cnt++] = i;
    } else {
      out_fric_overflow[fric_ovf_cnt++] = i;
    }
  }

  memset(out_plan, 0, sizeof(*out_plan));
  out_plan->n_colors = n_colors;

  off = 0;
  for (c = 0; c < n_colors; c++) {
    out_plan->color_off[c] = off;
    c_cursor[c] = off;
    off += c_counts[c];
  }
  out_plan->color_off[n_colors] = off;
  out_plan->overflow_off = off;
  out_plan->overflow_cnt = c_counts[SJ_BT_SOLVER_MAX_COLORS];
  out_plan->fric_overflow_cnt = fric_ovf_cnt;
  c_cursor[SJ_BT_SOLVER_MAX_COLORS] = off;

  for (i = 0; i < n_contacts; i++) {
    uint8_t col = c_color[i];
    out_contact_order[c_cursor[col]++] = i;
  }

  if (heap_masks) free(used_masks);
  if (heap_ccol) free(c_color);
  return 1;
}

typedef struct SjBtSpinBarrier {
  _Atomic uint32_t arrived;
  _Atomic uint32_t sense;
} SjBtSpinBarrier;

static inline void sj_bt_spin_barrier_wait(SjBtSpinBarrier *bar, int nthreads,
                                           uint32_t *io_sense)
{
  uint32_t target = (*io_sense) ^ 1u;
  *io_sense = target;
  if (atomic_fetch_add_explicit(&bar->arrived, 1u, memory_order_acq_rel) + 1u ==
      (uint32_t)nthreads) {
    atomic_store_explicit(&bar->arrived, 0u, memory_order_relaxed);
    atomic_store_explicit(&bar->sense, target, memory_order_release);
  } else {
    while (atomic_load_explicit(&bar->sense, memory_order_acquire) != target) {
      __asm__ volatile("pause" ::: "memory");
    }
  }
}

typedef void (*bt_resolve_row_fn)(void *solver, void *bodyA, void *bodyB, void *c);

typedef struct SjBtGiantSolverJob {
  void *solver;
  uint8_t *bodies_arr;
  uint8_t *contacts_arr;
  uint8_t *frics_arr;
  uint8_t *rolls_arr;
  int32_t n_rolls;
  int32_t num_iters;
  int32_t split_impulse;
  int32_t interleave_fric;
  const int32_t *c_order;
  const int32_t *c_fric0;
  const int32_t *c_fric1;
  const int32_t *f_ovf;
  const SjBtColorPlan *plan;
  bt_resolve_row_fn resolve_lower;
  bt_resolve_row_fn resolve_generic;
  bt_resolve_row_fn resolve_split;
  SjBtSpinBarrier barrier;
} SjBtGiantSolverJob;

static inline void sj_bt_resolve_one_fric(void *solver, uint8_t *bodies,
                                          uint8_t *contacts, uint8_t *frics,
                                          int32_t fi,
                                          bt_resolve_row_fn resolve_generic)
{
  uint8_t *fc = frics + (size_t)fi * 0xa0u;
  int32_t ci = *(const int32_t *)(fc + 0x94);
  float applied = *(const float *)(contacts + (size_t)ci * 0xa0u + 0x64u);
  if (applied > 0.0f) {
    float lim = applied * (*(const float *)(fc + 0x68));
    int32_t idA = *(const int32_t *)(fc + 0x98);
    int32_t idB = *(const int32_t *)(fc + 0x9c);
    *(float *)(fc + 0x7c) = lim;
    *(float *)(fc + 0x78) = -lim;
    resolve_generic(solver, bodies + (size_t)idA * 0xf8u,
                    bodies + (size_t)idB * 0xf8u, fc);
  }
}

static void sj_bt_giant_solver_worker_fn(int tid, int nthreads, void *ctx)
{
  SjBtGiantSolverJob *job = (SjBtGiantSolverJob *)ctx;
  void *solver = job->solver;
  uint8_t *bodies = job->bodies_arr;
  uint8_t *contacts = job->contacts_arr;
  uint8_t *frics = job->frics_arr;
  const int32_t *c_ord = job->c_order;
  const int32_t *c_f0 = job->c_fric0;
  const int32_t *c_f1 = job->c_fric1;
  const int32_t *f_ovf = job->f_ovf;
  const SjBtColorPlan *plan = job->plan;
  int32_t n_colors = plan->n_colors;
  int32_t iter, col, num_iters = job->num_iters;
  uint32_t sense = 0u;

  /* Phase 1: Split impulse penetration iterations (if enabled). */
  if (job->split_impulse != 0) {
    bt_resolve_row_fn resolve_split = job->resolve_split;
    for (iter = 0; iter < num_iters; iter++) {
      for (col = 0; col < n_colors; col++) {
        int32_t base = plan->color_off[col];
        int32_t cnt  = plan->color_off[col + 1] - base;
        int32_t s = (int32_t)(((int64_t)cnt * tid) / nthreads);
        int32_t e = (int32_t)(((int64_t)cnt * (tid + 1)) / nthreads);
        int32_t k;
        for (k = s; k < e; k++) {
          uint8_t *c = contacts + (size_t)c_ord[base + k] * 0xa0u;
          int32_t idA = *(const int32_t *)(c + 0x98);
          int32_t idB = *(const int32_t *)(c + 0x9c);
          resolve_split(solver, bodies + (size_t)idA * 0xf8u,
                        bodies + (size_t)idB * 0xf8u, c);
        }
        sj_bt_spin_barrier_wait(&job->barrier, nthreads, &sense);
      }
      if (plan->overflow_cnt > 0) {
        if (tid == 0) {
          int32_t k, base = plan->overflow_off, cnt = plan->overflow_cnt;
          for (k = 0; k < cnt; k++) {
            uint8_t *c = contacts + (size_t)c_ord[base + k] * 0xa0u;
            int32_t idA = *(const int32_t *)(c + 0x98);
            int32_t idB = *(const int32_t *)(c + 0x9c);
            resolve_split(solver, bodies + (size_t)idA * 0xf8u,
                          bodies + (size_t)idB * 0xf8u, c);
          }
        }
        sj_bt_spin_barrier_wait(&job->barrier, nthreads, &sense);
      }
    }
  }

  /* Phase 2: Velocity constraint iterations (interleaved or separate friction). */
  {
    bt_resolve_row_fn resolve_lower = job->resolve_lower;
    bt_resolve_row_fn resolve_generic = job->resolve_generic;
    int interleave = (job->interleave_fric != 0 && frics != NULL);
    for (iter = 0; iter < num_iters; iter++) {
      for (col = 0; col < n_colors; col++) {
        int32_t base = plan->color_off[col];
        int32_t cnt  = plan->color_off[col + 1] - base;
        int32_t s = (int32_t)(((int64_t)cnt * tid) / nthreads);
        int32_t e = (int32_t)(((int64_t)cnt * (tid + 1)) / nthreads);
        int32_t k;
        for (k = s; k < e; k++) {
          int32_t ci = c_ord[base + k];
          uint8_t *c = contacts + (size_t)ci * 0xa0u;
          int32_t idA = *(const int32_t *)(c + 0x98);
          int32_t idB = *(const int32_t *)(c + 0x9c);
          resolve_lower(solver, bodies + (size_t)idA * 0xf8u,
                        bodies + (size_t)idB * 0xf8u, c);
          if (interleave) {
            if (c_f0[ci] >= 0)
              sj_bt_resolve_one_fric(solver, bodies, contacts, frics,
                                     c_f0[ci], resolve_generic);
            if (c_f1[ci] >= 0)
              sj_bt_resolve_one_fric(solver, bodies, contacts, frics,
                                     c_f1[ci], resolve_generic);
          }
        }
        sj_bt_spin_barrier_wait(&job->barrier, nthreads, &sense);
      }
      if (plan->overflow_cnt > 0) {
        if (tid == 0) {
          int32_t k, base = plan->overflow_off, cnt = plan->overflow_cnt;
          for (k = 0; k < cnt; k++) {
            uint8_t *c = contacts + (size_t)c_ord[base + k] * 0xa0u;
            int32_t idA = *(const int32_t *)(c + 0x98);
            int32_t idB = *(const int32_t *)(c + 0x9c);
            resolve_lower(solver, bodies + (size_t)idA * 0xf8u,
                          bodies + (size_t)idB * 0xf8u, c);
          }
        }
        sj_bt_spin_barrier_wait(&job->barrier, nthreads, &sense);
      }

      if (frics && !interleave) {
        for (col = 0; col < n_colors; col++) {
          int32_t base = plan->color_off[col];
          int32_t cnt  = plan->color_off[col + 1] - base;
          int32_t s = (int32_t)(((int64_t)cnt * tid) / nthreads);
          int32_t e = (int32_t)(((int64_t)cnt * (tid + 1)) / nthreads);
          int32_t k;
          for (k = s; k < e; k++) {
            int32_t ci = c_ord[base + k];
            if (c_f0[ci] >= 0)
              sj_bt_resolve_one_fric(solver, bodies, contacts, frics,
                                     c_f0[ci], resolve_generic);
            if (c_f1[ci] >= 0)
              sj_bt_resolve_one_fric(solver, bodies, contacts, frics,
                                     c_f1[ci], resolve_generic);
          }
          sj_bt_spin_barrier_wait(&job->barrier, nthreads, &sense);
        }
      }

      if (frics && plan->fric_overflow_cnt > 0) {
        if (tid == 0) {
          int32_t k;
          for (k = 0; k < plan->fric_overflow_cnt; k++) {
            sj_bt_resolve_one_fric(solver, bodies, contacts, frics,
                                   f_ovf[k], resolve_generic);
          }
        }
        sj_bt_spin_barrier_wait(&job->barrier, nthreads, &sense);
      }

      if (job->n_rolls > 0 && job->rolls_arr) {
        if (tid == 0) {
          int32_t k;
          for (k = 0; k < job->n_rolls; k++) {
            uint8_t *rc = job->rolls_arr + (size_t)k * 0xa0u;
            int32_t ci = *(const int32_t *)(rc + 0x94);
            float applied = *(const float *)(contacts + (size_t)ci * 0xa0u + 0x64u);
            if (applied > 0.0f) {
              float fr = *(const float *)(rc + 0x68);
              float lim = applied * fr;
              int32_t idA = *(const int32_t *)(rc + 0x98);
              int32_t idB = *(const int32_t *)(rc + 0x9c);
              if (fr < lim) lim = fr;
              *(float *)(rc + 0x7c) = lim;
              *(float *)(rc + 0x78) = -lim;
              resolve_generic(solver, bodies + (size_t)idA * 0xf8u,
                              bodies + (size_t)idB * 0xf8u, rc);
            }
          }
        }
        sj_bt_spin_barrier_wait(&job->barrier, nthreads, &sense);
      }
    }
  }
}

static int sj_bt_solve_giant_island_mt(void *solver_ptr,
                                       void **bodies, int numBodies,
                                       void **manifolds, int numManifolds,
                                       const void *solver_info,
                                       void *debug_drawer)
{
  typedef float (*bt_solver_setup_fn)(void *, void **, int, void **, int,
                                      void **, int, const void *, void *);
  typedef float (*bt_solver_finish_fn)(void *, void **, int, const void *);
  uint8_t *s = (uint8_t *)solver_ptr;
  const uint8_t *info = (const uint8_t *)solver_info;
  int32_t n_bodies, n_c, n_nc, n_f, n_r, n_iters, max_ov;
  uint8_t *bodies_arr, *contacts_arr, *frics_arr, *rolls_arr;
  SjBtColorPlan plan;
  int32_t i;

  if (!g_opt_bullet_solver_mt || !g_bt_solver_mt_ok || !g_bt_mt_pool ||
      g_bt_mt_pool->num_threads < 2 || !s || !info ||
      *(void **)s != (void *)(g_opt_pie + DST_OFF_BT_SOLVER_VTBL))
    return 0;

  /* 1. Stock setup (0x376fb0) populates solver pools. */
  uint64_t gt0 = __builtin_expect(g_opt_profile_cpp && g_prof_phys.active, 0) ? sj_prof_now_ns() : 0;
  ((bt_solver_setup_fn)(g_opt_pie + DST_OFF_BT_SOLVER_SETUP))(
      solver_ptr, bodies, numBodies, manifolds, numManifolds,
      NULL, 0, solver_info, debug_drawer);
  uint64_t gt1 = __builtin_expect(gt0 != 0, 0) ? sj_prof_now_ns() : 0;
  if (__builtin_expect(gt0 != 0, 0))
    g_prof_phys.ns_giant_setup += gt1 - gt0;

  n_bodies = *(const int32_t *)(s + 0x0c);
  n_c      = *(const int32_t *)(s + 0x2c);
  n_nc     = *(const int32_t *)(s + 0x4c);
  n_f      = *(const int32_t *)(s + 0x6c);
  n_r      = *(const int32_t *)(s + 0x8c);
  n_iters  = *(const int32_t *)(info + 0x14);
  max_ov   = *(const int32_t *)(s + 0x128);
  if (max_ov > n_iters) n_iters = max_ov;

  bodies_arr   = *(uint8_t **)(s + 0x18);
  contacts_arr = *(uint8_t **)(s + 0x38);
  frics_arr    = *(uint8_t **)(s + 0x78);
  rolls_arr    = *(uint8_t **)(s + 0x98);

  if (n_nc > 0 || n_c < 96 || n_bodies <= 1 || n_iters <= 0 ||
      !bodies_arr || !contacts_arr) {
    /* Safe fallback to stock iterations + finish. */
    uint64_t f0 = __builtin_expect(gt0 != 0, 0) ? sj_prof_now_ns() : 0;
    if (__builtin_expect(gt0 != 0, 0)) {
      g_prof_phys.bpi_giant_fallback++;
      g_prof_phys.bpi_giant_nc += (uint32_t)n_c;
    }
    ((bt_solver_setup_fn)(g_opt_pie + DST_OFF_BT_SOLVER_ITERS))(
        solver_ptr, bodies, numBodies, manifolds, numManifolds,
        NULL, 0, solver_info, debug_drawer);
    uint64_t f1 = __builtin_expect(f0 != 0, 0) ? sj_prof_now_ns() : 0;
    ((bt_solver_finish_fn)(g_opt_pie + DST_OFF_BT_SOLVER_FINISH))(
        solver_ptr, bodies, numBodies, solver_info);
    if (__builtin_expect(f0 != 0, 0)) {
      uint64_t f2 = sj_prof_now_ns();
      g_prof_phys.ns_giant_iters += f1 - f0;
      g_prof_phys.ns_giant_finish += f2 - f1;
    }
    return 1;
  }

  /* Ensure scratch buffers. */
  if ((size_t)n_bodies > g_bt_col_dyn_cap) {
    size_t ncap = (size_t)n_bodies + 128u;
    uint8_t *nd = (uint8_t *)realloc(g_bt_col_dyn, ncap);
    if (!nd) goto serial_fallback;
    g_bt_col_dyn = nd;
    g_bt_col_dyn_cap = ncap;
  }
  if ((size_t)n_c > g_bt_col_c_cap) {
    size_t ncap = (size_t)n_c + 256u;
    int32_t *na  = (int32_t *)realloc(g_bt_col_a, ncap * sizeof(int32_t));
    int32_t *nb  = (int32_t *)realloc(g_bt_col_b, ncap * sizeof(int32_t));
    int32_t *no  = (int32_t *)realloc(g_bt_col_c_ord, ncap * sizeof(int32_t));
    int32_t *nf0 = (int32_t *)realloc(g_bt_col_c_f0, ncap * sizeof(int32_t));
    int32_t *nf1 = (int32_t *)realloc(g_bt_col_c_f1, ncap * sizeof(int32_t));
    if (na)  g_bt_col_a = na;
    if (nb)  g_bt_col_b = nb;
    if (no)  g_bt_col_c_ord = no;
    if (nf0) g_bt_col_c_f0 = nf0;
    if (nf1) g_bt_col_c_f1 = nf1;
    if (!na || !nb || !no || !nf0 || !nf1) goto serial_fallback;
    g_bt_col_c_cap = ncap;
  }
  if (n_f > 0 && (size_t)n_f > g_bt_col_f_cap) {
    size_t ncap = (size_t)n_f + 256u;
    int32_t *nc = (int32_t *)realloc(g_bt_col_f_ci, ncap * sizeof(int32_t));
    int32_t *no = (int32_t *)realloc(g_bt_col_f_ovf, ncap * sizeof(int32_t));
    if (nc) g_bt_col_f_ci = nc;
    if (no) g_bt_col_f_ovf = no;
    if (!nc || !no) goto serial_fallback;
    g_bt_col_f_cap = ncap;
  }

  for (i = 0; i < n_bodies; i++) {
    g_bt_col_dyn[i] =
        (*(void *const *)(bodies_arr + (size_t)i * 0xf8u + 0xf0u) != NULL) ? 1u : 0u;
  }
  for (i = 0; i < n_c; i++) {
    const uint8_t *c = contacts_arr + (size_t)i * 0xa0u;
    g_bt_col_a[i] = *(const int32_t *)(c + 0x98);
    g_bt_col_b[i] = *(const int32_t *)(c + 0x9c);
  }
  for (i = 0; i < n_f; i++) {
    const uint8_t *fc = frics_arr + (size_t)i * 0xa0u;
    int32_t ci = *(const int32_t *)(fc + 0x94);
    if (ci >= 0 && ci < n_c &&
        *(const int32_t *)(fc + 0x98) == g_bt_col_a[ci] &&
        *(const int32_t *)(fc + 0x9c) == g_bt_col_b[ci]) {
      g_bt_col_f_ci[i] = ci;
    } else {
      g_bt_col_f_ci[i] = -1; /* force serial friction overflow for 100% safety */
    }
  }

  if (!sj_bt_color_constraints(n_bodies, g_bt_col_dyn, n_c, g_bt_col_a, g_bt_col_b,
                               n_f, g_bt_col_f_ci, g_bt_col_c_ord,
                               g_bt_col_c_f0, g_bt_col_c_f1, g_bt_col_f_ovf,
                               &plan)) {
    goto serial_fallback;
  }
  uint64_t gt2 = __builtin_expect(gt0 != 0, 0) ? sj_prof_now_ns() : 0;
  if (__builtin_expect(gt0 != 0, 0)) {
    g_prof_phys.bpi_giant_fired++;
    g_prof_phys.bpi_giant_nc += (uint32_t)n_c;
    g_prof_phys.ns_giant_color += gt2 - gt1;
  }

  /* 2. Single-dispatch parallel colored iterations across all threads. */
  {
    SjBtGiantSolverJob job;
    job.solver = solver_ptr;
    job.bodies_arr = bodies_arr;
    job.contacts_arr = contacts_arr;
    job.frics_arr = (n_f > 0) ? frics_arr : NULL;
    job.rolls_arr = (n_r > 0) ? rolls_arr : NULL;
    job.n_rolls = n_r;
    job.num_iters = n_iters;
    job.split_impulse = *(const int32_t *)(info + 0x2c);
    job.interleave_fric = ((*(const int32_t *)(info + 0x40) & 0x200) != 0) ? 1 : 0;
    job.c_order = g_bt_col_c_ord;
    job.c_fric0 = g_bt_col_c_f0;
    job.c_fric1 = g_bt_col_c_f1;
    job.f_ovf   = g_bt_col_f_ovf;
    job.plan = &plan;
    job.resolve_lower   = (bt_resolve_row_fn)(g_opt_pie + DST_OFF_BT_SOLVER_ROW_LOWER);
    job.resolve_generic = (bt_resolve_row_fn)(g_opt_pie + DST_OFF_BT_SOLVER_ROW_GENERIC);
    job.resolve_split   = (bt_resolve_row_fn)(g_opt_pie + DST_OFF_BT_SOLVER_SPLIT_IMPULSE);
    atomic_init(&job.barrier.arrived, 0u);
    atomic_init(&job.barrier.sense, 0u);
    sj_bt_pool_run(g_bt_mt_pool, sj_bt_giant_solver_worker_fn, &job);
  }
  uint64_t gt3 = __builtin_expect(gt0 != 0, 0) ? sj_prof_now_ns() : 0;

  /* 3. Stock finish (0x3735c0) writes velocities back to btRigidBodies. */
  ((bt_solver_finish_fn)(g_opt_pie + DST_OFF_BT_SOLVER_FINISH))(
      solver_ptr, bodies, numBodies, solver_info);
  if (__builtin_expect(gt0 != 0, 0)) {
    uint64_t gt4 = sj_prof_now_ns();
    g_prof_phys.ns_giant_iters += gt3 - gt2;
    g_prof_phys.ns_giant_finish += gt4 - gt3;
  }
  return 1;

serial_fallback:
  ((bt_solver_setup_fn)(g_opt_pie + DST_OFF_BT_SOLVER_ITERS))(
      solver_ptr, bodies, numBodies, manifolds, numManifolds,
      NULL, 0, solver_info, debug_drawer);
  ((bt_solver_finish_fn)(g_opt_pie + DST_OFF_BT_SOLVER_FINISH))(
      solver_ptr, bodies, numBodies, solver_info);
  return 1;
}

static void sj_bt_build_and_process_islands_hook(void *mgr_ptr, void *dispatcher,
                                                 void *colWorld_ptr,
                                                 void *callback_ptr)
{
  typedef void (*build_islands_fn)(void *mgr, void *disp, void *colWorld);
  typedef void (*process_island_vfn)(void *cb, void **bodies, int numBodies,
                                     void **manifolds, int numManifolds,
                                     int islandId);
  uint8_t *mgr = (uint8_t *)mgr_ptr;
  uint8_t *cb = (uint8_t *)callback_ptr;
  uint8_t *cw = (uint8_t *)colWorld_ptr;
  int num_elems, num_mans;
  const int32_t *elems;
  void **col_objs;
  void **mans;
  int e_idx = 0, m_idx = 0;
  size_t total_bodies = 0, n_islands = 0;
  int n_par = 0, total_par_mans = 0;

  if (!g_bt_mt_island_on || !g_bt_mt_pool || g_bt_mt_pool->num_threads < 2 ||
      !mgr || !cb || !cw || mgr[0x68] == 0 ||
      *(void **)cb != (void *)(g_opt_pie + DST_OFF_BT_INPLACE_ISLAND_VTBL) ||
      *(const int *)(cb + 0x20) != 0 ||
      *(void **)(cb + 0x08) == NULL ||
      *(void **)(cb + 0x10) == NULL) {
    g_orig_bt_build_process_islands(mgr_ptr, dispatcher, colWorld_ptr, callback_ptr);
    return;
  }

  /* 1. Build Union-Find islands and collect active manifolds (stock 0x382390). */
  uint64_t bpi_t0 = __builtin_expect(g_opt_profile_cpp && g_prof_phys.active, 0) ? sj_prof_now_ns() : 0;
  ((build_islands_fn)(g_opt_pie + DST_OFF_BT_BUILD_ISLANDS))(
      mgr_ptr, dispatcher, colWorld_ptr);
  uint64_t bpi_t1 = __builtin_expect(bpi_t0 != 0, 0) ? sj_prof_now_ns() : 0;
  if (__builtin_expect(bpi_t0 != 0, 0)) {
    g_prof_phys.bpi_calls++;
    g_prof_phys.ns_bpi_build += bpi_t1 - bpi_t0;
  }

  num_elems = *(const int *)(mgr + 0x0c);
  num_mans  = *(const int *)(mgr + 0x2c);
  if (num_elems <= 0) {
    if (__builtin_expect(bpi_t0 != 0, 0))
      g_prof_phys.ns_bpi_total += sj_prof_now_ns() - bpi_t0;
    return;
  }

  elems = *(const int32_t *const *)(mgr + 0x18);
  mans  = *(void ***)(mgr + 0x38);
  col_objs = *(void ***)(cw + 0x18);

  /* 2. Sort manifolds by islandId ascending (matches 0x382bdc..0x382f0c).
     Opt 59C-2: O(M) stable counting sort (200-460us qsort -> ~12us!). */
  if (num_mans > 1 && mans) {
    int sorted = 0;
    if (g_opt_bullet_v4) {
      if ((size_t)num_mans > g_bt_man_sort_cap) {
        size_t ncap = (size_t)num_mans + 256u;
        int32_t *ni = (int32_t *)realloc(g_bt_man_ids, ncap * sizeof(int32_t));
        void **nt = (void **)realloc(g_bt_man_tmp, ncap * sizeof(void *));
        if (ni) g_bt_man_ids = ni;
        if (nt) g_bt_man_tmp = nt;
        if (ni && nt) g_bt_man_sort_cap = ncap;
      }
      if (!g_bt_man_counts) {
        g_bt_man_counts = (uint32_t *)malloc(65536u * sizeof(uint32_t));
        if (g_bt_man_counts) g_bt_man_counts_cap = 65536u;
      }
      if ((size_t)num_mans <= g_bt_man_sort_cap && g_bt_man_counts) {
        int mi;
        for (mi = 0; mi < num_mans; mi++)
          g_bt_man_ids[mi] = sj_bt_manifold_island_id(mans[mi]);
        sorted = sj_bt_counting_sort_manifolds(mans, num_mans, g_bt_man_ids,
                                               g_bt_man_tmp, g_bt_man_counts,
                                               g_bt_man_counts_cap);
      }
    }
    if (!sorted)
      qsort(mans, (size_t)num_mans, sizeof(void *), sj_bt_manifold_id_cmp);
  }
  if (__builtin_expect(bpi_t0 != 0, 0))
    g_prof_phys.ns_bpi_sort += sj_prof_now_ns() - bpi_t1;

  /* Ensure scratch capacity. */
  if ((size_t)num_elems > g_bt_isl_bodies_cap) {
    size_t ncap = (size_t)num_elems + 128u;
    void **nb = (void **)realloc(g_bt_isl_bodies, ncap * sizeof(void *));
    if (!nb) {
      g_orig_bt_build_process_islands(mgr_ptr, dispatcher, colWorld_ptr, callback_ptr);
      return;
    }
    g_bt_isl_bodies = nb;
    g_bt_isl_bodies_cap = ncap;
  }

  /* 3. Walk islands in lockstep (exact match to 0x382ab0..0x382ee8). */
  while (e_idx < num_elems) {
    int island_id = elems[e_idx * 2];
    int b_start = (int)total_bodies;
    int all_sleeping = 1;
    int m_start = m_idx, m_cnt = 0;

    while (e_idx < num_elems && elems[e_idx * 2] == island_id) {
      int obj_idx = elems[e_idx * 2 + 1];
      uint8_t *co = (uint8_t *)col_objs[obj_idx];
      int act = *(const int *)(co + 0xec);
      g_bt_isl_bodies[total_bodies++] = co;
      if (act != 2 && act != 5)
        all_sleeping = 0;
      e_idx++;
    }

    if (m_idx < num_mans && sj_bt_manifold_island_id(mans[m_idx]) == island_id) {
      int m_end = m_idx + 1;
      while (m_end < num_mans && sj_bt_manifold_island_id(mans[m_end]) == island_id)
        m_end++;
      m_cnt = m_end - m_idx;
      m_idx = m_end;
    }

    if (!all_sleeping) {
      int has_kin = 0;
      int k;
      for (k = 0; k < m_cnt; k++) {
        const uint8_t *mm = (const uint8_t *)mans[m_start + k];
        const uint8_t *b0 = *(const uint8_t *const *)(mm + 0x308);
        const uint8_t *b1 = *(const uint8_t *const *)(mm + 0x310);
        if (((*(const uint32_t *)(b0 + 0xe0) | *(const uint32_t *)(b1 + 0xe0)) & 0x2u) != 0) {
          has_kin = 1;
          break;
        }
      }

      if (n_islands == g_bt_isl_descs_cap) {
        size_t ncap = (g_bt_isl_descs_cap > 0) ? (g_bt_isl_descs_cap * 2u) : 128u;
        SjBtIslandDesc *nd = (SjBtIslandDesc *)realloc(
            g_bt_isl_descs, ncap * sizeof(SjBtIslandDesc));
        if (!nd) break;
        g_bt_isl_descs = nd;
        g_bt_isl_descs_cap = ncap;
      }
      {
        SjBtIslandDesc *d = &g_bt_isl_descs[n_islands++];
        d->body_off = b_start;
        d->body_cnt = (int)total_bodies - b_start;
        d->man_off = m_start;
        d->man_cnt = m_cnt;
        d->island_id = island_id;
        d->has_kinematic = has_kin;
        if (__builtin_expect(bpi_t0 != 0, 0)) {
          g_prof_phys.bpi_n_isl++;
          g_prof_phys.bpi_total_mans += (uint32_t)m_cnt;
          if ((uint32_t)m_cnt > g_prof_phys.bpi_max_mans)
            g_prof_phys.bpi_max_mans = (uint32_t)m_cnt;
        }
        if (!has_kin) {
          n_par++;
          total_par_mans += m_cnt;
        }
      }
    }
  }

  /* 4. Opt 55D + Opt 48A:
     - Solve any giant non-kinematic island (man_cnt >= 96) with ALL threads via
       graph-colored parallel constraint solver (fixes 3-idle-threads bottleneck!).
     - Dispatch remaining non-kinematic islands in parallel via LPT if >= 2 islands
       and >= 24 manifolds, else serially. */
  {
    void *const *cb_vtbl = *(void *const *const *)cb;
    process_island_vfn proc_isl =
        (process_island_vfn)cb_vtbl[0x10 / sizeof(void *)];
    void *main_solver = *(void **)(cb + 0x10);
    const void *solver_info = *(const void *const *)(cb + 0x08);
    void *debug_drawer = *(void **)(cb + 0x28);
    int nw = g_bt_mt_pool->num_threads;
    int n_small_par = 0, total_small_mans = 0;
    size_t i;

    if (g_opt_bullet_solver_mt && g_bt_solver_mt_ok) {
      for (i = 0; i < n_islands; i++) {
        SjBtIslandDesc *d = &g_bt_isl_descs[i];
        int use_giant = g_opt_bullet_v4
            ? sj_bt_should_parallel_giant_island_v2(d->man_cnt, d->has_kinematic,
                                                    nw, total_par_mans)
            : sj_bt_should_parallel_giant_island(d->man_cnt, d->has_kinematic, nw);
        if (use_giant) {
          if (sj_bt_solve_giant_island_mt(
                  main_solver,
                  (d->body_cnt > 0) ? (g_bt_isl_bodies + d->body_off) : NULL,
                  d->body_cnt,
                  (d->man_cnt > 0) ? (mans + d->man_off) : NULL,
                  d->man_cnt, solver_info, debug_drawer)) {
            d->has_kinematic = 2; /* mark solved */
            continue;
          }
        }
        if (d->has_kinematic == 0) {
          n_small_par++;
          total_small_mans += d->man_cnt;
        }
      }
    } else {
      n_small_par = n_par;
      total_small_mans = total_par_mans;
    }

    if (sj_bt_should_parallel_islands(n_small_par, total_small_mans)) {
      int p = 0;
      if ((size_t)n_small_par > g_bt_isl_par_cap) {
        size_t ncap = (size_t)n_small_par + 64u;
        int *mc = (int *)realloc(g_bt_isl_man_cnts, ncap * sizeof(int));
        int *wk = (int *)realloc(g_bt_isl_workers, ncap * sizeof(int));
        int *pi = (int *)realloc(g_bt_isl_par_idx, ncap * sizeof(int));
        if (mc) g_bt_isl_man_cnts = mc;
        if (wk) g_bt_isl_workers = wk;
        if (pi) g_bt_isl_par_idx = pi;
        if (mc && wk && pi) g_bt_isl_par_cap = ncap;
      }

      if ((size_t)n_small_par <= g_bt_isl_par_cap) {
        SjBtIslandJob ijob;
        for (i = 0; i < n_islands; i++) {
          if (g_bt_isl_descs[i].has_kinematic == 0) {
            g_bt_isl_par_idx[p] = (int)i;
            g_bt_isl_man_cnts[p] = g_bt_isl_descs[i].man_cnt;
            p++;
          }
        }
        sj_bt_partition_islands_lpt(g_bt_isl_man_cnts, n_small_par,
                                    nw, g_bt_isl_workers);
        ijob.bodies_flat = g_bt_isl_bodies;
        ijob.manifolds = mans;
        ijob.descs = g_bt_isl_descs;
        ijob.par_indices = g_bt_isl_par_idx;
        ijob.worker_of_par = g_bt_isl_workers;
        ijob.n_par = n_small_par;
        ijob.solver_info = solver_info;
        ijob.debug_drawer = debug_drawer;
        ijob.dispatcher = *(void **)(cb + 0x30);
        {
          uint64_t sm0 = __builtin_expect(bpi_t0 != 0, 0) ? sj_prof_now_ns() : 0;
          sj_bt_pool_run(g_bt_mt_pool, sj_bt_island_worker_fn, &ijob);
          if (__builtin_expect(sm0 != 0, 0)) {
            g_prof_phys.bpi_small_mt++;
            g_prof_phys.ns_small_isl += sj_prof_now_ns() - sm0;
          }
        }

        /* Solve any kinematic islands serially on main thread. */
        {
          uint64_t km0 = __builtin_expect(bpi_t0 != 0, 0) ? sj_prof_now_ns() : 0;
          for (i = 0; i < n_islands; i++) {
            const SjBtIslandDesc *d = &g_bt_isl_descs[i];
            if (d->has_kinematic == 1) {
              if (__builtin_expect(km0 != 0, 0)) g_prof_phys.bpi_kin_isl++;
              proc_isl(cb, g_bt_isl_bodies + d->body_off, d->body_cnt,
                       (d->man_cnt > 0) ? (mans + d->man_off) : NULL,
                       d->man_cnt, d->island_id);
            }
          }
          if (__builtin_expect(km0 != 0, 0))
            g_prof_phys.ns_kin_isl += sj_prof_now_ns() - km0;
        }
        if (__builtin_expect(bpi_t0 != 0, 0))
          g_prof_phys.ns_bpi_total += sj_prof_now_ns() - bpi_t0;
        return;
      }
    }

    /* Serial fallback for remaining unsolved islands. */
    for (i = 0; i < n_islands; i++) {
      const SjBtIslandDesc *d = &g_bt_isl_descs[i];
      if (d->has_kinematic != 2) {
        uint64_t st0 = __builtin_expect(bpi_t0 != 0, 0) ? sj_prof_now_ns() : 0;
        proc_isl(cb, g_bt_isl_bodies + d->body_off, d->body_cnt,
                 (d->man_cnt > 0) ? (mans + d->man_off) : NULL,
                 d->man_cnt, d->island_id);
        if (__builtin_expect(st0 != 0, 0)) {
          uint64_t sd = sj_prof_now_ns() - st0;
          if (d->has_kinematic == 1) {
            g_prof_phys.bpi_kin_isl++;
            g_prof_phys.ns_kin_isl += sd;
          } else {
            g_prof_phys.ns_small_isl += sd;
          }
        }
      }
    }
    if (__builtin_expect(bpi_t0 != 0, 0))
      g_prof_phys.ns_bpi_total += sj_prof_now_ns() - bpi_t0;
  }
}

typedef void (*bt_sync_motion_fn)(void *world);
static bt_sync_motion_fn g_orig_bt_sync_motion = NULL;
static int g_bt_sync_motion_hooked = 0;

/* Opt 59D-1: Fast btDiscreteDynamicsWorld::synchronizeMotionStates (0x364c90).
   DST's cPhysicsMotionState::setWorldTransform (0x12b820) ONLY reads m_origin
   (discarding the 3x3 rotation matrix computed by 0x364430 via cosf/sqrtf/quat)
   and calls cTransformComponent::SetPosition (0x150bb0). For stationary/frozen
   bodies whose interpolated (x,y,z) is bit-identical to tr->local/world pos,
   we skip SetPosition completely; for moving bodies we compute (x,y,z) in 3
   FMAs and call SetPosition directly! */
static void sj_bt_sync_motion_states_hook(void *world)
{
  typedef void (*sync_single_fn)(void *world, void *body);
  typedef void (*tr_setpos_fn)(void *tr, const float pos[3]);
  uint64_t t0 = __builtin_expect(g_opt_profile_cpp && g_prof_phys.active, 0) ? sj_prof_now_ns() : 0;
  uint8_t *w = (uint8_t *)world;
  void *motion_vtbl = (void *)(g_opt_pie + DST_OFF_PHYS_MOTION_VTBL);
  uint8_t threaded = *(const uint8_t *)(g_opt_pie + DST_OFF_PHYS_THREADED_FLAG);
  sync_single_fn sync_single = (sync_single_fn)(g_opt_pie + DST_OFF_BT_SYNC_SINGLE_MOTION);
  tr_setpos_fn set_pos = (tr_setpos_fn)(g_opt_pie + DST_OFF_TRANSFORM_SETPOS_FN);
  float local_time = *(const float *)(w + 0x170);
  int lat_comp = (w[0x1a4] != 0);
  float fts = *(const float *)(w + 0x174);
  int use_base_dt = (lat_comp && fts != 0.0f);
  float base_dt = use_base_dt ? (local_time - fts) : local_time;
  uint32_t tot_cnt = 0, skip_cnt = 0;

  if (w[0x17a] != 0) {
    int n = *(const int *)(w + 0x0c);
    int i;
    for (i = 0; i < n; i++) {
      uint8_t **arr = *(uint8_t ***)(w + 0x18);
      uint8_t *body = arr[i];
      uint8_t *ms;
      if ((body[0x100] & 0x02u) == 0) continue;
      ms = *(uint8_t **)(body + 0x200);
      if (!ms || (body[0xe0] & 0x03u) != 0) continue;
      tot_cnt++;
      if (!threaded && *(void **)ms == motion_vtbl) {
        uint8_t *tr = *(uint8_t **)(ms + 0x08);
        if (tr) {
          float dt = use_base_dt ? base_dt : (local_time * *(const float *)(body + 0x110));
          float pos[3];
          uint8_t *ent = *(uint8_t **)(tr + 0x18);
          pos[0] = *(const float *)(body + 0x78) + dt * *(const float *)(body + 0x88);
          pos[1] = *(const float *)(body + 0x7c) + dt * *(const float *)(body + 0x8c);
          pos[2] = *(const float *)(body + 0x80) + dt * *(const float *)(body + 0x90);
          if (ent && sj_bt_sync_motion_can_skip_pos(
                  pos[0], pos[1], pos[2],
                  (const float *)(tr + 0x38), (const float *)(tr + 0x50),
                  *(const uint16_t *)(tr + 0x1ba),
                  *(void *const *)(ent + 0x88),
                  *(void *const *)(ent + 0xb0),
                  *(void *const *)(ent + 0xb8))) {
            skip_cnt++;
            continue;
          }
          set_pos(tr, pos);
        }
      } else {
        sync_single(world, body);
      }
      n = *(const int *)(w + 0x0c);
    }
  } else {
    int n = *(const int *)(w + 0x144);
    int i;
    for (i = 0; i < n; i++) {
      uint8_t **arr = *(uint8_t ***)(w + 0x150);
      uint8_t *body = arr[i];
      int act = *(const int *)(body + 0xec);
      uint8_t *ms;
      if (act == 2 || act == 5) continue;
      ms = *(uint8_t **)(body + 0x200);
      if (!ms || (body[0xe0] & 0x03u) != 0) continue;
      tot_cnt++;
      if (!threaded && *(void **)ms == motion_vtbl) {
        uint8_t *tr = *(uint8_t **)(ms + 0x08);
        if (tr) {
          float dt = use_base_dt ? base_dt : (local_time * *(const float *)(body + 0x110));
          float pos[3];
          uint8_t *ent = *(uint8_t **)(tr + 0x18);
          pos[0] = *(const float *)(body + 0x78) + dt * *(const float *)(body + 0x88);
          pos[1] = *(const float *)(body + 0x7c) + dt * *(const float *)(body + 0x8c);
          pos[2] = *(const float *)(body + 0x80) + dt * *(const float *)(body + 0x90);
          if (ent && sj_bt_sync_motion_can_skip_pos(
                  pos[0], pos[1], pos[2],
                  (const float *)(tr + 0x38), (const float *)(tr + 0x50),
                  *(const uint16_t *)(tr + 0x1ba),
                  *(void *const *)(ent + 0x88),
                  *(void *const *)(ent + 0xb0),
                  *(void *const *)(ent + 0xb8))) {
            skip_cnt++;
            continue;
          }
          set_pos(tr, pos);
        }
      } else {
        sync_single(world, body);
      }
      n = *(const int *)(w + 0x144);
    }
  }
  if (__builtin_expect(t0 != 0, 0)) {
    g_prof_phys.ns_sync_m += sj_prof_now_ns() - t0;
    g_prof_phys.sync_total += tot_cnt;
    g_prof_phys.sync_skipped += skip_cnt;
  }
}

static int install_opt_bullet_mt(int ok_bullet_narrow, int num_threads,
                                 int min_pairs)
{
  /* 0x38d830: endbr64; sub rsp, 0x28 (4B); mov rax, fs:0x28 (9B) => 13B stolen after endbr64 */
  static const uint8_t p_disp[17] = {
    0xf3,0x0f,0x1e,0xfa, 0x48,0x83,0xec,0x28, 0x64,0x48,0x8b,0x04,0x25,0x28,0x00,0x00,0x00
  };
  static const uint8_t p_near[8] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x41,0x56
  };
  static const uint8_t p_mres[8] = {
    0xf3,0x0f,0x1e,0xfa, 0x48,0x8d,0x05,0x35
  };
  /* 0x3829b0: endbr64; push r15 (6B stolen) */
  static const uint8_t p_bpi[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x49,0x89,0xf4,0x55
  };
  static const uint8_t p_bi[8] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x49,0x89
  };
  static const uint8_t p_sctor[8] = {
    0xf3,0x0f,0x1e,0xfa, 0x48,0x8d,0x05,0x3d
  };
  static const uint8_t p_sdtor[8] = {
    0xf3,0x0f,0x1e,0xfa, 0x48,0x8d,0x05,0x7d
  };
  static const uint8_t p_sg[8] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x49,0x89
  };
  int ok = 0;

  if (num_threads <= 1)
    return 0;
  if (num_threads > SJ_BT_POOL_MAX_THREADS)
    num_threads = SJ_BT_POOL_MAX_THREADS;
  if (min_pairs < 32)
    min_pairs = 32;

  g_bt_mt_min_pairs = min_pairs;

  /* Opt 48A: Verify btCompoundCompoundCollisionAlgorithm::removeChildAlgorithms (0x3c7c70). */
  {
    static const uint8_t p_cc_rem[16] = {
      0xf3,0x0f,0x1e,0xfa, 0x41,0x56,0x41,0x55,0x41,0x54,0x55,0x53, 0x4c,0x8b,0x77,0x10
    };
    if (opt_verify_bytes(DST_OFF_BT_CC_REMOVE_CHILDREN, p_cc_rem, sizeof(p_cc_rem),
                         "bt_cc_rem_children")) {
      g_bt_cc_rem_children_ok = 1;
    }
  }

  /* 42C: Parallel Narrowphase (requires Opt 21A/B analytical hooks verified). */
  if ((ok_bullet_narrow & 3) == 3 &&
      opt_verify_bytes(DST_OFF_BT_DEFAULT_NEAR_CB, p_near, sizeof(p_near), "bt_near_cb") &&
      opt_verify_bytes(DST_OFF_BT_MANIFOLD_RES_CTOR, p_mres, sizeof(p_mres), "bt_mres_ctor")) {
    void *orig_disp = NULL;
    if (opt_install_callorig(DST_OFF_BT_DISPATCH_ALL_PAIRS, p_disp, 13,
                             (void *)sj_bt_dispatch_all_pairs_hook, &orig_disp,
                             "bt_dispatch_all_pairs")) {
      g_orig_bt_dispatch_all_pairs = (bt_dispatch_all_pairs_fn)orig_disp;
      g_bt_mt_narrow_on = 1;
      ok |= 1;
    }
  }

  /* 42D: Parallel Island Solver. */
  if (opt_verify_bytes(DST_OFF_BT_BUILD_ISLANDS, p_bi, sizeof(p_bi), "bt_build_islands") &&
      opt_verify_bytes(DST_OFF_BT_SOLVER_CTOR, p_sctor, sizeof(p_sctor), "bt_solver_ctor") &&
      opt_verify_bytes(DST_OFF_BT_SOLVER_DTOR, p_sdtor, sizeof(p_sdtor), "bt_solver_dtor") &&
      opt_verify_bytes(DST_OFF_BT_SOLVER_SOLVE_GROUP, p_sg, sizeof(p_sg), "bt_solve_group")) {
    void *orig_bpi = NULL;
    if (opt_install_callorig(DST_OFF_BT_BUILD_PROC_ISLANDS, p_bpi, 6,
                             (void *)sj_bt_build_and_process_islands_hook, &orig_bpi,
                             "bt_build_process_islands")) {
      g_orig_bt_build_process_islands = (bt_build_process_islands_fn)orig_bpi;
      g_bt_mt_island_on = 1;
      ok |= 2;
    }
  }

  if (ok) {
    g_bt_mt_pool = sj_bt_pool_create(num_threads);
    if (!g_bt_mt_pool || g_bt_mt_pool->num_threads < 2) {
      sj_bt_mt_cleanup();
      g_bt_mt_narrow_on = 0;
      g_bt_mt_island_on = 0;
      return 0;
    }
    atexit(sj_bt_mt_cleanup);

    /* Opt 55D: Verify btSequentialImpulseConstraintSolver vtable & row resolvers. */
    if (g_opt_bullet_solver_mt && (ok & 2)) {
      static const uint8_t endbr64[4] = { 0xf3, 0x0f, 0x1e, 0xfa };
      if (opt_verify_vtable_slot(DST_OFF_BT_SOLVER_VTBL + 0x48, DST_OFF_BT_SOLVER_FINISH, "bt_solv_fin") &&
          opt_verify_vtable_slot(DST_OFF_BT_SOLVER_VTBL + 0x58, DST_OFF_BT_SOLVER_SETUP,  "bt_solv_set") &&
          opt_verify_vtable_slot(DST_OFF_BT_SOLVER_VTBL + 0x60, DST_OFF_BT_SOLVER_ITERS,  "bt_solv_itr") &&
          opt_verify_bytes(DST_OFF_BT_SOLVER_ROW_GENERIC, endbr64, 4, "bt_row_gen") &&
          opt_verify_bytes(DST_OFF_BT_SOLVER_ROW_LOWER,   endbr64, 4, "bt_row_low") &&
          opt_verify_bytes(DST_OFF_BT_SOLVER_SPLIT_IMPULSE, endbr64, 4, "bt_row_spl")) {
        g_bt_solver_mt_ok = 1;
        ok |= 8;
      }
    }

    /* Opt 59D-1: Hook btDiscreteDynamicsWorld::synchronizeMotionStates (0x364c90). */
    if (g_opt_bullet_v4) {
      static const uint8_t p_sync_m[9] = {
        0xf3,0x0f,0x1e,0xfa, 0x55,0x53,0x48,0x89,0xfb
      };
      static const uint8_t p_setpos[8] = {
        0xf3,0x0f,0x1e,0xfa, 0x53,0x48,0x89,0xfb
      };
      void *orig_sm = NULL;
      if (opt_verify_bytes(DST_OFF_TRANSFORM_SETPOS_FN, p_setpos, sizeof(p_setpos), "tr_setpos") &&
          opt_install_callorig(DST_OFF_BT_SYNC_MOTION, p_sync_m, 5,
                               (void *)sj_bt_sync_motion_states_hook, &orig_sm,
                               "bt_sync_motion")) {
        g_orig_bt_sync_motion = (bt_sync_motion_fn)orig_sm;
        g_bt_sync_motion_hooked = 1;
        ok |= 16;
      }
    }

    /* Opt 55C: Hook btCollisionWorld::updateAabbs vtable slots (0x3884d0). */
    if (g_opt_bullet_mt_v3 && (ok_bullet_narrow & 8) &&
        opt_verify_vtable_slot(DST_OFF_BT_CW_UPDATE_AABBS_SL1, DST_OFF_BT_UPDATE_AABBS_FN, "bt_upd_aabbs1") &&
        opt_verify_vtable_slot(DST_OFF_BT_CW_UPDATE_AABBS_SL2, DST_OFF_BT_UPDATE_AABBS_FN, "bt_upd_aabbs2") &&
        opt_verify_vtable_slot(DST_OFF_BT_CW_UPDATE_AABBS_SL3, DST_OFF_BT_UPDATE_AABBS_FN, "bt_upd_aabbs3")) {
      void *orig_ua = NULL;
      if (opt_patch_vtable_slot(DST_OFF_BT_CW_UPDATE_AABBS_SL1, DST_OFF_BT_UPDATE_AABBS_FN,
                                (void *)sj_bt_update_aabbs_hook, &orig_ua, "bt_upd_aabbs1") &&
          opt_patch_vtable_slot(DST_OFF_BT_CW_UPDATE_AABBS_SL2, DST_OFF_BT_UPDATE_AABBS_FN,
                                (void *)sj_bt_update_aabbs_hook, NULL, "bt_upd_aabbs2") &&
          opt_patch_vtable_slot(DST_OFF_BT_CW_UPDATE_AABBS_SL3, DST_OFF_BT_UPDATE_AABBS_FN,
                                (void *)sj_bt_update_aabbs_hook, NULL, "bt_upd_aabbs3")) {
        g_orig_bt_update_aabbs = (bt_update_aabbs_fn)orig_ua;
        ok |= 4;
      }
    }
  }

  return ok;
}

/* Opt 55A: Parallel btDbvtBroadphase worker & deterministic commit. */
typedef struct SjBtDbvtJob {
  const SjDbvtStackPair *work;
  size_t n_work;
  const uint8_t *pairCache;
} SjBtDbvtJob;

static void sj_bt_dbvt_worker_fn(int tid, int nthreads, void *ctx)
{
  const SjBtDbvtJob *job = (const SjBtDbvtJob *)ctx;
  size_t n = job->n_work;
  size_t start = (n * (size_t)tid) / (size_t)nthreads;
  size_t end   = (n * (size_t)(tid + 1)) / (size_t)nthreads;
  SjBtBpWorkerOut *out = &g_bt_bp_new[tid];
  const uint8_t *pc = job->pairCache;
  SjDbvtStackPair inline_stk[1024];
  SjDbvtStackPair *stk = inline_stk;
  size_t cap = 1024;
  size_t w;

  out->cnt = 0;
  out->updates = 0;

  /* Opt 59C-4: Strided work distribution spreads dense root0-vs-root1 and
     root0-vs-root0 subtrees evenly across all workers (100% deterministic!). */
  (void)start;
  (void)end;
  for (w = (size_t)tid; w < n; w += (size_t)nthreads) {
    size_t sp = 0;
    stk[sp++] = job->work[w];
    while (sp > 0) {
      const SjDbvtNode *a = stk[--sp].a;
      const SjDbvtNode *b = stk[sp].b;

      if (sp + 4u > cap) {
        size_t ncap = cap * 2u;
        SjDbvtStackPair *nstk;
        if (stk == inline_stk) {
          nstk = (SjDbvtStackPair *)malloc(ncap * sizeof(SjDbvtStackPair));
          if (nstk) memcpy(nstk, inline_stk, sp * sizeof(SjDbvtStackPair));
        } else {
          nstk = (SjDbvtStackPair *)realloc(stk, ncap * sizeof(SjDbvtStackPair));
        }
        if (!nstk) break;
        stk = nstk;
        cap = ncap;
      }

      if (a == b) {
        if (a->child1 != NULL) {
          stk[sp].a = a->child0; stk[sp].b = a->child0; sp++;
          stk[sp].a = a->child1; stk[sp].b = a->child1; sp++;
          stk[sp].a = a->child0; stk[sp].b = a->child1; sp++;
        }
        continue;
      }

      if (!sj_bt_aabb_overlap_sse2(a->mins, a->maxs, b->mins, b->maxs))
        continue;

      if (a->child1 != NULL) {
        if (b->child1 != NULL) {
          stk[sp].a = a->child0; stk[sp].b = b->child0; sp++;
          stk[sp].a = a->child1; stk[sp].b = b->child0; sp++;
          stk[sp].a = a->child0; stk[sp].b = b->child1; sp++;
          stk[sp].a = a->child1; stk[sp].b = b->child1; sp++;
        } else {
          stk[sp].a = a->child0; stk[sp].b = b; sp++;
          stk[sp].a = a->child1; stk[sp].b = b; sp++;
        }
      } else if (b->child1 != NULL) {
        stk[sp].a = a; stk[sp].b = b->child0; sp++;
        stk[sp].a = a; stk[sp].b = b->child1; sp++;
      } else {
        uint8_t *p0 = (uint8_t *)a->child0;
        uint8_t *p1 = (uint8_t *)b->child0;
        int16_t g0 = *(const int16_t *)(p0 + 0x08);
        int16_t m0 = *(const int16_t *)(p0 + 0x0a);
        int16_t g1 = *(const int16_t *)(p1 + 0x08);
        int16_t m1 = *(const int16_t *)(p1 + 0x0a);
        if ((g0 & m1) == 0 || (g1 & m0) == 0)
          continue;
        out->updates += 1;
        /* Lock-free read-only probe: skip ~99% already-cached pairs! */
        if (sj_bt_paircache_contains_raw(pc, p0, p1))
          continue;
        if (out->cnt == out->cap) {
          size_t ncap = (out->cap > 0) ? (out->cap * 2u) : 64u;
          SjBtNewPair *ni = (SjBtNewPair *)realloc(
              out->items, ncap * sizeof(SjBtNewPair));
          if (!ni) continue;
          out->items = ni;
          out->cap = ncap;
        }
        out->items[out->cnt].p0 = p0;
        out->items[out->cnt].p1 = p1;
        out->cnt++;
      }
    }
  }

  if (stk != inline_stk)
    free(stk);
}

static int sj_dbvt_collide_trees_mt(const SjDbvtNode *root0,
                                    const SjDbvtNode *root1,
                                    uint8_t *bp, uint8_t *pairCache,
                                    void *(*add_pair_fn)(void *, void *, void *))
{
  SjDbvtStackPair cur_q[512];
  SjDbvtStackPair nxt_q[512];
  size_t n_cur = 0, target, i;
  int nw, w, rounds;

  if (!g_bt_mt_pool || g_bt_mt_pool->num_threads < 2)
    return 0;
  nw = g_bt_mt_pool->num_threads;
  target = (size_t)nw * 32u;
  if (target > 256u) target = 256u;

  if (root1) {
    cur_q[n_cur].a = root0;
    cur_q[n_cur].b = root1;
    n_cur++;
  }
  cur_q[n_cur].a = root0;
  cur_q[n_cur].b = root0;
  n_cur++;

  /* Expand top tree levels BFS-style until >= target work items. */
  for (rounds = 0; rounds < 8 && n_cur < target; rounds++) {
    size_t n_nxt = 0;
    int any_split = 0;
    for (i = 0; i < n_cur; i++) {
      const SjDbvtNode *a = cur_q[i].a;
      const SjDbvtNode *b = cur_q[i].b;
      if (n_nxt + 4u > 512u) {
        if (n_nxt < 512u) nxt_q[n_nxt++] = cur_q[i];
        continue;
      }
      if (a == b) {
        if (a->child1 != NULL) {
          nxt_q[n_nxt].a = a->child0; nxt_q[n_nxt].b = a->child0; n_nxt++;
          nxt_q[n_nxt].a = a->child1; nxt_q[n_nxt].b = a->child1; n_nxt++;
          nxt_q[n_nxt].a = a->child0; nxt_q[n_nxt].b = a->child1; n_nxt++;
          any_split = 1;
        }
        continue;
      }
      if (!sj_bt_aabb_overlap_sse2(a->mins, a->maxs, b->mins, b->maxs))
        continue;
      if (a->child1 != NULL) {
        if (b->child1 != NULL) {
          nxt_q[n_nxt].a = a->child0; nxt_q[n_nxt].b = b->child0; n_nxt++;
          nxt_q[n_nxt].a = a->child1; nxt_q[n_nxt].b = b->child0; n_nxt++;
          nxt_q[n_nxt].a = a->child0; nxt_q[n_nxt].b = b->child1; n_nxt++;
          nxt_q[n_nxt].a = a->child1; nxt_q[n_nxt].b = b->child1; n_nxt++;
          any_split = 1;
        } else {
          nxt_q[n_nxt].a = a->child0; nxt_q[n_nxt].b = b; n_nxt++;
          nxt_q[n_nxt].a = a->child1; nxt_q[n_nxt].b = b; n_nxt++;
          any_split = 1;
        }
      } else if (b->child1 != NULL) {
        nxt_q[n_nxt].a = a; nxt_q[n_nxt].b = b->child0; n_nxt++;
        nxt_q[n_nxt].a = a; nxt_q[n_nxt].b = b->child1; n_nxt++;
        any_split = 1;
      } else {
        nxt_q[n_nxt++] = cur_q[i];
      }
    }
    memcpy(cur_q, nxt_q, n_nxt * sizeof(SjDbvtStackPair));
    n_cur = n_nxt;
    if (!any_split || n_cur == 0)
      break;
  }

  if (n_cur < 16u)
    return 0; /* Too few work items -> serial path avoids wakeup overhead. */

  {
    SjBtDbvtJob job;
    job.work = cur_q;
    job.n_work = n_cur;
    job.pairCache = pairCache;
    sj_bt_pool_run(g_bt_mt_pool, sj_bt_dbvt_worker_fn, &job);
  }

  for (w = 0; w < nw; w++) {
    size_t j;
    *(int *)(bp + 0xfc) += g_bt_bp_new[w].updates;
    if (__builtin_expect(g_opt_profile_cpp && g_prof_phys.active, 0))
      g_prof_phys.bp_new_pairs += (uint32_t)g_bt_bp_new[w].cnt;
    for (j = 0; j < g_bt_bp_new[w].cnt; j++) {
      add_pair_fn(pairCache, g_bt_bp_new[w].items[j].p0,
                  g_bt_bp_new[w].items[j].p1);
    }
  }
  if (__builtin_expect(g_opt_profile_cpp && g_prof_phys.active, 0))
    g_prof_phys.bp_work += (uint32_t)n_cur;
  return 1;
}

/* Opt 55C: Parallel btCollisionWorld::updateAabbs (0x3884d0). */
typedef struct SjBtAabbJob {
  void *const *objs;
  uint8_t *status;
  size_t n_objs;
  uint8_t force_update_inactive;
  float thresh;
  float max_diag_sq;
} SjBtAabbJob;

static void sj_bt_aabb_worker_fn(int tid, int nthreads, void *ctx)
{
  const SjBtAabbJob *job = (const SjBtAabbJob *)ctx;
  size_t n = job->n_objs;
  size_t start = (n * (size_t)tid) / (size_t)nthreads;
  size_t end   = (n * (size_t)(tid + 1)) / (size_t)nthreads;
  float thresh = job->thresh;
  float max_diag_sq = job->max_diag_sq;
  uint8_t w_flag40 = job->force_update_inactive;
  size_t k;

  for (k = start; k < end; k++) {
    uint8_t *co = (uint8_t *)job->objs[k];
    uint8_t *proxy = *(uint8_t **)(co + 0xc0);
    uint8_t *shape = *(uint8_t **)(co + 0xc8);
    if (!proxy || !shape ||
        (!g_opt_bullet_v4 && w_flag40 != 0 && *(const int *)(co + 0x100) == 2)) {
      job->status[k] = 2u;
      continue;
    }
    {
      uint8_t *leaf = *(uint8_t **)(proxy + 0x40);
      int stage = *(const int *)(proxy + 0x58);
      if (!leaf || stage == 2) {
        job->status[k] = 3u;
        continue;
      }
      {
        float mn[4], mx[4];
        sj_bt_compute_body_aabb_ex(co, shape, w_flag40, thresh, mn, mx);

        if ((*(const int *)(co + 0xe0) & 1) == 0) {
          float dx = mx[0] - mn[0], dy = mx[1] - mn[1], dz = mx[2] - mn[2];
          float diag_sq = dx * dx + dy * dy + dz * dz;
          if (!(diag_sq < max_diag_sq)) {
            job->status[k] = 4u;
            continue;
          }
        }
        if (sj_bt_aabb_contains_sse2((const float *)(leaf + 0x00),
                                     (const float *)(leaf + 0x10), mn, mx)) {
          memcpy(proxy + 0x1c, mn, 16);
          memcpy(proxy + 0x2c, mx, 16);
          job->status[k] = 1u;
        } else {
          job->status[k] = 5u;
        }
      }
    }
  }
}

static void sj_bt_update_aabbs_hook(void *world)
{
  uint8_t *w = (uint8_t *)world;
  int n, i;
  void **objs;
  uint8_t force_all;
  uint8_t *bp;
  size_t active_cnt = 0;
  uint64_t ab_t0 = __builtin_expect(g_opt_profile_cpp && g_prof_phys.active, 0) ? sj_prof_now_ns() : 0;

  if (!w) return;
  n = *(const int *)(w + 0x0c);
  if (n <= 0) return;

  bp = *(uint8_t **)(w + 0x60);
  if (!g_opt_bullet_mt_v3 || !g_bt_mt_pool || g_bt_mt_pool->num_threads < 2 ||
      !g_orig_bt_upd_single_aabb || !bp ||
      *(void **)bp != (void *)(g_opt_pie + DST_OFF_BT_DBVT_VTBL)) {
    g_orig_bt_update_aabbs(world);
    if (__builtin_expect(ab_t0 != 0, 0)) {
      g_prof_phys.aabb_calls++;
      g_prof_phys.ns_aabb += sj_prof_now_ns() - ab_t0;
    }
    return;
  }

  objs = *(void ***)(w + 0x18);
  force_all = w[0x70];

  if ((size_t)n > g_bt_aabb_cap) {
    size_t ncap = (size_t)n + 256u;
    void **no = (void **)realloc(g_bt_aabb_objs, ncap * sizeof(void *));
    uint8_t *ns = (uint8_t *)realloc(g_bt_aabb_status, ncap * sizeof(uint8_t));
    if (!no || !ns) {
      if (no) g_bt_aabb_objs = no;
      if (ns) g_bt_aabb_status = ns;
      g_orig_bt_update_aabbs(world);
      return;
    }
    g_bt_aabb_objs = no;
    g_bt_aabb_status = ns;
    g_bt_aabb_cap = ncap;
  }

  for (i = 0; i < n; i++) {
    uint8_t *co = (uint8_t *)objs[i];
    if (!force_all) {
      int st = *(const int *)(co + 0xec);
      if (st == 2 || st == 5)
        continue;
    }
    g_bt_aabb_objs[active_cnt++] = co;
  }

  if (active_cnt == 0)
    return;

  if (active_cnt < 128u) {
    size_t k;
    for (k = 0; k < active_cnt; k++)
      sj_bt_upd_single_aabb_hook(world, g_bt_aabb_objs[k]);
    if (__builtin_expect(ab_t0 != 0, 0)) {
      g_prof_phys.aabb_calls++;
      g_prof_phys.aabb_active += (uint32_t)active_cnt;
      g_prof_phys.ns_aabb += sj_prof_now_ns() - ab_t0;
    }
    return;
  }

  {
    SjBtAabbJob job;
    job.objs = g_bt_aabb_objs;
    job.status = g_bt_aabb_status;
    job.n_objs = active_cnt;
    job.force_update_inactive = w[0x40];
    job.thresh = *(const float *)(g_opt_pie + DST_OFF_BT_CONTACT_THRESH_F32);
    job.max_diag_sq = *(const float *)(g_opt_pie + DST_OFF_BT_MAX_DIAG_SQ_F32);
    sj_bt_pool_run(g_bt_mt_pool, sj_bt_aabb_worker_fn, &job);
  }

  {
    int cur_stage = *(const int *)(bp + 0xec);
    size_t k;
    for (k = 0; k < active_cnt; k++) {
      uint8_t *co = (uint8_t *)g_bt_aabb_objs[k];
      if (g_bt_aabb_status[k] == 1u) {
        uint8_t *proxy = *(uint8_t **)(co + 0xc0);
        int stage = *(const int *)(proxy + 0x58);
        *(uint32_t *)(bp + 0x104) += 1u;
        if (stage != cur_stage) {
          void *prev = *(void **)(proxy + 0x48);
          void *next = *(void **)(proxy + 0x50);
          void *head;
          if (prev) *(void **)((uint8_t *)prev + 0x50) = next;
          else      *(void **)(bp + 0xc8 + (size_t)stage * 8u) = next;
          if (next) *(void **)((uint8_t *)next + 0x48) = prev;
          head = *(void **)(bp + 0xc8 + (size_t)cur_stage * 8u);
          *(void **)(proxy + 0x48) = NULL;
          *(void **)(proxy + 0x50) = head;
          *(int *)(proxy + 0x58) = cur_stage;
          if (head) *(void **)((uint8_t *)head + 0x48) = proxy;
          *(void **)(bp + 0xc8 + (size_t)cur_stage * 8u) = proxy;
        }
      } else {
        if (__builtin_expect(ab_t0 != 0, 0)) {
          uint8_t st = g_bt_aabb_status[k];
          g_prof_phys.aabb_escaped++;
          if (st == 2u) g_prof_phys.aabb_esc_null++;
          else if (st == 3u) g_prof_phys.aabb_esc_st2++;
          else if (st == 4u) g_prof_phys.aabb_esc_diag++;
          else g_prof_phys.aabb_esc_oob++;
        }
        g_orig_bt_upd_single_aabb(world, co);
      }
    }
  }
  if (__builtin_expect(ab_t0 != 0, 0)) {
    g_prof_phys.aabb_calls++;
    g_prof_phys.aabb_active += (uint32_t)active_cnt;
    g_prof_phys.aabb_mt_fired++;
    g_prof_phys.ns_aabb += sj_prof_now_ns() - ab_t0;
  }
}

/* Opt 48B: cPhysicsWorld::Update substep cap installer (shares 0x1bfa00 hook with Opt 18). */
static int install_opt_bullet_substep_cap(int max_substeps)
{
  static const uint8_t p_cc_rem[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x56,0x41,0x55,0x41,0x54,0x55,0x53, 0x4c,0x8b,0x77,0x10
  };
  if (!g_bt_cc_rem_children_ok &&
      opt_verify_bytes(DST_OFF_BT_CC_REMOVE_CHILDREN, p_cc_rem, sizeof(p_cc_rem),
                       "bt_cc_rem_children")) {
    g_bt_cc_rem_children_ok = 1;
  }
  if (max_substeps <= 0)
    return 0;
  if (!ensure_phys_world_update_hooked())
    return 0;
  g_opt_bt_max_substeps = max_substeps;
  return 1;
}

/* =========================================================================
** Opt 22: cTransform::UpdateMatrices Closed-Form T*S*R_y & Inverse +
**         SSE2 Matrix4x4::Inverse
** ========================================================================= */

static inline __m128 sj_m2_mul(__m128 a, __m128 b)
{
  return _mm_add_ps(
      _mm_mul_ps(a, _mm_shuffle_ps(b, b, _MM_SHUFFLE(3, 0, 3, 0))),
      _mm_mul_ps(_mm_shuffle_ps(a, a, _MM_SHUFFLE(2, 3, 0, 1)),
                 _mm_shuffle_ps(b, b, _MM_SHUFFLE(1, 2, 1, 2))));
}

static inline __m128 sj_m2_adj_mul(__m128 a, __m128 b)
{
  /* adj(a) * b = [a3*b0 - a1*b2, a3*b1 - a1*b3, a0*b2 - a2*b0, a0*b3 - a2*b1] */
  return _mm_sub_ps(
      _mm_mul_ps(_mm_shuffle_ps(a, a, _MM_SHUFFLE(0, 0, 3, 3)), b),
      _mm_mul_ps(_mm_shuffle_ps(a, a, _MM_SHUFFLE(2, 2, 1, 1)),
                 _mm_shuffle_ps(b, b, _MM_SHUFFLE(1, 0, 3, 2))));
}

static inline __m128 sj_m2_mul_adj(__m128 a, __m128 b)
{
  /* a * adj(b) = [a0*b3 - a1*b2, a1*b0 - a0*b1, a2*b3 - a3*b2, a3*b0 - a2*b1] */
  return _mm_sub_ps(
      _mm_mul_ps(a, _mm_shuffle_ps(b, b, _MM_SHUFFLE(0, 3, 0, 3))),
      _mm_mul_ps(_mm_shuffle_ps(a, a, _MM_SHUFFLE(2, 3, 0, 1)),
                 _mm_shuffle_ps(b, b, _MM_SHUFFLE(1, 2, 1, 2))));
}

/* Aliasing-safe SSE2 2x2-block Cramer's rule inverse for row-major 4x4 matrix.
   Falls back to Identity matrix when det == 0.0f or non-finite. */
SJ_OPT_API float *sj_mat4_inv(float *out, const float *in)
{
  __m128 r0 = _mm_loadu_ps(in + 0);
  __m128 r1 = _mm_loadu_ps(in + 4);
  __m128 r2 = _mm_loadu_ps(in + 8);
  __m128 r3 = _mm_loadu_ps(in + 12);

  __m128 A = _mm_shuffle_ps(r0, r1, _MM_SHUFFLE(1, 0, 1, 0));
  __m128 B = _mm_shuffle_ps(r0, r1, _MM_SHUFFLE(3, 2, 3, 2));
  __m128 C = _mm_shuffle_ps(r2, r3, _MM_SHUFFLE(1, 0, 1, 0));
  __m128 D = _mm_shuffle_ps(r2, r3, _MM_SHUFFLE(3, 2, 3, 2));

  /* detSub = [detA, detB, detC, detD] */
  __m128 detSub = _mm_sub_ps(
      _mm_mul_ps(_mm_shuffle_ps(r0, r2, _MM_SHUFFLE(2, 0, 2, 0)),
                 _mm_shuffle_ps(r1, r3, _MM_SHUFFLE(3, 1, 3, 1))),
      _mm_mul_ps(_mm_shuffle_ps(r0, r2, _MM_SHUFFLE(3, 1, 3, 1)),
                 _mm_shuffle_ps(r1, r3, _MM_SHUFFLE(2, 0, 2, 0))));
  __m128 detA = _mm_shuffle_ps(detSub, detSub, _MM_SHUFFLE(0, 0, 0, 0));
  __m128 detB = _mm_shuffle_ps(detSub, detSub, _MM_SHUFFLE(1, 1, 1, 1));
  __m128 detC = _mm_shuffle_ps(detSub, detSub, _MM_SHUFFLE(2, 2, 2, 2));
  __m128 detD = _mm_shuffle_ps(detSub, detSub, _MM_SHUFFLE(3, 3, 3, 3));

  __m128 D_C = sj_m2_adj_mul(D, C);
  __m128 A_B = sj_m2_adj_mul(A, B);

  __m128 X_ = _mm_sub_ps(_mm_mul_ps(detD, A), sj_m2_mul(B, D_C));
  __m128 W_ = _mm_sub_ps(_mm_mul_ps(detA, D), sj_m2_mul(C, A_B));

  /* trace(A_B * D_C) */
  __m128 tr_prod = _mm_mul_ps(A_B, _mm_shuffle_ps(D_C, D_C, _MM_SHUFFLE(3, 1, 2, 0)));
  __m128 tr_sum = _mm_add_ps(tr_prod, _mm_shuffle_ps(tr_prod, tr_prod, _MM_SHUFFLE(1, 0, 3, 2)));
  tr_sum = _mm_add_ss(tr_sum, _mm_shuffle_ps(tr_sum, tr_sum, _MM_SHUFFLE(1, 1, 1, 1)));
  __m128 detM_v = _mm_sub_ss(_mm_add_ss(_mm_mul_ss(detA, detD), _mm_mul_ss(detB, detC)), tr_sum);
  float det = _mm_cvtss_f32(detM_v);

  if (det == 0.0f || !(det == det)) {
    static const float k_ident[16] = {
      1.0f, 0.0f, 0.0f, 0.0f,
      0.0f, 1.0f, 0.0f, 0.0f,
      0.0f, 0.0f, 1.0f, 0.0f,
      0.0f, 0.0f, 0.0f, 1.0f
    };
    memcpy(out, k_ident, sizeof(k_ident));
    return out;
  }

  {
    __m128 Y_ = _mm_sub_ps(_mm_mul_ps(detB, C), sj_m2_mul_adj(D, A_B));
    __m128 Z_ = _mm_sub_ps(_mm_mul_ps(detC, B), sj_m2_mul_adj(A, D_C));
    float inv_det = 1.0f / det;
    __m128 inv_pm = _mm_set_ps(inv_det, -inv_det, -inv_det, inv_det);

    __m128 iA = _mm_mul_ps(_mm_shuffle_ps(X_, X_, _MM_SHUFFLE(0, 2, 1, 3)), inv_pm);
    __m128 iB = _mm_mul_ps(_mm_shuffle_ps(Y_, Y_, _MM_SHUFFLE(0, 2, 1, 3)), inv_pm);
    __m128 iC = _mm_mul_ps(_mm_shuffle_ps(Z_, Z_, _MM_SHUFFLE(0, 2, 1, 3)), inv_pm);
    __m128 iD = _mm_mul_ps(_mm_shuffle_ps(W_, W_, _MM_SHUFFLE(0, 2, 1, 3)), inv_pm);

    _mm_storeu_ps(out + 0,  _mm_shuffle_ps(iA, iB, _MM_SHUFFLE(1, 0, 1, 0)));
    _mm_storeu_ps(out + 4,  _mm_shuffle_ps(iA, iB, _MM_SHUFFLE(3, 2, 3, 2)));
    _mm_storeu_ps(out + 8,  _mm_shuffle_ps(iC, iD, _MM_SHUFFLE(1, 0, 1, 0)));
    _mm_storeu_ps(out + 12, _mm_shuffle_ps(iC, iD, _MM_SHUFFLE(3, 2, 3, 2)));
  }
  return out;
}

/* Closed-form M = (T * S) * R_y and M^-1 = R_y^T * S^-1 * T^-1 matching
   0x150420 and 0x1e26c0 (R_y[0][2] = +sin, R_y[2][0] = -sin). */
SJ_OPT_API void sj_transform_compute_trs_inv(const float pos[3],
                                             const float scale[3],
                                             float rot_rad,
                                             float out_local[16],
                                             float out_inv[16])
{
  float s, c;
  float tx = pos[0], ty = pos[1], tz = pos[2];
  float sx = scale[0], sy = scale[1], sz = scale[2];

  sincosf(rot_rad, &s, &c);

  out_local[0]  = sx * c;   out_local[1]  = 0.0f; out_local[2]  = sx * s;  out_local[3]  = tx;
  out_local[4]  = 0.0f;     out_local[5]  = sy;   out_local[6]  = 0.0f;    out_local[7]  = ty;
  out_local[8]  = -sz * s;  out_local[9]  = 0.0f; out_local[10] = sz * c;  out_local[11] = tz;
  out_local[12] = 0.0f;     out_local[13] = 0.0f; out_local[14] = 0.0f;    out_local[15] = 1.0f;

  if (sx != 0.0f && sy != 0.0f && sz != 0.0f) {
    float isx = 1.0f / sx;
    float isy = 1.0f / sy;
    float isz = 1.0f / sz;
    float c_isx = c * isx;
    float s_isx = s * isx;
    float c_isz = c * isz;
    float s_isz = s * isz;

    out_inv[0]  = c_isx; out_inv[1]  = 0.0f; out_inv[2]  = -s_isz; out_inv[3]  = s_isz * tz - c_isx * tx;
    out_inv[4]  = 0.0f;  out_inv[5]  = isy;  out_inv[6]  = 0.0f;   out_inv[7]  = -isy * ty;
    out_inv[8]  = s_isx; out_inv[9]  = 0.0f; out_inv[10] = c_isz;  out_inv[11] = -(s_isx * tx + c_isz * tz);
    out_inv[12] = 0.0f;  out_inv[13] = 0.0f; out_inv[14] = 0.0f;   out_inv[15] = 1.0f;
  } else {
    static const float k_ident[16] = {
      1.0f, 0.0f, 0.0f, 0.0f,
      0.0f, 1.0f, 0.0f, 0.0f,
      0.0f, 0.0f, 1.0f, 0.0f,
      0.0f, 0.0f, 0.0f, 1.0f
    };
    memcpy(out_inv, k_ident, sizeof(k_ident));
  }
}

static void sj_transform_update_matrices_hook(void *tr)
{
  typedef const float *(*ent_get_mat_fn)(void *ent);
  typedef void (*ent_void_fn)(void *ent);
  typedef void (*em_mark_sleep_fn)(void *em, void *ent);
  typedef void (*scenenode_set_mat_fn)(void *sn, const float *mat);
  typedef void (*mat_mul_vec3_fn)(float *out, const float *mat, const float *vec);
  typedef void (*listener_cb_fn)(void *comp);

  uint8_t *t = (uint8_t *)tr;
  float *local_mat = (float *)(t + 0x90);
  float *local_inv = (float *)(t + 0xd0);
  float *world_mat = (float *)(t + 0x110);
  float *world_inv = (float *)(t + 0x150);
  uint8_t *ent;
  uint8_t *parent;

  sj_transform_compute_trs_inv((const float *)(t + 0x38),
                               (const float *)(t + 0x70),
                               *(const float *)(t + 0x88),
                               local_mat, local_inv);

  ent = *(uint8_t **)(t + 0x18);
  parent = *(uint8_t **)(ent + 0x88);
  if (!parent) {
    memcpy(t + 0x50, t + 0x38, 12);
    memcpy(world_mat, local_mat, 64);
    memcpy(world_inv, local_inv, 64);
  } else {
    const float *pm = ((ent_get_mat_fn)(g_opt_pie + DST_OFF_ENT_GET_WORLD_MAT))(parent);
    const float *pinv;
    float wpos[3];
    sj_mat4_mul(world_mat, pm, local_mat);
    parent = *(uint8_t **)((*(uint8_t **)(t + 0x18)) + 0x88);
    pinv = ((ent_get_mat_fn)(g_opt_pie + DST_OFF_ENT_GET_WORLD_INV_MAT))(parent);
    sj_mat4_mul(world_inv, pinv, local_inv);
    ((mat_mul_vec3_fn)(g_opt_pie + DST_OFF_MAT4_MUL_VEC3))(
        wpos, world_mat, (const float *)(g_opt_pie + DST_OFF_VEC3_ZERO));
    memcpy(t + 0x50, wpos, 12);
    ent = *(uint8_t **)(t + 0x18);
  }

  ((ent_void_fn)(g_opt_pie + DST_OFF_ENT_UPD_CACHED_POS))(ent);
  {
    uint8_t *e2 = *(uint8_t **)(t + 0x18);
    uint8_t *sim = *(uint8_t **)(e2 + 0xc8);
    void *em = *(void **)(sim + 0xa0);
    ((em_mark_sleep_fn)(g_opt_pie + DST_OFF_EM_MARK_SLEEP_DIRTY))(em, e2);
  }
  {
    uint8_t *e2 = *(uint8_t **)(t + 0x18);
    void *sn = *(void **)(e2 + 0xe8);
    if (sn) {
      ((scenenode_set_mat_fn)(g_opt_pie + DST_OFF_SCENENODE_SET_MAT))(sn, local_mat);
      e2 = *(uint8_t **)(t + 0x18);
    }
    /* Recursively update child entities (0x150921..0x15095b). */
    {
      uint8_t **it = *(uint8_t ***)(e2 + 0x70);
      while (it != *(uint8_t ***)(e2 + 0x78)) {
        uint8_t *child = *it;
        uint8_t *ct = *(uint8_t **)(child + 0x1c0);
        if (ct) {
          uint8_t *f = *(uint8_t **)(ct + 0x30);
          if (!f || *(void **)(f + 0x50) == NULL) {
            sj_transform_update_matrices_hook(ct);
            e2 = *(uint8_t **)(t + 0x18);
          }
        }
        it++;
      }
    }
    /* Notify sleeping follower components (0x15095d..0x1509ad). */
    {
      uint8_t **it = *(uint8_t ***)(e2 + 0xb0);
      while (it != *(uint8_t ***)(e2 + 0xb8)) {
        uint8_t *comp = *it;
        uint8_t *ce = *(uint8_t **)(comp + 0x18);
        if (ce && ce[0x1ac] != 0 && ce[0x1f4] == 0) {
          void *const *vtbl = *(void *const *const *)comp;
          ((listener_cb_fn)vtbl[0x28 / sizeof(void *)])(comp);
          e2 = *(uint8_t **)(t + 0x18);
        }
        it++;
      }
    }
  }
}

static int install_opt_transform_mat(void)
{
  /* 0x150420: endbr64; push r14; push r13; push r12; lea r12, [rdi+0x90] */
  static const uint8_t p_upd[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x56,0x41,0x55,0x41,0x54, 0x4c,0x8d,0xa7,0x90,0x00,0x00
  };
  /* 0x0b5ba0: endbr64; movss xmm7, [rsi]; movss xmm5, [rsi+4]; mov rax, rdi */
  static const uint8_t p_inv[16] = {
    0xf3,0x0f,0x1e,0xfa, 0xf3,0x0f,0x10,0x3e, 0xf3,0x0f,0x10,0x6e,0x04, 0x48,0x89,0xf8
  };
  int ok = 0;

  if (opt_install_dropin(DST_OFF_MAT4_INV, p_inv, sizeof(p_inv),
                         (void *)sj_mat4_inv, "mat4_inv"))
    ok = 1;
  if (opt_install_dropin(DST_OFF_TRANSFORM_UPD_MAT, p_upd, sizeof(p_upd),
                         (void *)sj_transform_update_matrices_hook, "transform_upd_mat"))
    ok = 1;
  return ok;
}

/* =========================================================================
** Opt 24: cEntity mComponents Pre-Reserve (cap = 8 on first attach)
** ========================================================================= */

typedef void (*em_attach_comp_fn)(void *mgr, void *ent, void *comp);
static em_attach_comp_fn g_orig_em_attach_comp = NULL;

static void sj_em_attach_comp_hook(void *mgr, void *ent, void *comp)
{
  typedef void *(*op_new_fn)(size_t sz);
  if (ent != NULL) {
    uint8_t *e = (uint8_t *)ent;
    if (*(void **)(e + 0xd0) == NULL) {
      uint8_t *buf = (uint8_t *)((op_new_fn)(g_opt_pie + DST_OFF_OP_NEW))(64u);
      if (buf) {
        *(uint8_t **)(e + 0xd0) = buf;
        *(uint8_t **)(e + 0xd8) = buf;
        *(uint8_t **)(e + 0xe0) = buf + 64u;
      }
    }
  }
  g_orig_em_attach_comp(mgr, ent, comp);
}

static int install_opt_comp_reserve(void)
{
  /* 0x1b40f0: endbr64; push r12; mov rdi, rdx (5B stolen) */
  static const uint8_t p_att[14] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x54, 0x48,0x89,0xd7, 0x55, 0x53, 0x48,0x89,0xf3
  };
  void *orig_att = NULL;
  if (!opt_install_callorig(DST_OFF_EM_ATTACH_COMP, p_att, 5,
                            (void *)sj_em_attach_comp_hook, &orig_att,
                            "em_attach_comp"))
    return 0;
  g_orig_em_attach_comp = (em_attach_comp_fn)orig_att;
  return 1;
}

/* =========================================================================
** Opt 25: Fast Inline ASCII StringHash + Single-Pass RegisterNetVar +
**         Fast cNetVar::cNetVar (SSO inline copy, zero strlen/tolower@plt)
** ========================================================================= */

#ifndef STARVEJIT_OPT_UNIT_TEST
typedef void (*netvar_ctor_fn)(void *nv, lua_State *L);
static netvar_ctor_fn g_orig_netvar_ctor = NULL;

/* Opt 25C + Opt 50C: Streamlined cNetVar::cNetVar supporting arbitrary arg_base
   (eliminates lua_remove(L, 1) from sj_nv_ctor_lua_fast, skips redundant type
   re-validation, and fast-paths 2-arg eventless constructors). */
static void sj_netvar_ctor_impl(void *nv_ptr, lua_State *L,
                                int arg_base, int top, int validated)
{
  typedef void (*str_m_replace_fn)(void *str_obj, size_t pos, size_t len1,
                                   const char *s, size_t len2);
  uint8_t *nv = (uint8_t *)nv_ptr;

  if (!validated) {
    if (!nv || !L || top < arg_base + 1 ||
        (lua_type(L, arg_base) != LUA_TNUMBER && !lua_isnumber(L, arg_base)) ||
        lua_type(L, arg_base + 1) != LUA_TSTRING) {
      g_orig_netvar_ctor(nv_ptr, L);
      return;
    }
  }

  /* Match cNetVar::cNetVar (0x195e37..0x195e59) base initialization. */
  *(void **)(nv + 0x00)    = (void *)(g_opt_pie + DST_OFF_NETVAR_BASE_VTBL);
  nv[0x08]                 = 0u;
  *(uint8_t **)(nv + 0x10) = nv + 0x20;
  *(uint64_t *)(nv + 0x18) = 0ULL;
  nv[0x20]                 = 0u;
  *(void **)(nv + 0x30)    = NULL;

  {
    uint32_t guid = (uint32_t)lua_tointeger(L, arg_base);
    uint8_t *nm = *(uint8_t **)(g_opt_pie + DST_OFF_NM_GLOBAL_PTR);
    uint8_t *ent = NULL;
    if (nm) {
      uint8_t *p1 = *(uint8_t **)(nm + 0x2d8);
      uint8_t *p2 = p1 ? *(uint8_t **)(p1 + 0x40) : NULL;
      void *em = p2 ? *(void **)(p2 + 0xa0) : NULL;
      if (em)
        ent = (uint8_t *)sj_get_entity_by_guid(em, guid);
    }
    if (ent) {
      size_t nlen = 0;
      const char *name = lua_tolstring(L, arg_base + 1, &nlen);
      uint32_t h = g_opt_nv_direct_v2
          ? sj_nv_hash_cached(g_nv_hash_cache, name, nlen)
          : sj_string_hash_fast_len(name, nlen);
      if (g_opt_netvar_fast_reg && g_orig_ent_register_nv)
        sj_ent_register_nv_fast(ent, h, nv);
      else
        ((ent_reg_nv_fn)(g_opt_pie + DST_OFF_ENT_REGISTER_NV))(ent, h, nv);
      if (*(void **)(ent + 0x1b8) != NULL)
        *(void **)(nv + 0x30) = ent;
    }
  }

  /* Opt 50C: Fast-path 2-arg (eventless) net_* ctors — skip lua_type(L, arg_base+2)
     completely when top < arg_base + 2! */
  if (top >= arg_base + 2 && lua_type(L, arg_base + 2) == LUA_TSTRING) {
    size_t evlen = 0;
    const char *ev = lua_tolstring(L, arg_base + 2, &evlen);
    if (ev && evlen > 0) {
      if (evlen <= 15u) {
        /* libstdc++ CXX11 SSO inline buffer: zero strlen@plt / _M_replace@plt. */
        memcpy(nv + 0x20, ev, evlen + 1u);
        *(uint64_t *)(nv + 0x18) = (uint64_t)evlen;
      } else {
        ((str_m_replace_fn)(g_opt_pie + DST_OFF_STR_M_REPLACE))(
            nv + 0x10, 0u, 0u, ev, evlen);
      }
    }
  }
}

static void sj_netvar_ctor_hook(void *nv_ptr, lua_State *L)
{
  int top = L ? lua_gettop(L) : 0;
  sj_netvar_ctor_impl(nv_ptr, L, 1, top, 0);
}
#endif

static int install_opt_netvar_pool(void)
{
  /* 0x34bbf0: StringHash prologue (16B) */
  static const uint8_t p_strhash[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x54,0x45,0x31,0xe4,0x53,0x48,0x8d,0x5f,0x01,0x48,0x83
  };
  /* 0x40ad0: _Rb_tree_insert_and_rebalance@plt (16B) */
  static const uint8_t p_rb_plt[16] = {
    0xf3,0x0f,0x1e,0xfa, 0xf2,0xff,0x25,0x65,0x33,0x4e,0x00, 0x0f,0x1f,0x44,0x00,0x00
  };
  /* 0x1ae9b0: cEntity::RegisterNetVar (15B, 11B stolen after endbr64) */
  static const uint8_t p_reg_nv[15] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x41,0x56,0x4c,0x8d,0xb7,0x80,0x01,0x00,0x00
  };
  int any_ok = 0;

  /* 25A: Drop-in fast ASCII StringHash */
  if (opt_install_dropin(DST_OFF_STRING_HASH, p_strhash, sizeof(p_strhash),
                         (void *)sj_string_hash_fast, "string_hash_fast")) {
    any_ok = 1;
  }

  /* 25B: Single-pass RB-tree RegisterNetVar */
  if (opt_verify_bytes(DST_OFF_RBTREE_INS_REBAL, p_rb_plt, sizeof(p_rb_plt),
                       "rbtree_ins_rebal_plt")) {
    if (!g_ent_register_nv_hooked) {
      void *o_reg = NULL;
      if (opt_install_callorig(DST_OFF_ENT_REGISTER_NV, p_reg_nv, 11,
                               (void *)sj_ent_register_nv_hook, &o_reg,
                               "ent_register_nv_opt25")) {
        g_orig_ent_register_nv = (ent_reg_nv_fn)o_reg;
        g_ent_register_nv_hooked = 1;
      }
    }
    if (g_ent_register_nv_hooked) {
      g_opt_netvar_fast_reg = 1;
      any_ok = 1;
    }
  }

  /* 25C: Fast cNetVar::cNetVar (inline SSO + direct GetEntityByGUID + fast hash) */
#ifndef STARVEJIT_OPT_UNIT_TEST
  {
    /* 0x195e10: endbr64; push r12 (2B); push rbp (1B); mov rbp, rsi (3B) -> 6B stolen */
    static const uint8_t p_nv_ctor[16] = {
      0xf3,0x0f,0x1e,0xfa, 0x41,0x54,0x55,0x48,0x89,0xf5,0xbe,0x01,0x00,0x00,0x00,0x53
    };
    static const uint8_t p_mrep_plt[16] = {
      0xf3,0x0f,0x1e,0xfa, 0xf2,0xff,0x25,0x05,0x39,0x4e,0x00, 0x0f,0x1f,0x44,0x00,0x00
    };
    void *o_ctor = NULL;
    if (opt_verify_bytes(DST_OFF_STR_M_REPLACE, p_mrep_plt, sizeof(p_mrep_plt),
                         "str_m_replace_plt") &&
        opt_install_callorig(DST_OFF_NETVAR_CTOR, p_nv_ctor, 6,
                             (void *)sj_netvar_ctor_hook, &o_ctor,
                             "netvar_ctor_fast")) {
      g_orig_netvar_ctor = (netvar_ctor_fn)o_ctor;
      any_ok = 1;
    }
  }
#endif

  return any_ok;
}

/* =========================================================================
** Opt 39A/C/D: Lock-Free cNetVar & mNetVars RB-Tree Slab Pools + Cached 15
**              net_* Metatable Refs + Fast SetPristine + IsVisibleToClient
** ========================================================================= */

typedef enum SjNvInitKind {
  SJ_NVI_ZERO_U8 = 0,
  SJ_NVI_ZERO_U16,
  SJ_NVI_ZERO_U32,
  SJ_NVI_HASH,
  SJ_NVI_STRING,
  SJ_NVI_ENTITY,
  SJ_NVI_ARRAY_U8,
  SJ_NVI_ARRAY_U16
} SjNvInitKind;

typedef struct SjNvCtorSpec {
  const char *name;
  size_t obj_size;
  uintptr_t vtbl_rva;
  uintptr_t cn_rva;
  uintptr_t cnt_rva;
  uintptr_t ctor_rva;
  uintptr_t dtor1_rva;
  SjNvInitKind init_kind;
  uint8_t dtor1_sig[11];
} SjNvCtorSpec;

static const SjNvCtorSpec k_nv_ctor_specs[SJ_NV_NUM_TYPES] = {
  { "net_float", 0x40u, DST_OFF_NV_VTBL_FLOAT, DST_OFF_DB_NV_FLOAT_CN,
    DST_OFF_NV_CNT_FLOAT, DST_OFF_NV_CTOR_FLOAT, DST_OFF_NV_DTOR1_FLOAT,
    SJ_NVI_ZERO_U32, { 0xf3,0x0f,0x1e,0xfa, 0x48,0x8d,0x05,0xed,0x12,0x39,0x00 } },
  { "net_byte", 0x40u, DST_OFF_NV_VTBL_BYTE, DST_OFF_DB_NV_BYTE_CN,
    DST_OFF_NV_CNT_BYTE, DST_OFF_NV_CTOR_BYTE, DST_OFF_NV_DTOR1_BYTE,
    SJ_NVI_ZERO_U8,  { 0xf3,0x0f,0x1e,0xfa, 0x48,0x8d,0x05,0x8d,0x12,0x39,0x00 } },
  { "net_shortint", 0x40u, DST_OFF_NV_VTBL_SHORTINT, DST_OFF_DB_NV_SHORT_CN,
    DST_OFF_NV_CNT_SHORTINT, DST_OFF_NV_CTOR_SHORTINT, DST_OFF_NV_DTOR1_SHORTINT,
    SJ_NVI_ZERO_U16, { 0xf3,0x0f,0x1e,0xfa, 0x48,0x8d,0x05,0x2d,0x12,0x39,0x00 } },
  { "net_ushortint", 0x40u, DST_OFF_NV_VTBL_USHORTINT, DST_OFF_DB_NV_USHORT_CN,
    DST_OFF_NV_CNT_USHORTINT, DST_OFF_NV_CTOR_USHORTINT, DST_OFF_NV_DTOR1_USHORTINT,
    SJ_NVI_ZERO_U16, { 0xf3,0x0f,0x1e,0xfa, 0x48,0x8d,0x05,0xcd,0x11,0x39,0x00 } },
  { "net_int", 0x40u, DST_OFF_NV_VTBL_INT, DST_OFF_DB_NV_INT_CN,
    DST_OFF_NV_CNT_INT, DST_OFF_NV_CTOR_INT, DST_OFF_NV_DTOR1_INT,
    SJ_NVI_ZERO_U32, { 0xf3,0x0f,0x1e,0xfa, 0x48,0x8d,0x05,0x6d,0x11,0x39,0x00 } },
  { "net_uint", 0x40u, DST_OFF_NV_VTBL_UINT, DST_OFF_DB_NV_UINT_CN,
    DST_OFF_NV_CNT_UINT, DST_OFF_NV_CTOR_UINT, DST_OFF_NV_DTOR1_UINT,
    SJ_NVI_ZERO_U32, { 0xf3,0x0f,0x1e,0xfa, 0x48,0x8d,0x05,0x0d,0x11,0x39,0x00 } },
  { "net_bool", 0x40u, DST_OFF_NV_VTBL_BOOL, DST_OFF_DB_NV_BOOL_CN,
    DST_OFF_NV_CNT_BOOL, DST_OFF_NV_CTOR_BOOL, DST_OFF_NV_DTOR1_BOOL,
    SJ_NVI_ZERO_U8,  { 0xf3,0x0f,0x1e,0xfa, 0x48,0x8d,0x05,0x0d,0x14,0x39,0x00 } },
  { "net_hash", 0x48u, DST_OFF_NV_VTBL_HASH, DST_OFF_DB_NV_HASH_CN,
    DST_OFF_NV_CNT_HASH, DST_OFF_NV_CTOR_HASH, DST_OFF_NV_DTOR1_HASH,
    SJ_NVI_HASH,     { 0xf3,0x0f,0x1e,0xfa, 0x48,0x8d,0x05,0xad,0x13,0x39,0x00 } },
  { "net_string", 0x40u, DST_OFF_NV_VTBL_STRING, DST_OFF_NV_CN_STRING,
    DST_OFF_NV_CNT_STRING, DST_OFF_NV_CTOR_STRING, DST_OFF_NV_DTOR1_STRING,
    SJ_NVI_STRING,   { 0xf3,0x0f,0x1e,0xfa, 0x48,0x8d,0x05,0x35,0x77,0x38,0x00 } },
  { "net_entity", 0x40u, DST_OFF_NV_VTBL_ENTITY, DST_OFF_NV_CN_ENTITY,
    DST_OFF_NV_CNT_ENTITY, DST_OFF_NV_CTOR_ENTITY, DST_OFF_NV_DTOR1_ENTITY,
    SJ_NVI_ENTITY,   { 0xf3,0x0f,0x1e,0xfa, 0x48,0x8d,0x05,0x4d,0x13,0x39,0x00 } },
  { "net_tinybyte", 0x40u, DST_OFF_NV_VTBL_TINYBYTE, DST_OFF_DB_NV_TINYBYTE_CN,
    DST_OFF_NV_CNT_TINYBYTE, DST_OFF_NV_CTOR_TINYBYTE, DST_OFF_NV_DTOR1_TINYBYTE,
    SJ_NVI_ZERO_U8,  { 0xf3,0x0f,0x1e,0xfa, 0x48,0x8d,0x05,0xad,0x10,0x39,0x00 } },
  { "net_smallbyte", 0x40u, DST_OFF_NV_VTBL_SMALLBYTE, DST_OFF_DB_NV_SMBYTE_CN,
    DST_OFF_NV_CNT_SMALLBYTE, DST_OFF_NV_CTOR_SMALLBYTE, DST_OFF_NV_DTOR1_SMALLBYTE,
    SJ_NVI_ZERO_U8,  { 0xf3,0x0f,0x1e,0xfa, 0x48,0x8d,0x05,0x4d,0x10,0x39,0x00 } },
  { "net_bytearray", 0x58u, DST_OFF_NV_VTBL_BYTEARRAY, DST_OFF_NV_CN_BYTEARRAY,
    DST_OFF_NV_CNT_BYTEARRAY, DST_OFF_NV_CTOR_BYTEARRAY, DST_OFF_NV_DTOR1_BYTEARRAY,
    SJ_NVI_ARRAY_U8, { 0xf3,0x0f,0x1e,0xfa, 0x48,0x8d,0x05,0x95,0x79,0x38,0x00 } },
  { "net_ushortarray", 0x58u, DST_OFF_NV_VTBL_USHORTARRAY, DST_OFF_NV_CN_USHORTARRAY,
    DST_OFF_NV_CNT_USHORTARRAY, DST_OFF_NV_CTOR_USHORTARRAY, DST_OFF_NV_DTOR1_USHORTARRAY,
    SJ_NVI_ARRAY_U16,{ 0xf3,0x0f,0x1e,0xfa, 0x48,0x8d,0x05,0xc5,0x7b,0x38,0x00 } },
  { "net_smallbytearray", 0x58u, DST_OFF_NV_VTBL_SMALLBYTEARRAY, DST_OFF_NV_CN_SMALLBYTEARRAY,
    DST_OFF_NV_CNT_SMALLBYTEARRAY, DST_OFF_NV_CTOR_SMALLBYTEARRAY, DST_OFF_NV_DTOR1_SMALLBYTEARRAY,
    SJ_NVI_ARRAY_U8, { 0xf3,0x0f,0x1e,0xfa, 0x48,0x8d,0x05,0x55,0x79,0x38,0x00 } }
};

static SjSlabPool g_slab_nv64;
static SjSlabPool g_slab_nv96;
static int g_slab_nv_active = 0;

static void sj_nv_free_storage(uint8_t *nv)
{
  typedef void (*op_del_fn)(void *p);
  if (g_slab_nv_active) {
    if (sj_slab_free(&g_slab_nv64, nv))
      return;
    if (sj_slab_free(&g_slab_nv96, nv))
      return;
  }
  ((op_del_fn)(g_opt_pie + DST_OFF_OP_DELETE))(nv);
}

static void sj_nv_dtor1_simple(void *nv_ptr)
{
  typedef void (*op_del_fn)(void *p);
  uint8_t *nv = (uint8_t *)nv_ptr;
  uint8_t *evp;
  *(uintptr_t *)(nv + 0x00) = g_opt_pie + DST_OFF_NETVAR_BASE_VTBL;
  evp = *(uint8_t **)(nv + 0x10);
  if (evp != nv + 0x20)
    ((op_del_fn)(g_opt_pie + DST_OFF_OP_DELETE))(evp);
  sj_nv_free_storage(nv);
}

static void sj_nv_dtor1_string(void *nv_ptr)
{
  typedef void (*op_del_fn)(void *p);
  typedef void (*rakstr_dtor_fn)(void *rs);
  uint8_t *nv = (uint8_t *)nv_ptr;
  uint8_t *evp;
  *(uintptr_t *)(nv + 0x00) = g_opt_pie + DST_OFF_NV_VTBL_STRING;
  ((rakstr_dtor_fn)(g_opt_pie + DST_OFF_RAKSTR_DTOR))(nv + 0x38);
  *(uintptr_t *)(nv + 0x00) = g_opt_pie + DST_OFF_NETVAR_BASE_VTBL;
  evp = *(uint8_t **)(nv + 0x10);
  if (evp != nv + 0x20)
    ((op_del_fn)(g_opt_pie + DST_OFF_OP_DELETE))(evp);
  sj_nv_free_storage(nv);
}

static void sj_nv_dtor1_array(void *nv_ptr)
{
  typedef void (*op_del_fn)(void *p);
  uint8_t *nv = (uint8_t *)nv_ptr;
  void *buf = *(void **)(nv + 0x40);
  uint8_t *evp;
  if (buf)
    sj_nv_u16vec_free_buf(buf);
  *(uintptr_t *)(nv + 0x00) = g_opt_pie + DST_OFF_NETVAR_BASE_VTBL;
  evp = *(uint8_t **)(nv + 0x10);
  if (evp != nv + 0x20)
    ((op_del_fn)(g_opt_pie + DST_OFF_OP_DELETE))(evp);
  sj_nv_free_storage(nv);
}

#ifndef STARVEJIT_OPT_UNIT_TEST
typedef int (*nv_lua_ctor_fn)(lua_State *L);
static nv_lua_ctor_fn g_orig_nv_lua_ctor[SJ_NV_NUM_TYPES];
static lua_State *g_nv_mt_L = NULL;
static int g_nv_mt_refs[SJ_NV_NUM_TYPES];

static int sj_nv_get_mt_ref(lua_State *L, int idx, uintptr_t cn_rva)
{
  int i;
  if (L != g_nv_mt_L) {
    g_nv_mt_L = L;
    for (i = 0; i < SJ_NV_NUM_TYPES; i++)
      g_nv_mt_refs[i] = LUA_NOREF;
  }
  if (g_nv_mt_refs[idx] == LUA_NOREF) {
    const char *cn = *(const char *const *)(g_opt_pie + cn_rva);
    if (!cn) return LUA_NOREF;
    lua_getfield(L, LUA_REGISTRYINDEX, cn);
    if (lua_isnil(L, -1)) {
      lua_pop(L, 1);
      return LUA_NOREF;
    }
    g_nv_mt_refs[idx] = luaL_ref(L, LUA_REGISTRYINDEX);
  }
  return g_nv_mt_refs[idx];
}

static int sj_nv_ctor_lua_fast(lua_State *L, int idx)
{
  typedef void *(*op_new_fn)(size_t sz);
  typedef void (*rakstr_ctor_fn)(void *rs);
  const SjNvCtorSpec *sp = &k_nv_ctor_specs[idx];
  int mt_ref;
  int top = lua_gettop(L);
  uint8_t *nv, *ud;
  uint32_t cnt;

  /* Validate args BEFORE any mutation so error fallback is untouched. */
  if (top < 3 ||
      (lua_type(L, 2) != LUA_TNUMBER && !lua_isnumber(L, 2)) ||
      lua_type(L, 3) != LUA_TSTRING)
    return g_orig_nv_lua_ctor[idx](L);

  mt_ref = sj_nv_get_mt_ref(L, idx, sp->cn_rva);
  if (mt_ref == LUA_NOREF)
    return g_orig_nv_lua_ctor[idx](L);

  nv = NULL;
  if (g_slab_nv_active) {
    nv = (uint8_t *)sj_slab_alloc(sp->obj_size <= 0x40u ? &g_slab_nv64 : &g_slab_nv96);
  }
  if (!nv) {
    nv = (uint8_t *)((op_new_fn)(g_opt_pie + DST_OFF_OP_NEW))(sp->obj_size);
    if (!nv)
      return luaL_error(L, "out of memory");
  }

  /* Opt 50C: Read args at indices 2..4 directly with ZERO lua_remove(L, 1)!
     Only call lua_remove(L, 1) if falling back to stock DST_OFF_NETVAR_CTOR. */
  if (g_orig_netvar_ctor && g_opt_spawn_c_direct) {
    sj_netvar_ctor_impl(nv, L, 2, top, 1);
  } else {
    lua_remove(L, 1);
    if (g_orig_netvar_ctor)
      sj_netvar_ctor_hook(nv, L);
    else
      ((netvar_ctor_fn)(g_opt_pie + DST_OFF_NETVAR_CTOR))(nv, L);
  }

  /* Subtype vtable + payload initialization (exact match to 0x195f30..0x196ca0). */
  *(uintptr_t *)(nv + 0x00) = g_opt_pie + sp->vtbl_rva;
  switch (sp->init_kind) {
  case SJ_NVI_ZERO_U8:
    nv[0x38] = 0u;
    break;
  case SJ_NVI_ZERO_U16:
    *(uint16_t *)(nv + 0x38) = 0u;
    break;
  case SJ_NVI_ZERO_U32:
    *(uint32_t *)(nv + 0x38) = 0u;
    break;
  case SJ_NVI_HASH:
    *(uint32_t *)(nv + 0x38) = 0u;
    *(uint32_t *)(nv + 0x3c) = 0u;
    *(void **)(nv + 0x40) = *(void *const *)(g_opt_pie + DST_OFF_DB_EMPTY_STR_PTR);
    break;
  case SJ_NVI_STRING:
    ((rakstr_ctor_fn)(g_opt_pie + DST_OFF_RAKSTR_CTOR))(nv + 0x38);
    break;
  case SJ_NVI_ENTITY:
    *(uint64_t *)(nv + 0x38) = UINT64_MAX;
    break;
  case SJ_NVI_ARRAY_U8:
    nv[0x38] = 0u;
    *(uint64_t *)(nv + 0x40) = 0ULL;
    *(uint64_t *)(nv + 0x48) = 0ULL;
    *(uint64_t *)(nv + 0x50) = 0ULL;
    break;
  case SJ_NVI_ARRAY_U16:
    *(uint16_t *)(nv + 0x38) = 0u;
    *(uint64_t *)(nv + 0x40) = 0ULL;
    *(uint64_t *)(nv + 0x48) = 0ULL;
    *(uint64_t *)(nv + 0x50) = 0ULL;
    break;
  }

  /* Construct 24B Luna userdata with O(1) cached metatable ref. */
#ifdef STARVEJIT_HAS_UDATA_HELPERS
  ud = (uint8_t *)starvejit_newuserdata_mt_push(L, 0x18u, mt_ref);
  if (ud) {
    *(void **)(ud + 0x00) = nv;
    *(void **)(ud + 0x08) = (void *)(g_opt_pie + sp->cn_rva);
    ud[0x10] = 1u;
    cnt = *(uint32_t *)(g_opt_pie + sp->cnt_rva) + 1u;
    *(uint32_t *)(ud + 0x14) = cnt;
    *(uint32_t *)(g_opt_pie + sp->cnt_rva) = cnt;
    return 1;
  }
#endif
  ud = (uint8_t *)lua_newuserdata(L, 0x18u);
  *(void **)(ud + 0x00) = nv;
  *(void **)(ud + 0x08) = (void *)(g_opt_pie + sp->cn_rva);
  ud[0x10] = 1u;
  cnt = *(uint32_t *)(g_opt_pie + sp->cnt_rva) + 1u;
  *(uint32_t *)(ud + 0x14) = cnt;
  *(uint32_t *)(g_opt_pie + sp->cnt_rva) = cnt;
  lua_rawgeti(L, LUA_REGISTRYINDEX, mt_ref);
  lua_setmetatable(L, -2);
  return 1;
}

#if defined(STARVEJIT_HAS_DIRECT_CFUNC_R12) && defined(STARVEJIT_HAS_UDATA_HELPERS)
/* Opt 53C: Direct-Bridge SJ_DRET_UDATA leaf for ALL 15 net_* constructors!
   Zero Lua C-API calls, zero lj_gc_check, zero rollback on failure (allocates
   nv, rbnode, and GCudata* BEFORE mutating ent->mNetVars). */
static void *sj_dir_nv_ctor_common(lua_State *L, double guid_d,
                                   const char *name, const char *ev, int idx)
{
  typedef void *(*op_new_fn)(size_t sz);
  typedef void (*op_del_fn)(void *p);
  typedef void (*str_m_replace_fn)(void *str_obj, size_t pos, size_t len1,
                                   const char *s, size_t len2);
  typedef void (*rakstr_ctor_fn)(void *rs);

  const SjNvCtorSpec *sp = &k_nv_ctor_specs[idx];
  int mt_ref;
  uint32_t guid, h = 0u, cnt;
  uint8_t *nm, *ent = NULL, *nv = NULL, *rbnode = NULL, *ud_pay = NULL;
  void *rb_parent = NULL, *ud_gc = NULL;
  int ins_left = 1, dup = 0;

  if (!L || !name || !g_opt_nv_direct_v2 || !g_slab_nv_active)
    return NULL;
  if (L != g_nv_mt_L || g_nv_mt_refs[idx] == LUA_NOREF)
    return NULL;
  mt_ref = g_nv_mt_refs[idx];

  /* Validate guid as non-negative uint32 range. */
  if (!(guid_d >= 0.0 && guid_d <= 4294967295.0))
    return NULL;
  guid = (uint32_t)(int64_t)guid_d;

  /* Look up entity and verify non-duplicate hash BEFORE allocating anything. */
  nm = *(uint8_t **)(g_opt_pie + DST_OFF_NM_GLOBAL_PTR);
  if (nm) {
    uint8_t *p1 = *(uint8_t **)(nm + 0x2d8);
    uint8_t *p2 = p1 ? *(uint8_t **)(p1 + 0x40) : NULL;
    void *em = p2 ? *(void **)(p2 + 0xa0) : NULL;
    if (em)
      ent = (uint8_t *)sj_get_entity_by_guid(em, guid);
  }
  if (ent) {
    size_t nlen = strlen(name);
    h = sj_nv_hash_cached(g_nv_hash_cache, name, nlen);
    rb_parent = sj_rbtree_find_insert_pos(ent + 0x180, h, &ins_left, &dup);
    if (dup)
      return NULL; /* Fall back cleanly to duplicate warning path. */
  }

  /* Allocate nv, rbnode (if ent), and GCudata* BEFORE mutating ent->mNetVars. */
  nv = (uint8_t *)sj_slab_alloc(sp->obj_size <= 0x40u ? &g_slab_nv64 : &g_slab_nv96);
  if (!nv)
    return NULL;

  if (ent) {
    if (g_slab_rbnode_active)
      rbnode = (uint8_t *)sj_slab_alloc(&g_slab_rbnode);
    if (!rbnode)
      rbnode = (uint8_t *)((op_new_fn)(g_opt_pie + DST_OFF_OP_NEW))(0x30u);
    if (!rbnode) {
      sj_nv_free_storage(nv);
      return NULL;
    }
  }

  ud_gc = starvejit_newuserdata_mt_nothrow(L, 0x18u, mt_ref, (void **)&ud_pay);
  if (!ud_gc || !ud_pay) {
    if (rbnode) {
      if (!g_slab_rbnode_active || !sj_slab_free(&g_slab_rbnode, rbnode))
        ((op_del_fn)(g_opt_pie + DST_OFF_OP_DELETE))(rbnode);
    }
    sj_nv_free_storage(nv);
    return NULL;
  }

  /* From here onward, initialization is 100% infallible! */
  *(void **)(nv + 0x00)    = (void *)(g_opt_pie + DST_OFF_NETVAR_BASE_VTBL);
  nv[0x08]                 = 0u;
  *(uint8_t **)(nv + 0x10) = nv + 0x20;
  *(uint64_t *)(nv + 0x18) = 0ULL;
  nv[0x20]                 = 0u;
  *(void **)(nv + 0x30)    = NULL;

  if (ent) {
    *(uint32_t *)(rbnode + 0x20) = h;
    *(void **)(rbnode + 0x28)    = nv;
    sj_rbtree_insert_and_rebalance(ins_left ? 1 : 0, rbnode, rb_parent, ent + 0x180);
    *(uint64_t *)(ent + 0x1a0) += 1u;
    {
      SjEntNetCache *c = sj_ent_cache_get(ent, 0);
      if (c) sj_ent_cache_on_register_nv(c);
    }
    if (*(void **)(ent + 0x1b8) != NULL)
      *(void **)(nv + 0x30) = ent;
  }

  if (ev && ev[0] != '\0') {
    size_t evlen = strlen(ev);
    if (evlen <= 15u) {
      memcpy(nv + 0x20, ev, evlen + 1u);
      *(uint64_t *)(nv + 0x18) = (uint64_t)evlen;
    } else {
      ((str_m_replace_fn)(g_opt_pie + DST_OFF_STR_M_REPLACE))(
          nv + 0x10, 0u, 0u, ev, evlen);
    }
  }

  *(uintptr_t *)(nv + 0x00) = g_opt_pie + sp->vtbl_rva;
  switch (sp->init_kind) {
  case SJ_NVI_ZERO_U8:
    nv[0x38] = 0u;
    break;
  case SJ_NVI_ZERO_U16:
    *(uint16_t *)(nv + 0x38) = 0u;
    break;
  case SJ_NVI_ZERO_U32:
    *(uint32_t *)(nv + 0x38) = 0u;
    break;
  case SJ_NVI_HASH:
    *(uint32_t *)(nv + 0x38) = 0u;
    *(uint32_t *)(nv + 0x3c) = 0u;
    *(void **)(nv + 0x40) = *(void *const *)(g_opt_pie + DST_OFF_DB_EMPTY_STR_PTR);
    break;
  case SJ_NVI_STRING:
    ((rakstr_ctor_fn)(g_opt_pie + DST_OFF_RAKSTR_CTOR))(nv + 0x38);
    break;
  case SJ_NVI_ENTITY:
    *(uint64_t *)(nv + 0x38) = UINT64_MAX;
    break;
  case SJ_NVI_ARRAY_U8:
    nv[0x38] = 0u;
    *(uint64_t *)(nv + 0x40) = 0ULL;
    *(uint64_t *)(nv + 0x48) = 0ULL;
    *(uint64_t *)(nv + 0x50) = 0ULL;
    break;
  case SJ_NVI_ARRAY_U16:
    *(uint16_t *)(nv + 0x38) = 0u;
    *(uint64_t *)(nv + 0x40) = 0ULL;
    *(uint64_t *)(nv + 0x48) = 0ULL;
    *(uint64_t *)(nv + 0x50) = 0ULL;
    break;
  }

  *(void **)(ud_pay + 0x00) = nv;
  *(void **)(ud_pay + 0x08) = (void *)(g_opt_pie + sp->cn_rva);
  ud_pay[0x10] = 1u;
  cnt = *(uint32_t *)(g_opt_pie + sp->cnt_rva) + 1u;
  *(uint32_t *)(ud_pay + 0x14) = cnt;
  *(uint32_t *)(g_opt_pie + sp->cnt_rva) = cnt;
  return ud_gc;
}

#define DEFINE_NV_DIR_CTOR(idx) \
  static void *sj_dir_nv_ctor_##idx(lua_State *L, double guid_d, \
                                    const char *name, const char *ev) { \
    return sj_dir_nv_ctor_common(L, guid_d, name, ev, idx); \
  }

DEFINE_NV_DIR_CTOR(0)
DEFINE_NV_DIR_CTOR(1)
DEFINE_NV_DIR_CTOR(2)
DEFINE_NV_DIR_CTOR(3)
DEFINE_NV_DIR_CTOR(4)
DEFINE_NV_DIR_CTOR(5)
DEFINE_NV_DIR_CTOR(6)
DEFINE_NV_DIR_CTOR(7)
DEFINE_NV_DIR_CTOR(8)
DEFINE_NV_DIR_CTOR(9)
DEFINE_NV_DIR_CTOR(10)
DEFINE_NV_DIR_CTOR(11)
DEFINE_NV_DIR_CTOR(12)
DEFINE_NV_DIR_CTOR(13)
DEFINE_NV_DIR_CTOR(14)
#undef DEFINE_NV_DIR_CTOR

static void *const k_nv_dir_ctors[SJ_NV_NUM_TYPES] = {
  (void *)sj_dir_nv_ctor_0,  (void *)sj_dir_nv_ctor_1,  (void *)sj_dir_nv_ctor_2,
  (void *)sj_dir_nv_ctor_3,  (void *)sj_dir_nv_ctor_4,  (void *)sj_dir_nv_ctor_5,
  (void *)sj_dir_nv_ctor_6,  (void *)sj_dir_nv_ctor_7,  (void *)sj_dir_nv_ctor_8,
  (void *)sj_dir_nv_ctor_9,  (void *)sj_dir_nv_ctor_10, (void *)sj_dir_nv_ctor_11,
  (void *)sj_dir_nv_ctor_12, (void *)sj_dir_nv_ctor_13, (void *)sj_dir_nv_ctor_14
};

static int g_direct_bridge_r12_u16arr_ok = 0;

static int sj_verify_r12_nv_direct(void)
{
  static const uint8_t endbr64[4] = { 0xf3, 0x0f, 0x1e, 0xfa };
  int i, count = 0;
  g_direct_bridge_r12_u16arr_ok = 0;

  if (g_slab_nv_active) {
    for (i = 0; i < SJ_NV_NUM_TYPES; i++) {
      if (g_orig_nv_lua_ctor[i] != NULL)
        count++;
    }
  }

#ifdef STARVEJIT_HAS_R12_TABLE_HELPERS
  if (g_opt_netvar_on && g_opt_fast_addnet) {
    const char *cn = *(const char *const *)(g_opt_pie + DST_OFF_NV_CN_USHORTARRAY);
    const char *set_nm = *(const char *const *)(g_opt_pie + DST_OFF_DB_NV_USHORTARR_SET_REG);
    uintptr_t set_fn   = *(const uintptr_t *)(g_opt_pie + DST_OFF_DB_NV_USHORTARR_SET_REG + 8);
    intptr_t  set_adj  = *(const intptr_t  *)(g_opt_pie + DST_OFF_DB_NV_USHORTARR_SET_REG + 16);
    const char *sl_nm  = *(const char *const *)(g_opt_pie + DST_OFF_DB_NV_USHORTARR_SL_REG);
    uintptr_t sl_fn    = *(const uintptr_t *)(g_opt_pie + DST_OFF_DB_NV_USHORTARR_SL_REG + 8);
    intptr_t  sl_adj   = *(const intptr_t  *)(g_opt_pie + DST_OFF_DB_NV_USHORTARR_SL_REG + 16);
    if (opt_verify_bytes(DST_OFF_DB_NV_USHORTARR_THUNK, endbr64, 4, "nv_u16arr_thunk") &&
        cn && strcmp(cn, "net_ushortarray") == 0 &&
        set_nm && strcmp(set_nm, "set") == 0 && set_fn == 0x41UL && set_adj == 0 &&
        sl_nm && strcmp(sl_nm, "set_local") == 0 && sl_fn == 0x39UL && sl_adj == 0) {
      g_direct_bridge_r12_u16arr_ok = 1;
      count += 2;
    }
  }
#endif

  return count;
}

static int sj_register_r12_nv_direct(struct lua_State *L)
{
  int i, reg_ok = 0;
  if (!L || !g_opt_pie)
    return 0;

  if (g_slab_nv_active) {
    for (i = 0; i < SJ_NV_NUM_TYPES; i++) {
      SJDirectCFuncDesc d;
      if (g_orig_nv_lua_ctor[i] == NULL)
        continue;
      memset(&d, 0, sizeof(d));
      d.lua_cfunc = (lua_CFunction)(g_opt_pie + k_nv_ctor_specs[i].ctor_rva);
      d.match_uv0_lud = 0;
      d.native_fn = k_nv_dir_ctors[i];
      d.nlua_args = 4;
      d.min_lua_args = 3;
      d.nnative_args = 4;
      d.arg_kinds[0] = SJ_DARG_LUA_STATE;   d.arg_lua_pos[0] = 0;
      d.arg_kinds[1] = SJ_DARG_NUM;         d.arg_lua_pos[1] = 2;
      d.arg_kinds[2] = SJ_DARG_STR_PTR;     d.arg_lua_pos[2] = 3;
      d.arg_kinds[3] = SJ_DARG_OPT_STR_PTR; d.arg_lua_pos[3] = 4;
      d.ret_kind = SJ_DRET_UDATA;
      d.flags = 0;
      if (starvejit_register_direct_cfunc(L, &d) == 0)
        reg_ok++;
    }
  }

#ifdef STARVEJIT_HAS_R12_TABLE_HELPERS
  if (g_direct_bridge_r12_u16arr_ok) {
    SJDirectCFuncDesc d;
    memset(&d, 0, sizeof(d));
    d.lua_cfunc = (lua_CFunction)(g_opt_pie + DST_OFF_DB_NV_USHORTARR_THUNK);
    d.match_uv0_lud = 1;
    d.expected_uv0_lud = (void *)(g_opt_pie + DST_OFF_DB_NV_USHORTARR_SET_REG);
    d.native_fn = (void *)sj_dir_nv_ushortarray_set;
    d.nlua_args = 2;
    d.nnative_args = 2;
    d.arg_kinds[0] = SJ_DARG_SELF_THIS;
    d.arg_kinds[1] = SJ_DARG_TAB_PTR;
    d.ret_kind = SJ_DRET_VOID;
    d.flags = 0;
    d.ud_mt_name = "net_ushortarray";
    d.min_ud_len = 24u;
    d.tag_ofs = 8u;
    d.this_ofs = 0u;
    d.expected_tag = (void *)(g_opt_pie + DST_OFF_NV_CN_USHORTARRAY);
    if (starvejit_register_direct_cfunc(L, &d) == 0)
      reg_ok++;

    d.expected_uv0_lud = (void *)(g_opt_pie + DST_OFF_DB_NV_USHORTARR_SL_REG);
    d.native_fn = (void *)sj_dir_nv_ushortarray_set_local;
    if (starvejit_register_direct_cfunc(L, &d) == 0)
      reg_ok++;
  }
#endif

  return reg_ok;
}
#endif /* STARVEJIT_HAS_DIRECT_CFUNC_R12 && STARVEJIT_HAS_UDATA_HELPERS */

#define DEFINE_NV_LUA_CTOR(idx) \
  static int sj_nv_lua_ctor_##idx(lua_State *L) { return sj_nv_ctor_lua_fast(L, idx); }

DEFINE_NV_LUA_CTOR(0)
DEFINE_NV_LUA_CTOR(1)
DEFINE_NV_LUA_CTOR(2)
DEFINE_NV_LUA_CTOR(3)
DEFINE_NV_LUA_CTOR(4)
DEFINE_NV_LUA_CTOR(5)
DEFINE_NV_LUA_CTOR(6)
DEFINE_NV_LUA_CTOR(7)
DEFINE_NV_LUA_CTOR(8)
DEFINE_NV_LUA_CTOR(9)
DEFINE_NV_LUA_CTOR(10)
DEFINE_NV_LUA_CTOR(11)
DEFINE_NV_LUA_CTOR(12)
DEFINE_NV_LUA_CTOR(13)
DEFINE_NV_LUA_CTOR(14)
#undef DEFINE_NV_LUA_CTOR

static nv_lua_ctor_fn const k_nv_lua_ctor_hooks[SJ_NV_NUM_TYPES] = {
  sj_nv_lua_ctor_0,  sj_nv_lua_ctor_1,  sj_nv_lua_ctor_2,  sj_nv_lua_ctor_3,
  sj_nv_lua_ctor_4,  sj_nv_lua_ctor_5,  sj_nv_lua_ctor_6,  sj_nv_lua_ctor_7,
  sj_nv_lua_ctor_8,  sj_nv_lua_ctor_9,  sj_nv_lua_ctor_10, sj_nv_lua_ctor_11,
  sj_nv_lua_ctor_12, sj_nv_lua_ctor_13, sj_nv_lua_ctor_14
};
#endif /* !STARVEJIT_OPT_UNIT_TEST */

static int install_opt_netvar_slab_db(int ok_netvar)
{
  static const uint8_t p_rb_erase[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x48,0x85,0xf6,0x74,0x37,0x55,0x48,0x89,0xfd,0x53,0x48,0x89
  };
  static const uint8_t p_isvis[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x54,0x49,0x89,0xfc,0x55,0x48,0x89,0xf5,0x48,0x83,0xec
  };
  static const uint8_t p_isvis_in[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x41,0x56,0x41,0x55,0x4c,0x8d,0x2d,0x5f,0xb2,0x49
  };
  static const uint8_t p_asnet_null[7] = {
    0xf3,0x0f,0x1e,0xfa, 0x31,0xc0,0xc3
  };
  static const uint8_t p_asnet_this[8] = {
    0xf3,0x0f,0x1e,0xfa, 0x48,0x89,0xf8,0xc3
  };
  static const uint8_t p_tagcopy[8] = {
    0xf3,0x0f,0x1e,0xfa, 0x48,0x89,0xf8,0x48
  };
  static const uint8_t p_rak_ctor[8] = {
    0xf3,0x0f,0x1e,0xfa, 0x48,0x8d,0x05,0x65
  };
  static const uint8_t p_rak_dtor[8] = {
    0xf3,0x0f,0x1e,0xfa, 0xe9,0x47,0xff,0xff
  };
  int any_ok = 0;

  /* 39A-1: Enable 1-entry GUID MRU (invalidated in ~cEntity, FlushPending, Clear, ~EM). */
  if (ensure_em_dtor_hooked() && ensure_em_clear_hooked() && ensure_em_flush_hooked()) {
    g_opt_netvar_slab_db = 1;
    any_ok = 1;
  }

  /* 39A-2: Lock-free slab for mNetVars RB-tree nodes (0x30B), hooked ONLY if
     0x1accc0 (_M_erase, sole caller ~cEntity 0x1ad2d1) installs cleanly. */
  if (g_opt_netvar_fast_reg &&
      opt_install_dropin(DST_OFF_RBTREE_MNETVARS_ERASE, p_rb_erase, sizeof(p_rb_erase),
                         (void *)sj_rbtree_mnetvars_erase_hook, "rbtree_mnetvars_erase")) {
    sj_slab_init(&g_slab_rbnode, 0x30u, 4096u);
    g_slab_rbnode_active = 1;
    any_ok = 1;
  }

  /* 39A-3: Lock-free slabs for cNetVar (0x40B & 0x60B) + cached 15 net_* MT refs.
     Verify ALL 15 deleting dtors before installing ANY of them! */
  if (opt_verify_bytes(DST_OFF_RAKSTR_CTOR, p_rak_ctor, sizeof(p_rak_ctor), "rakstr_ctor") &&
      opt_verify_bytes(DST_OFF_RAKSTR_DTOR, p_rak_dtor, sizeof(p_rak_dtor), "rakstr_dtor")) {
    int i, all_dtor_verified = 1;
    for (i = 0; i < SJ_NV_NUM_TYPES; i++) {
      if (!opt_verify_bytes(k_nv_ctor_specs[i].dtor1_rva,
                            k_nv_ctor_specs[i].dtor1_sig,
                            sizeof(k_nv_ctor_specs[i].dtor1_sig),
                            k_nv_ctor_specs[i].name)) {
        all_dtor_verified = 0;
        break;
      }
    }
    if (all_dtor_verified) {
      int all_dtor_ok = 1;
      for (i = 0; i < SJ_NV_NUM_TYPES; i++) {
        void *hook = (void *)sj_nv_dtor1_simple;
        if (k_nv_ctor_specs[i].init_kind == SJ_NVI_STRING)
          hook = (void *)sj_nv_dtor1_string;
        else if (k_nv_ctor_specs[i].init_kind == SJ_NVI_ARRAY_U8 ||
                 k_nv_ctor_specs[i].init_kind == SJ_NVI_ARRAY_U16)
          hook = (void *)sj_nv_dtor1_array;
        if (!opt_install_dropin(k_nv_ctor_specs[i].dtor1_rva,
                                k_nv_ctor_specs[i].dtor1_sig,
                                sizeof(k_nv_ctor_specs[i].dtor1_sig),
                                hook, k_nv_ctor_specs[i].name)) {
          all_dtor_ok = 0;
          break;
        }
      }
      if (all_dtor_ok) {
        sj_slab_init(&g_slab_nv64, 0x40u, 4096u);
        sj_slab_init(&g_slab_nv96, 0x60u, 1024u);
        g_slab_nv_active = 1;
        any_ok = 1;
        /* Opt 53D: Activate 32B/64B backing slabs for net_ushortarray ONLY if
           dtor0, Deserialize, set, and set_local are all hooked so operator
           delete can never receive a slab-allocated buffer. */
        if (g_opt_nv_direct_v2 && ok_netvar) {
          void *o_d0 = NULL, *o_ds = NULL;
          if (opt_verify_vtable_slot(DST_OFF_NV_VTBL_USHORTARRAY + 0x00,
                                     DST_OFF_NV_DTOR0_USHORTARRAY, "nv_u16_dtor0") &&
              opt_verify_vtable_slot(DST_OFF_NV_VTBL_USHORTARRAY + 0x18,
                                     DST_OFF_NV_DESER_USHORTARRAY, "nv_u16_deser") &&
              opt_patch_vtable_slot(DST_OFF_NV_VTBL_USHORTARRAY + 0x00,
                                    DST_OFF_NV_DTOR0_USHORTARRAY,
                                    (void *)sj_nv_dtor0_13_hook, &o_d0, "nv_u16_dtor0") &&
              opt_patch_vtable_slot(DST_OFF_NV_VTBL_USHORTARRAY + 0x18,
                                    DST_OFF_NV_DESER_USHORTARRAY,
                                    (void *)sj_nv_deser_13_hook, &o_ds, "nv_u16_deser")) {
            g_orig_nv_dtor0_13 = (nv_dtor0_fn)o_d0;
            g_orig_nv_deser_13 = (nv_deser_fn)o_ds;
            sj_slab_init(&g_slab_u16vec16, 32u, 4096u);
            sj_slab_init(&g_slab_u16vec32, 64u, 2048u);
            g_slab_u16vec_active = 1;
          }
        }
      }
    }

#ifndef STARVEJIT_OPT_UNIT_TEST
    {
      /* All 15 net_* Lua ctors share the exact 12B prologue (7B stolen after endbr64). */
      static const uint8_t p_nv_lua_ctor[12] = {
        0xf3,0x0f,0x1e,0xfa, 0x41,0x54,0xbe,0x01,0x00,0x00,0x00, 0x55
      };
      int ctors_ok = 0;
      for (i = 0; i < SJ_NV_NUM_TYPES; i++) {
        void *o_fn = NULL;
        if (opt_install_callorig(k_nv_ctor_specs[i].ctor_rva, p_nv_lua_ctor, 7,
                                 (void *)k_nv_lua_ctor_hooks[i], &o_fn,
                                 k_nv_ctor_specs[i].name)) {
          g_orig_nv_lua_ctor[i] = (nv_lua_ctor_fn)o_fn;
          ctors_ok++;
        }
      }
      if (ctors_ok > 0)
        any_ok = 1;
    }
#endif
  }

  /* 39C: Fast Entity:SetPristine (0x1ab910) with inline RB-tree walk & AsNet skip. */
  if (ok_netvar &&
      opt_verify_bytes(DST_OFF_COMP_ASNET_NULL1, p_asnet_null, sizeof(p_asnet_null), "asnet_null1") &&
      opt_verify_bytes(DST_OFF_COMP_ASNET_NULL2, p_asnet_null, sizeof(p_asnet_null), "asnet_null2") &&
      opt_verify_bytes(DST_OFF_COMP_ASNET_THIS,  p_asnet_this, sizeof(p_asnet_this), "asnet_this") &&
      opt_verify_bytes(DST_OFF_SET_PRISTINE_TAGCOPY, p_tagcopy, sizeof(p_tagcopy), "setpristine_tagcopy")) {
    g_opt_set_pristine_fast = 1;
    any_ok = 1;
  }

  /* 39D: Fast cNetworkComponent::IsVisibleToClient (0xe51f0) bypassing FindClient. */
  if (opt_verify_bytes(DST_OFF_NETCOMP_IS_VIS_INNER, p_isvis_in, sizeof(p_isvis_in), "netcomp_isvis_inner") &&
      opt_install_dropin(DST_OFF_NETCOMP_IS_VIS_CLI, p_isvis, sizeof(p_isvis),
                         (void *)sj_netcomp_is_vis_cli_hook, "netcomp_isvis_cli")) {
    any_ok = 1;
  }

  return any_ok;
}

/* =========================================================================
** Opt 26: Per-Frame JIT Budget Reset (cSimulation::Update 0x1a3100) +
**         No-Op PushEvent Skip + No-Op OnEntityWake Skip
** ========================================================================= */

typedef void (*sim_update_fn)(void *sim, float dt, int force);
static sim_update_fn g_orig_sim_update = NULL;

#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_JIT_FRAME_BUDGET) && defined(STARVEJIT_HAS_DST_CORE_FAST)
static lua_State *g_core_fast_installed_L = NULL;
#endif

static void sj_sim_update_hook(void *sim, float dt, int force)
{
  sj_cli_cmask_cache_reset_global();
#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_JIT_FRAME_BUDGET)
  if (sim != NULL) {
    lua_State *L = *(lua_State **)((uint8_t *)sim + 0xd8);
    if (L != NULL) {
      starvejit_jit_frame_reset(L);
#ifdef STARVEJIT_HAS_DST_CORE_FAST
      if (L != g_core_fast_installed_L) {
        int n_inst = starvejit_install_dst_core_fast(L);
        if (n_inst > 0) {
          g_core_fast_installed_L = L;
          fprintf(stderr, "[starvejit-dst-opt] Track 13A DST Core Fast-Primitives installed (%d hooks)\n", n_inst);
        }
      }
#endif
    }
  }
#endif
  g_orig_sim_update(sim, dt, force);
}

static int ensure_sim_update_clock_hooked(void)
{
  /* 0x1a3100: endbr64; push rbp (1B); mov rbp, rsp (3B); push r15 (2B) -> 6B stolen */
  static const uint8_t p_sim_upd[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x55,0x48,0x89,0xe5,0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54
  };
  void *o_upd = NULL;

  if (g_sim_update_clock_hooked)
    return 1;
  if (opt_install_callorig(DST_OFF_SIM_UPDATE, p_sim_upd, 6,
                           (void *)sj_sim_update_hook, &o_upd,
                           "sim_update_jit_reset")) {
    g_orig_sim_update = (sim_update_fn)o_upd;
    g_sim_update_clock_hooked = 1;
    return 1;
  }
  return 0;
}

static int install_opt_event_wake_skip(void)
{
  int ok = 0;

  /* 26A: Hook cSimulation::Update so JIT frame budget resets before WallUpdate & FixedUpdate */
  if (ensure_sim_update_clock_hooked())
    ok = 1;

  /* 26C fallback: if Opt 20C (wake_pace) was disabled, still patch 0x1aa787 for no-op wake skip */
  if (!g_wake_branch_hooked) {
    static const uint8_t p_ret[5] = { 0x5b,0x5d,0x41,0x5c,0xc3 };
    static const uint8_t p_wake[31] = {
      0x48,0x8d,0x15,0xd0,0xe6,0x29,0x00,
      0x48,0x8b,0x83,0xc8,0x00,0x00,0x00,
      0xbe,0xee,0xd8,0xff,0xff,
      0x48,0x8b,0xb8,0xd8,0x00,0x00,0x00,
      0xe8,0x7a,0x64,0x27,0x00
    };
    if (opt_verify_bytes(DST_OFF_ENT_SETSLEEP_RET, p_ret, sizeof(p_ret), "ent_setsleep_ret26") &&
        opt_verify_bytes(DST_OFF_ENT_WAKE_BRANCH, p_wake, sizeof(p_wake), "ent_wake_branch26")) {
      uint8_t *st_wake = opt_tramp_alloc(48);
      if (st_wake) {
        uintptr_t fn_wake = (uintptr_t)sj_on_entity_wake_intercept;
        uintptr_t str_wake = g_opt_pie + DST_OFF_STR_ON_ENTITY_WAKE;
        intptr_t rel_ret = (intptr_t)((g_opt_pie + DST_OFF_ENT_SETSLEEP_RET) - (uintptr_t)(st_wake + 23));
        intptr_t rel_tail = (intptr_t)((g_opt_pie + DST_OFF_ENT_LUA_CALL_TAIL) - (uintptr_t)(st_wake + 38));
        if (rel_ret >= INT32_MIN && rel_ret <= INT32_MAX &&
            rel_tail >= INT32_MIN && rel_tail <= INT32_MAX) {
          int32_t r32_ret = (int32_t)rel_ret;
          int32_t r32_tail = (int32_t)rel_tail;
          memset(st_wake, 0x90, 48);
          st_wake[0]  = 0x48; st_wake[1]  = 0x89; st_wake[2]  = 0xdf;
          st_wake[3]  = 0x48; st_wake[4]  = 0xb8;
          memcpy(st_wake + 5, &fn_wake, sizeof(fn_wake));
          st_wake[13] = 0xff; st_wake[14] = 0xd0;
          st_wake[15] = 0x85; st_wake[16] = 0xc0;
          st_wake[17] = 0x0f; st_wake[18] = 0x85;
          memcpy(st_wake + 19, &r32_ret, sizeof(r32_ret));
          st_wake[23] = 0x48; st_wake[24] = 0xba;
          memcpy(st_wake + 25, &str_wake, sizeof(str_wake));
          st_wake[33] = 0xe9;
          memcpy(st_wake + 34, &r32_tail, sizeof(r32_tail));
          if (opt_patch_mid_jmp(DST_OFF_ENT_WAKE_BRANCH, p_wake, sizeof(p_wake),
                                st_wake, 7, "ent_wake_skip_only")) {
            g_wake_branch_hooked = 1;
          }
        }
      }
    }
  }

  g_opt_event_wake_skip = 1;
  return ok || g_wake_branch_hooked;
}

/* =========================================================================
** Opt 28: SetShape Skip btDbvt (with Lazy Fallback Guard) +
**         Bullet Solver m_numIterations=6 + SpawnPrefabFromSim Cached Closure
** ========================================================================= */

SJ_OPT_API int sj_bt_sanitize_solver_iters(int requested)
{
  if (requested <= 0) return 0; /* 0 = disabled (keep stock 10) */
  if (requested > 100) return 100;
  return requested;
}

/* Fallback guard if Opt 21A (bullet_narrow) is disabled while Opt 28A is enabled. */
static void sj_bt_cc_dbvt_guard_hook(void *algo, const void *body0Wrap,
                                     const void *body1Wrap,
                                     const void *dispatchInfo, void *resultOut)
{
  const uint8_t *w0 = (const uint8_t *)body0Wrap;
  const uint8_t *w1 = (const uint8_t *)body1Wrap;
  const uint8_t *s0 = *(const uint8_t *const *)(w0 + 0x08);
  const uint8_t *s1 = *(const uint8_t *const *)(w1 + 0x08);
  if (sj_bt_compound_needs_dbvt(s0))
    sj_bt_compound_ensure_dbvt((uint8_t *)(uintptr_t)s0);
  if (sj_bt_compound_needs_dbvt(s1))
    sj_bt_compound_ensure_dbvt((uint8_t *)(uintptr_t)s1);
  g_orig_bt_cc_process(algo, body0Wrap, body1Wrap, dispatchInfo, resultOut);
}

#ifndef STARVEJIT_OPT_UNIT_TEST
static lua_State *g_spawn_cache_L = NULL;
static int        g_spawn_fn_ref  = LUA_NOREF;

/* Shared helper for Opt 28C & Opt 36: push SpawnPrefabFromSim closure using
   O(1) lua_rawgeti(REG, ref) when simulation is playing. */
static void sj_push_spawn_prefab_from_sim(lua_State *L, const uint8_t *sim)
{
  uint8_t *sim_state = *(uint8_t **)(sim + 0xe0);
  int sim_playing = (sim_state != NULL && *(const int *)(sim_state + 0x38) == 0);

  if (L != g_spawn_cache_L) {
    g_spawn_cache_L = L;
    g_spawn_fn_ref = LUA_NOREF;
  }

  if (sim_playing) {
    if (g_spawn_fn_ref == LUA_NOREF) {
      lua_getfield(L, LUA_GLOBALSINDEX, "SpawnPrefabFromSim");
      if (lua_isfunction(L, -1)) {
        lua_pushvalue(L, -1);
        g_spawn_fn_ref = luaL_ref(L, LUA_REGISTRYINDEX);
      }
    } else {
      lua_rawgeti(L, LUA_REGISTRYINDEX, g_spawn_fn_ref);
    }
  } else {
    if (g_spawn_fn_ref != LUA_NOREF) {
      luaL_unref(L, LUA_REGISTRYINDEX, g_spawn_fn_ref);
      g_spawn_fn_ref = LUA_NOREF;
    }
    lua_getfield(L, LUA_GLOBALSINDEX, "SpawnPrefabFromSim");
  }
}

static void *sj_sim_spawn_prefab_hook(void *sim_ptr, const char *name)
{
  typedef uint8_t (*sim_call_lua_ret_fn)(void *sim, int nargs, int nres);
  typedef ptrdiff_t (*luaL_checkint_fn)(lua_State *L, int narg);
  uint8_t *sim = (uint8_t *)sim_ptr;
  lua_State *L;
  uint8_t ok;
  uint32_t guid;
  void *ent;

  if (!sim) return NULL;
  L = *(lua_State **)(sim + 0xd8);
  if (!L) return NULL;

  sj_push_spawn_prefab_from_sim(L, sim);
  lua_pushstring(L, name);
  ok = ((sim_call_lua_ret_fn)(g_opt_pie + DST_OFF_SIM_CALL_LUA))(sim, 1, 1);
  if (!ok)
    return NULL;

  if (lua_isnumber(L, -1))
    guid = (uint32_t)lua_tointeger(L, -1);
  else
    guid = (uint32_t)((luaL_checkint_fn)(g_opt_pie + DST_OFF_LUAL_CHECKINTEGER))(L, -1);
  lua_pop(L, 1);

  ent = sj_get_entity_by_guid(*(void **)(sim + 0xa0), guid);
  if (ent)
    ((ent_void_fn)(g_opt_pie + DST_OFF_ENT_POST_SPAWN_FN))(ent);
  return ent;
}
#endif

static int install_opt_spawn_bullet(int ok_bullet_narrow, int bt_iters)
{
  /* 28A: 0x12a420: call 362de0; mov esi, 1; mov rdi, rax; mov r12, rax; call 3a0f50 */
  static const uint8_t p_dbvt_site[20] = {
    0xe8,0xbb,0x89,0x23,0x00,
    0xbe,0x01,0x00,0x00,0x00,
    0x48,0x89,0xc7,
    0x49,0x89,0xc4,
    0xe8,0x1b,0x6b,0x27
  };
  static const uint8_t endbr64[4] = { 0xf3,0x0f,0x1e,0xfa };
  /* 28B: 0x366cc3: movabs rax, 0xa00000000; mov [rbx+0xa0], rax */
  static const uint8_t p_bt_iters[16] = {
    0x48,0xb8,0x00,0x00,0x00,0x00,0x0a,0x00,0x00,0x00,
    0x48,0x89,0x83,0xa0,0x00,0x00
  };
  int any_ok = 0;

  /* 28A: Skip btDbvt allocation on SetShape (protected by lazy ensure in bt_cc_process!) */
  if (opt_verify_bytes(DST_OFF_SETSHAPE_DBVT_SITE, p_dbvt_site, sizeof(p_dbvt_site), "setshape_dbvt") &&
      opt_verify_bytes(DST_OFF_BT_DBVT_CTOR, endbr64, 4, "bt_dbvt_ctor") &&
      opt_verify_bytes(DST_OFF_BT_DBVT_INSERT, endbr64, 4, "bt_dbvt_insert")) {
    int guard_ok = ok_bullet_narrow;
    if (!guard_ok) {
      void *o_proc = NULL;
      if (opt_patch_vtable_slot(DST_OFF_BT_CC_VTBL + 0x10, DST_OFF_BT_CC_PROCESS,
                                (void *)sj_bt_cc_dbvt_guard_hook, &o_proc,
                                "bt_cc_dbvt_guard")) {
        g_orig_bt_cc_process = (bt_algo_process_fn)o_proc;
        guard_ok = 1;
      }
    }
    if (guard_ok &&
        opt_patch_code_byte(DST_OFF_SETSHAPE_DBVT_SITE + 6, 0x01, 0x00)) {
      g_opt_spawn_bullet_dbvt = 1;
      any_ok = 1;
    }
  }

  /* 28B: Bullet solver m_numIterations (10 -> bt_iters, default 6) */
  {
    int iters = sj_bt_sanitize_solver_iters(bt_iters);
    if (iters > 0 && iters != 10 &&
        opt_verify_bytes(DST_OFF_BT_SOLVER_ITERS_SITE, p_bt_iters, sizeof(p_bt_iters),
                         "bt_solver_iters")) {
      if (opt_patch_code_byte(DST_OFF_BT_SOLVER_ITERS_SITE + 6, 0x0a, (uint8_t)iters)) {
        g_opt_bt_iters = iters;
        any_ok = 1;
      }
    }
  }

  /* 28C: cSimulation::SpawnPrefabFromSim cached closure */
#ifndef STARVEJIT_OPT_UNIT_TEST
  {
    static const uint8_t p_spawn[16] = {
      0xf3,0x0f,0x1e,0xfa, 0x41,0x54, 0x48,0x8d,0x15,0x3a,0x6a,0x2a,0x00, 0x49,0x89,0xf4
    };
    if (opt_verify_bytes(DST_OFF_ENT_POST_SPAWN_FN, endbr64, 4, "ent_post_spawn") &&
        opt_install_dropin(DST_OFF_SIM_SPAWN_PREFAB, p_spawn, sizeof(p_spawn),
                           (void *)sj_sim_spawn_prefab_hook, "sim_spawn_prefab")) {
      any_ok = 1;
    }
  }
#endif

  return any_ok;
}

/* =========================================================================
** Opt 29: O(1) cNode::AddChild / RemoveChild Hash Index + ~cNode Cleanup
**
** In Build 765779, cNode::AddChild (0x9a970) and cNode::RemoveChild (0x9aaa0)
** linearly scan mChildren ([this+0x58..+0x60]) via 0x9a8b0 (4x-unrolled
** std::find) on every AddTransform and Remove(). With 1,000-5,000 entities
** attached to the root cSceneNode, SpawnPrefab hits O(N^2) in 0x9a8b0 (5.97%
** of pure SpawnPrefab CPU).
**
** For any cNode with >= SJ_CNODE_INDEX_THRESHOLD (32) children, maintain a
** self-healing open-addressing hash index (child -> index_in_mChildren) with
** O(1) duplicate check on AddChild and O(1) swap-with-back removal on
** RemoveChild (preserving exact memmove order for small nodes <32 and any
** node where prepend!=0 was ever used). ~cNode (0x99700) drops the index.
** ========================================================================= */

#ifndef STARVEJIT_OPT_UNIT_TEST
#define SJ_CNODE_INDEX_THRESHOLD 32u

typedef struct SjNodeChildSlot {
  uintptr_t key; /* 0 = empty, 1 = tombstone, else cNode* child */
  uint32_t idx;
  uint32_t pad;
} SjNodeChildSlot;

typedef struct SjNodeChildIndex {
  void *parent;
  SjNodeChildSlot *slots;
  uint32_t cap;
  uint32_t size;
  uint32_t used;
  size_t tracked_len;
  uint8_t ordered_only;
} SjNodeChildIndex;
#endif

#define SJ_CNODE_MAX_TRACKED 16u

typedef uint8_t (*cnode_add_child_fn)(void *node, void *child, uint8_t prepend);
typedef uint8_t (*cnode_rem_child_fn)(void *node, void *child);
typedef void (*cnode_mark_dirty_fn)(void *node);
typedef void (*cnode_vec_realloc_fn)(void *vec, void **pos, void **val_ptr);

static SjNodeChildIndex g_cnode_indices[SJ_CNODE_MAX_TRACKED];
static cnode_add_child_fn g_orig_cnode_add_child = NULL;
static cnode_rem_child_fn g_orig_cnode_remove_child = NULL;

static void sj_cnode_idx_rehash(SjNodeChildIndex *ci, uint32_t min_cap)
{
  uint32_t cap = 64u;
  while (cap < min_cap) cap <<= 1;
  SjNodeChildSlot *ns = (SjNodeChildSlot *)calloc(cap, sizeof(SjNodeChildSlot));
  if (!ns) return;
  size_t mask = (size_t)cap - 1u;
  if (ci->slots) {
    uint32_t i;
    for (i = 0; i < ci->cap; i++) {
      uintptr_t k = ci->slots[i].key;
      if (k > 1u) {
        size_t pos = sj_ptr_hash_idx(k, mask);
        while (ns[pos].key != 0) pos = (pos + 1u) & mask;
        ns[pos].key = k;
        ns[pos].idx = ci->slots[i].idx;
      }
    }
    free(ci->slots);
  }
  ci->slots = ns;
  ci->cap = cap;
  ci->used = ci->size;
}

static void sj_cnode_idx_put(SjNodeChildIndex *ci, void *child, uint32_t vec_idx)
{
  uintptr_t k = (uintptr_t)child;
  size_t mask, pos;
  SjNodeChildSlot *first_tomb = NULL;
  if (k <= 1u) return;
  if (!ci->slots) {
    sj_cnode_idx_rehash(ci, 64u);
    if (!ci->slots) return;
  } else if ((uint64_t)(ci->used + 1u) * 10u >= (uint64_t)ci->cap * 7u) {
    sj_cnode_idx_rehash(ci, ci->size * 2u + 64u);
    if (!ci->slots) return;
  }
  mask = (size_t)ci->cap - 1u;
  pos = sj_ptr_hash_idx(k, mask);
  for (;;) {
    SjNodeChildSlot *slot = &ci->slots[pos];
    if (slot->key == k) {
      slot->idx = vec_idx;
      return;
    }
    if (slot->key == 1u) {
      if (!first_tomb) first_tomb = slot;
    } else if (slot->key == 0) {
      if (first_tomb) {
        first_tomb->key = k;
        first_tomb->idx = vec_idx;
        ci->size++;
      } else {
        slot->key = k;
        slot->idx = vec_idx;
        ci->size++;
        ci->used++;
      }
      return;
    }
    pos = (pos + 1u) & mask;
  }
}

static int sj_cnode_idx_lookup_raw(const SjNodeChildIndex *ci, void *child,
                                   uint32_t *out_idx)
{
  uintptr_t k = (uintptr_t)child;
  size_t mask, pos;
  if (!ci->slots || ci->size == 0 || k <= 1u) return 0;
  mask = (size_t)ci->cap - 1u;
  pos = sj_ptr_hash_idx(k, mask);
  for (;;) {
    const SjNodeChildSlot *slot = &ci->slots[pos];
    if (slot->key == k) {
      if (out_idx) *out_idx = slot->idx;
      return 1;
    }
    if (slot->key == 0) return 0;
    pos = (pos + 1u) & mask;
  }
}

static void sj_cnode_idx_erase_raw(SjNodeChildIndex *ci, void *child)
{
  uintptr_t k = (uintptr_t)child;
  size_t mask, pos;
  if (!ci->slots || ci->size == 0 || k <= 1u) return;
  mask = (size_t)ci->cap - 1u;
  pos = sj_ptr_hash_idx(k, mask);
  for (;;) {
    SjNodeChildSlot *slot = &ci->slots[pos];
    if (slot->key == k) {
      slot->key = 1u;
      slot->idx = 0;
      ci->size--;
      return;
    }
    if (slot->key == 0) return;
    pos = (pos + 1u) & mask;
  }
}

SJ_OPT_API void sj_cnode_idx_init(SjNodeChildIndex *ci, void *parent)
{
  memset(ci, 0, sizeof(*ci));
  ci->parent = parent;
  ci->tracked_len = (size_t)-1;
}

SJ_OPT_API void sj_cnode_idx_free(SjNodeChildIndex *ci)
{
  free(ci->slots);
  memset(ci, 0, sizeof(*ci));
}

SJ_OPT_API void sj_cnode_idx_clear(SjNodeChildIndex *ci)
{
  if (ci->slots && ci->cap > 0)
    memset(ci->slots, 0, (size_t)ci->cap * sizeof(SjNodeChildSlot));
  ci->size = 0;
  ci->used = 0;
  ci->tracked_len = 0;
}

SJ_OPT_API void sj_cnode_idx_rebuild(SjNodeChildIndex *ci, void *const *begin,
                                     size_t len)
{
  uint32_t need = (len < 32u) ? 64u : (uint32_t)(len * 2u + 32u);
  if (!ci->slots || ci->cap < need) {
    free(ci->slots);
    ci->slots = NULL;
    ci->cap = 0;
    ci->size = 0;
    ci->used = 0;
    sj_cnode_idx_rehash(ci, need);
  } else {
    memset(ci->slots, 0, (size_t)ci->cap * sizeof(SjNodeChildSlot));
    ci->size = 0;
    ci->used = 0;
  }
  if (!ci->slots) {
    ci->tracked_len = (size_t)-1;
    return;
  }
  {
    size_t i;
    for (i = 0; i < len; i++)
      sj_cnode_idx_put(ci, begin[i], (uint32_t)i);
  }
  ci->tracked_len = len;
}

SJ_OPT_API int32_t sj_cnode_idx_find(SjNodeChildIndex *ci, void *const *begin,
                                     size_t len, void *child)
{
  uint32_t idx = 0;
  if (len == 0 || !begin) {
    if (ci->tracked_len != 0)
      sj_cnode_idx_clear(ci);
    return -1;
  }
  if (ci->tracked_len != len || !ci->slots)
    sj_cnode_idx_rebuild(ci, begin, len);
  if (!ci->slots) {
    /* OOM fallback: linear scan */
    size_t i;
    for (i = 0; i < len; i++) {
      if (begin[i] == child) return (int32_t)i;
    }
    return -1;
  }
  if (sj_cnode_idx_lookup_raw(ci, child, &idx)) {
    if ((size_t)idx < len && begin[idx] == child)
      return (int32_t)idx;
    /* External mutation detected: self-heal by rebuilding from vector. */
    sj_cnode_idx_rebuild(ci, begin, len);
    if (sj_cnode_idx_lookup_raw(ci, child, &idx) &&
        (size_t)idx < len && begin[idx] == child)
      return (int32_t)idx;
    return -1;
  }
  return -1;
}

SJ_OPT_API void sj_cnode_idx_record_add(SjNodeChildIndex *ci, void *child,
                                        uint32_t new_idx, size_t new_len)
{
  sj_cnode_idx_put(ci, child, new_idx);
  ci->tracked_len = new_len;
}

SJ_OPT_API int sj_cnode_idx_remove(SjNodeChildIndex *ci, void **vec_begin,
                                   void ***vec_end_ptr, void *child)
{
  void **end = *vec_end_ptr;
  size_t len = (size_t)(end - vec_begin);
  int32_t idx = sj_cnode_idx_find(ci, (void *const *)vec_begin, len, child);
  if (idx < 0)
    return 0;

  if (!ci->ordered_only) {
    uint32_t last = (uint32_t)(len - 1u);
    if ((uint32_t)idx != last) {
      void *moved = vec_begin[last];
      vec_begin[idx] = moved;
      sj_cnode_idx_put(ci, moved, (uint32_t)idx);
    }
    *vec_end_ptr = end - 1;
    sj_cnode_idx_erase_raw(ci, child);
    ci->tracked_len = len - 1u;
  } else {
    size_t tail = len - 1u - (size_t)idx;
    if (tail > 0)
      memmove(vec_begin + idx, vec_begin + idx + 1, tail * sizeof(void *));
    *vec_end_ptr = end - 1;
    ci->tracked_len = (size_t)-1; /* lazy rebuild on next large lookup */
  }
  return 1;
}

static SjNodeChildIndex *sj_cnode_idx_get(void *parent, int create)
{
  uint32_t i;
  SjNodeChildIndex *free_slot = NULL;
  for (i = 0; i < SJ_CNODE_MAX_TRACKED; i++) {
    if (g_cnode_indices[i].parent == parent)
      return &g_cnode_indices[i];
    if (!g_cnode_indices[i].parent && !free_slot)
      free_slot = &g_cnode_indices[i];
  }
  if (create && free_slot) {
    sj_cnode_idx_init(free_slot, parent);
    return free_slot;
  }
  return NULL;
}

static void sj_cnode_idx_drop(void *parent)
{
  uint32_t i;
  for (i = 0; i < SJ_CNODE_MAX_TRACKED; i++) {
    if (g_cnode_indices[i].parent == parent) {
      sj_cnode_idx_free(&g_cnode_indices[i]);
      return;
    }
  }
}

static uint8_t sj_cnode_add_child_hook(void *node, void *child, uint8_t prepend)
{
  uint8_t *p = (uint8_t *)node;
  uint8_t *c = (uint8_t *)child;
  void **begin = *(void ***)(p + 0x58);
  void **end = *(void ***)(p + 0x60);
  size_t len = (size_t)(end - begin);
  SjNodeChildIndex *ci = sj_cnode_idx_get(node, (len >= SJ_CNODE_INDEX_THRESHOLD) ? 1 : 0);

  if (!ci)
    return g_orig_cnode_add_child(node, child, prepend);

  /* Detach child from any old parent (exact match to 0x9a983..0x9a997). */
  {
    void *old_parent = *(void **)(c + 0x88);
    if (old_parent) {
      void *const *vtbl = *(void *const *const *)old_parent;
      ((cnode_rem_child_fn)vtbl[0x58 / 8])(old_parent, child);
    }
  }

  /* Re-read mChildren in case old_parent == node modified it. */
  begin = *(void ***)(p + 0x58);
  end = *(void ***)(p + 0x60);
  len = (size_t)(end - begin);

  if (prepend) {
    ci->ordered_only = 1;
    if (sj_cnode_idx_find(ci, (void *const *)begin, len, child) >= 0)
      return 0;
    ci->tracked_len = (size_t)-1;
    return g_orig_cnode_add_child(node, child, prepend);
  }

  if (sj_cnode_idx_find(ci, (void *const *)begin, len, child) >= 0)
    return 0;

  /* Append child to mChildren (exact match to 0x9a9ca..0x9aa98). */
  {
    void **cap_end = *(void ***)(p + 0x68);
    if (end != cap_end) {
      *end = child;
      *(void ***)(p + 0x60) = end + 1;
    } else {
      void *tmp_child = child;
      ((cnode_vec_realloc_fn)(g_opt_pie + DST_OFF_CNODE_VEC_REALLOC))(
          p + 0x58, end, &tmp_child);
    }
  }

  sj_cnode_idx_record_add(ci, child, (uint32_t)len, len + 1u);

  {
    cnode_mark_dirty_fn mark_dirty =
        (cnode_mark_dirty_fn)(g_opt_pie + DST_OFF_CNODE_MARK_DIRTY);
    mark_dirty(node);
    *(void **)(c + 0x88) = node;
    mark_dirty(node);
  }
  return 1;
}

static uint8_t sj_cnode_remove_child_hook(void *node, void *child)
{
  uint8_t *p = (uint8_t *)node;
  SjNodeChildIndex *ci = sj_cnode_idx_get(node, 0);
  void **begin;
  void ***end_ptr;

  if (!ci)
    return g_orig_cnode_remove_child(node, child);

  begin = *(void ***)(p + 0x58);
  end_ptr = (void ***)(p + 0x60);
  if (!sj_cnode_idx_remove(ci, begin, end_ptr, child))
    return 0;

  ((cnode_mark_dirty_fn)(g_opt_pie + DST_OFF_CNODE_MARK_DIRTY))(node);
  *(void **)((uint8_t *)child + 0x88) = NULL;
  return 1;
}

static void sj_cnode_dtor_hook(void *node)
{
  typedef void (*op_del_fn)(void *);
  uint8_t *n = (uint8_t *)node;
  uint8_t **beg, **end;
  void *parent, *buf;

  sj_cnode_idx_drop(node);

  /* Exact replica of cNode::~cNode (0x99700). */
  *(uintptr_t *)n = g_opt_pie + DST_OFF_CNODE_VTBL;
  beg = *(uint8_t ***)(n + 0x58);
  end = *(uint8_t ***)(n + 0x60);
  if (beg != end) {
    uint8_t **p = beg;
    do {
      *(void **)(*p + 0x88) = NULL;
      p++;
    } while (p != *(uint8_t ***)(n + 0x60));
    beg = *(uint8_t ***)(n + 0x58);
    if (beg != p)
      *(uint8_t ***)(n + 0x60) = beg;
  }
  parent = *(void **)(n + 0x88);
  if (parent) {
    void *const *vtbl = *(void *const *const *)parent;
    ((cnode_rem_child_fn)vtbl[0x58 / 8])(parent, n);
  }
  buf = *(void **)(n + 0x58);
  if (buf)
    ((op_del_fn)(g_opt_pie + DST_OFF_OP_DELETE))(buf);
}

static int install_opt_cnode_index(void)
{
  /* 0x9a970: endbr64; push r13; push r12; push rbp; mov rbp, rdi (4+8=12B) */
  static const uint8_t p_add[12] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x55,0x41,0x54,0x55,0x48,0x89,0xfd
  };
  /* 0x9aaa0: endbr64; push rbp; push rbx; mov rbx, rdi (4+5=9B) */
  static const uint8_t p_rem[9] = {
    0xf3,0x0f,0x1e,0xfa, 0x55,0x53,0x48,0x89,0xfb
  };
  /* 0x99700: endbr64; lea rax,[rip+0x47cfd5]; push rbx; mov rbx,rdi (15B) */
  static const uint8_t p_dtor[15] = {
    0xf3,0x0f,0x1e,0xfa, 0x48,0x8d,0x05,0xd5,0xcf,0x47,0x00, 0x53,0x48,0x89,0xfb
  };
  static const uint8_t endbr64[4] = { 0xf3,0x0f,0x1e,0xfa };
  void *o_add = NULL, *o_rem = NULL;

  if (!opt_verify_bytes(DST_OFF_CNODE_ADD_CHILD, p_add, sizeof(p_add), "cnode_add_child") ||
      !opt_verify_bytes(DST_OFF_CNODE_REMOVE_CHILD, p_rem, sizeof(p_rem), "cnode_remove_child") ||
      !opt_verify_bytes(DST_OFF_CNODE_DTOR, p_dtor, sizeof(p_dtor), "cnode_dtor") ||
      !opt_verify_bytes(DST_OFF_CNODE_MARK_DIRTY, endbr64, 4, "cnode_mark_dirty") ||
      !opt_verify_bytes(DST_OFF_CNODE_VEC_REALLOC, endbr64, 4, "cnode_vec_realloc"))
    return 0;

  if (!opt_install_callorig(DST_OFF_CNODE_ADD_CHILD, p_add, 8,
                            (void *)sj_cnode_add_child_hook, &o_add,
                            "cnode_add_child") ||
      !opt_install_callorig(DST_OFF_CNODE_REMOVE_CHILD, p_rem, 5,
                            (void *)sj_cnode_remove_child_hook, &o_rem,
                            "cnode_remove_child") ||
      !opt_install_dropin(DST_OFF_CNODE_DTOR, p_dtor, sizeof(p_dtor),
                          (void *)sj_cnode_dtor_hook, "cnode_dtor"))
    return 0;

  g_orig_cnode_add_child = (cnode_add_child_fn)o_add;
  g_orig_cnode_remove_child = (cnode_rem_child_fn)o_rem;
  return 1;
}

/* =========================================================================
** Opt 30: O(1) RakNet::NetworkIDManager Hash Map & ID Allocator
**
** RakNet::NetworkIDManager uses a 1024-bucket singly-linked hash table
** ([mgr+0x8..+0x2007]) and walks chains calling virtual GetNetworkID()
** (0x2e6780) on every node in GetNewNetworkID (0x2e8b60, 3.12% of SpawnPrefab),
** GET_BASE_OBJECT_FROM_ID (0x2e8b00), and tail-appending TrackNetworkIDObject
** (0x2e8c70).
**
** Maintain an open-addressing hash map (id -> obj, initial 16K slots, zero
** virtual calls) alongside RakNet's own 1024-bucket table (updated via O(1)
** head-insert on Track and unlink on StopTrack). Seeds from existing buckets
** on first touch of any pre-existing manager.
** ========================================================================= */

#ifndef STARVEJIT_OPT_UNIT_TEST
typedef struct SjNetIdSlot {
  uint64_t id;
  void *obj; /* NULL = empty, (void*)1 = tombstone, else NetworkIDObject* */
} SjNetIdSlot;

typedef struct SjNetIdMap {
  void *mgr;
  SjNetIdSlot *slots;
  uint32_t cap;
  uint32_t size;
  uint32_t used;
  uint32_t dup_count;
} SjNetIdMap;
#endif

#define SJ_NETID_MAX_MGRS 4u
static SjNetIdMap g_netid_maps[SJ_NETID_MAX_MGRS];

static inline size_t sj_netid_hash_idx(uint64_t id, size_t mask)
{
  uint64_t h = id * 0x9e3779b97f4a7c15ULL;
  h ^= h >> 30;
  h *= 0xbf58476d1ce4e5b9ULL;
  h ^= h >> 27;
  return (size_t)h & mask;
}

static void sj_netid_map_rehash(SjNetIdMap *m, uint32_t min_cap)
{
  uint32_t cap = 16384u;
  while (cap < min_cap) cap <<= 1;
  SjNetIdSlot *ns = (SjNetIdSlot *)calloc(cap, sizeof(SjNetIdSlot));
  if (!ns) return;
  size_t mask = (size_t)cap - 1u;
  if (m->slots) {
    uint32_t i;
    for (i = 0; i < m->cap; i++) {
      void *o = m->slots[i].obj;
      if ((uintptr_t)o > 1u) {
        size_t pos = sj_netid_hash_idx(m->slots[i].id, mask);
        while (ns[pos].obj != NULL) pos = (pos + 1u) & mask;
        ns[pos].id = m->slots[i].id;
        ns[pos].obj = o;
      }
    }
    free(m->slots);
  }
  m->slots = ns;
  m->cap = cap;
  m->used = m->size;
}

SJ_OPT_API void sj_netid_map_init(SjNetIdMap *m, void *mgr)
{
  memset(m, 0, sizeof(*m));
  m->mgr = mgr;
}

SJ_OPT_API void sj_netid_map_free(SjNetIdMap *m)
{
  free(m->slots);
  memset(m, 0, sizeof(*m));
}

SJ_OPT_API void sj_netid_map_clear(SjNetIdMap *m)
{
  if (m->slots && m->cap > 0)
    memset(m->slots, 0, (size_t)m->cap * sizeof(SjNetIdSlot));
  m->size = 0;
  m->used = 0;
  m->dup_count = 0;
}

SJ_OPT_API void *sj_netid_map_find(const SjNetIdMap *m, uint64_t id)
{
  size_t mask, pos;
  if (!m || !m->slots || m->size == 0)
    return NULL;
  mask = (size_t)m->cap - 1u;
  pos = sj_netid_hash_idx(id, mask);
  for (;;) {
    const SjNetIdSlot *slot = &m->slots[pos];
    void *o = slot->obj;
    if (o == NULL)
      return NULL;
    if ((uintptr_t)o > 1u && slot->id == id)
      return o;
    pos = (pos + 1u) & mask;
  }
}

SJ_OPT_API void sj_netid_map_insert(SjNetIdMap *m, uint64_t id, void *obj)
{
  size_t mask, pos;
  SjNetIdSlot *first_tomb = NULL;
  if (!m || (uintptr_t)obj <= 1u) return;
  if (!m->slots) {
    sj_netid_map_rehash(m, 16384u);
    if (!m->slots) return;
  } else if ((uint64_t)(m->used + 1u) * 10u >= (uint64_t)m->cap * 6u) {
    sj_netid_map_rehash(m, m->size * 2u + 16384u);
    if (!m->slots) return;
  }
  mask = (size_t)m->cap - 1u;
  pos = sj_netid_hash_idx(id, mask);
  for (;;) {
    SjNetIdSlot *slot = &m->slots[pos];
    void *o = slot->obj;
    if (o == NULL) {
      if (first_tomb) {
        first_tomb->id = id;
        first_tomb->obj = obj;
        m->size++;
      } else {
        slot->id = id;
        slot->obj = obj;
        m->size++;
        m->used++;
      }
      return;
    }
    if ((uintptr_t)o == 1u) {
      if (!first_tomb) first_tomb = slot;
    } else if (slot->id == id) {
      if (o != obj)
        m->dup_count++;
      return;
    }
    pos = (pos + 1u) & mask;
  }
}

SJ_OPT_API int sj_netid_map_remove(SjNetIdMap *m, uint64_t id, void *obj)
{
  size_t mask, pos;
  if (!m || !m->slots || m->size == 0)
    return 0;
  mask = (size_t)m->cap - 1u;
  pos = sj_netid_hash_idx(id, mask);
  for (;;) {
    SjNetIdSlot *slot = &m->slots[pos];
    void *o = slot->obj;
    if (o == NULL)
      return 0;
    if ((uintptr_t)o > 1u && slot->id == id) {
      if (o == obj) {
        slot->obj = (void *)(uintptr_t)1u;
        slot->id = 0;
        m->size--;
        return 1;
      }
      if (m->dup_count > 0)
        m->dup_count--;
      return 0;
    }
    pos = (pos + 1u) & mask;
  }
}

SJ_OPT_API uint64_t sj_netid_mgr_get_new_id_kernel(const SjNetIdMap *m,
                                                   uint64_t *shared_id_ptr,
                                                   uint64_t min_id,
                                                   uint64_t max_id)
{
  uint64_t cur = *shared_id_ptr;
  uint64_t next_id = cur + 1u;
  *shared_id_ptr = next_id;

  /* First pass: [next_id .. max_id] if no uint64 overflow and <= max_id. */
  if (cur != UINT64_MAX && next_id <= max_id) {
    for (;;) {
      if (sj_netid_map_find(m, next_id) == NULL)
        return *shared_id_ptr;
      if (next_id == UINT64_MAX)
        break;
      next_id = *shared_id_ptr + 1u;
      *shared_id_ptr = next_id;
      if (next_id > max_id)
        break;
    }
  }

  /* Wrap around to min_id (exact match to 0x2e8bec..0x2e8c5c). */
  next_id = min_id;
  *shared_id_ptr = next_id;
  if (next_id > max_id)
    return max_id;

  for (;;) {
    if (sj_netid_map_find(m, next_id) == NULL)
      return *shared_id_ptr;
    if (next_id == UINT64_MAX)
      return max_id;
    next_id = *shared_id_ptr + 1u;
    *shared_id_ptr = next_id;
    if (next_id > max_id)
      return max_id;
  }
}

static inline uint64_t sj_netid_obj_get_id(void *obj)
{
  typedef uint64_t (*get_id_fn)(void *);
  void *const *vtbl = *(void *const *const *)obj;
  void *fn = vtbl[0x20 / 8];
  if ((uintptr_t)fn == g_opt_pie + DST_OFF_NETIDOBJ_GET_ID)
    return *(const uint64_t *)((const uint8_t *)obj + 0x08);
  return ((get_id_fn)fn)(obj);
}

static SjNetIdMap *sj_netid_get_map(void *mgr, int seed_if_new)
{
  uint32_t i;
  SjNetIdMap *free_slot = NULL;
  for (i = 0; i < SJ_NETID_MAX_MGRS; i++) {
    if (g_netid_maps[i].mgr == mgr)
      return &g_netid_maps[i];
    if (!g_netid_maps[i].mgr && !free_slot)
      free_slot = &g_netid_maps[i];
  }
  if (!free_slot)
    return NULL;
  sj_netid_map_init(free_slot, mgr);
  if (seed_if_new) {
    uint8_t **buckets = (uint8_t **)((uint8_t *)mgr + 0x08);
    uint32_t b;
    for (b = 0; b < 1024u; b++) {
      uint8_t *cur = buckets[b];
      while (cur) {
        sj_netid_map_insert(free_slot, sj_netid_obj_get_id(cur), cur);
        cur = *(uint8_t **)(cur + 0x20);
      }
    }
  }
  return free_slot;
}

static void sj_netid_drop_map(void *mgr)
{
  uint32_t i;
  for (i = 0; i < SJ_NETID_MAX_MGRS; i++) {
    if (g_netid_maps[i].mgr == mgr) {
      sj_netid_map_free(&g_netid_maps[i]);
      return;
    }
  }
}

static void sj_netidmgr_ctor_hook(void *mgr)
{
  uint8_t *m = (uint8_t *)mgr;
  SjNetIdMap *map = sj_netid_get_map(mgr, 0);
  if (map) sj_netid_map_clear(map);
  /* Exact replica of 0x2e8aa0. */
  *(uintptr_t *)m = g_opt_pie + DST_OFF_NETIDMGR_VTBL;
  memset(m + 0x08, 0, 1024u * sizeof(void *));
  *(uint64_t *)(m + 0x2008) = UINT64_MAX - 1u;
  *(uint64_t *)(m + 0x2010) = 0u;
  *(uint64_t *)(m + 0x2018) = UINT64_MAX - 1u;
}

static void sj_netidmgr_dtor_hook(void *mgr)
{
  sj_netid_drop_map(mgr);
}

static void sj_netidmgr_del_dtor_hook(void *mgr)
{
  typedef void (*op_del_fn)(void *);
  sj_netid_drop_map(mgr);
  ((op_del_fn)(g_opt_pie + DST_OFF_OP_DELETE))(mgr);
}

static void *sj_netidmgr_get_obj_hook(void *mgr, uint64_t id)
{
  SjNetIdMap *map = sj_netid_get_map(mgr, 1);
  if (map && map->slots)
    return sj_netid_map_find(map, id);
  /* Fallback if pool exhausted */
  {
    uint8_t **buckets = (uint8_t **)((uint8_t *)mgr + 0x08);
    uint8_t *cur = buckets[id & 0x3ffu];
    while (cur) {
      if (sj_netid_obj_get_id(cur) == id)
        return cur;
      cur = *(uint8_t **)(cur + 0x20);
    }
    return NULL;
  }
}

static uint64_t sj_netidmgr_get_new_id_hook(void *mgr)
{
  uint8_t *m = (uint8_t *)mgr;
  SjNetIdMap *map = sj_netid_get_map(mgr, 1);
  uint64_t *shared_ptr = (uint64_t *)(m + 0x2008);
  uint64_t min_id = *(const uint64_t *)(m + 0x2010);
  uint64_t max_id = *(const uint64_t *)(m + 0x2018);

  if (map)
    return sj_netid_mgr_get_new_id_kernel(map, shared_ptr, min_id, max_id);

  /* Fallback if pool exhausted */
  {
    uint64_t next_id = *shared_ptr + 1u;
    *shared_ptr = next_id;
    if (next_id <= max_id) {
      while (sj_netidmgr_get_obj_hook(mgr, next_id) != NULL) {
        next_id = *shared_ptr + 1u;
        *shared_ptr = next_id;
        if (next_id > max_id) break;
      }
      if (next_id <= max_id) return *shared_ptr;
    }
    next_id = min_id;
    *shared_ptr = next_id;
    if (next_id > max_id) return max_id;
    while (sj_netidmgr_get_obj_hook(mgr, next_id) != NULL) {
      next_id = *shared_ptr + 1u;
      *shared_ptr = next_id;
      if (next_id > max_id) return max_id;
    }
    return *shared_ptr;
  }
}

static void sj_netidmgr_track_hook(void *mgr, void *obj)
{
  uint8_t *m = (uint8_t *)mgr;
  uint8_t *o = (uint8_t *)obj;
  SjNetIdMap *map = sj_netid_get_map(mgr, 1);
  uint64_t id = sj_netid_obj_get_id(obj);
  uint8_t **bucket = (uint8_t **)(m + 0x08 + (id & 0x3ffu) * sizeof(void *));

  /* O(1) head insert keeps RakNet's own 1024-bucket table 100% consistent. */
  *(uint8_t **)(o + 0x20) = *bucket;
  *bucket = o;

  if (map)
    sj_netid_map_insert(map, id, obj);
}

static void sj_netidmgr_stop_track_hook(void *mgr, void *obj)
{
  uint8_t *m = (uint8_t *)mgr;
  uint8_t *o = (uint8_t *)obj;
  SjNetIdMap *map = sj_netid_get_map(mgr, 1);
  uint64_t id = sj_netid_obj_get_id(obj);
  uint8_t **bucket = (uint8_t **)(m + 0x08 + (id & 0x3ffu) * sizeof(void *));
  uint8_t *cur = *bucket;
  uint8_t *prev = NULL;
  int found = 0;

  while (cur) {
    if (cur == o) {
      if (prev)
        *(uint8_t **)(prev + 0x20) = *(uint8_t **)(o + 0x20);
      else
        *bucket = *(uint8_t **)(o + 0x20);
      found = 1;
      break;
    }
    prev = cur;
    cur = *(uint8_t **)(cur + 0x20);
  }

  if (found && map) {
    int removed = sj_netid_map_remove(map, id, obj);
    if (removed && map->dup_count > 0) {
      /* Promote any surviving duplicate with the same ID from this bucket. */
      uint8_t *scan = *bucket;
      while (scan) {
        if (sj_netid_obj_get_id(scan) == id) {
          sj_netid_map_insert(map, id, scan);
          map->dup_count--;
          break;
        }
        scan = *(uint8_t **)(scan + 0x20);
      }
    }
  }
}

static int install_opt_netid_mgr(void)
{
  /* 0x2e8a80: endbr64; ret; nop... (16B) */
  static const uint8_t p_dtor[16] = {
    0xf3,0x0f,0x1e,0xfa, 0xc3,0x66,0x2e,0x0f,0x1f,0x84,0x00,0x00,0x00,0x00,0x00,0x90
  };
  /* 0x2e8a90: endbr64; jmp 0x324110; nop... (16B) */
  static const uint8_t p_del_dtor[16] = {
    0xf3,0x0f,0x1e,0xfa, 0xe9,0x77,0xb6,0x03,0x00, 0x0f,0x1f,0x80,0x00,0x00,0x00,0x00
  };
  /* 0x2e8aa0: endbr64; lea rdx,[rip+0x232645]; mov rax,rdi; mov qword [rdi+0x2010],0 (16B) */
  static const uint8_t p_ctor[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x48,0x8d,0x15,0x45,0x26,0x23,0x00, 0x48,0x89,0xf8, 0x48,0xc7
  };
  /* 0x2e8b00: endbr64; push r12; mov rax,rsi; push rbx; and eax,0x3ff (15B) */
  static const uint8_t p_get_obj[15] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x54, 0x48,0x89,0xf0, 0x53, 0x25,0xff,0x03,0x00,0x00
  };
  /* 0x2e8b60: endbr64; push r12; mov r12,rdi; push rbp; push rbx; mov rax,[rdi+0x2008] (18B) */
  static const uint8_t p_get_new[18] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x54, 0x49,0x89,0xfc, 0x55,0x53,
    0x48,0x8b,0x87,0x08,0x20,0x00,0x00
  };
  /* 0x2e8c70: endbr64; push rbp; mov rbp,rdi; mov rdi,rsi; push rbx; mov rbx,rsi (15B) */
  static const uint8_t p_track[15] = {
    0xf3,0x0f,0x1e,0xfa, 0x55, 0x48,0x89,0xfd, 0x48,0x89,0xf7, 0x53, 0x48,0x89,0xf3
  };
  /* 0x2e8cd0: endbr64; push rbp; mov rbp,rdi; mov rdi,rsi; push rbx; mov rbx,rsi (15B) */
  static const uint8_t p_stop[15] = {
    0xf3,0x0f,0x1e,0xfa, 0x55, 0x48,0x89,0xfd, 0x48,0x89,0xf7, 0x53, 0x48,0x89,0xf3
  };
  /* 0x2e6780: endbr64; mov rax,[rdi+0x8]; ret (9B) */
  static const uint8_t p_obj_getid[9] = {
    0xf3,0x0f,0x1e,0xfa, 0x48,0x8b,0x47,0x08, 0xc3
  };

  if (!opt_verify_bytes(DST_OFF_NETIDMGR_DTOR, p_dtor, sizeof(p_dtor), "netidmgr_dtor") ||
      !opt_verify_bytes(DST_OFF_NETIDMGR_DEL_DTOR, p_del_dtor, sizeof(p_del_dtor), "netidmgr_del_dtor") ||
      !opt_verify_bytes(DST_OFF_NETIDMGR_CTOR, p_ctor, sizeof(p_ctor), "netidmgr_ctor") ||
      !opt_verify_bytes(DST_OFF_NETIDMGR_GET_OBJ, p_get_obj, sizeof(p_get_obj), "netidmgr_get_obj") ||
      !opt_verify_bytes(DST_OFF_NETIDMGR_GET_NEW_ID, p_get_new, sizeof(p_get_new), "netidmgr_get_new_id") ||
      !opt_verify_bytes(DST_OFF_NETIDMGR_TRACK, p_track, sizeof(p_track), "netidmgr_track") ||
      !opt_verify_bytes(DST_OFF_NETIDMGR_STOP_TRACK, p_stop, sizeof(p_stop), "netidmgr_stop_track") ||
      !opt_verify_bytes(DST_OFF_NETIDOBJ_GET_ID, p_obj_getid, sizeof(p_obj_getid), "netidobj_get_id"))
    return 0;

  if (!opt_install_dropin(DST_OFF_NETIDMGR_DTOR, p_dtor, sizeof(p_dtor),
                          (void *)sj_netidmgr_dtor_hook, "netidmgr_dtor") ||
      !opt_install_dropin(DST_OFF_NETIDMGR_DEL_DTOR, p_del_dtor, sizeof(p_del_dtor),
                          (void *)sj_netidmgr_del_dtor_hook, "netidmgr_del_dtor") ||
      !opt_install_dropin(DST_OFF_NETIDMGR_CTOR, p_ctor, sizeof(p_ctor),
                          (void *)sj_netidmgr_ctor_hook, "netidmgr_ctor") ||
      !opt_install_dropin(DST_OFF_NETIDMGR_GET_OBJ, p_get_obj, sizeof(p_get_obj),
                          (void *)sj_netidmgr_get_obj_hook, "netidmgr_get_obj") ||
      !opt_install_dropin(DST_OFF_NETIDMGR_GET_NEW_ID, p_get_new, sizeof(p_get_new),
                          (void *)sj_netidmgr_get_new_id_hook, "netidmgr_get_new_id") ||
      !opt_install_dropin(DST_OFF_NETIDMGR_TRACK, p_track, sizeof(p_track),
                          (void *)sj_netidmgr_track_hook, "netidmgr_track") ||
      !opt_install_dropin(DST_OFF_NETIDMGR_STOP_TRACK, p_stop, sizeof(p_stop),
                          (void *)sj_netidmgr_stop_track_hook, "netidmgr_stop_track"))
    return 0;

  return 1;
}

/* =========================================================================
** Opt 32: Fast cEntity::CreateSceneNode (0x1aa110)
**
** Eliminates glibc __snprintf_chk(buf, 15, 1, 15, "ENT_%u", guid) + StringHash
** on every Entity:AddTransform() by computing the exact SDBM hash of "ent_%u"
** inline from a precomputed "ent_" seed + decimal digits.
** ========================================================================= */

SJ_OPT_API uint32_t sj_ent_guid_hash(uint32_t guid)
{
  /* Precomputed lowercase SDBM hash of "ent_":
     (((('e') * 65599 + 'n') * 65599 + 't') * 65599 + '_') */
  uint32_t h = (uint32_t)'e';
  char digits[12];
  int n = 0;
  h = (uint32_t)'n' + h * 65599u;
  h = (uint32_t)'t' + h * 65599u;
  h = (uint32_t)'_' + h * 65599u;

  do {
    digits[n++] = (char)('0' + (guid % 10u));
    guid /= 10u;
  } while (guid != 0u);

  while (n > 0)
    h = (uint32_t)(unsigned char)digits[--n] + h * 65599u;

  return h;
}

static void sj_ent_create_scenenode_hook(void *ent)
{
  typedef void *(*op_new_fn)(size_t sz);
  typedef void (*cnode_ctor_fn)(void *node);
  typedef void (*cnode_init_fn)(void *node, void *scene, const void *strhash);
  uint8_t *e = (uint8_t *)ent;
  uint8_t *node, *sim, *scene, *parent_ent, *parent_node;
  struct {
    uint32_t hash;
    uint32_t pad;
    const char *str;
  } sh;

  if (*(void **)(e + 0xf0) != NULL)
    return;

  node = (uint8_t *)((op_new_fn)(g_opt_pie + DST_OFF_OP_NEW))(0xc8u);
  ((cnode_ctor_fn)(g_opt_pie + DST_OFF_CNODE_CTOR))(node);
  *(void **)(e + 0xf0) = node;

  sh.hash = sj_ent_guid_hash(*(const uint32_t *)(e + 0x08));
  sh.pad = 0;
  sh.str = NULL;

  sim = *(uint8_t **)(e + 0xc8);
  scene = *(uint8_t **)(sim + 0xe0);
  ((cnode_init_fn)(g_opt_pie + DST_OFF_CNODE_INIT))(node, scene, &sh);

  node = *(uint8_t **)(e + 0xf0);
  *(uint32_t *)(node + 0x4c) = 8u;
  node[0x08] = (uint8_t)(e[0xf8] ^ 1u);

  parent_ent = *(uint8_t **)(e + 0x88);
  parent_node = (parent_ent != NULL) ? *(uint8_t **)(parent_ent + 0xf0) : NULL;
  if (!parent_node) {
    sim = *(uint8_t **)(e + 0xc8);
    scene = *(uint8_t **)(sim + 0xe0);
    parent_node = *(uint8_t **)(scene + 0x78);
  }
  {
    void *const *vtbl = *(void *const *const *)parent_node;
    ((cnode_add_child_fn)vtbl[0x50 / 8])(parent_node, node, 0);
  }
}

static int install_opt_fast_scenenode(void)
{
  /* 0x1aa110: endbr64; push r13; push r12; push rbp; push rbx; sub rsp,0x38 (14B) */
  static const uint8_t p_create[14] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x55,0x41,0x54,0x55,0x53, 0x48,0x83,0xec,0x38
  };
  /* 0x99990: endbr64; lea rax,[rip+0x47cd45]; mov edx,0x100 (16B) */
  static const uint8_t p_ctor[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x48,0x8d,0x05,0x45,0xcd,0x47,0x00, 0xba,0x00,0x01,0x00,0x00
  };
  /* 0x998b0: endbr64; movdqu xmm0,[rdx]; mov byte [rdi+8],0 (12B) */
  static const uint8_t p_init[12] = {
    0xf3,0x0f,0x1e,0xfa, 0xf3,0x0f,0x6f,0x02, 0xc6,0x47,0x08,0x00
  };

  if (!opt_verify_bytes(DST_OFF_CNODE_CTOR, p_ctor, sizeof(p_ctor), "cnode_ctor") ||
      !opt_verify_bytes(DST_OFF_CNODE_INIT, p_init, sizeof(p_init), "cnode_init"))
    return 0;

  return opt_install_dropin(DST_OFF_ENT_CREATE_SCENENODE, p_create, sizeof(p_create),
                            (void *)sj_ent_create_scenenode_hook,
                            "ent_create_scenenode");
}

/* =========================================================================
** Opt 33: Heavy-Frame Adaptive OnEntityWake Deferral & Drain Frame-Cap
** ========================================================================= */

static int install_opt_wake_heavy_defer(int ok_wake_pace, int heavy_ms, int drain_cap_ms)
{
  if (!ok_wake_pace || heavy_ms <= 0)
    return 0;
  /* Ensure cSimulation::Update (0x1a3100) resets starvejit_frame_elapsed_ns(L)
     every frame even if Opt 26 (STARVEJIT_DST_OPT_EVENT_WAKE_SKIP=0) was disabled. */
  if (!ensure_sim_update_clock_hooked())
    return 0;
  g_wake_heavy_defer_ns = (uint64_t)heavy_ms * 1000000ULL;
  g_wake_drain_frame_cap_ns = (drain_cap_ms > 0)
      ? ((uint64_t)drain_cap_ms * 1000000ULL) : 0ULL;
  return 1;
}

/* =========================================================================
** Opt 34B: Fast cNetworkComponent::cNetworkComponent (0xe48a0) +
**          Fast Entity:AddNetwork (0xf5620) + OL::RemoveAtIndex (0x26ee00)
** ========================================================================= */

#define SJ_ADDCOMP_NUM_SLOTS 5

typedef struct SjAddCompSlot {
  const char *name;
  uint32_t type_id;
  uintptr_t fn_rva;
  uintptr_t proxy_vtbl_rva;
  uintptr_t cn_rva;
  uintptr_t cnt_rva;
  int use_ent_net_fast;
  void *cached_mgr;
  void *cached_factory;
  void *cached_complist;
} SjAddCompSlot;

static SjAddCompSlot g_addcomp_slots[SJ_ADDCOMP_NUM_SLOTS] = {
  { "Network",      DST_COMP_TYPEID_NETWORK,   DST_OFF_ENT_ADD_NETWORK,
    DST_OFF_ENT_COMP_PROXY_VTBL, DST_OFF_DB_NETWORK_CN, DST_OFF_NET_PROXY_COUNTER,
    1, NULL, NULL, NULL },
  { "Transform",    DST_COMP_TYPEID_TRANSFORM, DST_OFF_ENT_ADD_TRANSFORM,
    DST_OFF_COMP_PROXY_VTBL_TR,  DST_OFF_DB_TRANSFORM_CN, DST_OFF_PROXY_CNT_TR,
    0, NULL, NULL, NULL },
  { "AnimState",    DST_COMP_TYPEID_ANIMSTATE, DST_OFF_ENT_ADD_ANIMSTATE,
    DST_OFF_COMP_PROXY_VTBL_ANIM, DST_OFF_DB_ANIM_CN, DST_OFF_PROXY_CNT_ANIM,
    0, NULL, NULL, NULL },
  { "SoundEmitter", DST_COMP_TYPEID_SOUND,     DST_OFF_ENT_ADD_SOUND,
    DST_OFF_COMP_PROXY_VTBL_SND, DST_OFF_DB_SOUND_CN, DST_OFF_PROXY_CNT_SND,
    0, NULL, NULL, NULL },
  { "Physics",      DST_COMP_TYPEID_PHYSICS,   DST_OFF_ENT_ADD_PHYSICS,
    DST_OFF_COMP_PROXY_VTBL_PHYS, DST_OFF_DB_PHYSICS_CN, DST_OFF_PROXY_CNT_PHYS,
    0, NULL, NULL, NULL },
};

static void sj_addnet_on_em_reset(void *mgr)
{
  int i;
  for (i = 0; i < SJ_ADDCOMP_NUM_SLOTS; i++) {
    if (!mgr || mgr == g_addcomp_slots[i].cached_mgr) {
      g_addcomp_slots[i].cached_mgr      = NULL;
      g_addcomp_slots[i].cached_factory  = NULL;
      g_addcomp_slots[i].cached_complist = NULL;
    }
  }
}

/* Inlined cNetworkComponent::cNetworkComponent (0xe48a0) eliminating 6 nested
   sub-constructor calls (cComponent, Replica3, NetworkIDObject, 2x RakNetGUID,
   2x BitStream) and calling sj_rm_update_vis_mask directly. */
static void sj_netcomp_ctor_hook(void *self)
{
  typedef void (*rm_upd_vis_fn)(void *rm, void *replica,
                                uint64_t hidden_mask, uint64_t changed_mask);
  uint8_t *c = (uint8_t *)self;
  uintptr_t vtbl = g_opt_pie + DST_OFF_NETCOMP_VTBL;
  const uint8_t *guid_def = (const uint8_t *)(g_opt_pie + DST_OFF_NETCOMP_GUID_DEFAULT);
  const uint8_t *addr_def = (const uint8_t *)(g_opt_pie + DST_OFF_NETCOMP_ADDR_DEFAULT);
  uint8_t *nm;
  void *rm;

  /* cComponent base (0x1aeb50) + cNetworkComponent vtable */
  *(uintptr_t *)(c + 0x00) = vtbl;
  c[0x08] = 0;
  *(uint64_t *)(c + 0x10) = 0;
  *(uint64_t *)(c + 0x18) = 0;

  /* Replica3 / NetworkIDObject subobject at +0x20 (0x30c510 + 0x2e6910) */
  *(uintptr_t *)(c + 0x20) = vtbl + 0x150UL;
  *(uint64_t *)(c + 0x28)  = 0xffffffffffffffffULL;
  *(uint64_t *)(c + 0x30)  = 0;
  *(uint64_t *)(c + 0x38)  = 0;
  *(uint64_t *)(c + 0x40)  = 0;

  /* Replica3 RakNetGUID fields (+0x48 and +0x58, 10 bytes each) */
  memcpy(c + 0x48, guid_def, 10);
  memcpy(c + 0x58, guid_def, 10);
  *(uint64_t *)(c + 0x68)  = 0;

  /* Replica3 embedded BitStream #1 at +0x70 (0x2ecc60) */
  *(uint64_t *)(c + 0x70)  = 0x0000080000000000ULL;
  *(uint32_t *)(c + 0x78)  = 0;
  *(void **)(c + 0x80)     = c + 0x89;
  c[0x88]                  = 1;

  /* Replica3 tail fields */
  c[0x198]                 = 0;
  *(uint64_t *)(c + 0x1a0) = 0;
  *(uint32_t *)(c + 0x1a8) = 0xffffffffU;

  /* cNetworkComponent fields */
  *(uint64_t *)(c + 0x1b0) = 0;
  *(uint16_t *)(c + 0x1b8) = 0;
  *(uint64_t *)(c + 0x1c0) = 0;
  memcpy(c + 0x1c8, addr_def, 16);
  memcpy(c + 0x1d8, addr_def, 16);

  /* cNetworkComponent embedded BitStream #2 at +0x1e8 (0x2ecc60) */
  *(uint64_t *)(c + 0x1e8) = 0x0000080000000000ULL;
  *(uint32_t *)(c + 0x1f0) = 0;
  *(void **)(c + 0x1f8)    = c + 0x201;
  c[0x200]                 = 1;
  *(uint32_t *)(c + 0x308) = 0;

  nm = *(uint8_t **)(g_opt_pie + DST_OFF_NM_GLOBAL_PTR);
  rm = *(void **)(nm + 0x250);
  if (g_opt_vismask_on)
    sj_rm_update_vis_mask(rm, c + 0x20, 0ULL, 0xffffffffffffffffULL);
  else
    ((rm_upd_vis_fn)(g_opt_pie + DST_OFF_RM_UPDATE_VIS))(
        rm, c + 0x20, 0ULL, 0xffffffffffffffffULL);
}

#ifndef STARVEJIT_OPT_UNIT_TEST
typedef int (*ent_addnet_lua_fn)(lua_State *L);
static ent_addnet_lua_fn g_orig_ent_add_comp[SJ_ADDCOMP_NUM_SLOTS];

static lua_State *g_addcomp_ref_L = NULL;
static int g_addcomp_ents_ref = LUA_NOREF;
static int g_addcomp_mt_refs[SJ_ADDCOMP_NUM_SLOTS];
static int g_addcomp_name_refs[SJ_ADDCOMP_NUM_SLOTS];

static void sj_addcomp_ensure_lua_refs(lua_State *L, int slot_idx, const char *cn)
{
  int i;
  if (L != g_addcomp_ref_L) {
    g_addcomp_ref_L = L;
    g_addcomp_ents_ref = LUA_NOREF;
    for (i = 0; i < SJ_ADDCOMP_NUM_SLOTS; i++) {
      g_addcomp_mt_refs[i] = LUA_NOREF;
      g_addcomp_name_refs[i] = LUA_NOREF;
    }
  }
  if (g_addcomp_mt_refs[slot_idx] == LUA_NOREF && cn) {
    lua_getfield(L, LUA_REGISTRYINDEX, cn);
    if (!lua_isnil(L, -1))
      g_addcomp_mt_refs[slot_idx] = luaL_ref(L, LUA_REGISTRYINDEX);
    else
      lua_pop(L, 1);
  }
  if (g_addcomp_name_refs[slot_idx] == LUA_NOREF && cn) {
    lua_pushstring(L, cn);
    g_addcomp_name_refs[slot_idx] = luaL_ref(L, LUA_REGISTRYINDEX);
  }
  if (g_addcomp_ents_ref == LUA_NOREF) {
    lua_getfield(L, LUA_GLOBALSINDEX, "Ents");
    if (lua_istable(L, -1))
      g_addcomp_ents_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    else
      lua_pop(L, 1);
  }
}

static void *sj_find_comp_complist(uint8_t *mgr, uint32_t type_id)
{
  /* Binary search mgr->mComponentLists ([mgr+0x110..+0x118], cComponentList* with u32 id at +0x00). */
  void *const *beg = *(void *const *const *)(mgr + 0x110);
  void *const *end = *(void *const *const *)(mgr + 0x118);
  size_t lo = 0, hi = (size_t)(end - beg);
  while (lo < hi) {
    size_t mid = lo + ((hi - lo) >> 1);
    uint32_t id = *(const uint32_t *)beg[mid];
    if (id < type_id)
      lo = mid + 1u;
    else
      hi = mid;
  }
  if (lo < (size_t)(end - beg) && *(const uint32_t *)beg[lo] == type_id)
    return beg[lo];
  return NULL;
}

/* Opt 54C: Lock-free 32B slab pool for all 5 cComponentProxy types
   (activated ONLY when all 5 vtbl[1] deleting dtors patch cleanly!). */
static SjSlabPool g_slab_cproxy32;
static int g_slab_cproxy_active = 0;

static void sj_cproxy_del_dtor_hook(void *p)
{
  typedef void (*op_del_fn)(void *ptr);
  if (g_slab_cproxy_active && sj_slab_free(&g_slab_cproxy32, p))
    return;
  ((op_del_fn)(g_opt_pie + DST_OFF_OP_DELETE))(p);
}

/* Unified fast Entity:AddNetwork / AddTransform / AddAnimState / AddSoundEmitter / AddPhysics
   (Opt 34B + Opt 39D cached Ents/MT/name refs + Opt 40C + Opt 54C udata/slab). */
static int sj_ent_add_comp_fast(lua_State *L, int slot_idx)
{
  typedef void *(*op_new_fn)(size_t sz);
  typedef void (*mutex_fn)(void *mtx);
  typedef void *(*factory_create_fn)(void *factory);
  typedef void (*attach_comp_fn)(void *mgr, void *ent, void *comp);
  typedef void (*complist_push_fn)(void *vec, void **pos, void **elem);
  typedef void *(*getcomp_by_id_fn)(void *mgr, void *ent, uint32_t type_id);

  SjAddCompSlot *sl = &g_addcomp_slots[slot_idx];
  ent_addnet_lua_fn orig_fn = g_orig_ent_add_comp[slot_idx];
  uint8_t *ud, *proxy, *ent, *sim, *comp;
  uint8_t *cproxy, *ud_out;
  uint32_t guid, step, cnt;
  int ud_idx;
  const char *comp_cn;

  /* Validate arg 1 is a live Entity userdata (fallback to stock on any error). */
  if (lua_type(L, 1) != LUA_TUSERDATA || lua_objlen(L, 1) < 24u)
    return orig_fn(L);
  ud = (uint8_t *)lua_touserdata(L, 1);
  if (!ud || *(void **)(ud + 0x08) != (void *)(g_opt_pie + DST_OFF_DB_ENTITY_CN))
    return orig_fn(L);
  proxy = *(uint8_t **)(ud + 0x00);
  if (!proxy)
    return orig_fn(L);

  /* Single inline EntityProxy::Validate (replaces 4 calls to 0x1b0d90). */
  ent = *(uint8_t **)(proxy + 0x00);
  sim = *(uint8_t **)(proxy + 0x08);
  if (sim) {
    uint32_t cur_step = *(const uint32_t *)(sim + 0xa8);
    if (cur_step > *(const uint32_t *)(proxy + 0x14)) {
      if (ent && *(const uint32_t *)(ent + 0x08) == *(const uint32_t *)(proxy + 0x10)) {
        *(uint32_t *)(proxy + 0x14) = cur_step;
      } else {
        *(uint8_t **)(proxy + 0x00) = NULL;
        *(uint32_t *)(proxy + 0x14) = *(const uint32_t *)(sim + 0xa8);
        ent = NULL;
      }
    }
  }
  if (!ent) {
    lua_pushnil(L);
    return 1;
  }

  /* Check if entity already has this component. */
  if (sl->use_ent_net_fast) {
    comp = *(uint8_t **)(ent + 0x1b8);
  } else if (*(void *const *)(ent + 0xd0) == *(void *const *)(ent + 0xd8)) {
    comp = NULL;
  } else {
    uint8_t *ent_sim = *(uint8_t **)(ent + 0xc8);
    void *mgr = *(void **)(ent_sim + 0xa0);
    comp = (uint8_t *)((getcomp_by_id_fn)(g_opt_pie + DST_OFF_ENT_GETCOMP_BY_ID))(
        mgr, ent, sl->type_id);
  }

  if (!comp) {
    uint8_t *ent_sim = *(uint8_t **)(ent + 0xc8);
    uint8_t *mgr = *(uint8_t **)(ent_sim + 0xa0);
    void *factory, *clist;

    if (mgr != sl->cached_mgr || !sl->cached_factory || !sl->cached_complist) {
      ((mutex_fn)(g_opt_pie + DST_OFF_MUTEX_LOCK))(mgr + 0x130);
      factory = sj_find_comp_factory(mgr, sl->type_id);
      ((mutex_fn)(g_opt_pie + DST_OFF_MUTEX_UNLOCK))(mgr + 0x130);
      clist = sj_find_comp_complist(mgr, sl->type_id);
      if (!factory || !clist) {
        /* First Add* on this EntityManager: let stock create cComponentList once. */
        return orig_fn(L);
      }
      sl->cached_mgr      = mgr;
      sl->cached_factory  = factory;
      sl->cached_complist = clist;
    } else {
      factory = sl->cached_factory;
      clist   = sl->cached_complist;
    }

    ((mutex_fn)(g_opt_pie + DST_OFF_MUTEX_LOCK))(mgr + 0x130);
    comp = (uint8_t *)((factory_create_fn)(*(void *const *const *)factory)[0x10 / 8])(factory);
    ((mutex_fn)(g_opt_pie + DST_OFF_MUTEX_UNLOCK))(mgr + 0x130);
    if (!comp)
      return orig_fn(L);

    ((attach_comp_fn)(g_opt_pie + DST_OFF_ENT_ATTACH_COMP))(mgr, ent, comp);

    /* Append comp to cached cComponentList ([clist+0x08..+0x18]). */
    {
      uint8_t *cl = (uint8_t *)clist;
      void **cur = *(void ***)(cl + 0x10);
      if (cur != *(void ***)(cl + 0x18)) {
        *cur = comp;
        *(void ***)(cl + 0x10) = cur + 1;
      } else {
        void *elem = comp;
        ((complist_push_fn)(g_opt_pie + DST_OFF_ENT_COMPLIST_PUSH))(cl + 0x08, cur, &elem);
      }
    }
  }

  /* Opt 39D + Opt 54C: Check cached MT ref BEFORE allocating cproxy (zero leak). */
  comp_cn = *(const char *const *)(g_opt_pie + sl->cn_rva);
  sj_addcomp_ensure_lua_refs(L, slot_idx, comp_cn);
  if (g_addcomp_mt_refs[slot_idx] == LUA_NOREF)
    return orig_fn(L);

  /* Construct cComponentProxy (0x20 bytes, 32B slab when active). */
  cproxy = (g_opt_spawn_entity_v2 && g_slab_cproxy_active)
      ? (uint8_t *)sj_slab_alloc(&g_slab_cproxy32)
      : NULL;
  if (!cproxy)
    cproxy = (uint8_t *)((op_new_fn)(g_opt_pie + DST_OFF_OP_NEW))(0x20u);
  if (!cproxy)
    return orig_fn(L);
  sim  = *(uint8_t **)(ent + 0xc8);
  guid = *(const uint32_t *)(ent + 0x08);
  step = *(const uint32_t *)(sim + 0xa8);
  *(uintptr_t *)(cproxy + 0x00) = g_opt_pie + sl->proxy_vtbl_rva;
  *(void **)(cproxy + 0x08)     = comp;
  *(void **)(cproxy + 0x10)     = sim;
  *(uint32_t *)(cproxy + 0x18)  = guid;
  *(uint32_t *)(cproxy + 0x1c)  = step;

#ifdef STARVEJIT_HAS_UDATA_HELPERS
  ud_out = g_opt_spawn_entity_v2
      ? (uint8_t *)starvejit_newuserdata_mt_push(L, 0x18u, g_addcomp_mt_refs[slot_idx])
      : NULL;
  if (ud_out) {
    *(void **)(ud_out + 0x00) = cproxy;
    *(void **)(ud_out + 0x08) = (void *)(g_opt_pie + sl->cn_rva);
    ud_out[0x10] = 1u;
    cnt = *(uint32_t *)(g_opt_pie + sl->cnt_rva) + 1u;
    *(uint32_t *)(ud_out + 0x14) = cnt;
    *(uint32_t *)(g_opt_pie + sl->cnt_rva) = cnt;
  } else
#endif
  {
    ud_out = (uint8_t *)lua_newuserdata(L, 0x18u);
    *(void **)(ud_out + 0x00) = cproxy;
    *(void **)(ud_out + 0x08) = (void *)(g_opt_pie + sl->cn_rva);
    ud_out[0x10] = 1u;
    cnt = *(uint32_t *)(g_opt_pie + sl->cnt_rva) + 1u;
    *(uint32_t *)(ud_out + 0x14) = cnt;
    *(uint32_t *)(g_opt_pie + sl->cnt_rva) = cnt;
    lua_rawgeti(L, LUA_REGISTRYINDEX, g_addcomp_mt_refs[slot_idx]);
    lua_setmetatable(L, -2);
  }

  /* Store Ents[guid][comp_cn] = ud_out using O(1) cached refs + lua_rawgeti. */
  ud_idx = lua_gettop(L);
  if (g_addcomp_ents_ref != LUA_NOREF)
    lua_rawgeti(L, LUA_REGISTRYINDEX, g_addcomp_ents_ref);
  else
    lua_getfield(L, LUA_GLOBALSINDEX, "Ents");
  if (lua_istable(L, -1)) {
    lua_rawgeti(L, -1, (int)guid);
    if (!lua_istable(L, -1)) {
      lua_pop(L, 1);
      lua_pushnumber(L, (lua_Number)guid);
      lua_gettable(L, -2);
    }
    if (lua_istable(L, -1)) {
      if (g_addcomp_name_refs[slot_idx] != LUA_NOREF)
        lua_rawgeti(L, LUA_REGISTRYINDEX, g_addcomp_name_refs[slot_idx]);
      else
        lua_pushstring(L, comp_cn);
      lua_pushvalue(L, ud_idx);
      lua_rawset(L, -3);
    }
    lua_pop(L, 1);
  }
  lua_pop(L, 1);

#ifdef STARVEJIT_HAS_DIRECT_CFUNC
  if (slot_idx == 2 && g_opt_anim_tag_addcomp && L != g_anim_wrap_L)
    sj_anim_install_traceable_wrappers(L);
#endif
  return 1;
}

static int sj_ent_add_network_hook(lua_State *L)   { return sj_ent_add_comp_fast(L, 0); }
static int sj_ent_add_transform_hook(lua_State *L) { return sj_ent_add_comp_fast(L, 1); }
static int sj_ent_add_animstate_hook(lua_State *L) { return sj_ent_add_comp_fast(L, 2); }
static int sj_ent_add_sound_hook(lua_State *L)     { return sj_ent_add_comp_fast(L, 3); }
static int sj_ent_add_physics_hook(lua_State *L)   { return sj_ent_add_comp_fast(L, 4); }
#endif

static int install_opt_fast_addnet(int ok_vismask, int ok_netvar)
{
  /* 0xe48a0: cNetworkComponent::cNetworkComponent (16B) */
  static const uint8_t p_nc_ctor[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x55,0x53,0x48,0x89,0xfb,0x48,0x8d,0x6b,0x20,0x48,0x83,0xec
  };
  /* 0x26ee00: DataStructures::List<SjOrderedPair>::RemoveAtIndex (no endbr64, 16B) */
  static const uint8_t p_ol_rem[16] = {
    0x8b,0x47,0x08,0x83,0xe8,0x01,0x39,0xc6,0x73,0x37,0x66,0x0f,0x1f,0x44,0x00,0x00
  };
  /* 0xf5620: Entity:AddNetwork (endbr64 + push r15 + mov esi, 1 -> 7B stolen) */
  static const uint8_t p_addnet[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0xbe,0x01,0x00,0x00,0x00, 0x41,0x56,0x41,0x55,0x41
  };
  static const uint8_t endbr64[4] = { 0xf3, 0x0f, 0x1e, 0xfa };
  int any_ok = 0;

  /* 34A: Enable ReplicaManager staging + O(N) QueryReplicaList + memmove OL::RemoveAtIndex */
  if (ok_vismask &&
      opt_verify_bytes(DST_OFF_QRL_PUSH_OUT, endbr64, 4, "qrl_push_out") &&
      opt_verify_bytes(DST_OFF_QRL_SKIP_DEFAULT_VFN, endbr64, 4, "qrl_skip_def") &&
      opt_verify_bytes(DST_OFF_QRL_QDEST_DEFAULT_VFN, endbr64, 4, "qrl_qdest_def")) {
    g_opt_fast_addnet = 1;
    any_ok = 1;
  } else if (ok_netvar) {
    /* Still enable dense net_ushortarray:set even if vismask was off. */
    g_opt_fast_addnet = 1;
    any_ok = 1;
  }

  /* Patch OL::RemoveAtIndex (0x26ee00, no endbr64) with memmove fast-path via 16B stub. */
  if (opt_verify_bytes(DST_OFF_OL_REMOVE_AT_INDEX, p_ol_rem, sizeof(p_ol_rem), "ol_remove_at_idx")) {
    uint8_t *stub = opt_tramp_alloc(16);
    if (stub) {
      uintptr_t tgt = (uintptr_t)sj_ol_remove_at_index_hook;
      stub[0] = 0xff; stub[1] = 0x25;
      stub[2] = 0x00; stub[3] = 0x00; stub[4] = 0x00; stub[5] = 0x00;
      memcpy(stub + 6, &tgt, sizeof(tgt));
      stub[14] = 0x90; stub[15] = 0x90;
      if (opt_patch_mid_jmp(DST_OFF_OL_REMOVE_AT_INDEX, p_ol_rem, sizeof(p_ol_rem),
                            stub, 6, "ol_remove_at_idx"))
        any_ok = 1;
    }
  }

  /* 34B-1: Inlined cNetworkComponent::cNetworkComponent (0xe48a0) */
  if (opt_install_dropin(DST_OFF_NETCOMP_CTOR, p_nc_ctor, sizeof(p_nc_ctor),
                         (void *)sj_netcomp_ctor_hook, "netcomp_ctor")) {
    any_ok = 1;
  }

  /* 34B-2: Fast Entity:AddNetwork (0xf5620) */
#ifndef STARVEJIT_OPT_UNIT_TEST
  {
    void *o_addnet = NULL;
    if (ensure_em_dtor_hooked() &&
        ensure_em_clear_hooked() &&
        opt_verify_bytes(DST_OFF_ENT_ATTACH_COMP, endbr64, 4, "ent_attach_comp") &&
        opt_verify_bytes(DST_OFF_ENT_COMPLIST_PUSH, endbr64, 4, "ent_complist_push") &&
        opt_verify_bytes(DST_OFF_MUTEX_LOCK, endbr64, 4, "mutex_lock") &&
        opt_verify_bytes(DST_OFF_MUTEX_UNLOCK, endbr64, 4, "mutex_unlock") &&
        opt_install_callorig(DST_OFF_ENT_ADD_NETWORK, p_addnet, 7,
                             (void *)sj_ent_add_network_hook, &o_addnet,
                             "ent_add_network")) {
      g_orig_ent_add_comp[0] = (ent_addnet_lua_fn)o_addnet;
      any_ok = 1;
    }
  }
#else
  (void)p_addnet;
#endif

  return any_ok;
}

/* Opt 40C: Install fast Entity:AddTransform / AddAnimState / AddSoundEmitter / AddPhysics. */
static int install_opt_anim_tag_addcomp(void)
{
#ifndef STARVEJIT_OPT_UNIT_TEST
  static const uint8_t p_addcomp[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0xbe,0x01,0x00,0x00,0x00, 0x41,0x56,0x41,0x55,0x41
  };
  static const uint8_t p_getcomp[8] = {
    0xf3,0x0f,0x1e,0xfa, 0x55,0x53,0x48,0x89
  };
  static const uint8_t endbr64[4] = { 0xf3, 0x0f, 0x1e, 0xfa };
  static ent_addnet_lua_fn const k_hooks[4] = {
    sj_ent_add_transform_hook,
    sj_ent_add_animstate_hook,
    sj_ent_add_sound_hook,
    sj_ent_add_physics_hook
  };
  int i, installed = 0;

#ifdef STARVEJIT_HAS_DIRECT_CFUNC
  g_opt_anim_tag_addcomp = 1;
#endif

  if (!ensure_em_dtor_hooked() ||
      !ensure_em_clear_hooked() ||
      !opt_verify_bytes(DST_OFF_ENT_GETCOMP_BY_ID, p_getcomp, sizeof(p_getcomp), "ent_getcomp_by_id") ||
      !opt_verify_bytes(DST_OFF_ENT_ATTACH_COMP, endbr64, 4, "ent_attach_comp_r9") ||
      !opt_verify_bytes(DST_OFF_ENT_COMPLIST_PUSH, endbr64, 4, "ent_complist_push_r9") ||
      !opt_verify_bytes(DST_OFF_MUTEX_LOCK, endbr64, 4, "mutex_lock_r9") ||
      !opt_verify_bytes(DST_OFF_MUTEX_UNLOCK, endbr64, 4, "mutex_unlock_r9"))
    return 1; /* Direct-Bridge wrappers & tag early-exit still active */

  for (i = 0; i < 4; i++) {
    void *o_fn = NULL;
    SjAddCompSlot *sl = &g_addcomp_slots[i + 1];
    if (opt_install_callorig(sl->fn_rva, p_addcomp, 7,
                             (void *)k_hooks[i], &o_fn, sl->name)) {
      g_orig_ent_add_comp[i + 1] = (ent_addnet_lua_fn)o_fn;
      installed++;
    }
  }
  return (installed > 0) ? 1 : 0;
#else
  return 0;
#endif
}

/* =========================================================================
** Opt 36 + Opt 41: Fast SimProxy::SpawnPrefab (0x1d20d0) + Traceable Lua
**                  Wrapper Calling Direct-Bridge finish_spawn Leaf
** ========================================================================= */

#ifndef STARVEJIT_OPT_UNIT_TEST
typedef int (*sim_proxy_spawn_fn)(void *sim_proxy, lua_State *L);
static sim_proxy_spawn_fn g_orig_sim_proxy_spawn_prefab = NULL;

#ifdef STARVEJIT_HAS_DIRECT_CFUNC
static lua_State *g_spawn_wrap_L = NULL;

static void sj_sim_install_traceable_spawn_wrapper(lua_State *L)
{
  int top, mt_idx;
  const char *sim_cn;

  if (!L || !g_opt_spawn_traceable || !g_direct_bridge_ready || L == g_spawn_wrap_L)
    return;
  g_spawn_wrap_L = L;

  top = lua_gettop(L);
  sim_cn = *(const char *const *)(g_opt_pie + DST_OFF_DB_SIM_CN);
  if (!sim_cn) {
    lua_settop(L, top);
    return;
  }
  lua_getfield(L, LUA_REGISTRYINDEX, sim_cn);
  if (!lua_istable(L, -1)) {
    g_spawn_wrap_L = NULL;
    lua_settop(L, top);
    return;
  }
  /* Lunar stores methods on mt.__index (a separate methods table). */
  lua_pushliteral(L, "__index");
  lua_rawget(L, -2);
  if (lua_istable(L, -1)) {
    mt_idx = lua_gettop(L);
  } else {
    lua_pop(L, 1);
    mt_idx = lua_gettop(L);
  }

  /* Install ONLY if Sim["SpawnPrefab"] still holds the stock C closure. */
  if (sj_mt_slot_is_stock_luna(L, mt_idx, "SpawnPrefab",
                               DST_OFF_DB_SIM_THUNK, DST_OFF_DB_SIM_SPAWNPREFAB)) {
    static const char k_sp_src[] =
      "local orig, can_fast, finish_spawn, G, rg, pc, ty = ...\n"
      "return function(self, name, skin, skin_id, creator, skin_custom)\n"
      "  if skin == nil and skin_id == nil and creator == nil and skin_custom == nil\n"
      "     and ty(name) == 'string' and can_fast(self) then\n"
      "    local sp = rg(G, 'SpawnPrefabFromSim')\n"
      "    if sp ~= nil then\n"
      "      local ok, guid = pc(sp, name)\n"
      "      if ok then\n"
      "        if ty(guid) == 'number' then\n"
      "          return finish_spawn(self, guid)\n"
      "        end\n"
      "        return nil\n"
      "      end\n"
      "    end\n"
      "  end\n"
      "  return orig(self, name, skin, skin_id, creator, skin_custom)\n"
      "end\n";
    if (luaL_loadbuffer(L, k_sp_src, sizeof(k_sp_src) - 1, "=[sj_spawn_prefab]") == 0) {
      lua_pushliteral(L, "SpawnPrefab");
      lua_rawget(L, mt_idx);
      lua_pushcfunction(L, sj_lua_sim_can_fast_spawn);
      lua_pushcfunction(L, sj_lua_sim_finish_spawn);
      lua_pushvalue(L, LUA_GLOBALSINDEX);
      lua_getfield(L, LUA_GLOBALSINDEX, "rawget");
      lua_getfield(L, LUA_GLOBALSINDEX, "pcall");
      lua_getfield(L, LUA_GLOBALSINDEX, "type");
      if (lua_isfunction(L, -1) && lua_isfunction(L, -2) && lua_isfunction(L, -3) &&
          lua_pcall(L, 7, 1, 0) == 0 && lua_isfunction(L, -1)) {
        lua_pushliteral(L, "SpawnPrefab");
        lua_insert(L, -2);
        lua_rawset(L, mt_idx);
      }
    }
  }
  lua_settop(L, top);
}
#endif

static int sj_sim_proxy_spawn_prefab_hook(void *sim_proxy, lua_State *L)
{
  typedef uint8_t (*sim_call_lua_ret_fn)(void *sim, int nargs, int nres);
  typedef ptrdiff_t (*luaL_checkint_fn)(lua_State *L, int narg);
  typedef void (*rm3_ref_fn)(void *rm, void *rep, uint8_t flag);

  uint8_t *sim = *(uint8_t **)sim_proxy;
  uint8_t *sim_state;

#ifdef STARVEJIT_HAS_DIRECT_CFUNC
  if (g_opt_spawn_traceable && L != g_spawn_wrap_L)
    sj_sim_install_traceable_spawn_wrapper(L);
#endif

  if (!sim)
    return g_orig_sim_proxy_spawn_prefab(sim_proxy, L);
  sim_state = *(uint8_t **)(sim + 0xe0);
  if (sim_state && *(const int *)(sim_state + 0x38) == 2) {
    lua_pushnil(L);
    return 1;
  }

  /* Fast nil-skin path: scripts/mainfunctions.lua:435 calls
     TheSim:SpawnPrefab(name, skin, skin_id, creator, skin_custom) with top==5
     and args 2..5 == nil, so accept both 1-arg and 5-arg nil-tail calls! */
  {
    int top = lua_gettop(L);
    if (top >= 1 && top <= 5 && lua_type(L, 1) == LUA_TSTRING &&
        (top == 1 || (lua_isnoneornil(L, 2) && lua_isnoneornil(L, 3) &&
                      lua_isnoneornil(L, 4) && lua_isnoneornil(L, 5)))) {
      uint8_t ok;
      uint32_t guid;
      uint8_t *ent;
      uint8_t *nm;

      sj_push_spawn_prefab_from_sim(L, sim);
      lua_pushvalue(L, 1);
      ok = ((sim_call_lua_ret_fn)(g_opt_pie + DST_OFF_SIM_CALL_LUA))(sim, 1, 1);
      if (!ok) {
        lua_pushnil(L);
        return 1;
      }

      if (lua_isnumber(L, -1))
        guid = (uint32_t)lua_tointeger(L, -1);
      else
        guid = (uint32_t)((luaL_checkint_fn)(g_opt_pie + DST_OFF_LUAL_CHECKINTEGER))(L, -1);
      lua_pop(L, 1);

      ent = (uint8_t *)sj_get_entity_by_guid(*(void **)(sim + 0xa0), guid);
      if (!ent) {
        lua_pushnil(L);
        return 1;
      }

#ifdef STARVEJIT_HAS_DIRECT_CFUNC
      sj_ent_post_spawn_fast(ent);
#else
      ((ent_void_fn)(g_opt_pie + DST_OFF_ENT_POST_SPAWN_FN))(ent);
#endif

      /* Exact match to 0x1a1f62..0x1a1f9f: auto-reference networked entity on server. */
      nm = *(uint8_t **)(g_opt_pie + DST_OFF_NM_GLOBAL_PTR);
      if (nm && nm[0x2d1] != 0) {
        uint8_t *net = *(uint8_t **)(ent + 0x1b8);
        if (net && *(void **)(net + 0x68) == NULL) {
          void *rm = *(void **)(nm + 0x250);
          ((rm3_ref_fn)(g_opt_pie + DST_OFF_RM3_REFERENCE))(rm, net + 0x20, 0);
        }
      }

      lua_pushnumber(L, (lua_Number)(*(const uint32_t *)(ent + 0x08)));
      return 1;
    }
  }

  return g_orig_sim_proxy_spawn_prefab(sim_proxy, L);
}
#endif

static int install_opt_fast_spawn_sim(void)
{
#ifndef STARVEJIT_OPT_UNIT_TEST
  /* 0x1d20d0: endbr64; push r15 (2B); push r14 (2B); push r13 (2B) -> 6B stolen */
  static const uint8_t p_sp_proxy[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x55,0x48,0x89,0xf5
  };
  static const uint8_t p_rm3_ref[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x44,0x0f,0xb6,0xc2,0x0f,0xb6,0xd2,0x41,0x56,0x41
  };
  static const uint8_t endbr64[4] = { 0xf3, 0x0f, 0x1e, 0xfa };
  void *o_sp = NULL;

  if (!opt_verify_bytes(DST_OFF_ENT_POST_SPAWN_FN, endbr64, 4, "ent_post_spawn_r8") ||
      !opt_verify_bytes(DST_OFF_RM3_REFERENCE, p_rm3_ref, sizeof(p_rm3_ref), "rm3_reference_r8"))
    return 0;

  if (opt_install_callorig(DST_OFF_SIM_PROXY_SPAWN_PREFAB, p_sp_proxy, 6,
                           (void *)sj_sim_proxy_spawn_prefab_hook, &o_sp,
                           "sim_proxy_spawn_prefab")) {
    g_orig_sim_proxy_spawn_prefab = (sim_proxy_spawn_fn)o_sp;
    return 1;
  }
#endif
  return 0;
}

/* =========================================================================
** Opt 54B/C: Fast SimProxy::CreateEntity (pre-sized Ents[guid] + cached refs)
**            & 32B cComponentProxy Slab Pool
** ========================================================================= */

#ifndef STARVEJIT_OPT_UNIT_TEST
typedef int (*sim_proxy_ce_fn)(void *sim_proxy, lua_State *L);
static sim_proxy_ce_fn g_orig_sim_proxy_create_entity = NULL;
static lua_State *g_ce_L = NULL;
static int g_ce_mt_ref = LUA_NOREF;
static int g_ce_ents_ref = LUA_NOREF;
static int g_ce_ent_str_ref = LUA_NOREF;

static int sj_ce_ensure_refs(lua_State *L)
{
  if (L != g_ce_L) {
    g_ce_L = L;
    g_ce_mt_ref = LUA_NOREF;
    g_ce_ents_ref = LUA_NOREF;
    g_ce_ent_str_ref = LUA_NOREF;
  }
  if (g_ce_mt_ref == LUA_NOREF) {
    const char *cn = *(const char *const *)(g_opt_pie + DST_OFF_DB_ENTITY_CN);
    if (!cn) return 0;
    lua_getfield(L, LUA_REGISTRYINDEX, cn);
    if (lua_isnil(L, -1)) {
      lua_pop(L, 1);
      return 0;
    }
    g_ce_mt_ref = luaL_ref(L, LUA_REGISTRYINDEX);
  }
  if (g_ce_ents_ref == LUA_NOREF) {
    lua_getfield(L, LUA_GLOBALSINDEX, "Ents");
    if (!lua_istable(L, -1)) {
      lua_pop(L, 1);
      return 0;
    }
    if (lua_getmetatable(L, -1)) {
      lua_pop(L, 2);
      return 0; /* Ents has custom metatable -> keep stock fallback. */
    }
    g_ce_ents_ref = luaL_ref(L, LUA_REGISTRYINDEX);
  }
  if (g_ce_ent_str_ref == LUA_NOREF) {
    lua_pushliteral(L, "Entity");
    g_ce_ent_str_ref = luaL_ref(L, LUA_REGISTRYINDEX);
  }
  return 1;
}

static int sj_sim_proxy_create_entity_hook(void *sim_proxy, lua_State *L)
{
  typedef void *(*em_create_ent_fn)(void *mgr, int arg);
  typedef void *(*op_new_fn)(size_t sz);
  uint8_t *sim, *ent, *ent_sim, *proxy, *ud;
  uint32_t guid, step, cnt;
  int ud_idx;

  if (!g_opt_spawn_entity_v2 || !sim_proxy || !L)
    return g_orig_sim_proxy_create_entity(sim_proxy, L);
  sim = *(uint8_t **)sim_proxy;
  if (!sim || !sj_ce_ensure_refs(L))
    return g_orig_sim_proxy_create_entity(sim_proxy, L);

  ent = (uint8_t *)((em_create_ent_fn)(g_opt_pie + DST_OFF_EM_CREATE_ENTITY))(
      *(void **)(sim + 0xa0), 0);
  proxy = (uint8_t *)((op_new_fn)(g_opt_pie + DST_OFF_OP_NEW))(0x18u);
  if (!ent || !proxy)
    return luaL_error(L, "CreateEntity allocation failed");

  /* Inline EntityProxy::EntityProxy (0x1b0d60). */
  ent_sim = *(uint8_t **)(ent + 0xc8);
  guid    = *(const uint32_t *)(ent + 0x08);
  step    = *(const uint32_t *)(ent_sim + 0xa8);
  *(void **)(proxy + 0x00)    = ent;
  *(void **)(proxy + 0x08)    = ent_sim;
  *(uint32_t *)(proxy + 0x10) = guid;
  *(uint32_t *)(proxy + 0x14) = step;

  /* Allocate 24B Luna Entity userdata with cached MT ref. */
#ifdef STARVEJIT_HAS_UDATA_HELPERS
  ud = (uint8_t *)starvejit_newuserdata_mt_push(L, 0x18u, g_ce_mt_ref);
  if (ud) {
    *(void **)(ud + 0x00) = proxy;
    *(void **)(ud + 0x08) = (void *)(g_opt_pie + DST_OFF_DB_ENTITY_CN);
    ud[0x10] = 1u;
    cnt = *(uint32_t *)(g_opt_pie + DST_OFF_ENTITY_PROXY_COUNTER) + 1u;
    *(uint32_t *)(ud + 0x14) = cnt;
    *(uint32_t *)(g_opt_pie + DST_OFF_ENTITY_PROXY_COUNTER) = cnt;
  } else
#endif
  {
    ud = (uint8_t *)lua_newuserdata(L, 0x18u);
    *(void **)(ud + 0x00) = proxy;
    *(void **)(ud + 0x08) = (void *)(g_opt_pie + DST_OFF_DB_ENTITY_CN);
    ud[0x10] = 1u;
    cnt = *(uint32_t *)(g_opt_pie + DST_OFF_ENTITY_PROXY_COUNTER) + 1u;
    *(uint32_t *)(ud + 0x14) = cnt;
    *(uint32_t *)(g_opt_pie + DST_OFF_ENTITY_PROXY_COUNTER) = cnt;
    lua_rawgeti(L, LUA_REGISTRYINDEX, g_ce_mt_ref);
    lua_setmetatable(L, -2);
  }
  ud_idx = lua_gettop(L);

  /* Ents[guid] = pre-sized { Entity = ud } (16 hash slots -> zero rehashes!). */
  lua_rawgeti(L, LUA_REGISTRYINDEX, g_ce_ents_ref);
  lua_createtable(L, 0, 16);
  lua_rawgeti(L, LUA_REGISTRYINDEX, g_ce_ent_str_ref);
  lua_pushvalue(L, ud_idx);
  lua_rawset(L, -3);
  if (guid <= (uint32_t)INT32_MAX) {
    lua_rawseti(L, -2, (int)guid);
  } else {
    lua_pushnumber(L, (lua_Number)guid);
    lua_insert(L, -2);
    lua_rawset(L, -3);
  }
  lua_pop(L, 1); /* pop Ents; leave ud on top */
  return 1;
}
#endif

static int install_opt_spawn_entity_v2(void)
{
  int ok = 0;
#ifndef STARVEJIT_OPT_UNIT_TEST
  /* 54B: SimProxy::CreateEntity (0x1ca160, 6B stolen after endbr64). */
  static const uint8_t p_ce[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x54,0x55,0x48,0x89,0xf5, 0x31,0xf6,0x53,0x48,0x8b,0x07
  };
  static const uint8_t p_em_ce[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x56,0x41,0x55,0x41,0x54,0x55,0x89,0xf5,0x53,0x48,0x89
  };
  void *o_ce = NULL;
  if (opt_verify_bytes(DST_OFF_EM_CREATE_ENTITY, p_em_ce, sizeof(p_em_ce), "em_create_ent") &&
      opt_install_callorig(DST_OFF_SIM_PROXY_CREATE_ENTITY, p_ce, 6,
                           (void *)sj_sim_proxy_create_entity_hook, &o_ce,
                           "sim_proxy_create_entity")) {
    g_orig_sim_proxy_create_entity = (sim_proxy_ce_fn)o_ce;
    ok |= 1;
  }

  /* 54C: 32B cComponentProxy slab pool — verify & patch ALL 5 vtbl[1] del_dtors. */
  {
    static const uintptr_t vtbls[5] = {
      DST_OFF_ENT_COMP_PROXY_VTBL,
      DST_OFF_COMP_PROXY_VTBL_TR,
      DST_OFF_COMP_PROXY_VTBL_ANIM,
      DST_OFF_COMP_PROXY_VTBL_SND,
      DST_OFF_COMP_PROXY_VTBL_PHYS
    };
    static const uintptr_t dtors[5] = {
      DST_OFF_COMP_PROXY_DTOR1_NET,
      DST_OFF_COMP_PROXY_DTOR1_TR,
      DST_OFF_COMP_PROXY_DTOR1_ANIM,
      DST_OFF_COMP_PROXY_DTOR1_SND,
      DST_OFF_COMP_PROXY_DTOR1_PHYS
    };
    static const char *const names[5] = {
      "cproxy_dtor_net", "cproxy_dtor_tr", "cproxy_dtor_anim",
      "cproxy_dtor_snd", "cproxy_dtor_phys"
    };
    int i, all_ok = 1;
    for (i = 0; i < 5; i++) {
      if (!opt_verify_vtable_slot(vtbls[i] + 0x08, dtors[i], names[i])) {
        all_ok = 0;
        break;
      }
    }
    if (all_ok) {
      for (i = 0; i < 5; i++) {
        if (!opt_patch_vtable_slot(vtbls[i] + 0x08, dtors[i],
                                   (void *)sj_cproxy_del_dtor_hook, NULL, names[i])) {
          all_ok = 0;
          break;
        }
      }
      if (all_ok) {
        sj_slab_init(&g_slab_cproxy32, 0x20u, 4096u);
        g_slab_cproxy_active = 1;
        ok |= 2;
      }
    }
  }
#endif
  return ok;
}

static int install_opt_spawn_traceable(int ok_fast_spawn_sim,
                                       int want_postspawn_fast,
                                       int want_lua_wrapper)
{
#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_DIRECT_CFUNC)
  static const uint8_t p_ps_noop[5] = { 0xf3,0x0f,0x1e,0xfa, 0xc3 };
  int mask = 0;
  if (!ok_fast_spawn_sim)
    return 0;
  if (want_postspawn_fast &&
      opt_verify_bytes(DST_OFF_COMP_POSTSPAWN_NOOP, p_ps_noop, sizeof(p_ps_noop),
                       "comp_postspawn_noop")) {
    g_opt_postspawn_fast = 1;
    mask |= 1;
  }
  if (want_lua_wrapper) {
    g_opt_spawn_traceable = 1;
    mask |= 2;
  }
  return mask;
#else
  (void)ok_fast_spawn_sim;
  (void)want_postspawn_fast;
  (void)want_lua_wrapper;
  return 0;
#endif
}

/* =========================================================================
** Track 16B: Env-gated C++ Engine Sub-Zone Profiler (default OFF)
** ========================================================================= */

typedef void (*prof_em_pu_fn)(void *mgr);
typedef void (*prof_em_cs_fn)(void *mgr);
typedef void (*prof_bp_calc_fn)(void *bp, void *dispatcher);
typedef void (*prof_bt_world_dt_fn)(void *world, float dt);
typedef void (*prof_bt_world_fn)(void *world);

static prof_em_pu_fn       g_orig_prof_em_pu = NULL;
static prof_em_cs_fn       g_orig_prof_em_cs = NULL;
static prof_bp_calc_fn     g_orig_prof_bp_calc = NULL;
static prof_bt_world_dt_fn g_orig_prof_bt_pred_c = NULL;
static prof_bt_world_fn    g_orig_prof_bt_calc_isl = NULL;
static prof_bt_world_dt_fn g_orig_prof_bt_integ = NULL;
static prof_bt_world_fn    g_orig_prof_bt_sync_m = NULL;

static void sj_prof_em_post_update_hook(void *mgr)
{
  uint64_t t0, tot;
  memset(&g_prof_empu, 0, sizeof(g_prof_empu));
  g_prof_empu.active = 1;
  t0 = sj_prof_now_ns();
  g_orig_prof_em_pu(mgr);
  tot = sj_prof_now_ns() - t0;
  g_prof_empu.active = 0;
  if (tot >= 400000ULL) {
    uint64_t fl_other = (g_prof_empu.ns_flush >
        (g_prof_empu.ns_postflush + g_prof_empu.ns_add_awake + g_prof_empu.ns_pd_total))
        ? (g_prof_empu.ns_flush -
           (g_prof_empu.ns_postflush + g_prof_empu.ns_add_awake + g_prof_empu.ns_pd_total))
        : 0;
    uint64_t empu_other = (tot > (g_prof_empu.ns_flush + g_prof_empu.ns_pu_comps + g_prof_empu.ns_check_sleep))
        ? (tot - (g_prof_empu.ns_flush + g_prof_empu.ns_pu_comps + g_prof_empu.ns_check_sleep))
        : 0;
    fprintf(stderr,
            "[SJ_PROF_EMPU] tot=%luus flush=%luus(c=%u add=%u rem=%u) puC=%luus(c=%u f=%u top=%x:%luus,%x:%luus) "
            "chkSlp=%luus oth=%luus | "
            "fl_sub: pf=%luus(%u) addAwk=%luus(%u/%u) pd=%luus(k=%u p1=%lu p2=%lu p3=%lu bc=%lu/%u lsr=%lu fr=%lu topFr=%x:%luus) flOth=%luus | "
            "ew(c=%u pre=%u sk=%u def=%u lua=%u skT=%luus) pw(c=%u sk=%u lua=%u skT=%luus)\n",
            (unsigned long)(tot / 1000ULL),
            (unsigned long)(g_prof_empu.ns_flush / 1000ULL),
            g_prof_empu.flush_calls, g_prof_empu.n_add, g_prof_empu.n_rem,
            (unsigned long)(g_prof_empu.ns_pu_comps / 1000ULL),
            g_prof_empu.pu_calls, g_prof_empu.pu_filter_cnt,
            g_prof_empu.pu_top_tid[0], (unsigned long)(g_prof_empu.pu_top_ns[0] / 1000ULL),
            g_prof_empu.pu_top_tid[1], (unsigned long)(g_prof_empu.pu_top_ns[1] / 1000ULL),
            (unsigned long)(g_prof_empu.ns_check_sleep / 1000ULL),
            (unsigned long)(empu_other / 1000ULL),
            (unsigned long)(g_prof_empu.ns_postflush / 1000ULL), g_prof_empu.n_postflush,
            (unsigned long)(g_prof_empu.ns_add_awake / 1000ULL),
            g_prof_empu.n_add_awake_fast, g_prof_empu.n_add_awake,
            (unsigned long)(g_prof_empu.ns_pd_total / 1000ULL),
            g_prof_empu.pd_k,
            (unsigned long)(g_prof_empu.ns_pd_p1 / 1000ULL),
            (unsigned long)(g_prof_empu.ns_pd_p2 / 1000ULL),
            (unsigned long)(g_prof_empu.ns_pd_p3 / 1000ULL),
            (unsigned long)(g_prof_empu.ns_pd_bcast / 1000ULL), g_prof_empu.pd_reps,
            (unsigned long)(g_prof_empu.ns_pd_lsr / 1000ULL),
            (unsigned long)(g_prof_empu.ns_pd_free / 1000ULL),
            g_prof_empu.pd_top_free_tid, (unsigned long)(g_prof_empu.pd_top_free_ns / 1000ULL),
            (unsigned long)(fl_other / 1000ULL),
            g_prof_empu.ew_calls, g_prof_empu.ew_predefer, g_prof_empu.ew_skip,
            g_prof_empu.ew_defer, g_prof_empu.ew_lua,
            (unsigned long)(g_prof_empu.ns_ew_skip / 1000ULL),
            g_prof_empu.pw_calls, g_prof_empu.pw_skip, g_prof_empu.pw_lua,
            (unsigned long)(g_prof_empu.ns_pw_skip / 1000ULL));
  }
}

static void sj_prof_em_check_sleepers_hook(void *mgr)
{
  uint64_t t0 = g_prof_empu.active ? sj_prof_now_ns() : 0;
  g_orig_prof_em_cs(mgr);
  if (t0 != 0)
    g_prof_empu.ns_check_sleep += sj_prof_now_ns() - t0;
}

static void sj_prof_bt_dbvt_calc_pairs_hook(void *bp, void *dispatcher)
{
  uint64_t t0 = g_prof_phys.active ? sj_prof_now_ns() : 0;
  g_orig_prof_bp_calc(bp, dispatcher);
  if (t0 != 0) {
    g_prof_phys.bp_calc_calls++;
    g_prof_phys.ns_bp_calc += sj_prof_now_ns() - t0;
  }
}

static void sj_prof_bt_pred_contacts_hook(void *world, float dt)
{
  uint64_t t0 = g_prof_phys.active ? sj_prof_now_ns() : 0;
  g_orig_prof_bt_pred_c(world, dt);
  if (t0 != 0)
    g_prof_phys.ns_pred_c += sj_prof_now_ns() - t0;
}

static void sj_prof_bt_calc_islands_hook(void *world)
{
  uint64_t t0 = g_prof_phys.active ? sj_prof_now_ns() : 0;
  g_orig_prof_bt_calc_isl(world);
  if (t0 != 0)
    g_prof_phys.ns_calc_isl += sj_prof_now_ns() - t0;
}

static void sj_prof_bt_integ_transforms_hook(void *world, float dt)
{
  uint64_t t0 = g_prof_phys.active ? sj_prof_now_ns() : 0;
  g_orig_prof_bt_integ(world, dt);
  if (t0 != 0)
    g_prof_phys.ns_integ += sj_prof_now_ns() - t0;
}

static void sj_prof_bt_sync_motion_hook(void *world)
{
  uint64_t t0 = g_prof_phys.active ? sj_prof_now_ns() : 0;
  g_orig_prof_bt_sync_m(world);
  if (t0 != 0)
    g_prof_phys.ns_sync_m += sj_prof_now_ns() - t0;
}

static int opt_install_callorig_rel_lea_rsi(uintptr_t rva, const uint8_t *expected,
                                            uintptr_t lea_target_rva,
                                            void *hook_fn, void **out_orig_fn,
                                            const char *name)
{
  /* Exact 13B prologue: endbr64 (4B) + push r14/r15 (2B) + lea disp32(%rip),%rsi (7B) */
  long pagesz = sysconf(_SC_PAGESIZE);
  uint8_t *site = (uint8_t *)(g_opt_pie + rva);
  uintptr_t pstart, pend;
  uint8_t *hook_stub, *orig_stub;
  uintptr_t target = (uintptr_t)hook_fn;
  intptr_t rel_hook, rel_back, rel_lea;
  int32_t rel32_hook, rel32_back, rel32_lea;

  if (!opt_verify_bytes(rva, expected, 13, name))
    return 0;
  hook_stub = opt_tramp_alloc(16);
  orig_stub = opt_tramp_alloc(32);
  if (!hook_stub || !orig_stub) return 0;

  rel_hook = (intptr_t)(hook_stub - (site + 9));
  rel_lea  = (intptr_t)((g_opt_pie + lea_target_rva) - (uintptr_t)(orig_stub + 13));
  rel_back = (intptr_t)((site + 13) - (orig_stub + 18));
  if (rel_hook < INT32_MIN || rel_hook > INT32_MAX ||
      rel_lea  < INT32_MIN || rel_lea  > INT32_MAX ||
      rel_back < INT32_MIN || rel_back > INT32_MAX)
    return 0;

  rel32_hook = (int32_t)rel_hook;
  rel32_lea  = (int32_t)rel_lea;
  rel32_back = (int32_t)rel_back;

  hook_stub[0] = 0xff; hook_stub[1] = 0x25;
  hook_stub[2] = 0x00; hook_stub[3] = 0x00;
  hook_stub[4] = 0x00; hook_stub[5] = 0x00;
  memcpy(hook_stub + 6, &target, sizeof(target));
  hook_stub[14] = 0x90; hook_stub[15] = 0x90;

  memset(orig_stub, 0x90, 32);
  memcpy(orig_stub, expected, 13);
  memcpy(orig_stub + 9, &rel32_lea, sizeof(rel32_lea));
  orig_stub[13] = 0xe9;
  memcpy(orig_stub + 14, &rel32_back, sizeof(rel32_back));

  *out_orig_fn = (void *)orig_stub;

  pstart = ((uintptr_t)site) & ~((uintptr_t)pagesz - 1);
  pend = (((uintptr_t)site + 13) + (uintptr_t)pagesz - 1) & ~((uintptr_t)pagesz - 1);
  if (mprotect((void *)pstart, pend - pstart,
               PROT_READ | PROT_WRITE | PROT_EXEC) != 0)
    return 0;

  site[4] = 0xe9;
  memcpy(site + 5, &rel32_hook, sizeof(rel32_hook));
  site[9] = 0x90; site[10] = 0x90; site[11] = 0x90; site[12] = 0x90;
  mprotect((void *)pstart, pend - pstart, PROT_READ | PROT_EXEC);
  return 1;
}

static int install_opt_profile_cpp(void)
{
  static const uint8_t p_empu[13] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x56, 0x48,0x8d,0x35,0x0b,0xf4,0x28,0x00
  };
  static const uint8_t p_cs[13] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57, 0x48,0x8d,0x35,0x0e,0x2b,0x29,0x00
  };
  static const uint8_t p_bp[12] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54
  };
  static const uint8_t p_pred_c[10] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x41,0x56,0x41,0x55
  };
  static const uint8_t p_calc_isl[9] = {
    0xf3,0x0f,0x1e,0xfa, 0x55,0x48,0x89,0xfd,0x53
  };
  static const uint8_t p_integ[11] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x49,0x89,0xff,0x41,0x56
  };
  static const uint8_t p_sync_m[9] = {
    0xf3,0x0f,0x1e,0xfa, 0x55,0x53,0x48,0x89,0xfb
  };
  void *o_empu = NULL, *o_cs = NULL, *o_bp = NULL;
  void *o_pred_c = NULL, *o_calc_isl = NULL, *o_integ = NULL, *o_sync_m = NULL;
  int ok = 0;

  if (opt_install_callorig_rel_lea_rsi(DST_OFF_EM_POST_UPDATE, p_empu, 0x4497a8UL,
                                       (void *)sj_prof_em_post_update_hook, &o_empu,
                                       "prof_em_pu")) {
    g_orig_prof_em_pu = (prof_em_pu_fn)o_empu;
    ok |= 1;
  }
  if (opt_install_callorig_rel_lea_rsi(DST_OFF_EM_CHECK_SLEEPERS, p_cs, 0x4496bbUL,
                                       (void *)sj_prof_em_check_sleepers_hook, &o_cs,
                                       "prof_em_cs")) {
    g_orig_prof_em_cs = (prof_em_cs_fn)o_cs;
    ok |= 2;
  }
  if (opt_install_callorig(DST_OFF_BT_DBVT_CALC_PAIRS, p_bp, 8,
                           (void *)sj_prof_bt_dbvt_calc_pairs_hook, &o_bp, "prof_bp_calc")) {
    g_orig_prof_bp_calc = (prof_bp_calc_fn)o_bp;
    ok |= 4;
  }
  if (opt_install_callorig(DST_OFF_BT_PRED_CONTACTS, p_pred_c, 6,
                           (void *)sj_prof_bt_pred_contacts_hook, &o_pred_c, "prof_bt_pred_c")) {
    g_orig_prof_bt_pred_c = (prof_bt_world_dt_fn)o_pred_c;
    ok |= 8;
  }
  if (opt_install_callorig(DST_OFF_BT_CALC_ISLANDS, p_calc_isl, 5,
                           (void *)sj_prof_bt_calc_islands_hook, &o_calc_isl, "prof_bt_calc_isl")) {
    g_orig_prof_bt_calc_isl = (prof_bt_world_fn)o_calc_isl;
    ok |= 16;
  }
  if (opt_install_callorig(DST_OFF_BT_INTEG_TRANSFORMS, p_integ, 7,
                           (void *)sj_prof_bt_integ_transforms_hook, &o_integ, "prof_bt_integ")) {
    g_orig_prof_bt_integ = (prof_bt_world_dt_fn)o_integ;
    ok |= 32;
  }
  if (!g_bt_sync_motion_hooked &&
      opt_install_callorig(DST_OFF_BT_SYNC_MOTION, p_sync_m, 5,
                           (void *)sj_prof_bt_sync_motion_hook, &o_sync_m, "prof_bt_sync_m")) {
    g_orig_prof_bt_sync_m = (prof_bt_world_fn)o_sync_m;
    ok |= 64;
  }
  return ok;
}

/* =========================================================================
** Entrypoint
** ========================================================================= */

void sj_dst_opt_linux_init(uintptr_t pie_base)
{
  int en_qt, en_mat4, en_contact, en_pu, en_bullet, en_sh, en_guid, en_vismask;
  int en_netvar, en_tilechunk, en_anim, en_direct, en_direct_r8;
  int en_fixed_pace, en_ref_int, en_awake, en_find_ent, en_phys_defer;
  int en_phys_wake_skip, en_wake_pace, en_bullet_narrow, en_transform_mat;
  int en_tag_bs, en_comp_res;
  int en_netvar_pool, en_event_wake_skip, en_spawn_bullet;
  int en_cnode_idx, en_netid_mgr, en_netvar_evfast, en_fast_scenenode;
  int en_wake_heavy_defer, en_fast_addnet, en_fast_spawn_sim;
  int en_evfast_sg, en_empu_headless, en_netvar_slab_db, en_anim_tag_addcomp;
  int en_postspawn_fast, en_spawn_traceable;
  int en_bullet_mt, en_checksleepers, en_autoconstruct;
  int en_flush_fast, en_bullet_mt_v2, en_addtag_fast, en_spawn_c_direct;
  int en_empu_v2, en_emwu_fast, en_nv_direct_v2, en_spawn_entity_v2, en_bullet_mt_v3;
  int en_net_wall_fast, en_empu_v3, en_anim_rgba_dedup, en_bullet_solver_mt;
  int en_emwu_v2, en_empu_v4, en_bullet_v4;
  int budget, wake_budget, bt_iters, wake_heavy_ms, wake_drain_cap_ms;
  int bt_mt_threads, bt_mt_min_pairs, bt_max_substeps;
  int ok_qt = 0, ok_mat4 = 0, ok_contact = 0, ok_pu = 0;
  int ok_bullet = 0, ok_bullet_def = 0, ok_sh = 0, ok_guid = 0;
  int ok_vismask = 0, ok_pacing = 0;
  int ok_netvar = 0, ok_tilechunk = 0, ok_anim = 0, ok_direct = 0, ok_anim_col = 0;
  int ok_fixed_pace = 0, ok_ref_int = 0, ok_awake = 0, ok_find_ent = 0, ok_phys_defer = 0;
  int ok_phys_wake_skip = 0, ok_wake_pace = 0, ok_bullet_narrow = 0;
  int ok_transform_mat = 0, ok_tag_bs = 0, ok_comp_res = 0;
  int ok_netvar_pool = 0, ok_event_wake_skip = 0, ok_spawn_bullet = 0;
  int ok_cnode_idx = 0, ok_netid_mgr = 0, ok_fast_scenenode = 0;
  int ok_wake_heavy_defer = 0, ok_fast_addnet = 0, ok_fast_spawn_sim = 0;
  int ok_empu_headless = 0, ok_netvar_slab_db = 0, ok_anim_tag_addcomp = 0, ok_spawn_traceable = 0;
  int ok_bullet_mt = 0, ok_checksleepers = 0, ok_autoconstruct = 0;
  int ok_flush_fast = 0, ok_bt_subcap = 0;
  int ok_rm3_deref = 0, ok_spawn_entity_v2 = 0;
  char summary[2048];
  size_t pos = 0;

  if (!pie_base) return;
  if (!env_enabled_default_on("STARVEJIT_DST_ENGINE_OPT")) {
    fprintf(stderr, "[StarveJIT] Engine opts (Linux Server): disabled via STARVEJIT_DST_ENGINE_OPT=0\n");
    return;
  }

  g_opt_pie = pie_base;
  g_opt_tramp = opt_alloc_near_trampoline(pie_base + 0x200000UL, 32768);
  if (!g_opt_tramp) {
    fprintf(stderr, "[StarveJIT] Engine opts skipped: failed to mmap near trampoline\n");
    return;
  }

  en_qt               = env_enabled_default_on("STARVEJIT_DST_QUADTREE_OPT");
  en_mat4             = env_enabled_default_on("STARVEJIT_DST_MAT4_OPT");
  en_contact          = env_enabled_default_on("STARVEJIT_DST_CONTACT_OPT");
  en_pu               = env_enabled_default_on("STARVEJIT_DST_POSTUPDATE_OPT");
  en_bullet           = env_enabled_default_on("STARVEJIT_DST_BULLET_OPT");
  en_sh               = env_enabled_default_on("STARVEJIT_DST_SPATIALHASH_OPT");
  en_guid             = env_enabled_default_on("STARVEJIT_DST_GUID_OPT");
  en_vismask          = env_enabled_default_on("STARVEJIT_DST_VISMASK_OPT");
  en_netvar           = env_enabled_default_on("STARVEJIT_DST_NETVAR_OPT");
  en_tilechunk        = env_enabled_default_on("STARVEJIT_DST_TILECHUNK_OPT");
  en_anim             = env_enabled_default_on("STARVEJIT_DST_ANIM_OPT");
  en_direct           = env_enabled_default_on("STARVEJIT_DST_DIRECT_BRIDGE");
  en_direct_r8        = env_enabled_default_on("STARVEJIT_DST_OPT_DIRECT_BRIDGE_R8");
  en_fixed_pace       = env_enabled_default_on("STARVEJIT_DST_OPT_FIXEDUPDATE_PACE");
  en_ref_int          = env_enabled_default_on("STARVEJIT_DST_OPT_REF_INTERNAL");
  en_awake            = env_enabled_default_on("STARVEJIT_DST_OPT_AWAKE_INDEX");
  en_find_ent         = env_enabled_default_on("STARVEJIT_DST_OPT_FIND_ENTITIES");
  en_phys_defer       = env_enabled_default_on("STARVEJIT_DST_OPT_PHYS_DEFER");
  en_phys_wake_skip   = env_enabled_default_on("STARVEJIT_DST_OPT_PHYS_WAKE_SKIP");
  en_wake_pace        = env_enabled_default_on("STARVEJIT_DST_OPT_WAKE_PACE");
  en_bullet_narrow    = env_enabled_default_on("STARVEJIT_DST_OPT_BULLET_NARROW");
  en_transform_mat    = env_enabled_default_on("STARVEJIT_DST_OPT_TRANSFORM_MAT");
  en_tag_bs           = env_enabled_default_on("STARVEJIT_DST_OPT_TAG_BITSTREAM");
  en_comp_res         = env_enabled_default_on("STARVEJIT_DST_OPT_COMP_RESERVE");
  en_netvar_pool      = env_enabled_default_on("STARVEJIT_DST_OPT_NETVAR_POOL");
  en_event_wake_skip  = env_enabled_default_on("STARVEJIT_DST_OPT_EVENT_WAKE_SKIP");
  en_spawn_bullet     = env_enabled_default_on("STARVEJIT_DST_OPT_SPAWN_BULLET");
  en_cnode_idx        = env_enabled_default_on("STARVEJIT_DST_OPT_CNODE_INDEX");
  en_netid_mgr        = env_enabled_default_on("STARVEJIT_DST_OPT_NETID_MGR");
  en_netvar_evfast    = env_enabled_default_on("STARVEJIT_DST_OPT_NETVAR_EVFAST");
  en_fast_scenenode   = env_enabled_default_on("STARVEJIT_DST_OPT_FAST_SCENENODE");
  en_wake_heavy_defer = env_enabled_default_on("STARVEJIT_DST_OPT_WAKE_HEAVY_DEFER");
  en_fast_addnet      = env_enabled_default_on("STARVEJIT_DST_OPT_FAST_ADDNET");
  en_fast_spawn_sim   = env_enabled_default_on("STARVEJIT_DST_OPT_FAST_SPAWN_SIM");
  en_evfast_sg        = env_opt_enabled("STARVEJIT_DST_OPT_NETVAR_EVFAST_SG", "STARVEJIT_NO_OPT37");
  en_empu_headless    = env_opt_enabled("STARVEJIT_DST_OPT_EMPU_HEADLESS",    "STARVEJIT_NO_OPT38");
  en_netvar_slab_db   = env_opt_enabled("STARVEJIT_DST_OPT_NETVAR_SLAB_DB",   "STARVEJIT_NO_OPT39");
  en_anim_tag_addcomp = env_opt_enabled("STARVEJIT_DST_OPT_ANIM_TAG_ADDCOMP", "STARVEJIT_NO_OPT40");
  /* Opt 41 default fix: keep C++ PostSpawn fast-path ON by default; make Lua
     SpawnPrefab wrapper opt-in (0 unless STARVEJIT_DST_OPT_SPAWN_TRACEABLE=1). */
  en_postspawn_fast   = env_opt_enabled("STARVEJIT_DST_OPT_POSTSPAWN_FAST",   "STARVEJIT_NO_OPT41");
  en_spawn_traceable  = (env_int_default("STARVEJIT_DST_OPT_SPAWN_TRACEABLE", 0) != 0 &&
                         env_int_default("STARVEJIT_NO_OPT41", 0) == 0);
  /* Round 10 (Opts 42-45) */
  en_bullet_mt        = env_opt_enabled("STARVEJIT_DST_OPT_BULLET_MT",        "STARVEJIT_NO_OPT42");
  en_checksleepers    = env_opt_enabled("STARVEJIT_DST_OPT_CHECKSLEEPERS",    "STARVEJIT_NO_OPT44");
  en_autoconstruct    = env_opt_enabled("STARVEJIT_DST_OPT_AUTOCONSTRUCT",    "STARVEJIT_NO_OPT45");
  /* Round 11 (Opts 46-50) */
  en_flush_fast       = env_opt_enabled("STARVEJIT_DST_OPT_FLUSH_FAST",       "STARVEJIT_NO_OPT46");
  en_bullet_mt_v2     = env_opt_enabled("STARVEJIT_DST_OPT_BULLET_MT_V2",     "STARVEJIT_NO_OPT48");
  en_addtag_fast      = env_opt_enabled("STARVEJIT_DST_OPT_ADDTAG_FAST",      "STARVEJIT_NO_OPT49");
  en_spawn_c_direct   = env_opt_enabled("STARVEJIT_DST_OPT_SPAWN_C_DIRECT",   "STARVEJIT_NO_OPT50");
  /* Round 12 (Opts 51-55) */
  en_empu_v2          = env_opt_enabled("STARVEJIT_DST_OPT_EMPU_V2",          "STARVEJIT_NO_OPT51");
  en_emwu_fast        = env_opt_enabled("STARVEJIT_DST_OPT_EMWU_FAST",        "STARVEJIT_NO_OPT52");
  en_nv_direct_v2     = env_opt_enabled("STARVEJIT_DST_OPT_NV_DIRECT_V2",     "STARVEJIT_NO_OPT53");
  en_spawn_entity_v2  = env_opt_enabled("STARVEJIT_DST_OPT_SPAWN_ENTITY_V2",  "STARVEJIT_NO_OPT54");
  en_bullet_mt_v3     = env_opt_enabled("STARVEJIT_DST_OPT_BULLET_MT_V3",     "STARVEJIT_NO_OPT55");
  /* Round 13 (Opts 56, 57, 58, 55D) */
  en_net_wall_fast    = env_opt_enabled("STARVEJIT_DST_OPT_NET_WALL_FAST",    "STARVEJIT_NO_OPT56");
  en_empu_v3          = env_opt_enabled("STARVEJIT_DST_OPT_EMPU_V3",          "STARVEJIT_NO_OPT57");
  en_anim_rgba_dedup  = env_opt_enabled("STARVEJIT_DST_OPT_ANIM_RGBA_DEDUP",  "STARVEJIT_NO_OPT58");
  en_bullet_solver_mt = env_opt_enabled("STARVEJIT_DST_OPT_BULLET_SOLVER_MT", "STARVEJIT_NO_OPT55D");
  /* Round 16 (Opts 59A, 59B, 59C) */
  en_emwu_v2          = env_opt_enabled("STARVEJIT_DST_OPT_EMWU_V2",          "STARVEJIT_NO_OPT59A");
  en_empu_v4          = env_opt_enabled("STARVEJIT_DST_OPT_EMPU_V4",          "STARVEJIT_NO_OPT59B");
  en_bullet_v4        = env_opt_enabled("STARVEJIT_DST_OPT_BULLET_V4",        "STARVEJIT_NO_OPT59C");
  /* Opt 45C: smart default replica pacing budget = 256 when Opt 45 enabled. */
  budget              = env_int_default("STARVEJIT_DST_SERVER_REPLICA_BUDGET",
                                        en_autoconstruct ? 256 : 0);
  wake_budget         = env_int_default("STARVEJIT_DST_OPT_WAKE_BUDGET", SJ_WAKE_BUDGET_DEFAULT);
  /* Opt 42A: default 0 keeps stock DST m_numIterations = 4 (was 6). */
  bt_iters            = env_int_default("STARVEJIT_DST_OPT_BT_ITERS", 0);
  bt_mt_threads       = env_int_default("STARVEJIT_DST_OPT_BULLET_THREADS", 4);
  bt_mt_min_pairs     = env_int_default("STARVEJIT_DST_OPT_BULLET_MT_MIN_PAIRS",
                                        en_bullet_mt_v2 ? 64 : 192);
  bt_max_substeps     = env_int_default("STARVEJIT_DST_OPT_BT_MAX_SUBSTEPS",
                                        en_bullet_mt_v2 ? 1 : 0);
  wake_heavy_ms       = env_int_default("STARVEJIT_DST_OPT_WAKE_HEAVY_MS", SJ_WAKE_HEAVY_MS_DEFAULT);
  wake_drain_cap_ms   = env_int_default("STARVEJIT_DST_OPT_WAKE_DRAIN_CAP_MS", SJ_WAKE_DRAIN_CAP_MS_DEFAULT);

  g_opt_netvar_evfast = en_netvar_evfast;
  g_opt_netvar_evfast_sg = en_evfast_sg;
  g_opt_flush_fast = en_flush_fast;
  g_opt_addtag_fast = en_addtag_fast;
  g_opt_spawn_c_direct = en_spawn_c_direct;
  g_opt_empu_v2 = en_empu_v2;
  g_opt_emwu_fast = en_emwu_fast;
  g_opt_nv_direct_v2 = en_nv_direct_v2;
  g_opt_spawn_entity_v2 = en_spawn_entity_v2;
  g_opt_bullet_mt_v3 = en_bullet_mt_v3;
  g_opt_net_wall_fast = en_net_wall_fast;
  g_opt_empu_v3 = en_empu_v3;
  g_opt_anim_rgba_dedup = en_anim_rgba_dedup;
  g_opt_bullet_solver_mt = en_bullet_solver_mt;
  g_opt_emwu_v2 = en_emwu_v2;
  g_opt_empu_v4 = en_empu_v4;
  g_opt_bullet_v4 = en_bullet_v4;
  g_opt_profile_cpp = (env_int_default("STARVEJIT_DST_OPT_PROFILE_CPP", 0) != 0) ? 1 : 0;
  g_direct_bridge_r8_on = en_direct_r8;
#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_DIRECT_CFUNC)
  g_direct_bridge_r9_on = (en_netvar_slab_db || en_anim_tag_addcomp ||
                           en_postspawn_fast || en_spawn_traceable) ? 1 : 0;
#endif

  if (en_qt)               ok_qt               = install_opt_quadtree();
  if (en_mat4)             ok_mat4             = install_opt_mat4();
  if (en_contact)          ok_contact          = install_opt_contact();
  if (en_pu)               ok_pu               = install_opt_postupdate();
  if (en_empu_headless)    ok_empu_headless    = install_opt_empu_headless(ok_pu);
  if (en_bullet)           ok_bullet           = install_opt_bullet(&ok_bullet_def);
  if (en_sh)               ok_sh               = install_opt_spatialhash();
  if (en_guid)             ok_guid             = install_opt_guid();
  if (en_vismask || budget > 0)
    install_opt_vismask_and_pacing(en_vismask, budget, &ok_vismask, &ok_pacing);
  if (en_autoconstruct)    ok_autoconstruct    = install_opt_autoconstruct();
  if (en_netvar)           ok_netvar           = install_opt_netvar();
  g_opt_netvar_on = ok_netvar;
  if (en_tilechunk)        ok_tilechunk        = install_opt_tilechunk();
  if (en_anim)             ok_anim             = install_opt_anim();
  if (en_fixed_pace)       ok_fixed_pace       = install_opt_fixed_update();
  if (en_ref_int)          ok_ref_int          = install_opt_ref_internal();
  if (en_awake)            ok_awake            = install_opt_awake_index();
  if (en_flush_fast)       ok_flush_fast       = install_opt_flush_fast();
  if (en_empu_v2 || en_empu_v3) ok_rm3_deref = install_opt_rm3_deref();
  if (en_find_ent)         ok_find_ent         = install_opt_find_entities();
  if (en_checksleepers)    ok_checksleepers    = install_opt_checksleepers();
  if (en_phys_defer)       ok_phys_defer       = install_opt_phys_defer();
  if (en_phys_wake_skip)   ok_phys_wake_skip   = install_opt_phys_wake_skip();
  if (en_wake_pace)        ok_wake_pace        = install_opt_wake_pace(wake_budget);
  if (en_bullet_narrow)    ok_bullet_narrow    = install_opt_bullet_narrow();
  if (en_bullet_mt)        ok_bullet_mt        = install_opt_bullet_mt(ok_bullet_narrow, bt_mt_threads, bt_mt_min_pairs);
  if (en_bullet_mt_v2)     ok_bt_subcap        = install_opt_bullet_substep_cap(bt_max_substeps);
  if (en_transform_mat)    ok_transform_mat    = install_opt_transform_mat();
  if (en_tag_bs)           ok_tag_bs           = install_opt_tag_bitstream();
  if (en_comp_res)         ok_comp_res         = install_opt_comp_reserve();
  if (en_netvar_pool)      ok_netvar_pool      = install_opt_netvar_pool();
  if (en_netvar_slab_db)   ok_netvar_slab_db   = install_opt_netvar_slab_db(ok_netvar);
  if (en_event_wake_skip)  ok_event_wake_skip  = install_opt_event_wake_skip();
  if (en_spawn_bullet)     ok_spawn_bullet     = install_opt_spawn_bullet(ok_bullet_narrow, bt_iters);
  if (en_cnode_idx)        ok_cnode_idx        = install_opt_cnode_index();
  if (en_netid_mgr)        ok_netid_mgr        = install_opt_netid_mgr();
  if (en_fast_scenenode)   ok_fast_scenenode   = install_opt_fast_scenenode();
  if (en_wake_heavy_defer) ok_wake_heavy_defer = install_opt_wake_heavy_defer(ok_wake_pace, wake_heavy_ms, wake_drain_cap_ms);
  if (en_fast_addnet)      ok_fast_addnet      = install_opt_fast_addnet(ok_vismask, ok_netvar);
  if (en_anim_tag_addcomp) ok_anim_tag_addcomp = install_opt_anim_tag_addcomp();
  if (en_fast_spawn_sim)   ok_fast_spawn_sim   = install_opt_fast_spawn_sim();
  if (en_spawn_entity_v2)  ok_spawn_entity_v2  = install_opt_spawn_entity_v2();
  if (en_postspawn_fast || en_spawn_traceable)
    ok_spawn_traceable = install_opt_spawn_traceable(ok_fast_spawn_sim, en_postspawn_fast, en_spawn_traceable);
  if (en_direct && en_direct_r8) ok_anim_col   = install_opt_anim_colour_fast();
  if (en_direct)           ok_direct           = verify_opt_direct_bridge(en_direct_r8,
                                                     (en_netvar_slab_db || en_anim_tag_addcomp ||
                                                      en_postspawn_fast || en_spawn_traceable) ? 1 : 0);
  g_direct_bridge_ready = (ok_direct > 0) ? 1 : 0;
  g_direct_bridge_count = ok_direct;
  if (g_opt_profile_cpp)
    (void)install_opt_profile_cpp();

  /* Seal trampoline island as strictly RX (W^X). */
  mprotect(g_opt_tramp, g_opt_tramp_cap, PROT_READ | PROT_EXEC);

  summary[0] = '\0';
#define APPEND_OPT(cond, label) do { \
    if ((cond) && pos + 32 < sizeof(summary)) { \
      pos += (size_t)snprintf(summary + pos, sizeof(summary) - pos, \
                              "%s%s", pos ? " " : "", (label)); \
    } \
  } while (0)

  APPEND_OPT(ok_qt, "quadtree");
  APPEND_OPT(ok_mat4, "mat4-sse2");
  APPEND_OPT(ok_contact, "contact-flag");
  APPEND_OPT(ok_pu, "postupdate");
  APPEND_OPT(ok_empu_headless, "empu-headless");
  APPEND_OPT(ok_bullet && ok_bullet_def, "bullet+defer");
  APPEND_OPT(ok_bullet && !ok_bullet_def, "bullet");
  APPEND_OPT(ok_sh, "spatialhash");
  APPEND_OPT(ok_guid, "guid-interp");
  APPEND_OPT(ok_vismask, "vismask-lazy");
  APPEND_OPT(ok_autoconstruct, "autoconstruct-fast");
  APPEND_OPT(ok_netvar && en_netvar_evfast && en_evfast_sg, "netvar-evfast+sg");
  APPEND_OPT(ok_netvar && en_netvar_evfast && !en_evfast_sg, "netvar-evfast");
  APPEND_OPT(ok_netvar && !en_netvar_evfast, "netvar-bitset");
  APPEND_OPT(ok_tilechunk, "tilechunk");
  APPEND_OPT(ok_anim, "anim-noop");
  APPEND_OPT(ok_fixed_pace, "fixedupd-pace");
  APPEND_OPT(ok_ref_int, "rm3-ref-o1");
  APPEND_OPT(ok_awake, "awake-o1");
  APPEND_OPT(ok_flush_fast, "flush-fast");
  APPEND_OPT(en_empu_v2 && ok_rm3_deref, "empu-v2+rm3-deref");
  APPEND_OPT(en_empu_v2 && !ok_rm3_deref, "empu-v2");
  APPEND_OPT(en_emwu_fast && ok_netvar, "emwu-fast");
  APPEND_OPT(en_nv_direct_v2 && ok_netvar_slab_db, "nv-direct-v2");
  APPEND_OPT(ok_spawn_entity_v2, "spawn-ent-v2");
  APPEND_OPT(en_bullet_mt_v3 && (ok_bullet_mt & 4), "bullet-mt-v3");
  APPEND_OPT(en_net_wall_fast && ok_netvar, "net-wall-fast");
  APPEND_OPT(en_empu_v3 && ok_flush_fast && g_rm3_bcast_hooked, "empu-v3+rm3-bcast");
  APPEND_OPT(en_empu_v3 && ok_flush_fast && !g_rm3_bcast_hooked, "empu-v3");
  APPEND_OPT(en_anim_rgba_dedup && ok_anim_col, "anim-rgba-dedup");
  APPEND_OPT(en_bullet_solver_mt && (ok_bullet_mt & 8), "bullet-solver-mt");
  APPEND_OPT(en_emwu_v2 && ok_netvar, "emwu-v2");
  APPEND_OPT(en_empu_v4 && ok_flush_fast, "empu-v4");
  APPEND_OPT(en_bullet_v4 && ok_bullet, "bullet-v4");
  APPEND_OPT(g_opt_profile_cpp, "profile-cpp");
  APPEND_OPT(ok_find_ent, "findent-gather");
  APPEND_OPT(ok_checksleepers, "checksleepers-fast");
  APPEND_OPT(ok_phys_defer, "phys-defer");
  APPEND_OPT(ok_phys_wake_skip, "phys-wakeskip");
  APPEND_OPT(ok_wake_pace, "wake-pace");
  APPEND_OPT(ok_bullet_narrow, "bullet-narrow");
  if (ok_bullet_mt && pos + 32 < sizeof(summary)) {
    pos += (size_t)snprintf(summary + pos, sizeof(summary) - pos,
                            "%sbullet-mt=%d", pos ? " " : "",
                            sj_bt_pool_num_threads(g_bt_mt_pool));
  }
  if (ok_bt_subcap && pos + 32 < sizeof(summary)) {
    pos += (size_t)snprintf(summary + pos, sizeof(summary) - pos,
                            "%sbt-subcap=%d", pos ? " " : "",
                            g_opt_bt_max_substeps);
  }
  APPEND_OPT(en_addtag_fast && ok_direct > 0, "addtag-fast");
  APPEND_OPT(en_spawn_c_direct && ok_direct > 0, "spawn-c-direct");
  APPEND_OPT(ok_transform_mat, "transform-trs");
  APPEND_OPT(ok_tag_bs, "tag+bitstream");
  APPEND_OPT(ok_comp_res, "comp-res8");
  APPEND_OPT(ok_netvar_pool, "netvar-fast");
  APPEND_OPT(ok_netvar_slab_db, "netvar-slab-db");
  APPEND_OPT(ok_event_wake_skip, "evwake-skip");
  APPEND_OPT(ok_spawn_bullet, "spawn-bullet");
  APPEND_OPT(ok_cnode_idx, "cnode-o1");
  APPEND_OPT(ok_netid_mgr, "netid-o1");
  APPEND_OPT(ok_fast_scenenode, "scenenode-fast");
  APPEND_OPT(ok_wake_heavy_defer, "wake-heavy-defer");
  APPEND_OPT(ok_fast_addnet, "addnet-fast");
  APPEND_OPT(ok_anim_tag_addcomp, "anim-tag-addcomp");
  APPEND_OPT(ok_fast_spawn_sim, "spawn-sim-fast");
  APPEND_OPT((ok_spawn_traceable & 2) != 0, "spawn-traceable");
  APPEND_OPT((ok_spawn_traceable & 3) == 1, "postspawn-fast");
  APPEND_OPT(ok_anim_col, "anim-col-fast");
  if (pos + 32 < sizeof(summary)) {
    pos += (size_t)snprintf(summary + pos, sizeof(summary) - pos,
                            "%sdirect-bridge=%d", pos ? " " : "",
                            ok_direct);
  }
  if (pos + 32 < sizeof(summary)) {
    pos += (size_t)snprintf(summary + pos, sizeof(summary) - pos,
                            "%sreplica-pace=%d", pos ? " " : "",
                            ok_pacing ? budget : 0);
  }
#undef APPEND_OPT

  fprintf(stderr, "[StarveJIT] Engine opts (Linux Server 765779): %s\n",
          pos ? summary : "none");
}
