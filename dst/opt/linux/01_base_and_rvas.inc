/*
** StarveJIT Linux x86-64 DST Dedicated Server C++ Engine Optimizations
** (PIE ELF64 — Build-neutral base includes, helpers & active build RVA slices)
*/

#define _GNU_SOURCE
#include <ctype.h>
#include <emmintrin.h>
#include <errno.h>
#include <fcntl.h>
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
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#include <xmmintrin.h>

#include "../sj_dst_opt_linux.h"
#include "../../inject/sj_dst_guid.h"
#ifndef STARVEJIT_OPT_UNIT_TEST
#include "luajit.h"
#include "lauxlib.h"
#include "lj_tab.h"
#include "lj_gc.h"
#else
#include "luajit.h"
#include "lauxlib.h"
#include "lj_tab.h"
#endif

/* Canonical component-MT cache states shared with vm/src/lj_api.c (P0-3). */
#ifndef SJ_COMP_MT_SAFE
#define SJ_COMP_MT_SAFE   1u
#define SJ_COMP_MT_UNSAFE 2u
#define SJ_COMP_MT_PROP   3u
#endif

static int sj_source_is_stock_script(const char *src, const char *rel_path);

#if defined(STARVEJIT_OPT_UNIT_TEST) || defined(STARVEJIT_HAS_ENTITY_SKIP_PROBES)
static int sj_verify_fn_source(lua_State *L, int fn_idx, const char *rel_script,
                               const void **cached_ptr)
{
  const void *fn_ptr;
  if (!lua_isfunction(L, fn_idx))
    return 0;
  fn_ptr = lua_topointer(L, fn_idx);
  if (!*cached_ptr) {
    lua_Debug ar;
    memset(&ar, 0, sizeof(ar));
    lua_pushvalue(L, fn_idx);
    if (!lua_getinfo(L, ">S", &ar) ||
        !sj_source_is_stock_script(ar.source, rel_script))
      return 0;
    *cached_ptr = fn_ptr;
    return 1;
  }
  if (fn_ptr == *cached_ptr)
    return 1;
  return 0;
}
#endif

static inline void sj_ro_mt_epoch_bump(uint32_t *epoch, uint32_t *gen, size_t n)
{
  if (++(*epoch) == 0u) {
    if (gen && n > 0u)
      memset(gen, 0, n * sizeof(uint32_t));
    *epoch = 1u;
  }
}

#ifdef STARVEJIT_OPT_UNIT_TEST
#define SJ_OPT_API
#else
#define SJ_OPT_API static __attribute__((unused))
#endif

/* Build-invariant Klei component TypeID & tag SDBM/FNV hashes */
#define DST_COMP_TYPEID_TRANSFORM        0x36e2166cu
#define DST_COMP_TYPEID_ANIMSTATE        0x1f59da00u
#define DST_COMP_TYPEID_NETWORK          0x64d5c3eeu
#define DST_COMP_TYPEID_SOUND            0xeea70effu
#define DST_COMP_TYPEID_PHYSICS          0xea2ffc07u
#define DST_COMP_TYPEID_FOLLOWER         0x3f8e281eu
#define DST_COMP_TYPEID_MINIMAP          0xdf465b08u
#define DST_COMP_TYPEID_LIGHT            0xb7134338u
#define DST_COMP_TYPEID_DYNSHADOW        0x56462bdfu
#define DST_COMP_TYPEID_NET6C28          0xb66c4a9bu
#define DST_COMP_TYPEID_NET7148          0x8a4ef7a6u
#define DST_COMP_TYPEID_NET7BF8          0x7eebc81du
#define DST_COMP_TYPEID_UITRANSFORM      0xd74dae38u
#define DST_TAG_HASH_PLATFORM_WALK       0x383225a1u

/* Active DST build identities, typed ABI layouts, contracts & PIE RVAs */
#include "../../builds/active_meta.inc"
#include "../../builds/active_linux_rvas.inc"
#include "../sj_dst_abi.h"
#include "../common/sj_opt_common_base.h"
#include "../common/sj_opt_tagset_spatial.h"
#include "../common/sj_opt_db_guards.h"
#include "../common/sj_opt_caches_rm3.h"
#include "../common/sj_opt_bullet_empu.h"

