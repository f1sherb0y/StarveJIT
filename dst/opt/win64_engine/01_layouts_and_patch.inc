/*
** StarveJIT Win64 DST Unified Dual-Profile C++ Engine Optimizations
** (dontstarve_dedicated_server_nullrenderer_x64.exe & dontstarve_steam_x64.exe
**  — Builds 768999 / 768736 / 768513 / 765779, PE64/MSVC)
**
** Dual-profile engine verified against all supported Win64 builds via
** disassembler-extracted dst/builds/<build>/meta.inc (19 C++ classes) and
** dst/opt/sj_dst_abi.h (MSVC 9.0 x64 STL & Luna<T> ABI layouts).
**
** Every target RVA, prologue byte sequence, vtable slot, and .data function
** pointer is verified before modifying a single byte. Any mismatch logs a
** warning and cleanly skips that optimization without crashing.
*/

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <emmintrin.h>
#include <float.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lua.h"
#include "lauxlib.h"
#include "luajit.h"
#include "lj_obj.h"
#include "lj_tab.h"
#include "../../inject/sj_dst_guid.h"
#include "lj_gc.h"
#include "../sj_dst_opt_win64_engine.h"
#include "../sj_dst_opt_win64_server.h"
#include "../sj_dst_abi.h"
#include "../sj_dst_win64_rvas.h"

#ifdef STARVEJIT_WIN64_SRV_UNIT_TEST
#define SJ_SRV_API
#else
#define SJ_SRV_API static __attribute__((unused))
#endif

/* =========================================================================
** Verified Multi-Build MSVC x64 Struct Layouts & Compile-Time Proofs
** (Consolidated onto dst/opt/sj_dst_abi.h + dst/builds/<build>/meta.inc)
** ========================================================================= */

#ifndef STARVEJIT_WIN64_SRV_UNIT_TEST
typedef SjMsvcProxyVec       SjMsvcPtrVec;
typedef SjMsvcSpatialCellAbi SjMsvcSpatialCell;

/* Win64 LLP64 zlib 1.2.3 z_stream (uLong = 4B -> 88 bytes = 0x58).
   Verified in inflateInit2_ @ 0x26f502: `cmp r9d, 0x58`. */
typedef struct SjZStreamWin64 {
  const uint8_t *next_in;   /* +0x00 */
  uint32_t       avail_in;  /* +0x08 */
  uint32_t       total_in;  /* +0x0c */
  uint8_t       *next_out;  /* +0x10 */
  uint32_t       avail_out; /* +0x18 */
  uint32_t       total_out; /* +0x1c */
  char          *msg;       /* +0x20 */
  void          *state;     /* +0x28 */
  void          *zalloc;    /* +0x30 */
  void          *zfree;     /* +0x38 */
  void          *opaque;    /* +0x40 */
  int32_t        data_type; /* +0x48 */
  uint32_t       adler;     /* +0x4c */
  uint32_t       reserved;  /* +0x50 */
  uint32_t       pad54;     /* +0x54 */
} SjZStreamWin64;

typedef struct SjSrvAdjLink {
  int32_t prev;
  int32_t next;
} SjSrvAdjLink;

typedef struct SjSrvUidSlot {
  int32_t uid;
  int32_t head;
  uint8_t used;
} SjSrvUidSlot;

typedef struct SjSrvBtAdj {
  SjSrvAdjLink *links;
  int32_t       links_cap;
  SjSrvUidSlot *map;
  uint32_t      map_cap;
  uint32_t      map_mask;
  uint32_t      map_count;
  int32_t       tracked_size;
  int           valid;
} SjSrvBtAdj;

/* Opt 17: Bullet Step Pipeline Fast structs */
#define SJ_SRV_BT_DAMP_CACHE_SIZE 8u

typedef struct SjSrvBtDampCacheSlot {
  uint32_t damp_bits;
  uint32_t dt_bits;
  float    factor;
  uint32_t valid;
} SjSrvBtDampCacheSlot;

typedef struct SjSrvBtDampCache {
  SjSrvBtDampCacheSlot slots[SJ_SRV_BT_DAMP_CACHE_SIZE];
} SjSrvBtDampCache;

typedef struct SjSrvBtUfElem {
  int32_t m_id;
  int32_t m_sz;
} SjSrvBtUfElem;

typedef struct SjWinZipEntry {
  uint32_t hash;
  uint32_t local_hdr_off;
  uint32_t comp_size;
  uint32_t uncomp_size;
  uint16_t method;
  uint16_t name_len;
  uint32_t name_off;
} SjWinZipEntry;

typedef struct SjWinZipIndex {
  const uint8_t *base;
  size_t         size;
  SjWinZipEntry *slots;
  uint32_t       cap;
  uint32_t       mask;
  uint32_t       count;
} SjWinZipIndex;

/* MSVC cAnimManager sorted vector entry layouts (verified @ 0x13f0a0, 0x13f260) */
typedef struct SjMsvcBuildEntry {
  uint32_t hash;      /* +0x00 */
  uint32_t pad04;     /* +0x04 */
  void    *debug_str; /* +0x08 */
  void    *build_ptr; /* +0x10 */
} SjMsvcBuildEntry;

typedef struct SjMsvcAnimEntry {
  uint32_t hash;                 /* +0x00 */
  uint32_t pad04;                /* +0x04 */
  void    *debug_str;            /* +0x08 */
  uint8_t  bank_anim_data[0x40]; /* +0x10..+0x4f */
} SjMsvcAnimEntry;

typedef struct SjMsvcBankEntry {
  uint32_t         hash;        /* +0x00 */
  uint32_t         pad04;       /* +0x04 */
  void            *debug_str;   /* +0x08 */
  void            *alloc_proxy; /* +0x10 */
  SjMsvcAnimEntry *anim_beg;    /* +0x18 */
  SjMsvcAnimEntry *anim_end;    /* +0x20 */
  SjMsvcAnimEntry *anim_cap;    /* +0x28 */
} SjMsvcBankEntry;

