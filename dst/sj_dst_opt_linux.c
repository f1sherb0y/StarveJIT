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
**
** Every hook verifies exact Build-765779 prologue bytes or vtable slots
** before patching. Zero network protocol changes. Zero Lua edits.
*/

#define _GNU_SOURCE
#include <ctype.h>
#include <emmintrin.h>
#include <float.h>
#include <math.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <xmmintrin.h>

#include "sj_dst_opt_linux.h"
#ifndef STARVEJIT_OPT_UNIT_TEST
#include "luajit.h"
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

/* =========================================================================
** Shared state & detour / patch infrastructure
** ========================================================================= */

static uintptr_t g_opt_pie = 0;
static uint8_t *g_opt_tramp = NULL;
static size_t g_opt_tramp_used = 0;
static size_t g_opt_tramp_cap = 0;

static int env_enabled_default_on(const char *name)
{
  const char *v = getenv(name);
  if (!v || !v[0]) return 1;
  return strcmp(v, "0") != 0;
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

static void sj_post_update_components(void *mgr, const SjPtrVec *filter)
{
  typedef void (*post_update_fn)(void *comp);
  uint8_t *m = (uint8_t *)mgr;
  void *noop_fn = (void *)(g_opt_pie + DST_OFF_COMP_NOOP_PU);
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

  for (; pool_it != *(void ***)(m + 0x80); pool_it++) {
    uint8_t *pool = (uint8_t *)(*pool_it);
    void **it, **end;
    if (pool[0x40] != 0) {
      it = *(void ***)(pool + 0x20);
      end = *(void ***)(pool + 0x28);
    } else {
      it = *(void ***)(pool + 0x08);
      end = *(void ***)(pool + 0x10);
    }

    for (; it != end; it++) {
      uint8_t *comp = (uint8_t *)(*it);
      void *const *vtbl = *(void *const *const *)comp;
      void *fn = vtbl[5]; /* +0x28: Component::PostUpdate */

      /* Check noop Component::PostUpdate FIRST: skips 80%+ of components
         without touching the filter hash table at all. */
      if (fn == noop_fn) continue;

      if (filter) {
        uintptr_t ent = *(const uintptr_t *)(comp + 0x18);
        int found = 0;
        if (fcnt <= 4) {
          size_t k;
          for (k = 0; k < fcnt; k++) {
            if ((uintptr_t)fbegin[k] == ent) {
              found = 1;
              break;
            }
          }
        } else if (ht) {
          if (ent == 0) {
            found = has_null;
          } else {
            size_t idx = sj_ptr_hash_idx(ent, ht_mask);
            while (ht[idx] != 0) {
              if (ht[idx] == ent) {
                found = 1;
                break;
              }
              idx = (idx + 1) & ht_mask;
            }
          }
        } else {
          /* OOM fallback: linear scan */
          void **p;
          for (p = fbegin; p != fend; p++) {
            if ((uintptr_t)(*p) == ent) {
              found = 1;
              break;
            }
          }
        }
        if (!found) continue;
      }

      ((post_update_fn)fn)(comp);

      /* Guard against hypothetical filter vector mutation inside PostUpdate. */
      if (filter && (filter->begin != fbegin || filter->end != fend)) {
        sj_postupdate_build_filter(filter, stack_ht, 4096,
                                   &ht, &ht_mask, &ht_heap, &has_null,
                                   &fbegin, &fend, &fcnt);
        if (fcnt == 0) break;
      }
    }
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

static void sj_em_flush_pending_hook(void *mgr, void *out_spawned)
{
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
  g_orig_em_flush(mgr, out_spawned);
}

static void sj_em_dtor_hook(void *mgr)
{
  if (g_sh_cache)
    memset(g_sh_cache, 0, SJ_SH_CACHE_SIZE * sizeof(SjShCacheEntry));
  sj_awake_on_em_destroy(mgr);
  sj_wake_on_em_destroy(mgr);
  g_orig_em_dtor(mgr);
}

static void sj_em_del_dtor_hook(void *mgr)
{
  if (g_sh_cache)
    memset(g_sh_cache, 0, SJ_SH_CACHE_SIZE * sizeof(SjShCacheEntry));
  sj_awake_on_em_destroy(mgr);
  sj_wake_on_em_destroy(mgr);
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
  sj_awake_on_em_clear(mgr);
  sj_wake_on_em_clear(mgr);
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

static void *sj_get_entity_by_guid(void *mgr, uint32_t guid)
{
  const uint8_t *m = (const uint8_t *)mgr;
  uint8_t *const *b1 = *(uint8_t *const *const *)(m + 0xa8);
  uint8_t *const *e1 = *(uint8_t *const *const *)(m + 0xb0);
  void *res = sj_search_entity_vec(b1, e1, guid);
  if (res) return res;
  uint8_t *const *b2 = *(uint8_t *const *const *)(m + 0xd8);
  uint8_t *const *e2 = *(uint8_t *const *const *)(m + 0xe0);
  return sj_search_entity_vec(b2, e2, guid);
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

typedef struct SjOrderedPair {
  void *key;
  void *val;
} SjOrderedPair;

typedef struct SjRmSet {
  uintptr_t *slots; /* 0 = empty, 1 = tombstone, else Replica3* */
  size_t cap;
  size_t size;
  size_t used;
} SjRmSet;

typedef void (*ol_insert_fn)(void *list, void **key_ptr, void **val_ptr);
typedef uint8_t (*ol_remove_key_fn)(void *list, void **key_ptr);
typedef void (*ol_clear_fn)(void *list, uint8_t do_not_dealloc, const char *file, uint32_t line);
typedef void *(*op_new_arr_fn)(size_t bytes);
typedef void *(*nm_find_client_fn)(void *nm, void *sys_addr);
typedef void (*rm_dtor_fn)(void *rm);
typedef void (*query_rep_list_fn)(void *conn, void *out_construct, void *out_destroy);

static int g_opt_vismask_on = 0;
static int g_opt_replica_budget = 0;
static int g_in_query_replica_list = 0;
static int g_construct_budget = 0;

static void *g_rm_ptr = NULL;
static uint64_t g_rm_active_slots = 0;
static SjRmSet g_rm_set = { NULL, 0, 0, 0 };

static rm_dtor_fn        g_orig_rm_dtor         = NULL;
static rm_dtor_fn        g_orig_rm_del_dtor     = NULL;
static query_rep_list_fn g_orig_query_rep_list  = NULL;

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

  /* Reset slot's pending list cleanly before bulk population. */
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

static void sj_rm_update_vis_mask(void *rm, void *replica,
                                  uint64_t hidden_mask, uint64_t changed_mask)
{
  ol_insert_fn ol_ins = (ol_insert_fn)(g_opt_pie + DST_OFF_OL_INSERT);
  ol_remove_key_fn ol_rem = (ol_remove_key_fn)(g_opt_pie + DST_OFF_OL_REMOVE_KEY);

  if (rm != g_rm_ptr) {
    g_rm_ptr = rm;
    g_rm_active_slots = 0;
    sj_rm_set_clear(&g_rm_set);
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
    void *pending_list = (uint8_t *)rm + 0x8a8 + (size_t)slot * 0x28;
    if ((hidden_mask >> slot) & 1ULL) {
      ol_rem(pending_list, &replica);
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
      ol_rem((uint8_t *)rm + 0x12a8 + off, &replica);
      ol_rem((uint8_t *)rm + 0x08a8 + off, &replica);
      ol_rem((uint8_t *)rm + 0x1ca8 + off, &replica);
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

    if (rm == g_rm_ptr)
      g_rm_active_slots &= ~(1ULL << slot);
  }
}

static void sj_rm_dtor_hook(void *rm)
{
  if (rm == g_rm_ptr) {
    g_rm_ptr = NULL;
    g_rm_active_slots = 0;
    sj_rm_set_clear(&g_rm_set);
  }
  g_orig_rm_dtor(rm);
}

static void sj_rm_del_dtor_hook(void *rm)
{
  if (rm == g_rm_ptr) {
    g_rm_ptr = NULL;
    g_rm_active_slots = 0;
    sj_rm_set_clear(&g_rm_set);
  }
  g_orig_rm_del_dtor(rm);
}

static void sj_query_replica_list_hook(void *conn, void *out_construct,
                                       void *out_destroy)
{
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
          }
          if (!(g_rm_active_slots & (1ULL << slot))) {
            sj_rm_materialize_slot(rm, slot);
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
#define SJ_NV_MAX_VARS   256u
#define SJ_NV_MASK_WORDS (SJ_NV_MAX_VARS / 64u)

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
  uint8_t *inline_vars[8];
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
static SjEntCacheSlot *g_ent_cache_slots = NULL;
static size_t g_ent_cache_cap = 0;
static size_t g_ent_cache_size = 0;
static size_t g_ent_cache_used = 0;
static SjEntNetCache *g_ent_cache_freelist = NULL;
static size_t g_ent_cache_freelist_cnt = 0;
static uint32_t g_nv_layout_gen = 1u;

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

SJ_OPT_API void sj_ent_cache_free_vars(SjEntNetCache *c)
{
  if (c->vars && c->vars != c->inline_vars)
    free(c->vars);
  c->vars = NULL;
  c->vars_cap = 0;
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
  return 1;
}

SJ_OPT_API void sj_ent_cache_on_set(SjEntNetCache *c, uint8_t *nv)
{
  uint16_t idx;
  uint32_t gen;
  memcpy(&idx, nv + 0x0a, sizeof(idx));
  memcpy(&gen, nv + 0x0c, sizeof(gen));
  if (!c->layout_dirty && gen == c->layout_gen && gen != 0 &&
      idx < c->count && c->vars[idx] == nv) {
    uint64_t bit = 1ULL << (idx & 63u);
    uint32_t w = idx >> 6;
    c->dirty_mask[w]      |= bit;
    c->nondefault_mask[w] |= bit;
    c->event_mask[w]      |= bit;
  } else {
    c->has_unknown_dirty = 1;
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
DEFINE_NV_HOOKS(13)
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

static void sj_ent_set_pristine_hook(void *ent)
{
  uint8_t *e = (uint8_t *)ent;
  g_orig_ent_set_pristine(ent);
  uint8_t *nm = *(uint8_t **)(g_opt_pie + DST_OFF_NM_GLOBAL_PTR);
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

static void sj_ent_register_nv_hook(void *ent, uint32_t hash, void *nv)
{
  g_orig_ent_register_nv(ent, hash, nv);
  SjEntNetCache *c = sj_ent_cache_get(ent, 0);
  if (c) c->layout_dirty = 1;
}

static void sj_ent_push_dirty_events_hook(void *ent)
{
  uint8_t *e = (uint8_t *)ent;
  SjEntNetCache *c = sj_ent_cache_get(e, 0);
  if (c) c->in_wall_queue = 0;

  uint64_t node_count = *(const uint64_t *)(e + 0x1a0);
  if (node_count == 0)
    return;

  if (!c && node_count <= SJ_NV_MAX_VARS)
    c = sj_ent_cache_get(e, 1);

  if (!c || node_count > SJ_NV_MAX_VARS) {
    g_orig_ent_push_dirty_ev(ent);
    return;
  }

  if (c->layout_dirty || c->has_unknown_dirty ||
      c->count != (uint16_t)node_count) {
    if (!sj_ent_cache_rebuild(e, c)) {
      g_orig_ent_push_dirty_ev(ent);
      return;
    }
  }

  uint32_t w, nw = c->mask_words;
  uint64_t any_ev = 0;
  for (w = 0; w < nw; w++)
    any_ev |= c->event_mask[w];
  if (any_ev == 0)
    return;

  /* Collect unique non-empty event names on stack before clearing flags so any
     overflow cleanly falls back to the original std::set<std::string> path. */
  char ev_names[16][96];
  size_t ev_count = 0;
  int overflow = 0;

  for (w = 0; w < nw && !overflow; w++) {
    uint64_t bits = c->event_mask[w];
    while (bits != 0) {
      uint32_t b = (uint32_t)__builtin_ctzll(bits);
      bits &= bits - 1;
      uint8_t *nv = c->vars[(w << 6) + b];
      if (!(nv[0x08] & 0x01u)) continue;
      uint64_t slen = *(const uint64_t *)(nv + 0x18);
      if (slen == 0) continue;
      if (slen >= sizeof(ev_names[0])) {
        overflow = 1;
        break;
      }
      const char *sptr = *(const char *const *)(nv + 0x10);
      size_t k;
      int dup = 0;
      for (k = 0; k < ev_count; k++) {
        if (strcmp(ev_names[k], sptr) == 0) {
          dup = 1;
          break;
        }
      }
      if (!dup) {
        if (ev_count >= 16) {
          overflow = 1;
          break;
        }
        memcpy(ev_names[ev_count], sptr, (size_t)slen + 1u);
        ev_count++;
      }
    }
  }

  if (overflow) {
    memset(c->event_mask, 0, nw * sizeof(uint64_t));
    g_orig_ent_push_dirty_ev(ent);
    return;
  }

  /* Clear EVENT_DIRTY bits and event_mask BEFORE invoking Lua PushEvent so
     re-entrant netvar:set() inside event listeners queues cleanly for next tick. */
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

  if (ev_count == 0)
    return;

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

  void *sim = *(void **)(e + 0xc8);
  uint32_t guid = *(const uint32_t *)(e + 0x08);
  if (sim) {
    sim_push_ev_fn push_ev = (sim_push_ev_fn)(g_opt_pie + DST_OFF_SIM_PUSH_EVENT);
    size_t i;
    for (i = 0; i < ev_count; i++)
      push_ev(sim, ev_names[i], guid);
  }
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
  void **scratch = stack_buf;
  int heap_buf = 0;
  if (raw_n > 1024) {
    scratch = (void **)malloc(raw_n * sizeof(void *));
    if (!scratch) {
      /* OOM fallback: process in-place after resetting queue chunk-by-chunk */
      scratch = stack_buf;
      raw_n = 1024;
    } else {
      heap_buf = 1;
    }
  }

  size_t count = 0;
  void **p;
  for (p = beg; p < end && count < raw_n; p++) {
    void *ent = *p;
    if (!ent) continue;
    SjEntNetCache *c = sj_ent_cache_get(ent, 0);
    if (c) {
      if (!c->in_wall_queue) continue;
      c->in_wall_queue = 0;
    }
    scratch[count++] = ent;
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

  size_t i;
  for (i = 0; i < count; i++) {
    uint8_t *e = (uint8_t *)scratch[i];
    if (e[0x1f4] == 0)
      sj_ent_push_dirty_events_hook(e);
  }

  if (heap_buf) free(scratch);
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
  sj_ent_cache_remove(ent);
  g_orig_ent_dtor(ent);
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
  g_orig_ent_push_dirty_ev  = (ent_void_fn)o_push;
  g_orig_ent_dtor           = (ent_void_fn)o_dtor;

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
** Opt 13: Direct-to-Native C++ JIT Intrinsics (36 Verified DST Methods)
** ========================================================================= */

static int g_opt_netvar_on = 0;
static int g_direct_bridge_ready = 0;
static int g_direct_bridge_count = 0;

/* Exact match to Klei StringHash (0x34bbf0): lowercase SDBM up to NUL. */
static uint32_t sj_dst_string_hash(const char *s, size_t len)
{
  uint32_t h = 0;
  size_t i;
  for (i = 0; i < len; i++) {
    int c = (int)(signed char)s[i];
    if (c == 0) break;
    c = tolower(c);
    h = (uint32_t)c + (h << 6) + (h << 16) - h;
  }
  return h;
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

static int32_t sj_dir_ent_add_tag(void *proxy, const char *tag_str)
{
  typedef void (*hs_ctor_fn)(void *hs, const char *s);
  typedef void (*tagset_add_fn)(void *tagset, const void *hs);
  struct { uint32_t hash; uint32_t pad; const char *str; } hs;
  uint8_t *ent;
  SJ_RESOLVE_ENTITY_PROXY(proxy, ent);
  if (!ent) return 0;
  hs.hash = 0;
  hs.pad = 0;
  hs.str = *(const char *const *)(g_opt_pie + DST_OFF_DB_EMPTY_STR_PTR);
  ((hs_ctor_fn)(g_opt_pie + DST_OFF_DB_HASHSTR_CTOR_REG))(&hs, tag_str);
  ((tagset_add_fn)(g_opt_pie + DST_OFF_DB_TAGSET_ADD))(ent + 0x120, &hs);
  *(uint64_t *)(ent + 0x100) = UINT64_MAX;
  *(uint64_t *)(ent + 0x108) = UINT64_MAX;
  return 0;
}

__attribute__((target("no-sse")))
static int32_t sj_dir_ent_remove_tag(void *proxy, uint32_t hash)
{
  typedef void (*tagset_rem_fn)(void *tagset, const uint32_t *h);
  uint8_t *ent;
  uint32_t h = hash;
  SJ_RESOLVE_ENTITY_PROXY(proxy, ent);
  if (!ent) return 0;
  /* 0x346230 is verified pure-GPR (0 XMM insns, 0 calls) and reads only *h. */
  ((tagset_rem_fn)(g_opt_pie + DST_OFF_DB_TAGSET_REMOVE))(ent + 0x120, &h);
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
};

static int verify_opt_direct_bridge(void)
{
  static const uint8_t endbr64[4] = { 0xf3, 0x0f, 0x1e, 0xfa };
  static const uintptr_t helper_rvas[] = {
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
  };
  size_t i, nspec = sizeof(g_dst_direct_specs) / sizeof(g_dst_direct_specs[0]);

  for (i = 0; i < sizeof(helper_rvas) / sizeof(helper_rvas[0]); i++) {
    if (!opt_verify_bytes(helper_rvas[i], endbr64, 4, "direct_bridge_helper"))
      return 0;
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
  return (int)nspec;
}

int sj_dst_opt_linux_register_direct(struct lua_State *L)
{
  size_t i, nspec = sizeof(g_dst_direct_specs) / sizeof(g_dst_direct_specs[0]);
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
    if (starvejit_register_direct_cfunc(L, &d) == 0)
      reg_ok++;
  }
  return reg_ok;
}

#else

static int verify_opt_direct_bridge(void)
{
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

#ifdef STARVEJIT_OPT_UNIT_TEST
/* Exact binary-search kernel matching 0x1b5f80 (lower_bound on (cx, cz)). */
SJ_OPT_API const SjSpatialCell *sj_spatial_find_cell(const SjSpatialCell *begin,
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
  if (lo < (size_t)(end - begin) && begin[lo].cx == cx && begin[lo].cz == cz)
    return &begin[lo];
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

static void sj_phys_world_update_hook(void *world, float dt)
{
  if (g_phys_defer.cnt > 0) {
    void *comp;
    g_phys_flushing = 1;
    while ((comp = sj_phys_defer_pop(&g_phys_defer)) != NULL) {
      const uint8_t *p = (const uint8_t *)comp;
      if (sj_phys_should_be_in_world(p))
        g_orig_phys_add_to_world(comp);
    }
    g_phys_flushing = 0;
  }
  g_orig_phys_world_update(world, dt);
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
  static const uint8_t p_wupd[16] = {
    0xf3,0x0f,0x1e,0xfa,0x53,0x48,0x83,0xec,0x10,0x0f,0x2f,0x05,0x44,0x26,0x28,0x00
  };
  void *o_add = NULL, *o_rem = NULL, *o_upd = NULL, *o_wupd = NULL;
  void *o_d0 = NULL, *o_d1 = NULL;

  if (!opt_verify_bytes(DST_OFF_PHYS_ADD_TO_WORLD, p_add, sizeof(p_add), "phys_add_world") ||
      !opt_verify_bytes(DST_OFF_PHYS_REM_FROM_WORLD, p_rem, sizeof(p_rem), "phys_rem_world") ||
      !opt_verify_bytes(DST_OFF_PHYS_UPDATE_ACTIVE, p_upd, sizeof(p_upd), "phys_upd_active") ||
      !opt_verify_bytes(DST_OFF_PHYS_WORLD_UPDATE, p_wupd, sizeof(p_wupd), "phys_world_upd") ||
      !opt_verify_vtable_slot(DST_OFF_PHYS_VTBL + 0x00, DST_OFF_PHYS_DTOR, "phys_dtor") ||
      !opt_verify_vtable_slot(DST_OFF_PHYS_VTBL + 0x08, DST_OFF_PHYS_DEL_DTOR, "phys_del_dtor"))
    return 0;

  if (!opt_install_callorig(DST_OFF_PHYS_ADD_TO_WORLD, p_add, 7, (void *)sj_phys_add_to_world_hook, &o_add, "phys_add_world") ||
      !opt_install_callorig(DST_OFF_PHYS_REM_FROM_WORLD, p_rem, 7, (void *)sj_phys_rem_from_world_hook, &o_rem, "phys_rem_world") ||
      !opt_install_callorig(DST_OFF_PHYS_UPDATE_ACTIVE, p_upd, 5, (void *)sj_phys_update_active_hook, &o_upd, "phys_upd_active") ||
      !opt_install_callorig(DST_OFF_PHYS_WORLD_UPDATE, p_wupd, 5, (void *)sj_phys_world_update_hook, &o_wupd, "phys_world_upd") ||
      !opt_patch_vtable_slot(DST_OFF_PHYS_VTBL + 0x00, DST_OFF_PHYS_DTOR, (void *)sj_phys_dtor_hook, &o_d0, "phys_dtor") ||
      !opt_patch_vtable_slot(DST_OFF_PHYS_VTBL + 0x08, DST_OFF_PHYS_DEL_DTOR, (void *)sj_phys_del_dtor_hook, &o_d1, "phys_del_dtor"))
    return 0;

  g_orig_phys_add_to_world   = (phys_void_hook_fn)o_add;
  g_orig_phys_rem_from_world = (phys_void_hook_fn)o_rem;
  g_orig_phys_update_active  = (phys_update_active_fn)o_upd;
  g_orig_phys_world_update   = (phys_world_update_fn)o_wupd;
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
** Opt 20A: C-Level OnPhysicsWake Fast-Skip (0x1295c8)
** ========================================================================= */

#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_TABLE_HELPERS)

static lua_State  *g_pw_L = NULL;
static const void *g_pw_stock_fn_ptr = NULL;
static int         g_pw_class_idx_found = 0;
static char        g_pw_class_idx_key = 0;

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
  while (comp_checked < 8 && lua_next(L, -2) != 0) {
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
          lua_pushlightuserdata(L, (void *)&g_pw_class_idx_key);
          lua_pushvalue(L, -2);
          lua_rawset(L, LUA_REGISTRYINDEX);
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
  }

  /* Verify _G.OnPhysicsWake is stock mainfunctions.lua (fall back if modded). */
  lua_getfield(L, LUA_GLOBALSINDEX, "OnPhysicsWake");
  if (!lua_isfunction(L, -1)) {
    lua_settop(L, top);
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
        return 0;
      }
      g_pw_stock_fn_ptr = fn_ptr;
    } else {
      lua_pop(L, 1);
      if (fn_ptr != g_pw_stock_fn_ptr) {
        lua_settop(L, top);
        return 0;
      }
    }
  }

  lua_getfield(L, LUA_GLOBALSINDEX, "Ents");
  if (!lua_istable(L, -1)) {
    lua_settop(L, top);
    return 0;
  }
  ents_idx = lua_gettop(L);

#ifdef STARVEJIT_HAS_CHILD_FIELD_EX
  if (!g_pw_class_idx_found)
    sj_pw_discover_class_index(L, ents_idx, guid);
  {
    int class_idx = 0;
    if (g_pw_class_idx_found) {
      lua_pushlightuserdata(L, (void *)&g_pw_class_idx_key);
      lua_rawget(L, LUA_REGISTRYINDEX);
      if (lua_isfunction(L, -1))
        class_idx = lua_gettop(L);
      else
        lua_pop(L, 1);
    }
    rc = starvejit_has_child_field_ex(L, ents_idx, guid, "OnPhysicsWake",
                                      "components", class_idx, "_");
  }
#else
  (void)sj_pw_discover_class_index;
  rc = starvejit_has_child_field(L, ents_idx, guid, "OnPhysicsWake", "components");
#endif

  lua_settop(L, top);
  return (rc <= 0) ? 1 : 0;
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
static SjWakeFifo g_wake_fifo = { NULL, NULL, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 64, 0 };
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
  q->budget = (budget > 0) ? budget : 64;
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

SJ_OPT_API int sj_wake_fifo_on_wake(SjWakeFifo *q, void *sim, uint32_t guid,
                                    int sim_playing, int is_exempt)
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

  if (q->wakes_this_frame < q->budget) {
    if (q->map_size > 0)
      sj_wake_fifo_cancel(q, guid);
    q->wakes_this_frame++;
    return 0;
  }

  /* Burst excess: queue Lua OnEntityWake(guid) for 60Hz FIFO drain. */
  return sj_wake_fifo_push(q, guid);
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

static void sj_on_entity_sleep_intercept(void *ent)
{
  const uint8_t *e = (const uint8_t *)ent;
  uint32_t guid;
  if (!g_wake_fifo.active || !e || g_wake_fifo.map_size == 0)
    return;
  guid = *(const uint32_t *)(e + 0x08);
  sj_wake_fifo_cancel(&g_wake_fifo, guid);
}

static int sj_on_entity_wake_intercept(void *ent)
{
  const uint8_t *e = (const uint8_t *)ent;
  uint8_t *sim;
  uint8_t *sim_state;
  uint32_t guid;
  int sim_playing, is_exempt;

  if (!g_wake_fifo.active || !e)
    return 0;

  guid = *(const uint32_t *)(e + 0x08);
  sim  = *(uint8_t **)(e + 0xc8);
  if (!sim)
    return 0;

  sim_state = *(uint8_t **)(sim + 0xe0);
  sim_playing = (sim_state != NULL && *(const int *)(sim_state + 0x38) == 0);
  is_exempt = sj_ent_has_wake_exempt_tag(e);

  return sj_wake_fifo_on_wake(&g_wake_fifo, sim, guid, sim_playing, is_exempt);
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
  const uint64_t max_ns = 4000000ULL; /* 4 ms soft frame guard */
  int drained = 0;

  while (g_wake_fifo.active &&
         g_wake_fifo.owner_sim == sim &&
         g_wake_fifo.map_size > 0 &&
         g_wake_fifo.wakes_this_frame < g_wake_fifo.budget) {
    uint32_t guid = 0;
    uint8_t *ent;
    lua_State *L;

    if (drained > 0 && (sj_monotonic_ns() - start_ns) >= max_ns) {
      g_wake_fifo.wakes_this_frame = g_wake_fifo.budget;
      break;
    }

    if (!sj_wake_fifo_pop(&g_wake_fifo, &guid))
      break;

    ent = (uint8_t *)sj_get_entity_by_guid(mgr, guid);
    if (!ent)
      continue;
    if (ent[0x1ac] != 0 || *(uint8_t **)(ent + 0xc8) != sim)
      continue;

    L = *(lua_State **)(sim + 0xd8);
    if (!L)
      break;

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

  st_sleep = opt_tramp_alloc(32);
  st_wake  = opt_tramp_alloc(48);
  if (!st_sleep || !st_wake)
    return 0;

  /* Sleep-cancel stub (30 bytes):
       mov rdi, rbx
       movabs rax, sj_on_entity_sleep_intercept
       call rax
       movabs rdx, g_opt_pie + 0x448e50 ("OnEntitySleep")
       jmp 0x1aa78e */
  rel_sleep_tail = (intptr_t)((g_opt_pie + DST_OFF_ENT_LUA_CALL_TAIL) - (uintptr_t)(st_sleep + 30));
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
  if (rel_sleep_tail < INT32_MIN || rel_sleep_tail > INT32_MAX ||
      rel_wake_ret   < INT32_MIN || rel_wake_ret   > INT32_MAX ||
      rel_wake_tail  < INT32_MIN || rel_wake_tail  > INT32_MAX)
    return 0;
  r32_sleep_tail = (int32_t)rel_sleep_tail;
  r32_wake_ret   = (int32_t)rel_wake_ret;
  r32_wake_tail  = (int32_t)rel_wake_tail;

  memset(st_sleep, 0x90, 32);
  st_sleep[0]  = 0x48; st_sleep[1]  = 0x89; st_sleep[2]  = 0xdf;
  st_sleep[3]  = 0x48; st_sleep[4]  = 0xb8;
  memcpy(st_sleep + 5, &fn_sleep, sizeof(fn_sleep));
  st_sleep[13] = 0xff; st_sleep[14] = 0xd0;
  st_sleep[15] = 0x48; st_sleep[16] = 0xba;
  memcpy(st_sleep + 17, &str_sleep, sizeof(str_sleep));
  st_sleep[25] = 0xe9;
  memcpy(st_sleep + 26, &r32_sleep_tail, sizeof(r32_sleep_tail));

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

static void sj_bt_cc_process_hook(void *algo, const void *body0Wrap,
                                  const void *body1Wrap,
                                  const void *dispatchInfo, void *resultOut)
{
  uint8_t *a = (uint8_t *)algo;
  const uint8_t *w0 = (const uint8_t *)body0Wrap;
  const uint8_t *w1 = (const uint8_t *)body1Wrap;
  const uint8_t *s0 = *(const uint8_t *const *)(w0 + 0x08);
  const uint8_t *s1 = *(const uint8_t *const *)(w1 + 0x08);
  const uint8_t *cache = *(const uint8_t *const *)(a + 0x10);
  float c0[3], u0[3], h0, r0, c1[3], u1[3], h1, r1;

  if (s0 && s1 && cache && *(const int *)(cache + 0x0c) == 0 &&
      sj_bt_extract_single_cap_or_sphere(s0, *(const float *const *)(w0 + 0x18), c0, u0, &h0, &r0) &&
      sj_bt_extract_single_cap_or_sphere(s1, *(const float *const *)(w1 + 0x18), c1, u1, &h1, &r1)) {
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

  sj_bt_release_owned_manifold(a);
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

  if (root1)
    sj_dbvt_collide_pair(root0, root1, bp, pairCache, add_pair_fn, has_filter_cb);
  sj_dbvt_collide_pair(root0, root0, bp, pairCache, add_pair_fn, has_filter_cb);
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

static void sj_bt_upd_single_aabb_hook(void *world, void *colObj)
{
  typedef void (*get_aabb_fn)(const void *shape, const void *tr, float *mn, float *mx);
  uint8_t *w = (uint8_t *)world;
  uint8_t *co = (uint8_t *)colObj;
  uint8_t *bp = *(uint8_t **)(w + 0x60);
  uint8_t *proxy = *(uint8_t **)(co + 0xc0);
  uint8_t *shape = *(uint8_t **)(co + 0xc8);

  if (bp && proxy && shape &&
      *(void **)bp == (void *)(g_opt_pie + DST_OFF_BT_DBVT_VTBL) &&
      (w[0x40] == 0 || *(const int *)(co + 0x100) != 2)) {
    uint8_t *leaf = *(uint8_t **)(proxy + 0x40);
    int stage = *(int *)(proxy + 0x58);
    if (leaf && stage != 2) {
      float mn[4], mx[4];
      float thresh = *(const float *)(g_opt_pie + DST_OFF_BT_CONTACT_THRESH_F32);
      void *const *svtbl = *(void *const *const *)shape;
      ((get_aabb_fn)svtbl[0x10 / sizeof(void *)])(shape, co + 0x08, mn, mx);
      mn[0] -= thresh; mn[1] -= thresh; mn[2] -= thresh; mn[3] = 0.0f;
      mx[0] += thresh; mx[1] += thresh; mx[2] += thresh; mx[3] = 0.0f;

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
** Entrypoint
** ========================================================================= */

void sj_dst_opt_linux_init(uintptr_t pie_base)
{
  int en_qt, en_mat4, en_contact, en_pu, en_bullet, en_sh, en_guid, en_vismask;
  int en_netvar, en_tilechunk, en_anim, en_direct;
  int en_fixed_pace, en_ref_int, en_awake, en_find_ent, en_phys_defer;
  int en_phys_wake_skip, en_wake_pace, en_bullet_narrow, en_transform_mat;
  int en_tag_bs, en_comp_res;
  int budget, wake_budget;
  int ok_qt = 0, ok_mat4 = 0, ok_contact = 0, ok_pu = 0;
  int ok_bullet = 0, ok_bullet_def = 0, ok_sh = 0, ok_guid = 0;
  int ok_vismask = 0, ok_pacing = 0;
  int ok_netvar = 0, ok_tilechunk = 0, ok_anim = 0, ok_direct = 0;
  int ok_fixed_pace = 0, ok_ref_int = 0, ok_awake = 0, ok_find_ent = 0, ok_phys_defer = 0;
  int ok_phys_wake_skip = 0, ok_wake_pace = 0, ok_bullet_narrow = 0;
  int ok_transform_mat = 0, ok_tag_bs = 0, ok_comp_res = 0;
  char summary[768];
  size_t pos = 0;

  if (!pie_base) return;
  if (!env_enabled_default_on("STARVEJIT_DST_ENGINE_OPT")) {
    fprintf(stderr, "[StarveJIT] Engine opts (Linux Server): disabled via STARVEJIT_DST_ENGINE_OPT=0\n");
    return;
  }

  g_opt_pie = pie_base;
  g_opt_tramp = opt_alloc_near_trampoline(pie_base + 0x200000UL, 16384);
  if (!g_opt_tramp) {
    fprintf(stderr, "[StarveJIT] Engine opts skipped: failed to mmap near trampoline\n");
    return;
  }

  en_qt             = env_enabled_default_on("STARVEJIT_DST_QUADTREE_OPT");
  en_mat4           = env_enabled_default_on("STARVEJIT_DST_MAT4_OPT");
  en_contact        = env_enabled_default_on("STARVEJIT_DST_CONTACT_OPT");
  en_pu             = env_enabled_default_on("STARVEJIT_DST_POSTUPDATE_OPT");
  en_bullet         = env_enabled_default_on("STARVEJIT_DST_BULLET_OPT");
  en_sh             = env_enabled_default_on("STARVEJIT_DST_SPATIALHASH_OPT");
  en_guid           = env_enabled_default_on("STARVEJIT_DST_GUID_OPT");
  en_vismask        = env_enabled_default_on("STARVEJIT_DST_VISMASK_OPT");
  en_netvar         = env_enabled_default_on("STARVEJIT_DST_NETVAR_OPT");
  en_tilechunk      = env_enabled_default_on("STARVEJIT_DST_TILECHUNK_OPT");
  en_anim           = env_enabled_default_on("STARVEJIT_DST_ANIM_OPT");
  en_direct         = env_enabled_default_on("STARVEJIT_DST_DIRECT_BRIDGE");
  en_fixed_pace     = env_enabled_default_on("STARVEJIT_DST_OPT_FIXEDUPDATE_PACE");
  en_ref_int        = env_enabled_default_on("STARVEJIT_DST_OPT_REF_INTERNAL");
  en_awake          = env_enabled_default_on("STARVEJIT_DST_OPT_AWAKE_INDEX");
  en_find_ent       = env_enabled_default_on("STARVEJIT_DST_OPT_FIND_ENTITIES");
  en_phys_defer     = env_enabled_default_on("STARVEJIT_DST_OPT_PHYS_DEFER");
  en_phys_wake_skip = env_enabled_default_on("STARVEJIT_DST_OPT_PHYS_WAKE_SKIP");
  en_wake_pace      = env_enabled_default_on("STARVEJIT_DST_OPT_WAKE_PACE");
  en_bullet_narrow  = env_enabled_default_on("STARVEJIT_DST_OPT_BULLET_NARROW");
  en_transform_mat  = env_enabled_default_on("STARVEJIT_DST_OPT_TRANSFORM_MAT");
  en_tag_bs         = env_enabled_default_on("STARVEJIT_DST_OPT_TAG_BITSTREAM");
  en_comp_res       = env_enabled_default_on("STARVEJIT_DST_OPT_COMP_RESERVE");
  budget            = env_int_default("STARVEJIT_DST_SERVER_REPLICA_BUDGET", 0);
  wake_budget       = env_int_default("STARVEJIT_DST_OPT_WAKE_BUDGET", 64);

  if (en_qt)             ok_qt             = install_opt_quadtree();
  if (en_mat4)           ok_mat4           = install_opt_mat4();
  if (en_contact)        ok_contact        = install_opt_contact();
  if (en_pu)             ok_pu             = install_opt_postupdate();
  if (en_bullet)         ok_bullet         = install_opt_bullet(&ok_bullet_def);
  if (en_sh)             ok_sh             = install_opt_spatialhash();
  if (en_guid)           ok_guid           = install_opt_guid();
  if (en_vismask || budget > 0)
    install_opt_vismask_and_pacing(en_vismask, budget, &ok_vismask, &ok_pacing);
  if (en_netvar)         ok_netvar         = install_opt_netvar();
  g_opt_netvar_on = ok_netvar;
  if (en_tilechunk)      ok_tilechunk      = install_opt_tilechunk();
  if (en_anim)           ok_anim           = install_opt_anim();
  if (en_fixed_pace)     ok_fixed_pace     = install_opt_fixed_update();
  if (en_ref_int)        ok_ref_int        = install_opt_ref_internal();
  if (en_awake)          ok_awake          = install_opt_awake_index();
  if (en_find_ent)       ok_find_ent       = install_opt_find_entities();
  if (en_phys_defer)     ok_phys_defer     = install_opt_phys_defer();
  if (en_phys_wake_skip) ok_phys_wake_skip = install_opt_phys_wake_skip();
  if (en_wake_pace)      ok_wake_pace      = install_opt_wake_pace(wake_budget);
  if (en_bullet_narrow)  ok_bullet_narrow  = install_opt_bullet_narrow();
  if (en_transform_mat)  ok_transform_mat  = install_opt_transform_mat();
  if (en_tag_bs)         ok_tag_bs         = install_opt_tag_bitstream();
  if (en_comp_res)       ok_comp_res       = install_opt_comp_reserve();
  if (en_direct)         ok_direct         = verify_opt_direct_bridge();
  g_direct_bridge_ready = (ok_direct > 0) ? 1 : 0;
  g_direct_bridge_count = ok_direct;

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
  APPEND_OPT(ok_bullet && ok_bullet_def, "bullet+defer");
  APPEND_OPT(ok_bullet && !ok_bullet_def, "bullet");
  APPEND_OPT(ok_sh, "spatialhash");
  APPEND_OPT(ok_guid, "guid-interp");
  APPEND_OPT(ok_vismask, "vismask-lazy");
  APPEND_OPT(ok_netvar, "netvar-bitset");
  APPEND_OPT(ok_tilechunk, "tilechunk");
  APPEND_OPT(ok_anim, "anim-noop");
  APPEND_OPT(ok_fixed_pace, "fixedupd-pace");
  APPEND_OPT(ok_ref_int, "rm3-ref-o1");
  APPEND_OPT(ok_awake, "awake-o1");
  APPEND_OPT(ok_find_ent, "findent-gather");
  APPEND_OPT(ok_phys_defer, "phys-defer");
  APPEND_OPT(ok_phys_wake_skip, "phys-wakeskip");
  APPEND_OPT(ok_wake_pace, "wake-pace");
  APPEND_OPT(ok_bullet_narrow, "bullet-narrow");
  APPEND_OPT(ok_transform_mat, "transform-trs");
  APPEND_OPT(ok_tag_bs, "tag+bitstream");
  APPEND_OPT(ok_comp_res, "comp-res8");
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