#ifdef STARVEJIT_OPT_UNIT_TEST
static inline const Node *sj_guid_hash(const GCtab *t, const TValue *key,
                                       uint64_t inv, uint32_t divisor)
{
  if (divisor == (t->hmask | 1u)) {
    uint32_t slot = sj_guid_remainder(key->u32.lo + key->u32.hi, inv, divisor);
    return &noderef(t->node)[slot];
  }
  return hashnum(t, key);
}
static inline cTValue *sj_lj_tab_getu32_fastmod(const GCtab *t, uint32_t k,
                                                uint64_t inv, uint32_t divisor)
{
  return sj_common_lj_tab_getu32_fastmod(t, k, inv, divisor);
}
static inline cTValue *sj_lj_tab_getu32_fast(const GCtab *t, uint32_t k)
{
  return sj_common_lj_tab_getu32_fast(t, k);
}
#endif

static int sj_source_is_stock_script(const char *src, const char *rel_path)
{
  return sj_common_source_is_stock_script(src, rel_path);
}

/* Disassembler-verified Linux x86-64 sub-object, internal sub-field & vtable
** byte-offset constants for Part-A slices (01..13_*.inc) not in the 19
** top-level meta.inc layout tables. Scoped with SJ_LA_* to prevent any macro
** or enum collision across unity-TU slices. */
/* Trampoline low-VA guard */
#define SJ_LA_TRAMP_MIN_VA_GUARD            0x100000

/* Itanium C++ ABI & Klei cComponent / Replica3 / cNetVar vtable byte offsets */
#define SJ_LA_VTBL_OFF_DTOR                 0x00
#define SJ_LA_VTBL_OFF_DEL_DTOR             0x08
#define SJ_LA_DRAWABLE_VTBL_OFF_GET_SORT    0x10 /* cDrawableAnim::GetSortOrder */
#define SJ_LA_NV_VTBL_OFF_SERIALIZE         0x10 /* cNetVar::Serialize (slot 2) */
#define SJ_LA_NETIDOBJ_VTBL_OFF_GET_ID      0x20 /* NetworkIDObject::GetNetworkID */
#define SJ_LA_COMP_VTBL_OFF_POST_UPDATE     0x28 /* cComponent::PostUpdate (slot 5) */
#define SJ_LA_COMP_VTBL_OFF_GET_TYPEID      0x38 /* cComponent::GetComponentTypeID (slot 7) */
#define SJ_LA_NV_VTBL_OFF_SET_LOCAL         0x38 /* cNetVar::SetLocal (slot 7) */
#define SJ_LA_COMP_VTBL_OFF_POST_SPAWN      0x40 /* cComponent::PostSpawn (slot 8) */
#define SJ_LA_NV_VTBL_OFF_SET               0x40 /* cNetVar::Set (slot 8) */
#define SJ_LA_REP3_VTBL_OFF_QCONSTR         0x48 /* Replica3::QueryConstruction */
#define SJ_LA_REP3_VTBL_OFF_QDESTR          0x50 /* Replica3::QueryDestruction */
#define SJ_LA_CONN_RM3_VTBL_OFF_QCM         0x50 /* Connection_RM3::QueryConstructionMode */
#define SJ_LA_CONN_RM3_VTBL_OFF_QRL         0x58 /* Connection_RM3::QueryReplicaList */
#define SJ_LA_CONN_RM3_VTBL_OFF_SEND_CONSTR 0x78 /* Connection_RM3::SendConstruction */
#define SJ_LA_COMP_VTBL_OFF_AS_NET          0x88 /* cComponent::GetNetworkInterface */
#define SJ_LA_COMP_VTBL_OFF_USES_U32_SIZE   0x98 /* Uses32BitSize (0x6ea50 / 0xbbcc0) */
#define SJ_LA_COMP_VTBL_OFF_POST_SERIALIZE  0xb0 /* PostSerialize */
#define SJ_LA_COMP_VTBL_OFF_SET_PRISTINE    0xb8 /* SetPristine */
#define SJ_LA_TR_VTBL_OFF_GET_LOCAL_POS     0xf0 /* cTransformComponent::GetLocalPosition */
#define SJ_LA_TR_VTBL_OFF_GET_WORLD_POS     0xf8 /* cTransformComponent::GetWorldPosition */
#define SJ_LA_REP3_VTBL_OFF_SKIP            0x140 /* KleiReplica3::ShouldSkipQuery */
#define SJ_LA_BT_PC_VTBL_OFF_ADD_PAIR       0x10 /* btOverlappingPairCache::addOverlappingPair */
#define SJ_LA_BT_PC_VTBL_OFF_REM_PAIR       0x18 /* btOverlappingPairCache::removeOverlappingPair */
#define SJ_LA_BT_PC_VTBL_OFF_REM_PROXY      0x20 /* removeOverlappingPairsContainingProxy */
#define SJ_LA_BT_PC_VTBL_OFF_CLEAN_PROXY    0x50 /* btOverlappingPairCache::cleanProxyFromPairs */