/* Opt 7 v2 & Opt 8 v5: SpatialHash 64-slot cell cache & FindEntities radix item */
#define SJ_SRV_SH_CELL_HT64_SIZE 64u

typedef struct SjSrvShCellHt64Slot {
  const void              *sh;
  const SjMsvcSpatialCell *beg;
  const SjMsvcSpatialCell *end;
  const SjMsvcSpatialCell *cell;
  int32_t                  cx;
  int32_t                  cz;
} SjSrvShCellHt64Slot;

typedef struct SjSrvShCellHt64 {
  SjSrvShCellHt64Slot slots[SJ_SRV_SH_CELL_HT64_SIZE];
} SjSrvShCellHt64;

typedef struct SjSrvFindEntItem {
  float    dist2;
  uint32_t guid;
} SjSrvFindEntItem;
#endif /* !STARVEJIT_WIN64_SRV_UNIT_TEST */

/* Consolidated sj_dst_abi.h aliases for Klei HashedString, Luna::RegType & cTagSet */
typedef SjDstHashedString SjMsvcHashedString;
typedef sj_abi_luna_mfunc_fn sj_luna_mfunc_fn;
typedef SjLunaRegMsvc     SjLunaReg;
typedef SjMsvcTagSetAbi   SjMsvcTagSet;

typedef struct SjSrvBtPair {
  void *p0;
  void *p1;
  void *algorithm;
  void *internal_info1;
} SjSrvBtPair;

typedef struct SjSrvBtHashedCache {
  void       **vtable;     /* +0x00 */
  int32_t      pad08;      /* +0x08 */
  int32_t      m_size;     /* +0x0c */
  int32_t      m_capacity; /* +0x10 */
  int32_t      pad14;      /* +0x14 */
  SjSrvBtPair *m_data;     /* +0x18 */
} SjSrvBtHashedCache;

/* =========================================================================
** Disassembly-Verified Sub-Struct & Auxiliary Field Displacements (Win64 MSVC)
** (Complements the 19 auto-extracted classes in dst/builds/<build>/meta.inc;
**  defined as integer literals so tools/verify_bin_cfg.py Check C resolves all
**  Direct-Bridge guard offsets statically.)
** ========================================================================= */

/* Common cEntityComponent base (`comp->mEntity` @ +0x18 across all components) */
#define SJ_WIN_COMP_OFF_OWNER_ENT              0x018u

/* Additional cEntity fields not in meta.inc (verified in cEntity::Retire,
   cEntity::SetSleeping, cEntity::SerializeTags & UpdateEntityPosition) */
#define SJ_WIN_ENT_OFF_FOLLOWERS_BEGIN         0x0d8u /* mFollowers._Myfirst */
#define SJ_WIN_ENT_OFF_FOLLOWERS_END           0x0e0u /* mFollowers._Mylast */
#define SJ_WIN_ENT_OFF_SPAWN_TICK              0x12cu /* mSpawnStep (SetSleeping +0x12c) */
#define SJ_WIN_ENT_OFF_PREV_SER_TAGS_PTR       0x1a0u /* mPrevSerializedTags (SjMsvcProxyVec*) */
#define SJ_WIN_ENT_OFF_NETVARS_COUNT           0x1b8u /* mNetVars._Mysize (NETVARS_TREE + 0x08) */
#define SJ_WIN_ENT_OFF_CLICKABLE               0x1c7u /* mClickable */
#define SJ_WIN_ENT_OFF_LIGHT_OR_MAP_NODE       0x1e8u /* mLightWatcher / map spatial node */

/* Additional cTransformComponent fields (verified in SetPosition_inner & SetFacingModel) */
#define SJ_WIN_TR_OFF_POS_PROVIDER_SUBOBJ      0x020u /* ITransform / cNode position subobject */
#define SJ_WIN_TR_OFF_PHYS_COMP                0x028u /* cached sibling cPhysicsComponent* */
#define SJ_WIN_TR_OFF_WORLD_POS_X              0x050u /* mWorldPos.x */
#define SJ_WIN_TR_OFF_WORLD_POS_Y              0x054u /* mWorldPos.y */
#define SJ_WIN_TR_OFF_WORLD_POS_Z              0x058u /* mWorldPos.z */
#define SJ_WIN_TR_OFF_FACING_MODEL             0x194u /* mFacingModel */

/* cPhysicsWaker, cPhysicsWorld & cPhysicsMotionState sub-structs */
#define SJ_WIN_PHYS_WAKER_OFF_ENABLED          0x050u /* cPhysicsWaker::mEnabled (WakePhysicsWaker) */
#define SJ_WIN_PHYS_WORLD_OFF_BT_WORLD         0x030u /* cPhysicsWorld::mDynamicsWorld */
#define SJ_WIN_PHYS_MSTATE_OFF_TRANSFORM       0x008u /* cPhysicsMotionState::mTransform */

/* Additional cAnimStateComponent & cAnimManager fields */
#define SJ_WIN_ANIM_OFF_OVR_MULT_COLOUR        0x0c0u /* mOverrideMultColour */
#define SJ_WIN_ANIMMGR_OFF_BANKS_BEGIN         0x0c0u /* cAnimManager::mBanks._Myfirst */
#define SJ_WIN_ANIMMGR_OFF_BANKS_END           0x0c8u /* cAnimManager::mBanks._Mylast */
#define SJ_WIN_ANIMMGR_OFF_BUILDS_BEGIN        0x0e0u /* cAnimManager::mBuilds._Myfirst */
#define SJ_WIN_ANIMMGR_OFF_BUILDS_END          0x0e8u /* cAnimManager::mBuilds._Mylast */