/* cSceneNode & cScene (auto-extracted in meta.inc) */
#define SJ_LA_SCENENODE_OFF_QT_NODE         SJ_SCENENODE_LIN_OFF_QT_NODE
#define SJ_LA_SCENENODE_OFF_DIRTY           SJ_SCENENODE_LIN_OFF_DIRTY
#define SJ_LA_SCENE_OFF_ROOT_QT_NODE        SJ_SCENE_LIN_OFF_ROOT_QT_NODE

/* cEntity Linux internal sub-fields (auto-extracted in meta.inc) */
#define SJ_LA_ENT_OFF_FOLLOWERS_BEGIN       SJ_ENT_LIN_OFF_FOLLOWERS_BEGIN
#define SJ_LA_ENT_OFF_FOLLOWERS_END         SJ_ENT_LIN_OFF_FOLLOWERS_END
#define SJ_LA_ENT_OFF_SPAWN_STEP            SJ_ENT_LIN_OFF_SPAWN_STEP
#define SJ_LA_ENT_OFF_REG_TAG_MASK0         SJ_ENT_LIN_OFF_REG_TAG_IDS
#define SJ_LA_ENT_OFF_REG_TAG_MASK1         (SJ_ENT_LIN_OFF_REG_TAG_IDS + 0x08u)
#define SJ_LA_ENT_OFF_SENT_TAGS_VEC         SJ_ENT_LIN_OFF_PREV_SER_TAGS
#define SJ_LA_ENT_OFF_POST_FLUSHED          SJ_ENT_LIN_OFF_POST_FLUSHED
#define SJ_LA_ENT_OFF_CLICKABLE             SJ_ENT_LIN_OFF_CLICKABLE
#define SJ_LA_ENT_OFF_MINIMAP_COMP          SJ_ENT_LIN_OFF_SPATIAL_NODE
#define SJ_LA_ENT_OFF_SJ_PAD_IDX            (SJ_ENT_LIN_OFF_SLEEP_CHECK_STATE + 0x04u) /* 4B tail padding in cEntity */

/* cEntityManager, cComponent & cComponentList (auto-extracted in meta.inc) */
#define SJ_LA_EM_OFF_REM_ENTS_BEGIN         SJ_EM_LIN_OFF_REM_ENTS_BEGIN
#define SJ_LA_EM_OFF_REM_ENTS_END           SJ_EM_LIN_OFF_REM_ENTS_END
#define SJ_LA_COMP_OFF_AWAKE                SJ_COMP_LIN_OFF_AWAKE
#define SJ_LA_COMP_OFF_OWNER_ENT            SJ_COMP_LIN_OFF_OWNER_ENT
#define SJ_LA_COMPLIST_OFF_ALL_BEGIN        SJ_CPOOL_LIN_OFF_ALL_BEGIN
#define SJ_LA_COMPLIST_OFF_ALL_END          SJ_CPOOL_LIN_OFF_ALL_END
#define SJ_LA_COMPLIST_OFF_AWAKE_BEGIN      SJ_CPOOL_LIN_OFF_AWAKE_BEGIN
#define SJ_LA_COMPLIST_OFF_AWAKE_END        SJ_CPOOL_LIN_OFF_AWAKE_END
#define SJ_LA_COMPLIST_OFF_AWAKE_ONLY       SJ_CPOOL_LIN_OFF_IS_SPLIT

/* cTransformComponent internal fields (auto-extracted in meta.inc) */
#define SJ_LA_TR_OFF_PHYSICS_COMP           SJ_TR_LIN_OFF_PHYSICS_COMP
#define SJ_LA_TR_OFF_WORLD_POS_X            SJ_TR_LIN_OFF_WORLD_POS_X
#define SJ_LA_TR_OFF_WORLD_POS_Y            SJ_TR_LIN_OFF_WORLD_POS_Y
#define SJ_LA_TR_OFF_WORLD_POS_Z            SJ_TR_LIN_OFF_WORLD_POS_Z
#define SJ_LA_TR_OFF_FACING_MODEL           SJ_TR_LIN_OFF_FACING_MODEL
#define SJ_LA_TR_OFF_INTERP_Q0              SJ_TR_LIN_OFF_INTERP_Q0
#define SJ_LA_TR_OFF_INTERP_Q1              SJ_TR_LIN_OFF_INTERP_Q1

/* cPhysicsWaker, cSoundEmitterComponent, cDynamicShadow, cLightWatcher, cPathfinder & net comps */
#define SJ_LA_PHYS_WAKER_OFF_ENABLED        SJ_PHYS_WAKER_LIN_OFF_ENABLED
#define SJ_LA_SOUND_OFF_KILLQ_BEGIN         SJ_SOUND_LIN_OFF_KILLQ_BEGIN
#define SJ_LA_SOUND_OFF_KILLQ_END           SJ_SOUND_LIN_OFF_KILLQ_END
#define SJ_LA_SOUND_OFF_NAMED_TREE          SJ_SOUND_LIN_OFF_NAMED_TREE
#define SJ_LA_SOUND_NODE_OFF_EVENT          0x30 /* std::pair<const HashedString, FMOD::Event*>.second */
#define SJ_LA_DYNSHADOW_OFF_SIZE_W          SJ_DYNSHADOW_LIN_OFF_SIZE_W
#define SJ_LA_DYNSHADOW_OFF_SIZE_H          SJ_DYNSHADOW_LIN_OFF_SIZE_H
#define SJ_LA_DYNSHADOW_OFF_ENABLED         SJ_DYNSHADOW_LIN_OFF_ENABLED
#define SJ_LA_DYNSHADOW_OFF_PRIOR_REP_FLAGS SJ_DYNSHADOW_LIN_OFF_PRIOR_REP_FLAGS
#define SJ_LA_DYNSHADOW_OFF_DIRTY_REP_FLAGS SJ_DYNSHADOW_LIN_OFF_DIRTY_REP_FLAGS
#define SJ_LA_LW_OFF_IN_LIGHT               SJ_LIGHTWATCH_LIN_OFF_IN_LIGHT
#define SJ_LA_LW_OFF_LIGHT_VAL              SJ_LIGHTWATCH_LIN_OFF_LIGHT_VAL
#define SJ_LA_PF_OFF_WORLD_GRID             SJ_PF_LIN_OFF_WORLD_GRID
#define SJ_LA_NET7148_OFF_PRIOR_REP_FLAGS   SJ_LIGHTWATCH_LIN_OFF_PRIOR_REP_FLAGS
#define SJ_LA_NET7148_OFF_DIRTY_REP_FLAGS   SJ_LIGHTWATCH_LIN_OFF_DIRTY_REP_FLAGS
#define SJ_LA_NET7BF8_OFF_REP_FLAGS         0x20 /* IReplica subobj rep flags */
#define SJ_LA_NET6C28_OFF_DIRTY_REP_FLAGS   SJ_MAPEXPL_LIN_OFF_DIRTY_REP_FLAGS
#define SJ_LA_SHARDCLI_OFF_DIRTY            SJ_SHARDCLI_LIN_OFF_DIRTY
#define SJ_LA_SHARDCLI_OFF_READY            SJ_SHARDCLI_LIN_OFF_READY

/* cAnimManager sorted table layouts (FindBuild 24B, FindAnim 40B bank / 80B anim) */
#define SJ_LA_ANIM_BUILD_ENTRY_SIZE         24
#define SJ_LA_ANIM_BUILD_OFF_PTR            SJ_ANIMMGR_LIN_OFF_BUILD_PTR
#define SJ_LA_ANIM_BANK_ENTRY_SIZE          40
#define SJ_LA_ANIM_BANK_OFF_ANIMS_BEGIN     SJ_ANIMMGR_LIN_OFF_BANK_ANIMS_BEGIN
#define SJ_LA_ANIM_BANK_OFF_ANIMS_END       SJ_ANIMMGR_LIN_OFF_BANK_ANIMS_END
#define SJ_LA_ANIM_DEF_ENTRY_SIZE           80