/* cSimulation, cGame/cSimState & cEntityManager ComponentPool sub-structs */
#define SJ_WIN_SIM_OFF_ERR_HANDLER_REF         0x1a4u /* cSimulation Lua error-handler ref */
#define SJ_WIN_SIM_OFF_AMBIENT_RGBA            0x1ccu /* cSimulation::mAmbientColour */
#define SJ_WIN_GAME_OFF_SIM_STATE              0x020u /* cGame::mSimState (1=paused, 2=shutdown) */
#define SJ_WIN_EM_OFF_PAUSED_WUPD_BEGIN        0x0c0u /* paused wall-update pool vector begin */
#define SJ_WIN_EM_OFF_PAUSED_WUPD_END          0x0c8u /* paused wall-update pool vector end */
#define SJ_WIN_CPOOL_OFF_ALL_BEGIN             0x010u /* ComponentPool unsplit vector begin */
#define SJ_WIN_CPOOL_OFF_ALL_END               0x018u /* ComponentPool unsplit vector end */
#define SJ_WIN_CPOOL_OFF_ACTIVE_BEGIN          0x030u /* ComponentPool awake-split vector begin */
#define SJ_WIN_CPOOL_OFF_ACTIVE_END            0x038u /* ComponentPool awake-split vector end */
#define SJ_WIN_CPOOL_OFF_BATCH_FN              0x048u /* ComponentPool batch update fn */
#define SJ_WIN_CPOOL_OFF_IS_SPLIT              0x050u /* ComponentPool awake-split flag */

/* SpatialHash::QueryCircle visitor context & call-site displacement */
#define SJ_WIN_SH_QCTX_OFF_RESULTS             0x000u /* SjMsvcPtrVec *results */
#define SJ_WIN_SH_QCTX_OFF_MUST_TAGS           0x008u /* const SjMsvcTagSet *must */
#define SJ_WIN_SH_QCTX_OFF_ONEOF_TAGS          0x010u /* const SjMsvcTagSet *oneof */
#define SJ_WIN_SH_QCTX_OFF_CANT_TAGS           0x018u /* const SjMsvcTagSet *cant */
#define SJ_WIN_SH_QCTX_OFF_RADIUS_SQ           0x020u /* float radius_sq */
#define SJ_WIN_SH_QCTX_OFF_CENTER_POS          0x028u /* const float *center_xyz */
#define SJ_WIN_SH_QUERY_VISITOR_CALL_DISP      0x239u /* QueryCircle visitor rel32 call site */

/* cNetworkComponent, RakNet Replica3 / BitStream / RM3 & NetVar auxiliary fields */
#define SJ_WIN_NETCOMP_OFF_NET_ID              0x028u /* Replica3::allocationNumber on cNetworkComponent */
#define SJ_WIN_NETCOMP_OFF_RM3_PTR             0x068u /* Replica3::replicaManager on cNetworkComponent */
#define SJ_WIN_REP3_OFF_NET_ID                 0x008u /* NetworkID relative to Replica3* */
#define SJ_WIN_REP3_OFF_ALREADY_PRESER         0x178u /* Replica3::alreadyPreSerialized */
#define SJ_WIN_BS_OFF_BITS_USED                0x000u /* BitStream::numberOfBitsUsed */
#define SJ_WIN_BS_OFF_BITS_ALLOC               0x004u /* BitStream::numberOfBitsAllocated */
#define SJ_WIN_BS_OFF_READ_OFFSET              0x008u /* BitStream::readOffset */
#define SJ_WIN_BS_OFF_DATA                     0x010u /* BitStream::data */
#define SJ_WIN_RM3_SP_OFF_PRO_PRIORITY         0x134u /* SerializeParameters::pro[0].priority */
#define SJ_WIN_RM3_SP_OFF_PRO_RECEIPT          0x13cu /* SerializeParameters::pro[0].sendReceipt */
#define SJ_WIN_RM3_SP_OFF_WHEN_LAST_SER        0x150u /* SerializeParameters::whenLastSerialized */
#define SJ_WIN_RM3_LSR_OFF_LAST_BS             0x010u /* LastSerializationResult::lastSerializationResultBS */
#define SJ_WIN_RM3_WORLD_OFF_REPLICAS_DATA     0x010u /* RM3_World::replicaList.listArray */
#define SJ_WIN_RM3_WORLD_OFF_REPLICAS_SIZE     0x018u /* RM3_World::replicaList.list_size */
#define SJ_WIN_RM3_OLIST_OFF_SIZE              0x008u /* DataStructures::OrderedList::list_size */
#define SJ_WIN_RM3_OLIST_STRIDE                0x028u /* 40B OrderedList stride in vis maps */
#define SJ_WIN_RM3_VIS_MAP_SPAN                0xa00u /* 64 * 0x28B per vis map array */
#define SJ_WIN_RM3_VIS_MAP_SPAN2               0x1400u /* 2 * 64 * 0x28B (3rd vis map array) */
#define SJ_WIN_NETVAR_OFF_HASH_DEBUG_STR       0x048u /* net_hash debug string ptr */
#define SJ_WIN_RAKSTR_SHARED_OFF_CSTR          0x020u /* RakString::SharedString::c_str */

/* RM3 non-meta.inc networked component dirty-flag offsets (verified in Opt 14) */
#define SJ_WIN_DYNSHADOW_OFF_PRIOR_REP_FLAGS   0x029u /* cDynamicShadowComponent prior rep flags */
#define SJ_WIN_DYNSHADOW_OFF_DIRTY_REP_FLAGS   0x02au /* cDynamicShadowComponent dirty rep flags */
#define SJ_WIN_FOLLOWER_NET_OFF_REP_FLAGS      0x020u /* cFollowerComponent IReplica subobj rep flags */
#define SJ_WIN_LIGHTWATCH_OFF_IN_LIGHT         0x020u /* cLightWatcherComponent::mInLight */
#define SJ_WIN_LIGHTWATCH_OFF_PRIOR_REP_FLAGS  0x04cu /* cLightWatcherComponent prior rep flags */
#define SJ_WIN_LIGHTWATCH_OFF_DIRTY_REP_FLAGS  0x04du /* cLightWatcherComponent dirty rep flags */
#define SJ_WIN_MAPEXPL_OFF_DIRTY_REP_FLAGS     0x110u /* cMapExplorerComponent dirty rep flags */
#define SJ_WIN_MINIMAP_OFF_ALWAYS_OUTSIDE_VRS  0x03du /* cMiniMapEntityComponent::mAlwaysOutsideVRS */