/* cSimulation & cGame internal fields (auto-extracted in meta.inc) */
#define SJ_LA_SIM_OFF_PUSH_EVENT_REF        SJ_SIM_LIN_OFF_PUSH_EVENT_REF
#define SJ_LA_SIM_OFF_AMBIENT_R             SJ_SIM_LIN_OFF_AMBIENT_RGBA
#define SJ_LA_SIM_OFF_AMBIENT_G             (SJ_SIM_LIN_OFF_AMBIENT_RGBA + 1u)
#define SJ_LA_SIM_OFF_AMBIENT_B             (SJ_SIM_LIN_OFF_AMBIENT_RGBA + 2u)
#define SJ_LA_GAME_OFF_SHUTDOWN_STATE       SJ_GAME_LIN_OFF_SIM_STATE

/* cNetVar, cNetworkComponent, Replica3, RM3, NetworkManager, BitStream & TileChunk */
#define SJ_LA_NV_FLAG_EVENT_PENDING         0x01
#define SJ_LA_NV_FLAG_WIRE_DIRTY            0x02
#define SJ_LA_NV_FLAG_LOCAL_SET             0x04
#define SJ_LA_NV_FLAG_NONDEFAULT            0x08
#define SJ_LA_NV_OFF_SJ_SLOT_IDX            0x0a /* 2B cache slot stamp in cNetVar pad */
#define SJ_LA_NV_OFF_SJ_LAYOUT_GEN          0x0c /* 4B layout gen stamp in cNetVar pad */
#define SJ_LA_RAKSTR_SHARED_OFF_CSTR        0x20 /* RakString::SharedString::c_str */
#define SJ_LA_NETCOMP_OFF_NETWORK_ID        0x028 /* NetworkIDObject::networkID in cNetworkComponent */
#define SJ_LA_NETCOMP_OFF_CLI_HIDDEN_MASK   SJ_NETCOMP_LIN_OFF_CLI_HIDDEN_MASK
#define SJ_LA_NETCOMP_OFF_CLASSIFY_ADDR     SJ_NETCOMP_LIN_OFF_CLASSIFY_ADDR
#define SJ_LA_REPLICA3_OFF_PRESER_DIRTY     0x178 /* Replica3 pre-serialize dirty byte */
#define SJ_LA_REPLICA3_OFF_REF_IDX          0x188 /* Replica3 reference index (0x3104f0) */
#define SJ_LA_REPLICA3_OFF_SJ_PAD_GEN       0x18c /* 4B padding generation stamp (Opt 75A-2) */
#define SJ_LA_REPLICA3_OFF_VIS_MASK         0x190 /* Replica3 hidden-from-clients bitmask */
#define SJ_LA_OL_OFF_DATA                   0x00 /* DataStructures::OrderedList / List */
#define SJ_LA_OL_OFF_SIZE                   0x08
#define SJ_LA_OL_OFF_CAP                    0x0c
#define SJ_LA_OL_OFF_UNSORTED               0x20
#define SJ_LA_RM_OFF_PENDING_LISTS          0x08a8 /* Klei ReplicaManager per-slot OrderedLists */
#define SJ_LA_RM_OFF_CONSTRUCTED_LISTS      0x12a8
#define SJ_LA_RM_OFF_ALREADY_LISTS          0x1ca8
#define SJ_LA_RM_SLOT_STRIDE                0x28
#define SJ_LA_CONN_RM3_OFF_SYS_ADDR         0x20 /* Connection_RM3::destinationConnection (0x3103b0) */
#define SJ_LA_CONN_RM3_OFF_SYS_ADDR_PORT    0x28
#define SJ_LA_CONN_RM3_OFF_CONSTR_OL        0x30
#define SJ_LA_CONN_RM3_OFF_CONSTR_SIZE      0x38
#define SJ_LA_CONN_RM3_OFF_CONSTR_CAP       0x3c
#define SJ_LA_CONN_RM3_OFF_QUERY_LIST       0x50
#define SJ_LA_CONN_RM3_OFF_QUERY_SIZE       0x58
#define SJ_LA_CONN_RM3_OFF_QUERY_CAP        0x5c
#define SJ_LA_CONN_RM3_OFF_NEW_REPS         0x70
#define SJ_LA_CONN_RM3_OFF_NEW_SIZE         0x78
#define SJ_LA_CONN_RM3_OFF_NEW_CAP          0x7c
#define SJ_LA_CONN_RM3_OFF_DES_REPS         0x80
#define SJ_LA_CONN_RM3_OFF_DES_SIZE         0x88
#define SJ_LA_CONN_RM3_OFF_DES_CAP          0x8c
#define SJ_LA_RM3_OFF_SEND_PARAM0           0x08
#define SJ_LA_RM3_OFF_SEND_PARAM1           0x18
#define SJ_LA_RM3_OFF_SEND_PARAM2           0x20
#define SJ_LA_NM_OFF_REPLICA_MGR            SJ_NETMGR_LIN_OFF_REPLICA_MGR
#define SJ_LA_NM_OFF_IS_CLIENT              SJ_NETMGR_LIN_OFF_IS_CLIENT
#define SJ_LA_NM_OFF_IS_SERVER              SJ_NETMGR_LIN_OFF_IS_SERVER
#define SJ_LA_NM_OFF_SESSION                SJ_NETMGR_LIN_OFF_SESSION
#define SJ_LA_NETSESS_OFF_MAX_PLAYERS       SJ_NETSESS_LIN_OFF_MAX_PLAYERS
#define SJ_LA_NETSESS_OFF_IS_DEDICATED      SJ_NETSESS_LIN_OFF_IS_DEDICATED
#define SJ_LA_NETSESS_OFF_IS_CLIENT_HOSTED  SJ_NETSESS_LIN_OFF_IS_CLIENT_HOSTED
#define SJ_LA_NETSESS_OFF_PVP_ENABLED       SJ_NETSESS_LIN_OFF_PVP_ENABLED
#define SJ_LA_NETSESS_OFF_CLIENTS_RB_ROOT   0x370 /* mClients RB-tree root (0x202e60) */
#define SJ_LA_NETSESS_OFF_CLIENTS_RB_COUNT  0x388 /* mClients RB-tree node_count */
#define SJ_LA_NETCLI_OFF_SLOT_MASK          SJ_NETCLI_LIN_OFF_SLOT_MASK
#define SJ_LA_RAK_BS_OFF_BITS_USED          0x00 /* RakNet::BitStream */
#define SJ_LA_RAK_BS_OFF_BITS_ALLOC         0x04
#define SJ_LA_RAK_BS_OFF_DATA               0x10
#define SJ_LA_TILECHUNK_OFF_LAST_BS         SJ_TILECHUNK_LIN_OFF_LAST_BS
#define SJ_LA_TILECHUNK_OFF_CX              SJ_TILECHUNK_LIN_OFF_CX
#define SJ_LA_TILECHUNK_OFF_CY              SJ_TILECHUNK_LIN_OFF_CY
#define SJ_LA_TILECHUNK_OFF_GRID            SJ_TILECHUNK_LIN_OFF_GRID
#define SJ_LA_TILECHUNK_OFF_CACHED_TILES    SJ_TILECHUNK_LIN_OFF_CACHED_TILES
#define SJ_LA_TILEGRID_OFF_CHUNK_W          SJ_TILEGRID_LIN_OFF_CHUNK_W
#define SJ_LA_TILEGRID_OFF_CHUNK_H          SJ_TILEGRID_LIN_OFF_CHUNK_H
#define SJ_LA_TILEGRID_OFF_GRID_W           SJ_TILEGRID_LIN_OFF_GRID_W
#define SJ_LA_TILEGRID_OFF_TILES            SJ_TILEGRID_LIN_OFF_TILES
#define SJ_LA_RM3_SP_OFF_LAST_SENT_BS       0x120 /* RM3 SerializeParameters */
#define SJ_LA_RM3_SP_OFF_PRO_PRIO           0x134
#define SJ_LA_RM3_SP_OFF_PRO_REL            0x13c

/* Bullet Physics internal sub-fields (btTransform, btRigidBody, btDbvtNode, btSolver*) */
#define SJ_LA_BT_TR_OFF_ROW0                0x00 /* btTransform 64B: 3x16B basis + 16B origin */
#define SJ_LA_BT_TR_OFF_ROW1                0x10
#define SJ_LA_BT_TR_OFF_ROW2                0x20
#define SJ_LA_BT_TR_OFF_ORIGIN              0x30
#define SJ_LA_BT_TR_BASIS_BYTES             48
#define SJ_LA_BT_VEC3_STRIDE                16
#define SJ_LA_BT_BODY_OFF_USER_PTR          0x108 /* btCollisionObject::m_userObjectPointer */
#define SJ_LA_BT_BODY_OFF_UPDATE_REV        0x120 /* btCollisionObject::m_updateRevision */
#define SJ_LA_BT_BODY_OFF_INV_INERTIA_WORLD 0x124 /* btRigidBody::m_invInertiaTensorWorld (0x36ed70) */
#define SJ_LA_BT_BODY_OFF_INV_INERTIA_DIAG1 0x138
#define SJ_LA_BT_BODY_OFF_INV_INERTIA_DIAG2 0x14c
#define SJ_LA_BT_BODY_OFF_INV_INERTIA_LOCAL 0x1a8 /* btRigidBody::m_invInertiaLocal */
#define SJ_LA_BT_PROXY_OFF_UNIQUE_ID        0x18 /* btBroadphaseProxy::m_uniqueId */
#define SJ_LA_BT_DBVT_OFF_VOL_MIN           0x00 /* btDbvtNode (0x393540) */
#define SJ_LA_BT_DBVT_OFF_VOL_MAX           0x10
#define SJ_LA_BT_DBVT_OFF_CHILD0            0x28
#define SJ_LA_BT_DBVT_OFF_CHILD1            0x30
#define SJ_LA_BT_PC_OFF_COUNT               0x0c /* btHashedOverlappingPairCache */
#define SJ_LA_BT_PC_OFF_DATA                0x18
#define SJ_LA_BT_CP_OFF_POS_A               0x20 /* btManifoldPoint */
#define SJ_LA_BT_CP_OFF_POS_B               0x30
#define SJ_LA_BT_CP_OFF_NORM_B              0x40
#define SJ_LA_BT_CP_OFF_LIFETIME            0x98
#define SJ_LA_BT_SBODY_SIZE                 0xf8 /* btSolverBody */
#define SJ_LA_BT_SBODY_OFF_DLIN             0x40
#define SJ_LA_BT_SBODY_OFF_DANG             0x50
#define SJ_LA_BT_SBODY_OFF_PUSH             0x90
#define SJ_LA_BT_SBODY_OFF_TURN             0xa0
#define SJ_LA_BT_SCONSTR_SIZE               0xa0 /* btSolverConstraint */
#define SJ_LA_BT_SCONSTR_OFF_FRIC_IDX       0x94