/* cMap, cMapGrid, cNetworkClient & ServerListing Direct-Bridge read-only fields */
#define SJ_WIN_MAP_OFF_GRID_PTR                0x1a0u /* cMap::mGrid */
#define SJ_WIN_MAPGRID_OFF_WIDTH               0x010u /* cMapGrid::mWidth */
#define SJ_WIN_MAPGRID_OFF_HEIGHT              0x014u /* cMapGrid::mHeight */
#define SJ_WIN_NETCLI_OFF_USER_FLAGS           0x244u /* ClientTableEntry::user_flags */
#define SJ_WIN_NETCLI_OFF_PLAYER_AGE           0x246u /* ClientTableEntry::player_age */
#define SJ_WIN_NETCLI_OFF_IS_ADMIN             0x248u /* ClientTableEntry::is_admin */
#define SJ_WIN_NETCLI_OFF_IS_CONSEC_MATCH      0x350u /* ClientTableEntry::is_consecutive_match */
#define SJ_WIN_NETCLI_OFF_IS_FRIENDS           0x351u /* ClientTableEntry::is_playing_with_friends */
#define SJ_WIN_SRVLIST_OFF_MAX_PLAYERS         0x262u /* ServerListing::max_players */
#define SJ_WIN_SRVLIST_OFF_IS_DEDICATED        0x2dcu /* ServerListing::is_dedicated */
#define SJ_WIN_SRVLIST_OFF_IS_CLIENT_HOST      0x2ddu /* ServerListing::is_client_hosted */
#define SJ_WIN_SRVLIST_OFF_PVP_ENABLED         0x2deu /* ServerListing::pvp_enabled */

/* Bullet Physics sub-struct offsets (btTransform, btDbvtBroadphase, btDbvtNode,
   btUnionFind, btCompoundShape, btAlignedObjectArray & auxiliary body/world fields) */
#define SJ_WIN_BT_TR_OFF_ROW0                  0x000u /* btTransform::m_basis[0] */
#define SJ_WIN_BT_TR_OFF_ROW1                  0x010u /* btTransform::m_basis[1] */
#define SJ_WIN_BT_TR_OFF_ROW2                  0x020u /* btTransform::m_basis[2] */
#define SJ_WIN_BT_TR_OFF_ORIGIN                0x030u /* btTransform::m_origin */
#define SJ_WIN_BT_BODY_OFF_WORLD_ROW1          0x020u /* m_worldTransform.m_basis[1] */
#define SJ_WIN_BT_BODY_OFF_WORLD_ROW2          0x030u /* m_worldTransform.m_basis[2] */
#define SJ_WIN_BT_BODY_OFF_WORLD_ORIGIN        0x040u /* m_worldTransform.m_origin */
#define SJ_WIN_BT_BODY_OFF_INTERP_ORIGIN       0x080u /* m_interpolationWorldTransform.m_origin */
#define SJ_WIN_BT_BODY_OFF_COMPANION_ID        0x128u /* m_companionId / island deactivation gen */
#define SJ_WIN_BT_BODY_OFF_INV_INERTIA_WORLD   0x130u /* m_invInertiaTensorWorld (3x4 floats) */
#define SJ_WIN_BT_BODY_OFF_INV_INERTIA_LOCAL   0x1c0u /* m_invInertiaLocal (float[3]) */
#define SJ_WIN_BT_WORLD_OFF_DISPATCHER         0x028u /* btCollisionWorld::m_dispatcher1 */
#define SJ_WIN_BT_WORLD_OFF_FIXED_TIMESTEP     0x174u /* btDiscreteDynamicsWorld::m_fixedTimeStep */
#define SJ_WIN_BT_WORLD_OFF_SPEC_CONTACT_REST  0x17bu /* m_applySpeculativeContactRestitution */
#define SJ_WIN_BT_WORLD_OFF_PRED_MANIFOLDS_SZ  0x1acu /* m_predictiveManifolds.m_size */
#define SJ_WIN_BT_WORLD_OFF_PRED_MANIFOLDS_CAP 0x1b0u /* m_predictiveManifolds.m_capacity */
#define SJ_WIN_BT_WORLD_OFF_PRED_MANIFOLDS_DATA 0x1b8u /* m_predictiveManifolds.m_data */
#define SJ_WIN_BT_WORLD_OFF_PRED_MANIFOLDS_OWN 0x1c0u /* m_predictiveManifolds.m_ownsMemory */
#define SJ_WIN_BT_PROXY_OFF_UID                0x018u /* btBroadphaseProxy::m_uniqueId */
#define SJ_WIN_BT_DBVT_PROXY_OFF_LEAF          0x040u /* btDbvtProxy::leaf */
#define SJ_WIN_BT_DBVT_PROXY_OFF_STAGE         0x058u /* btDbvtProxy::stage */
#define SJ_WIN_BT_ARR_OFF_SIZE                 0x004u /* btAlignedObjectArray::m_size */
#define SJ_WIN_BT_ARR_OFF_DATA                 0x010u /* btAlignedObjectArray::m_data */
#define SJ_WIN_BT_DBVT_BP_OFF_SET0_ROOT        0x008u /* btDbvtBroadphase::m_sets[0].m_root */
#define SJ_WIN_BT_DBVT_BP_OFF_SET1_ROOT        0x068u /* btDbvtBroadphase::m_sets[1].m_root */
#define SJ_WIN_BT_DBVT_BP_OFF_PAIRCACHE        0x0e0u /* btDbvtBroadphase::m_paircache */
#define SJ_WIN_BT_DBVT_BP_OFF_CID              0x114u /* btDbvtBroadphase::m_cid */
#define SJ_WIN_BT_DBVT_BP_OFF_DEFER_COLLIDE    0x11du /* btDbvtBroadphase::m_deferedcollide */
#define SJ_WIN_BT_DBVT_NODE_OFF_VOLUME_MIN     0x000u /* btDbvtNode::volume.mi */
#define SJ_WIN_BT_DBVT_NODE_OFF_VOLUME_MAX     0x010u /* btDbvtNode::volume.mx */
#define SJ_WIN_BT_DBVT_NODE_OFF_CHILD0         0x028u /* btDbvtNode::childs[0] / data */
#define SJ_WIN_BT_DBVT_NODE_OFF_CHILD1         0x030u /* btDbvtNode::childs[1] */
#define SJ_WIN_BT_PCACHE_OFF_FILTER_CB         0x028u /* btHashedOverlappingPairCache::m_overlapFilterCallback */
#define SJ_WIN_BT_PAIR_STRIDE                  0x020u /* sizeof(btBroadphasePair) == 32B */
#define SJ_WIN_BT_PAIR_OFF_P0                  0x000u /* btBroadphasePair::m_pProxy0 */
#define SJ_WIN_BT_PAIR_OFF_P1                  0x008u /* btBroadphasePair::m_pProxy1 */
#define SJ_WIN_BT_CSHAPE_OFF_CHILDREN_SZ       0x01cu /* btCompoundShape::m_children.m_size */
#define SJ_WIN_BT_CSHAPE_OFF_LOCAL_AABB_MIN    0x040u /* btCompoundShape::m_localAabbMin */
#define SJ_WIN_BT_CSHAPE_OFF_LOCAL_AABB_MAX    0x050u /* btCompoundShape::m_localAabbMax */
#define SJ_WIN_BT_CSHAPE_OFF_MARGIN            0x06cu /* btCompoundShape::m_collisionMargin */

/* Compile-time ABI layout & sj_dst_abi.h / meta.inc consistency proofs */
_Static_assert(sizeof(SjMsvcPtrVec) == sizeof(SjMsvcProxyVec), "MSVC Klei std::vector must be 32B");
_Static_assert(sizeof(SjMsvcSpatialCell) == sizeof(SjMsvcSpatialCellAbi), "MSVC SpatialCell must be 40B");
_Static_assert(sizeof(SjZStreamWin64) == 0x58, "Win64 LLP64 z_stream must be 0x58B");
_Static_assert(offsetof(SjZStreamWin64, state) == 0x28, "z_stream::state must be +0x28");
_Static_assert(sizeof(SjSrvBtPair) == SJ_WIN_BT_PAIR_STRIDE, "Bullet btBroadphasePair must be 32B");
_Static_assert(sizeof(SjLunaReg) == sizeof(SjLunaRegMsvc), "MSVC Luna::RegType must be 24B");
_Static_assert(sizeof(SjMsvcTagSet) == sizeof(SjMsvcTagSetAbi), "MSVC cTagSet must be 0x50B");
_Static_assert(SJ_ENT_WIN_OFF_TAGSET + offsetof(SjMsvcTagSetAbi, dirty) == SJ_ENT_WIN_OFF_TAGS_DIRTY,
               "cEntity::mTags.dirty must match SJ_ENT_WIN_OFF_TAGS_DIRTY");
_Static_assert(SJ_ENT_WIN_OFF_NETVARS_TREE + offsetof(SjMsvcTreeHeader, size) == SJ_WIN_ENT_OFF_NETVARS_COUNT,
               "cEntity::mNetVars._Mysize must sit at +0x1b8");
_Static_assert(SJ_NETCOMP_WIN_OFF_REPLICA_SUBOBJ + SJ_WIN_REP3_OFF_NET_ID == SJ_WIN_NETCOMP_OFF_NET_ID,
               "cNetworkComponent Replica3::NetworkID offset");
_Static_assert(SJ_BT_BODY_WIN_OFF_WORLD_TRANSFORM + SJ_WIN_BT_TR_OFF_ORIGIN == SJ_WIN_BT_BODY_OFF_WORLD_ORIGIN,
               "btRigidBody::m_worldTransform.m_origin offset");
_Static_assert(SJ_BT_BODY_WIN_OFF_INTERP_WORLD_TRANSFORM + SJ_WIN_BT_TR_OFF_ORIGIN == SJ_WIN_BT_BODY_OFF_INTERP_ORIGIN,
               "btRigidBody::m_interpolationWorldTransform.m_origin offset");
_Static_assert(SJ_WIN_COMP_OFF_OWNER_ENT == SJ_TR_WIN_OFF_OWNER_ENT &&
               SJ_WIN_COMP_OFF_OWNER_ENT == SJ_PHYS_WIN_OFF_OWNER_ENT &&
               SJ_WIN_COMP_OFF_OWNER_ENT == SJ_ANIM_WIN_OFF_OWNER_ENT &&
               SJ_WIN_COMP_OFF_OWNER_ENT == SJ_SOUND_WIN_OFF_OWNER_ENT &&
               SJ_WIN_COMP_OFF_OWNER_ENT == SJ_FOLLOWER_WIN_OFF_OWNER_ENT,
               "cEntityComponent::mEntity must sit at +0x18");