_Static_assert(SJ_ENT_LIN_OFF_TAGSET + offsetof(SjDstTagSet, dirty) == SJ_ENT_LIN_OFF_TAGS_DIRTY,
               "cEntity::mTags.dirty must match SJ_ENT_LIN_OFF_TAGS_DIRTY");
_Static_assert(SJ_NETCOMP_LIN_OFF_REPLICA_SUBOBJ + SJ_LA_REPLICA3_OFF_VIS_MASK == SJ_NETCOMP_LIN_OFF_VIS_MASK,
               "cNetworkComponent Replica3 subobject vis_mask must match SJ_NETCOMP_LIN_OFF_VIS_MASK");
_Static_assert(SJ_NETVAR_LIN_OFF_EVENT_STR + offsetof(SjGccSsoStr, len) == SJ_NETVAR_LIN_OFF_EVENT_LEN,
               "cNetVar::mEventName.len must match SJ_NETVAR_LIN_OFF_EVENT_LEN");

/* Little-endian 32-bit RIP-relative displacement bytes for static byte signatures */
#define SJ_REL32_BYTES(tgt, next_ip) \
  (uint8_t)(((uint32_t)((uintptr_t)(tgt) - (uintptr_t)(next_ip))) & 0xffu), \
  (uint8_t)((((uint32_t)((uintptr_t)(tgt) - (uintptr_t)(next_ip))) >> 8) & 0xffu), \
  (uint8_t)((((uint32_t)((uintptr_t)(tgt) - (uintptr_t)(next_ip))) >> 16) & 0xffu), \
  (uint8_t)((((uint32_t)((uintptr_t)(tgt) - (uintptr_t)(next_ip))) >> 24) & 0xffu)