_Static_assert(sizeof(SjMsvcBuildEntry) == 0x18, "MSVC BuildEntry must be 24B");
_Static_assert(sizeof(SjMsvcAnimEntry) == 0x50, "MSVC AnimEntry must be 80B");
_Static_assert(sizeof(SjMsvcBankEntry) == 0x30, "MSVC BankEntry must be 48B");
_Static_assert(offsetof(SjMsvcBankEntry, anim_beg) == 0x18, "BankEntry::anim_beg +0x18");
_Static_assert(offsetof(SjMsvcBankEntry, anim_end) == 0x20, "BankEntry::anim_end +0x20");
_Static_assert(sizeof(SjMsvcHashedString) == sizeof(SjDstHashedString), "MSVC HashedString must be 16B");
#ifdef _WIN32
_Static_assert(SJ_ENT_OFF_GUID == SJ_ENT_WIN_OFF_GUID &&
               SJ_ENT_OFF_NV_EVER_DIRTY == SJ_ENT_WIN_OFF_NV_EVER_DIRTY &&
               SJ_ENT_OFF_NV_DIRTY_REARM == SJ_ENT_WIN_OFF_NV_DIRTY_REARM &&
               SJ_TR_OFF_DIRTY_REP_FLAGS == SJ_TR_WIN_OFF_DIRTY_REP_FLAGS &&
               SJ_PHYS_OFF_BODY == SJ_PHYS_WIN_OFF_BODY &&
               SJ_ANIM_OFF_DRAWABLE == SJ_ANIM_WIN_OFF_DRAWABLE &&
               SJ_NETCOMP_OFF_REPLICA_SUBOBJ == SJ_NETCOMP_WIN_OFF_REPLICA_SUBOBJ &&
               SJ_NETVAR_OFF_VAL == SJ_NETVAR_WIN_OFF_VAL &&
               SJ_EM_OFF_SLEEP_ON == SJ_EM_WIN_OFF_SLEEP_ON &&
               SJ_SH_OFF_ENT_MAP == SJ_SH_WIN_OFF_ENT_MAP &&
               SJ_SIM_OFF_LUA_STATE == SJ_SIM_WIN_OFF_LUA_STATE &&
               SJ_BT_BODY_OFF_WORLD_TRANSFORM == SJ_BT_BODY_WIN_OFF_WORLD_TRANSFORM &&
               SJ_BT_WORLD_OFF_LOCAL_TIME == SJ_BT_WORLD_WIN_OFF_LOCAL_TIME &&
               SJ_BT_PROXY_OFF_COLLISION_FILTER_MASK == SJ_BT_PROXY_WIN_OFF_COLLISION_FILTER_MASK,
               "sj_dst_abi.h SJ_*_OFF_* aliases must resolve to Win64 meta.inc offsets");
#endif

/* =========================================================================
** Dual-Profile RVA Table & Shared State / Safe Win64 Patching Infrastructure
** ========================================================================= */

#define SRV_TAG_HASH_PLATFORM_WALK    0x383225a1u

static const SjWin64EngineRvas *g_srv_rvas = &g_sj_win64_rvas_srv_active;
static uintptr_t                g_srv_base = 0;
static int                      g_srv_verified = 0;
static sj_dst_opt_srv_log_fn    g_srv_log = NULL;
static sj_dst_opt_sim_gc_cb_fn  g_srv_sim_gc_client_cb = NULL;
static int                      g_srv_jit_reset_enabled = 0;
static int                      g_srv_bt_max_substeps_explicit = 0;
static int                      g_srv_client_vis_opt_enabled = 0;
static int                      g_srv_rm3_vismask_opt_enabled = 0;
static int                      g_srv_opt2_host_dirty = 0;
static int                      g_srv_opt6_getent_hooked = 0;
static int                      g_srv_opt31_deref_hooked = 0;

static inline int sj_srv_is_pure_client(void)
{
  const uint8_t *nm;
  if (!g_srv_rvas || !g_srv_rvas->is_client || !g_srv_base)
    return 0;
  nm = SJ_ABI_RD(const uint8_t *, g_srv_base, g_srv_rvas->g_netmgr);
  return (nm != NULL && SJ_ABI_RD(uint8_t, nm, SJ_WCLI_WIN_OFF_NETMGR_IS_SERVER) == 0u);
}

/* Matches cNetworkReplicaManager::RemoveReplicaFromAllMaps: three 64-slot
   OrderedList arrays at SJ_WCLI_WIN_OFF_RM3_VIS_MAPS_BASE, stride 0x28, size +0x08. */
static inline int sj_srv_opt2_rm_has_any_entries(const void *self)
{
  const uint8_t *base;
  uint32_t i;
  if (!self)
    return 0;
  base = SJ_ABI_CPTR(uint8_t, self, SJ_WCLI_WIN_OFF_RM3_VIS_MAPS_BASE);
  for (i = 0; i < 64u; i++, base += SJ_WIN_RM3_OLIST_STRIDE) {
    if (SJ_ABI_RD(uint32_t, base, SJ_WIN_RM3_OLIST_OFF_SIZE) != 0u ||
        SJ_ABI_RD(uint32_t, base, SJ_WIN_RM3_VIS_MAP_SPAN + SJ_WIN_RM3_OLIST_OFF_SIZE) != 0u ||
        SJ_ABI_RD(uint32_t, base, SJ_WIN_RM3_VIS_MAP_SPAN2 + SJ_WIN_RM3_OLIST_OFF_SIZE) != 0u) {
      return 1;
    }
  }
  return 0;
}

static int sj_srv_env_is_disabled(const char *name)
{
  const char *v = getenv(name);
  return (v && strcmp(v, "0") == 0);
}

#define SJ_SRV_ISLAND_SIZE  65536U
#define SJ_SRV_DETOUR_SLOT   64U
#define SJ_SRV_ISLAND_MIN_VA 0x100000UL

static uint8_t *g_srv_island = NULL;
static size_t   g_srv_island_used = 0;
static size_t   g_srv_island_cap = 0;

static uint8_t *sj_srv_alloc_near_island(uintptr_t near_addr, size_t sz)
{
  SYSTEM_INFO si;
  uintptr_t gran, map_sz, off;
  const uintptr_t max_off = 0x60000000UL;

  GetSystemInfo(&si);
  gran = (uintptr_t)(si.dwAllocationGranularity ? si.dwAllocationGranularity : 0x10000U);
  map_sz = (sz + gran - 1) & ~(gran - 1);

  for (off = gran; off <= max_off; off += gran) {
    uintptr_t candidates[2];
    int n = 0, k;
    candidates[n++] = (near_addr + off) & ~(gran - 1);
    if (near_addr > off + SJ_SRV_ISLAND_MIN_VA)
      candidates[n++] = (near_addr - off) & ~(gran - 1);

    for (k = 0; k < n; k++) {
      MEMORY_BASIC_INFORMATION mbi;
      uintptr_t cand = candidates[k];
      void *mem;
      intptr_t diff;

      if (VirtualQuery((LPCVOID)cand, &mbi, sizeof(mbi)) == 0)
        continue;
      if (mbi.State != MEM_FREE || mbi.RegionSize < map_sz)
        continue;
      mem = VirtualAlloc((LPVOID)cand, map_sz,
                         MEM_RESERVE | MEM_COMMIT,
                         PAGE_EXECUTE_READWRITE);
      if (!mem)
        continue;
      diff = (intptr_t)((uintptr_t)mem - near_addr);
      if (diff >= -0x70000000LL && diff <= 0x70000000LL) {
        g_srv_island_cap = (size_t)map_sz;
        return (uint8_t *)mem;
      }
      VirtualFree(mem, 0, MEM_RELEASE);
    }
  }
  return NULL;
}

static int sj_srv_verify_bytes_masked(uintptr_t rva, const uint8_t *expected,
                                      const uint8_t *mask, size_t len,
                                      const char *name)
{
  const uint8_t *p = (const uint8_t *)(g_srv_base + rva);
  size_t i;
  for (i = 0; i < len; i++) {
    if ((!mask || mask[i]) && p[i] != expected[i]) {
      if (g_srv_log) {
        g_srv_log("SrvOpt skip %s: signature mismatch at rva=0x%llx+0x%zx "
                  "(got %02x %02x %02x %02x %02x %02x %02x %02x)",
                  name, (unsigned long long)rva, i,
                  p[0], p[1], p[2], p[3], p[4], p[5], p[6], p[7]);
      }
      return 0;
    }
  }
  return 1;
}

static int sj_srv_verify_bytes(uintptr_t rva, const uint8_t *expected,
                               size_t len, const char *name)
{
  return sj_srv_verify_bytes_masked(rva, expected, NULL, len, name);
}

static int sj_srv_verify_vtable_slot(uintptr_t vtable_rva, size_t slot_idx,
                                     uintptr_t expected_fn_rva, const char *name)
{
  uintptr_t *slot = (uintptr_t *)(g_srv_base + vtable_rva) + slot_idx;
  uintptr_t expected = g_srv_base + expected_fn_rva;
  if (*slot != expected) {
    if (g_srv_log) {
      g_srv_log("SrvOpt skip %s: vtable[0x%llx][%zu] mismatch "
                "(expected 0x%llx got 0x%llx)",
                name, (unsigned long long)vtable_rva, slot_idx,
                (unsigned long long)expected, (unsigned long long)*slot);
    }
    return 0;
  }
  return 1;
}

static int sj_srv_patch_vtable_slot(uintptr_t vtable_rva, size_t slot_idx,
                                    uintptr_t expected_fn_rva, uintptr_t new_fn,
                                    uintptr_t *out_orig, const char *name)
{
  uintptr_t *slot = (uintptr_t *)(g_srv_base + vtable_rva) + slot_idx;
  uintptr_t expected = g_srv_base + expected_fn_rva;
  DWORD old_prot = 0;

  if (!sj_srv_verify_vtable_slot(vtable_rva, slot_idx, expected_fn_rva, name))
    return 0;
  if (!VirtualProtect(slot, sizeof(uintptr_t), PAGE_READWRITE, &old_prot)) {
    if (g_srv_log)
      g_srv_log("SrvOpt skip %s: VirtualProtect vtable failed (err=%lu)",
                name, (unsigned long)GetLastError());
    return 0;
  }
  *slot = new_fn;
  VirtualProtect(slot, sizeof(uintptr_t), old_prot, &old_prot);
  if (out_orig)
    *out_orig = expected;
  return 1;
}

static int sj_srv_patch_bytes_masked(uintptr_t rva, const uint8_t *expected,
                                     const uint8_t *mask, size_t verify_len,
                                     size_t patch_off,
                                     const uint8_t *patch_data, size_t patch_len,
                                     const char *name)
{
  uint8_t *site = (uint8_t *)(g_srv_base + rva);
  DWORD old_prot = 0;

  if (!sj_srv_verify_bytes_masked(rva, expected, mask, verify_len, name))
    return 0;
  if (!VirtualProtect(site + patch_off, patch_len, PAGE_EXECUTE_READWRITE, &old_prot)) {
    if (g_srv_log)
      g_srv_log("SrvOpt skip %s: VirtualProtect RWX failed (err=%lu)",
                name, (unsigned long)GetLastError());
    return 0;
  }
  memcpy(site + patch_off, patch_data, patch_len);
  FlushInstructionCache(GetCurrentProcess(), site + patch_off, patch_len);
  VirtualProtect(site + patch_off, patch_len, old_prot, &old_prot);
  return 1;
}

static int sj_srv_patch_bytes(uintptr_t rva, const uint8_t *expected,
                              size_t verify_len, size_t patch_off,
                              const uint8_t *patch_data, size_t patch_len,
                              const char *name)
{
  return sj_srv_patch_bytes_masked(rva, expected, NULL, verify_len, patch_off,
                                   patch_data, patch_len, name);
}

static int sj_srv_install_detour_masked(uintptr_t rva, const uint8_t *expected,
                                        const uint8_t *mask, size_t verify_len,
                                        size_t stolen_len,
                                        uintptr_t hook_fn, uintptr_t *out_orig,
                                        const char *name)
{
  uint8_t *site = (uint8_t *)(g_srv_base + rva);
  uint8_t *entry_stub;
  uint8_t *orig_stub;
  uintptr_t resume_addr;
  intptr_t rel;
  int32_t rel32;
  DWORD old_prot = 0;

  if (stolen_len < 5 || stolen_len > 16 || verify_len < stolen_len)
    return 0;
  if (!sj_srv_verify_bytes_masked(rva, expected, mask, verify_len, name))
    return 0;

  if (!g_srv_island) {
    g_srv_island = sj_srv_alloc_near_island(g_srv_base + g_srv_rvas->island_anchor,
                                            SJ_SRV_ISLAND_SIZE);
    if (!g_srv_island) {
      if (g_srv_log)
        g_srv_log("SrvOpt skip %s: VirtualAlloc near island failed", name);
      return 0;
    }
  }
  if (g_srv_island_used + SJ_SRV_DETOUR_SLOT > g_srv_island_cap) {
    if (g_srv_log)
      g_srv_log("SrvOpt skip %s: trampoline island exhausted", name);
    return 0;
  }

  entry_stub = g_srv_island + g_srv_island_used;
  orig_stub  = entry_stub + 16;
  rel = (intptr_t)(entry_stub - (site + 5));
  if (rel < INT32_MIN || rel > INT32_MAX) {
    if (g_srv_log)
      g_srv_log("SrvOpt skip %s: rel32 out of range", name);
    return 0;
  }
  rel32 = (int32_t)rel;

  /* Entry redirect: jmp qword ptr [rip+0]; <hook_fn> */
  entry_stub[0] = 0xff;
  entry_stub[1] = 0x25;
  entry_stub[2] = 0x00;
  entry_stub[3] = 0x00;
  entry_stub[4] = 0x00;
  entry_stub[5] = 0x00;
  memcpy(entry_stub + 6, &hook_fn, sizeof(hook_fn));
  entry_stub[14] = 0x90;
  entry_stub[15] = 0x90;

  /* Call-original trampoline: <stolen prologue> + abs jmp to site+stolen_len */
  memcpy(orig_stub, site, stolen_len);
  orig_stub[stolen_len + 0] = 0xff;
  orig_stub[stolen_len + 1] = 0x25;
  orig_stub[stolen_len + 2] = 0x00;
  orig_stub[stolen_len + 3] = 0x00;
  orig_stub[stolen_len + 4] = 0x00;
  orig_stub[stolen_len + 5] = 0x00;
  resume_addr = (uintptr_t)(site + stolen_len);
  memcpy(orig_stub + stolen_len + 6, &resume_addr, sizeof(resume_addr));

  FlushInstructionCache(GetCurrentProcess(), entry_stub, SJ_SRV_DETOUR_SLOT);
  if (out_orig)
    *out_orig = (uintptr_t)orig_stub;

  if (!VirtualProtect(site, stolen_len, PAGE_EXECUTE_READWRITE, &old_prot)) {
    if (g_srv_log)
      g_srv_log("SrvOpt skip %s: VirtualProtect RWX failed (err=%lu)",
                name, (unsigned long)GetLastError());
    if (out_orig) *out_orig = 0;
    return 0;
  }

  site[0] = 0xe9;
  memcpy(site + 1, &rel32, sizeof(rel32));
  if (stolen_len > 5)
    memset(site + 5, 0x90, stolen_len - 5);

  FlushInstructionCache(GetCurrentProcess(), site, stolen_len);
  VirtualProtect(site, stolen_len, old_prot, &old_prot);
  g_srv_island_used += SJ_SRV_DETOUR_SLOT;
  return 1;
}

static int sj_srv_install_detour(uintptr_t rva, const uint8_t *expected,
                                 size_t verify_len, size_t stolen_len,
                                 uintptr_t hook_fn, uintptr_t *out_orig,
                                 const char *name)
{
  return sj_srv_install_detour_masked(rva, expected, NULL, verify_len,
                                      stolen_len, hook_fn, out_orig, name);
}

static uint8_t *sj_srv_alloc_island_bytes(size_t nbytes)
{
  size_t aligned = (nbytes + 15u) & ~(size_t)15u;
  uint8_t *out;
  if (!g_srv_island) {
    g_srv_island = sj_srv_alloc_near_island(g_srv_base + g_srv_rvas->island_anchor,
                                            SJ_SRV_ISLAND_SIZE);
    if (!g_srv_island)
      return NULL;
  }
  if (g_srv_island_used + aligned > g_srv_island_cap)
    return NULL;
  out = g_srv_island + g_srv_island_used;
  g_srv_island_used += aligned;
  return out;
}

static int sj_srv_patch_call_rel32_to_stub(uintptr_t call_rva,
                                           const uint8_t expected5[5],
                                           const uint8_t *stub,
                                           const char *name)
{
  uint8_t *site = (uint8_t *)(g_srv_base + call_rva);
  intptr_t rel = (intptr_t)(stub - (site + 5));
  int32_t rel32;
  uint8_t patch[5];

  if (rel < INT32_MIN || rel > INT32_MAX) {
    if (g_srv_log)
      g_srv_log("SrvOpt skip %s: call rel32 out of range", name);
    return 0;
  }
  rel32 = (int32_t)rel;
  patch[0] = 0xe8;
  memcpy(patch + 1, &rel32, 4);
  return sj_srv_patch_bytes(call_rva, expected5, 5, 0, patch, 5, name);
}

#if defined(STARVEJIT) && LJ_GC64
static inline int32_t sj_srv_shape_find_slot(const SJShape *sh, const GCstr *key)
{
  uint32_t mask, idx;
  uint8_t ent;
  if (!sh || sh->nkeys == 0)
    return -1;
  mask = (uint32_t)sh->hash_mask;
  idx = key->sid & mask;
  while ((ent = sh->slot_hash[idx]) != 0) {
    uint32_t slot = (uint32_t)ent - 1u;
    if (sh->keys[slot] == key)
      return (int32_t)slot;
    idx = (idx + 1u) & mask;
  }
  return -1;
}
#endif

static inline cTValue *sj_srv_lj_tab_getstr_fast(const GCtab *t, const GCstr *key)
{
  const Node *n;
  uint64_t ktv;
  if (!t || !key) return NULL;
#if defined(STARVEJIT) && LJ_GC64
  if (!(t->sj_str_bloom & (1u << (key->sid & 31u))))
    return NULL;
  if (sj_tab_is_shaped(t)) {
    int32_t slot = sj_srv_shape_find_slot(sj_tab_shape(t), key);
    return (slot >= 0) ? &tvref(t->array)[slot] : NULL;
  }
#endif
  n = hashstr(t, key);
  ktv = ((uint64_t)LJ_TSTR << 47) | (uint64_t)(uintptr_t)key;
  do {
    if (n->key.u64 == ktv)
      return &n->val;
  } while ((n = nextnode(n)));
  return NULL;
}

static void sj_srv_seal_island(void)
{
  DWORD old_prot = 0;
  if (g_srv_island && g_srv_island_used > 0) {
    VirtualProtect(g_srv_island, g_srv_island_cap, PAGE_EXECUTE_READ, &old_prot);
    FlushInstructionCache(GetCurrentProcess(), g_srv_island, g_srv_island_used);
  }
}

