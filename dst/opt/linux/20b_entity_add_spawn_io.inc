/* =========================================================================
** Opt 34B: Fast cNetworkComponent::cNetworkComponent (0xe48a0) +
**          Fast Entity:AddNetwork (0xf5620) + OL::RemoveAtIndex (0x26ee00)
** ========================================================================= */

/* Linux C++ internal sub-struct offsets for Opts 34B..63A (disassembly-verified
   @ 0x0e48a0, 0x0f5620, 0x1b40f0, 0x1d20d0, 0x1ca160, 0x41cd90, 0x329e40, 0x32b6b0). */
#define SJ_L20B_VTBL_OFF_DEL_DTOR            0x008UL /* Itanium C++ ABI vtable +0x08: deleting dtor */
#define SJ_L20B_COMP_OFF_VTBL                0x000u  /* cComponent vptr */
#define SJ_L20B_COMP_OFF_BASE_FLAG           0x008u  /* cComponent base byte @ +0x08 */
#define SJ_L20B_COMP_OFF_FIELD10             0x010u  /* cComponent base qword @ +0x10 */
#define SJ_L20B_COMP_OFF_OWNER_ENT           0x018u  /* cComponent::mEntity (cEntity*) */
#define SJ_L20B_COMP_VSLOT_GET_TYPE_ID       (0x38u / sizeof(void *)) /* cComponent vtable +0x38: GetTypeId */
#define SJ_L20B_COMP_VSLOT_ON_ATTACH         (0x90u / sizeof(void *)) /* cComponent vtable +0x90: OnAttach */
#define SJ_L20B_FACTORY_VSLOT_CREATE         (0x10u / sizeof(void *)) /* cComponentFactory vtable +0x10: Create */
#define SJ_L20B_COMPLIST_OFF_VEC             0x008u  /* cComponentList::mComponents (SjGccVec @ +0x08) */
#define SJ_L20B_ENT_LIN_OFF_LIGHT_COMP       0x1d0u  /* cEntity::mLightComponent (cached cLightComponent*) */
#define SJ_L20B_NETCOMP_REP3_VTBL_OFF        0x150UL /* cNetworkComponent secondary Replica3 vtable disp */
#define SJ_L20B_NETCOMP_OFF_NET_ID           0x028u  /* Replica3/NetworkIDObject::networkID (uint64_t) */
#define SJ_L20B_NETCOMP_OFF_NETID_MGR        0x030u  /* NetworkIDObject::networkIDManager */
#define SJ_L20B_NETCOMP_OFF_NETID_PARENT     0x038u  /* NetworkIDObject::parent */
#define SJ_L20B_NETCOMP_OFF_NETID_NEXT       0x040u  /* NetworkIDObject::nextInstance */
#define SJ_L20B_NETCOMP_OFF_CREATING_GUID    0x048u  /* Replica3::creatingSystemGUID (10B) */
#define SJ_L20B_NETCOMP_OFF_LAST_SENT_GUID   0x058u  /* Replica3::lastSentToSystemGUID (10B) */
#define SJ_L20B_NETCOMP_OFF_REPLICA_MGR      0x068u  /* Replica3::replicaManager (ReplicaManager3*) */
#define SJ_L20B_NETCOMP_OFF_REP3_BITSTREAM   0x070u  /* Replica3 embedded RakNet::BitStream #1 */
#define SJ_L20B_NETCOMP_OFF_REP3_FORCE_SEND  0x198u  /* Replica3::forceSendUntilNextUpdate (uint8_t) */
#define SJ_L20B_NETCOMP_OFF_REP3_FIELD1A0    0x1a0u  /* Replica3 qword @ +0x1a0 */
#define SJ_L20B_NETCOMP_OFF_REP3_ALLOC_ID    0x1a8u  /* Replica3 allocationNumber (uint32_t) */
#define SJ_L20B_NETCOMP_OFF_REP3_RM_GEN      0x1acu  /* Opt 75A-2 g_rm_set generation stamp (uint32_t) */
#define SJ_L20B_NETCOMP_OFF_NET_FLAGS        0x1b8u  /* cNetworkComponent flags (uint16_t) */
#define SJ_L20B_NETCOMP_OFF_FIELD1C0         0x1c0u  /* cNetworkComponent qword @ +0x1c0 */
#define SJ_L20B_NETCOMP_OFF_SYS_ADDR0        0x1c8u  /* cNetworkComponent SystemAddress #0 (16B) */
#define SJ_L20B_NETCOMP_OFF_SYS_ADDR1        0x1d8u  /* cNetworkComponent SystemAddress #1 (16B) */
#define SJ_L20B_BITSTREAM_OFF_BITS_HDR       0x000u  /* RakNet::BitStream bitsUsed + bitsAllocated (uint64_t) */
#define SJ_L20B_BITSTREAM_OFF_READ_OFF       0x008u  /* RakNet::BitStream::readOffset (uint32_t) */
#define SJ_L20B_BITSTREAM_OFF_DATA_PTR       0x010u  /* RakNet::BitStream::data (uint8_t*) */
#define SJ_L20B_BITSTREAM_OFF_COPY_DATA      0x018u  /* RakNet::BitStream::copyData (uint8_t) */
#define SJ_L20B_BITSTREAM_OFF_STACK_DATA     0x019u  /* RakNet::BitStream::stackData[256] */
#define SJ_L20B_NETMGR_LIN_OFF_RM3           0x250u  /* cNetworkManager::mReplicaManager (ReplicaManager3*) */
#define SJ_L20B_NETMGR_LIN_OFF_IS_SERVER     0x2d1u  /* cNetworkManager::mIsServer (uint8_t) */
#define SJ_L20B_GAME_LIN_OFF_SHUTDOWN_STATE  0x038u  /* cScene/cGame shutdown state (int; 2 = shutting down) */
#define SJ_L20B_SIM_LIN_OFF_SIM_SUBTICK      0x0bcu  /* cSimulation::mSimTimeSubTick (float, after SIM_TICK @ 0xb8) */
#define SJ_L20B_SIM_LIN_OFF_ERR_REF          0x21cu  /* cSimulation::mErrorHandlerRef (int Lua registry ref) */
#define SJ_L20B_TMOTION_LIN_ALLOC_SIZE       0x050u  /* sizeof(cTransformMotionState) = 80B */
#define SJ_L20B_ZIPHT_OFF_BUCKETS_BEGIN      0x008u  /* zip_hashtable buckets._M_start */
#define SJ_L20B_ZIPHT_OFF_BUCKETS_END        0x010u  /* zip_hashtable buckets._M_finish */
#define SJ_L20B_ZIPNODE_OFF_NEXT             0x000u  /* zip_hashnode::next */
#define SJ_L20B_ZIPNODE_OFF_KEY              0x008u  /* zip_hashnode::name._M_p */
#define SJ_L20B_ZIPNODE_OFF_LEN              0x010u  /* zip_hashnode::name._M_string_length */
#define SJ_L20B_ZIPNODE_OFF_IDX              0x028u  /* zip_hashnode::index (int32_t) */
#define SJ_L20B_CFILE_OFF_STATUS             0x004u  /* cFile::mStatus (int; 2=loading,3=loaded,6=enoent,7=err) */
#define SJ_L20B_CFILE_OFF_REL_PATH           0x00cu  /* cFile::mFilename (inline char[]) */
#define SJ_L20B_CFILE_OFF_MODE               0x120u  /* cFile::mOpenMode (int) */
#define SJ_L20B_CFILE_OFF_SIZE               0x128u  /* cFile::mSize (int32_t) */
#define SJ_L20B_CFILE_OFF_DATA               0x130u  /* cFile::mData (uint8_t*) */
#define SJ_L20B_CFILE_OFF_CB0                0x148u  /* cFile::mCallback word 0 */
#define SJ_L20B_CFILE_OFF_CB1                0x150u  /* cFile::mCallback word 1 */
#define SJ_L20B_CFILE_OFF_OWNS_DATA          0x178u  /* cFile::mOwnsData (uint8_t) */
#define SJ_L20B_ZIPFS_OFF_ARCHIVE            0x120u  /* cZipFileSystem::mZip (struct zip*) */
#define SJ_L20B_DISKFS_OFF_BASE_STR          0x120u  /* cDiskFileSystem::mBasePath (SjGccSsoStr) */
#define SJ_L20B_ZIPSTAT_OFF_SIZE             0x018u  /* struct zip_stat::size (uint64_t) */
#define SJ_L20B_ZIPSTAT_BUF_SIZE             80u     /* sizeof(struct zip_stat) = 0x50B */

#define SJ_ADDCOMP_NUM_SLOTS 9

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
  { "Network",       DST_COMP_TYPEID_NETWORK,   DST_OFF_ENT_ADD_NETWORK,
    DST_OFF_ENT_COMP_PROXY_VTBL, DST_OFF_DB_NETWORK_CN, DST_OFF_NET_PROXY_COUNTER,
    1, NULL, NULL, NULL },
  { "Transform",     DST_COMP_TYPEID_TRANSFORM, DST_OFF_ENT_ADD_TRANSFORM,
    DST_OFF_COMP_PROXY_VTBL_TR,  DST_OFF_DB_TRANSFORM_CN, DST_OFF_PROXY_CNT_TR,
    0, NULL, NULL, NULL },
  { "AnimState",     DST_COMP_TYPEID_ANIMSTATE, DST_OFF_ENT_ADD_ANIMSTATE,
    DST_OFF_COMP_PROXY_VTBL_ANIM, DST_OFF_DB_ANIM_CN, DST_OFF_PROXY_CNT_ANIM,
    0, NULL, NULL, NULL },
  { "SoundEmitter",  DST_COMP_TYPEID_SOUND,     DST_OFF_ENT_ADD_SOUND,
    DST_OFF_COMP_PROXY_VTBL_SND, DST_OFF_DB_SOUND_CN, DST_OFF_PROXY_CNT_SND,
    0, NULL, NULL, NULL },
  { "Physics",       DST_COMP_TYPEID_PHYSICS,   DST_OFF_ENT_ADD_PHYSICS,
    DST_OFF_COMP_PROXY_VTBL_PHYS, DST_OFF_DB_PHYSICS_CN, DST_OFF_PROXY_CNT_PHYS,
    0, NULL, NULL, NULL },
  { "Follower",      DST_COMP_TYPEID_FOLLOWER,  DST_OFF_ENT_ADD_FOLLOWER,
    DST_OFF_COMP_PROXY_VTBL_FOL, DST_OFF_DB_FOLLOWER_CN, DST_OFF_PROXY_CNT_FOL,
    0, NULL, NULL, NULL },
  { "MiniMapEntity", DST_COMP_TYPEID_MINIMAP,   DST_OFF_ENT_ADD_MINIMAP,
    DST_OFF_COMP_PROXY_VTBL_MM,  DST_OFF_DB_MINIMAP_CN,  DST_OFF_PROXY_CNT_MM,
    0, NULL, NULL, NULL },
  { "Light",         DST_COMP_TYPEID_LIGHT,     DST_OFF_ENT_ADD_LIGHT,
    DST_OFF_COMP_PROXY_VTBL_LT,  DST_OFF_DB_LIGHT_CN,    DST_OFF_PROXY_CNT_LT,
    0, NULL, NULL, NULL },
  { "DynamicShadow", DST_COMP_TYPEID_DYNSHADOW, DST_OFF_ENT_ADD_DYNSHADOW,
    DST_OFF_COMP_PROXY_VTBL_DS,  DST_OFF_DB_DYNSHAD_CN, DST_OFF_PROXY_CNT_DS,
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

static inline void sj_rak_bitstream_init_lin(uint8_t *bs)
{
  SJ_ABI_WR(uint64_t, bs, SJ_L20B_BITSTREAM_OFF_BITS_HDR, 0x0000080000000000ULL);
  SJ_ABI_WR(uint32_t, bs, SJ_L20B_BITSTREAM_OFF_READ_OFF, 0u);
  sj_abi_wr_ptr(bs, SJ_L20B_BITSTREAM_OFF_DATA_PTR,
                SJ_ABI_PTR(uint8_t, bs, SJ_L20B_BITSTREAM_OFF_STACK_DATA));
  SJ_ABI_WR(uint8_t, bs, SJ_L20B_BITSTREAM_OFF_COPY_DATA, 1u);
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
  uint8_t *nm, *rep3;
  void *rm;

  /* cComponent base (0x1aeb50) + cNetworkComponent vtable */
  SJ_ABI_WR(uintptr_t, c, SJ_L20B_COMP_OFF_VTBL, vtbl);
  SJ_ABI_WR(uint8_t,   c, SJ_L20B_COMP_OFF_BASE_FLAG, 0u);
  SJ_ABI_WR(uint64_t,  c, SJ_L20B_COMP_OFF_FIELD10, 0ULL);
  SJ_ABI_WR(uint64_t,  c, SJ_NETCOMP_OFF_OWNER_ENT, 0ULL);

  /* Replica3 / NetworkIDObject subobject at SJ_NETCOMP_OFF_REPLICA_SUBOBJ */
  rep3 = SJ_ABI_PTR(uint8_t, c, SJ_NETCOMP_OFF_REPLICA_SUBOBJ);
  SJ_ABI_WR(uintptr_t, c, SJ_NETCOMP_OFF_REPLICA_SUBOBJ, vtbl + SJ_L20B_NETCOMP_REP3_VTBL_OFF);
  SJ_ABI_WR(uint64_t,  c, SJ_L20B_NETCOMP_OFF_NET_ID, 0xffffffffffffffffULL);
  SJ_ABI_WR(uint64_t,  c, SJ_L20B_NETCOMP_OFF_NETID_MGR, 0ULL);
  SJ_ABI_WR(uint64_t,  c, SJ_L20B_NETCOMP_OFF_NETID_PARENT, 0ULL);
  SJ_ABI_WR(uint64_t,  c, SJ_L20B_NETCOMP_OFF_NETID_NEXT, 0ULL);

  /* Replica3 RakNetGUID fields (10 bytes each) */
  memcpy(SJ_ABI_PTR(uint8_t, c, SJ_L20B_NETCOMP_OFF_CREATING_GUID), guid_def, 10);
  memcpy(SJ_ABI_PTR(uint8_t, c, SJ_L20B_NETCOMP_OFF_LAST_SENT_GUID), guid_def, 10);
  SJ_ABI_WR(uint64_t, c, SJ_L20B_NETCOMP_OFF_REPLICA_MGR, 0ULL);

  /* Replica3 embedded BitStream #1 (0x2ecc60) */
  sj_rak_bitstream_init_lin(SJ_ABI_PTR(uint8_t, c, SJ_L20B_NETCOMP_OFF_REP3_BITSTREAM));

  /* Replica3 tail fields */
  SJ_ABI_WR(uint8_t,  c, SJ_L20B_NETCOMP_OFF_REP3_FORCE_SEND, 0u);
  SJ_ABI_WR(uint64_t, c, SJ_L20B_NETCOMP_OFF_REP3_FIELD1A0, 0ULL);
  SJ_ABI_WR(uint32_t, c, SJ_L20B_NETCOMP_OFF_REP3_ALLOC_ID, 0xffffffffU);
  SJ_ABI_WR(uint32_t, c, SJ_L20B_NETCOMP_OFF_REP3_RM_GEN, 0u);

  /* cNetworkComponent fields */
  SJ_ABI_WR(uint64_t, c, SJ_NETCOMP_OFF_VIS_MASK, 0ULL);
  SJ_ABI_WR(uint16_t, c, SJ_L20B_NETCOMP_OFF_NET_FLAGS, 0u);
  SJ_ABI_WR(uint64_t, c, SJ_L20B_NETCOMP_OFF_FIELD1C0, 0ULL);
  memcpy(SJ_ABI_PTR(uint8_t, c, SJ_L20B_NETCOMP_OFF_SYS_ADDR0), addr_def, 16);
  memcpy(SJ_ABI_PTR(uint8_t, c, SJ_L20B_NETCOMP_OFF_SYS_ADDR1), addr_def, 16);

  /* cNetworkComponent embedded BitStream #2 (0x2ecc60) */
  sj_rak_bitstream_init_lin(SJ_ABI_PTR(uint8_t, c, SJ_NETCOMP_OFF_BITSTREAM));
  SJ_ABI_WR(uint32_t, c, SJ_NETCOMP_OFF_LAST_SER_MODE, 0u);

  nm = *(uint8_t **)(g_opt_pie + DST_OFF_NM_GLOBAL_PTR);
  rm = sj_abi_rd_ptr(nm, SJ_L20B_NETMGR_LIN_OFF_RM3);
  if (g_opt_vismask_on)
    sj_rm_update_vis_mask(rm, rep3, 0ULL, 0xffffffffffffffffULL);
  else
    ((rm_upd_vis_fn)(g_opt_pie + DST_OFF_RM_UPDATE_VIS))(
        rm, rep3, 0ULL, 0xffffffffffffffffULL);
}

#ifndef STARVEJIT_OPT_UNIT_TEST
typedef int (*ent_addnet_lua_fn)(lua_State *L);
static ent_addnet_lua_fn g_orig_ent_add_comp[SJ_ADDCOMP_NUM_SLOTS];

static global_State *g_addcomp_ref_g = NULL;
static int g_ents_key_ref = LUA_NOREF;

static void sj_ensure_ents_key(lua_State *L)
{
  if (!sj_binding_key(L, g_ents_key_ref, "Ents")) {
    lua_pushliteral(L, "Ents");
    g_ents_key_ref = luaL_ref(L, LUA_REGISTRYINDEX);
  }
}

static int g_addcomp_mt_refs[SJ_ADDCOMP_NUM_SLOTS];
static int g_addcomp_name_refs[SJ_ADDCOMP_NUM_SLOTS];

static void sj_addcomp_ensure_lua_refs(lua_State *L, int slot_idx, const char *cn)
{
  int i;
  global_State *g = G(L);
  if (g != g_addcomp_ref_g) {
    g_addcomp_ref_g = g;
    for (i = 0; i < SJ_ADDCOMP_NUM_SLOTS; i++) {
      g_addcomp_mt_refs[i] = LUA_NOREF;
      g_addcomp_name_refs[i] = LUA_NOREF;
    }
  }
  if (g_addcomp_mt_refs[slot_idx] == LUA_NOREF && cn) {
    lua_pushstring(L, cn);
    lua_rawget(L, LUA_REGISTRYINDEX);
    if (lua_istable(L, -1))
      g_addcomp_mt_refs[slot_idx] = luaL_ref(L, LUA_REGISTRYINDEX);
    else
      lua_pop(L, 1);
  }
  if (g_addcomp_name_refs[slot_idx] == LUA_NOREF && cn) {
    lua_pushstring(L, cn);
    g_addcomp_name_refs[slot_idx] = luaL_ref(L, LUA_REGISTRYINDEX);
  }
  sj_ensure_ents_key(L);
}

static void *sj_find_comp_complist(uint8_t *mgr, uint32_t type_id)
{
  /* Binary search mgr->mComponentLists ([mgr+0x110..+0x118], cComponentList* with u32 id at +0x00). */
  void *const *beg = *(void *const *const *)(mgr + SJ_EM_LIN_OFF_COMPLIST_BEGIN);
  void *const *end = *(void *const *const *)(mgr + SJ_EM_LIN_OFF_COMPLIST_END);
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

/* Opt 54C + Opt 61A-4: Lock-free 32B slab pool for 5 (+4 R18) cComponentProxy types
   (activated ONLY when vtbl[1] deleting dtors patch cleanly!). */
static SjSlabPool g_slab_cproxy32;
static int g_slab_cproxy_active = 0;
static int g_slab_cproxy_r18_active = 0;

static void sj_cproxy_del_dtor_hook(void *p)
{
  typedef void (*op_del_fn)(void *ptr);
  if (g_slab_cproxy_active && sj_slab_free(&g_slab_cproxy32, p))
    return;
  ((op_del_fn)(g_opt_pie + DST_OFF_OP_DELETE))(p);
}

static inline uint8_t *sj_ent_lookup_existing_comp_lin(uint8_t *ent, int slot_idx,
                                                       uint32_t target_tid, int use_v2)
{
  typedef uint32_t (*comp_tid_vfn)(const void *c);
  const SjGccVec *comps;
  void *const *cbeg;
  void *const *cend;
  if (slot_idx == 0)
    return (uint8_t *)sj_abi_rd_ptr(ent, SJ_ENT_OFF_NET_COMP);
  if (use_v2) {
    if (slot_idx == 1) return (uint8_t *)sj_abi_rd_ptr(ent, SJ_ENT_OFF_TRANSFORM_COMP);
    if (slot_idx == 2) return (uint8_t *)sj_abi_rd_ptr(ent, SJ_ENT_OFF_ANIMSTATE_COMP);
    if (slot_idx == 7) return (uint8_t *)sj_abi_rd_ptr(ent, SJ_L20B_ENT_LIN_OFF_LIGHT_COMP);
  }
  comps = SJ_ABI_CPTR(SjGccVec, ent, SJ_ENT_OFF_COMPS_BEGIN);
  if (comps->begin == comps->end)
    return NULL;
#if !SJ_DST_CONTRACT_ADDCOMP_REUSES_PROXY
  if (!use_v2) {
    typedef void *(*getcomp_by_id_fn)(void *mgr, void *ent, uint32_t type_id);
    uint8_t *ent_sim = (uint8_t *)sj_abi_rd_ptr(ent, SJ_ENT_OFF_SIM);
    void *mgr = sj_abi_rd_ptr(ent_sim, SJ_SIM_OFF_ENTITY_MGR);
    return (uint8_t *)((getcomp_by_id_fn)(g_opt_pie + DST_OFF_ENT_GETCOMP_BY_ID))(
        mgr, ent, target_tid);
  }
#endif
  cbeg = (void *const *)comps->begin;
  cend = (void *const *)comps->end;
  for (; cbeg < cend; cbeg++) {
    void *c = *cbeg;
    uintptr_t cvt = *(const uintptr_t *)c;
    uint32_t ctid = sj_ent_comp_vtable_to_tid_r25(cvt, g_opt_pie);
    if (ctid == 0u)
      ctid = ((comp_tid_vfn)((void *const *)cvt)[SJ_L20B_COMP_VSLOT_GET_TYPE_ID])(c);
    if (ctid == target_tid)
      return (uint8_t *)c;
  }
  return NULL;
}

static inline void sj_ent_attach_and_list_push_lin(uint8_t *mgr, uint8_t *ent,
                                                   uint8_t *comp, void *clist,
                                                   uint32_t type_id, int slot_idx)
{
  typedef void (*attach_comp_fn)(void *mgr, void *ent, void *comp);
  typedef void (*complist_push_fn)(void *vec, void **pos, void **elem);
  typedef void (*comp_onattach_vfn)(void *c);
  typedef uint32_t (*comp_tid_vfn)(const void *c);
  SjGccVec *comps = SJ_ABI_PTR(SjGccVec, ent, SJ_ENT_OFF_COMPS_BEGIN);

  if (g_opt_addcomp_v2 && comps->end < comps->cap) {
    void *const *comp_vt = *(void *const *const *)comp;
    void *on_attach = comp_vt[SJ_L20B_COMP_VSLOT_ON_ATTACH];
    sj_abi_wr_ptr(comp, SJ_L20B_COMP_OFF_OWNER_ENT, ent);
    if (on_attach != (void *)(g_opt_pie + DST_OFF_COMP_ONATTACH_NOOP))
      ((comp_onattach_vfn)on_attach)(comp);

    if (comps->end < comps->cap) {
      void **cbeg = comps->begin, **cend = comps->end;
      size_t n = (size_t)(cend - cbeg), pos = n, j;
      int exists = 0;
      for (j = 0; j < n; j++) {
        void *ec = cbeg[j];
        uintptr_t evt = *(const uintptr_t *)ec;
        uint32_t etid = sj_ent_comp_vtable_to_tid_r25(evt, g_opt_pie);
        if (etid == 0u)
          etid = ((comp_tid_vfn)((void *const *)evt)[SJ_L20B_COMP_VSLOT_GET_TYPE_ID])(ec);
        if (etid >= type_id) {
          pos = j;
          exists = (etid == type_id) ? 1 : 0;
          break;
        }
      }
      if (!exists) {
        for (j = n; j > pos; j--)
          cbeg[j] = cbeg[j - 1u];
        comps->end = cend + 1;
      }
      cbeg[pos] = comp;
      if (slot_idx == 0)      sj_abi_wr_ptr(ent, SJ_ENT_OFF_NET_COMP, comp);
      else if (slot_idx == 1) sj_abi_wr_ptr(ent, SJ_ENT_OFF_TRANSFORM_COMP, comp);
      else if (slot_idx == 2) sj_abi_wr_ptr(ent, SJ_ENT_OFF_ANIMSTATE_COMP, comp);
      else if (slot_idx == 7) sj_abi_wr_ptr(ent, SJ_L20B_ENT_LIN_OFF_LIGHT_COMP, comp);
    } else {
      ((attach_comp_fn)(g_opt_pie + DST_OFF_ENT_ATTACH_COMP))(mgr, ent, comp);
    }
  } else {
    ((attach_comp_fn)(g_opt_pie + DST_OFF_ENT_ATTACH_COMP))(mgr, ent, comp);
  }

  {
    SjGccVec *cl_vec = SJ_ABI_PTR(SjGccVec, clist, SJ_L20B_COMPLIST_OFF_VEC);
    void **cur = cl_vec->end;
    if (cur != cl_vec->cap) {
      *cur = comp;
      cl_vec->end = cur + 1;
    } else {
      void *elem = comp;
      ((complist_push_fn)(g_opt_pie + DST_OFF_ENT_COMPLIST_PUSH))(cl_vec, cur, &elem);
    }
  }
}

static inline void sj_fill_comp_proxy_and_ud_lin(uint8_t *cproxy, uintptr_t proxy_vtbl_rva,
                                                 void *comp, void *sim, uint32_t guid,
                                                 uint32_t step, uint8_t *ud_out,
                                                 uintptr_t cn_rva, uintptr_t cnt_rva)
{
  SjComponentProxy *cp = (SjComponentProxy *)cproxy;
  SjLunaUserdata *lud = (SjLunaUserdata *)ud_out;
  uint32_t cnt = *(uint32_t *)(g_opt_pie + cnt_rva) + 1u;
  cp->vtbl = (void *)(g_opt_pie + proxy_vtbl_rva);
  cp->comp = comp;
  cp->sim = sim;
  cp->guid = guid;
  cp->sim_step = step;
  lud->obj = cproxy;
  lud->class_tag = (const char *const *)(g_opt_pie + cn_rva);
  lud->gc_collect = 1u;
  lud->alloc_seq = cnt;
  *(uint32_t *)(g_opt_pie + cnt_rva) = cnt;
}

/* Unified fast Entity:AddNetwork / AddTransform / AddAnimState / AddSoundEmitter / AddPhysics
   (Opt 34B + Opt 39D cached Ents/MT/name refs + Opt 40C + Opt 54C udata/slab). */
static int sj_ent_add_comp_fast(lua_State *L, int slot_idx)
{
  typedef void *(*op_new_fn)(size_t sz);
  typedef void (*mutex_fn)(void *mtx);
  typedef void *(*factory_create_fn)(void *factory);

  SjAddCompSlot *sl = &g_addcomp_slots[slot_idx];
  ent_addnet_lua_fn orig_fn = g_orig_ent_add_comp[slot_idx];
  SjLunaUserdata *in_lud;
  SjEntityProxy *ep;
  uint8_t *ud, *ent, *sim, *comp;
  uint8_t *cproxy, *ud_out;
  uint32_t guid, step;
  int ud_idx;
  const char *comp_cn;
  GCtab *ents;

  /* Validate arg 1 is a live Entity userdata (fallback to stock on any error). */
  if (g_opt_spawn_r18) {
    GCudata *u;
    if (L->top <= L->base || !tvisudata(&L->base[0]))
      return orig_fn(L);
    u = udataV(&L->base[0]);
    if (u->len < sizeof(SjLunaUserdata))
      return orig_fn(L);
    ud = (uint8_t *)uddata(u);
  } else {
    if (lua_type(L, 1) != LUA_TUSERDATA || lua_objlen(L, 1) < sizeof(SjLunaUserdata))
      return orig_fn(L);
    ud = (uint8_t *)lua_touserdata(L, 1);
  }
  in_lud = (SjLunaUserdata *)ud;
  if (!in_lud || (const void *)in_lud->class_tag != (const void *)(g_opt_pie + DST_OFF_DB_ENTITY_CN))
    return orig_fn(L);
  ep = (SjEntityProxy *)in_lud->obj;
  if (!ep)
    return orig_fn(L);

  /* Single inline EntityProxy::Validate (replaces 4 calls to 0x1b0d90). */
  ent = (uint8_t *)ep->ent;
  sim = (uint8_t *)ep->sim;
  if (sim) {
    uint32_t cur_step = SJ_ABI_RD(uint32_t, sim, SJ_SIM_OFF_SIM_STEP);
    if (cur_step > ep->sim_step) {
      if (ent && SJ_ABI_RD(uint32_t, ent, SJ_ENT_OFF_GUID) == ep->guid) {
        ep->sim_step = cur_step;
      } else {
        ep->ent = NULL;
        ep->sim_step = SJ_ABI_RD(uint32_t, sim, SJ_SIM_OFF_SIM_STEP);
        ent = NULL;
      }
    }
  }
  if (!ent) {
    lua_pushnil(L);
    return 1;
  }

  /* Resolve every fallible binding before creating or attaching the
     component. A fallback after attachment could repeat that mutation. */
  comp_cn = *(const char *const *)(g_opt_pie + sl->cn_rva);
  sj_addcomp_ensure_lua_refs(L, slot_idx, comp_cn);
  if (!sj_binding_matches_mt(L, g_addcomp_mt_refs[slot_idx],
          sj_binding_key(L, g_addcomp_name_refs[slot_idx], comp_cn)) ||
      !sj_current_plain_ents(L, g_ents_key_ref))
    return orig_fn(L);

  /* Check if entity already has this component (Opt 68A). */
  comp = sj_ent_lookup_existing_comp_lin(ent, slot_idx, sl->type_id, g_opt_addcomp_v2);

#if SJ_DST_CONTRACT_ADDCOMP_REUSES_PROXY
  if (comp) {
    /* DST 768999+: Duplicate Entity:Add* returns existing Ents[guid][comp_cn]
       without allocating a new cComponentProxy / userdata or mutating Ents[guid]. */
    guid = SJ_ABI_RD(uint32_t, ent, SJ_ENT_OFF_GUID);
    ents = sj_current_plain_ents(L, g_ents_key_ref);
    if (ents && L->top < tvref(L->maxstack)) {
      cTValue *inst_tv = sj_lj_tab_getu32_fast(ents, guid);
      GCstr *name = sj_binding_key(L, g_addcomp_name_refs[slot_idx], comp_cn);
      if (name && inst_tv && tvistab(inst_tv)) {
        GCtab *inst_tab = tabV(inst_tv);
        cTValue *existing = sj_lj_tab_getstr_fast(inst_tab, name);
        if (existing && !tvisnil(existing)) {
          *L->top++ = *existing;
          return 1;
        }
        if (tabref(inst_tab->metatable) == NULL) {
          setnilV(L->top++);
          return 1;
        }
      }
    }
    lua_getfield(L, LUA_GLOBALSINDEX, "Ents");
    lua_pushnumber(L, (lua_Number)guid);
    lua_gettable(L, -2);
    lua_pushstring(L, comp_cn);
    lua_gettable(L, -2);
    return 1;
  }
#endif

  if (!comp) {
    uint8_t *ent_sim = (uint8_t *)sj_abi_rd_ptr(ent, SJ_ENT_OFF_SIM);
    uint8_t *mgr = (uint8_t *)sj_abi_rd_ptr(ent_sim, SJ_SIM_OFF_ENTITY_MGR);
    void *factory, *clist;

    if (mgr != sl->cached_mgr || !sl->cached_factory || !sl->cached_complist) {
      ((mutex_fn)(g_opt_pie + DST_OFF_MUTEX_LOCK))(mgr + SJ_EM_LIN_OFF_FACTORY_MUTEX);
      factory = sj_find_comp_factory(mgr, sl->type_id);
      ((mutex_fn)(g_opt_pie + DST_OFF_MUTEX_UNLOCK))(mgr + SJ_EM_LIN_OFF_FACTORY_MUTEX);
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

    if (g_opt_r28_71a && g_opt_main_tid_valid &&
        pthread_equal(pthread_self(), g_opt_main_tid)) {
      comp = (uint8_t *)((factory_create_fn)(*(void *const *const *)factory)[SJ_L20B_FACTORY_VSLOT_CREATE])(factory);
    } else {
      ((mutex_fn)(g_opt_pie + DST_OFF_MUTEX_LOCK))(mgr + SJ_EM_LIN_OFF_FACTORY_MUTEX);
      comp = (uint8_t *)((factory_create_fn)(*(void *const *const *)factory)[SJ_L20B_FACTORY_VSLOT_CREATE])(factory);
      ((mutex_fn)(g_opt_pie + DST_OFF_MUTEX_UNLOCK))(mgr + SJ_EM_LIN_OFF_FACTORY_MUTEX);
    }
    if (!comp)
      return orig_fn(L);

    sj_ent_attach_and_list_push_lin(mgr, ent, comp, clist, sl->type_id, slot_idx);
  }

  /* Construct cComponentProxy (32B slab when active). */
  {
    int use_slab = g_opt_spawn_entity_v2 &&
        ((slot_idx < 5) ? g_slab_cproxy_active : g_slab_cproxy_r18_active);
    cproxy = use_slab ? (uint8_t *)sj_slab_alloc(&g_slab_cproxy32) : NULL;
  }
  if (!cproxy)
    cproxy = (uint8_t *)((op_new_fn)(g_opt_pie + DST_OFF_OP_NEW))(sizeof(SjComponentProxy));
  if (!cproxy)
    return orig_fn(L);
  sim  = (uint8_t *)sj_abi_rd_ptr(ent, SJ_ENT_OFF_SIM);
  guid = SJ_ABI_RD(uint32_t, ent, SJ_ENT_OFF_GUID);
  step = SJ_ABI_RD(uint32_t, sim, SJ_SIM_OFF_SIM_STEP);

  /* lua_newuserdata may run finalizers. Bind by name afterwards. */
  ud_out = (uint8_t *)lua_newuserdata(L, sizeof(SjLunaUserdata));
  sj_fill_comp_proxy_and_ud_lin(cproxy, sl->proxy_vtbl_rva, comp, sim, guid, step,
                                ud_out, sl->cn_rva, sl->cnt_rva);
  luaL_setmetatable(L, comp_cn);

  /* Allocation can run a finalizer which replaces Ents. Resolve again
     at publication, just as the ordinary native path does. */
  ents = sj_current_plain_ents(L, g_ents_key_ref);
  if (g_opt_addcomp_v2 && ents && L->top + 3 <= tvref(L->maxstack)) {
    cTValue *inst_tv = sj_lj_tab_getu32_fast(ents, guid);
    GCstr *name = sj_binding_key(L, g_addcomp_name_refs[slot_idx], comp_cn);
    if (name && inst_tv && tvistab(inst_tv)) {
      L->top[0] = *inst_tv;
      setstrV(L, L->top + 1, name);
      L->top[2] = L->top[-1];
      L->top += 3;
      lua_rawset(L, -3);
      L->top--;
      return 1;
    }
  }
  ud_idx = lua_gettop(L);
  lua_getfield(L, LUA_GLOBALSINDEX, "Ents");
  if (lua_istable(L, -1)) {
    lua_pushnumber(L, (lua_Number)guid);
    lua_gettable(L, -2);
    if (lua_istable(L, -1)) {
      lua_pushstring(L, comp_cn);
      lua_pushvalue(L, ud_idx);
      lua_rawset(L, -3);
    }
    lua_pop(L, 1);
  }
  lua_pop(L, 1);
  return 1;
}

static int sj_ent_add_network_hook(lua_State *L)   { return sj_ent_add_comp_fast(L, 0); }
static int sj_ent_add_transform_hook(lua_State *L) { return sj_ent_add_comp_fast(L, 1); }
static int sj_ent_add_animstate_hook(lua_State *L) { return sj_ent_add_comp_fast(L, 2); }
static int sj_ent_add_sound_hook(lua_State *L)     { return sj_ent_add_comp_fast(L, 3); }
static int sj_ent_add_physics_hook(lua_State *L)   { return sj_ent_add_comp_fast(L, 4); }
static int sj_ent_add_follower_hook(lua_State *L)  { return sj_ent_add_comp_fast(L, 5); }
static int sj_ent_add_minimap_hook(lua_State *L)   { return sj_ent_add_comp_fast(L, 6); }
static int sj_ent_add_light_hook(lua_State *L)     { return sj_ent_add_comp_fast(L, 7); }
static int sj_ent_add_dynshadow_hook(lua_State *L) { return sj_ent_add_comp_fast(L, 8); }

#if defined(STARVEJIT_HAS_DIRECT_CFUNC_R12) && defined(STARVEJIT_HAS_UDATA_HELPERS) && defined(STARVEJIT_HAS_R28_BRIDGE_HELPERS)
/* Opt 71A-Part2: Direct-Bridge SJ_DRET_UDATA leaf for ALL 9 Entity:Add* methods!
   Strictly pre-mutation safe: verifies Ents[guid] table + starvejit_tab_can_setstr_norehash
   AND pre-allocates cproxy + GCudata* BEFORE creating/attaching the C++ component! */
static void *sj_dir_ent_add_comp_r28_common(void *proxy_ptr, lua_State *L, int slot_idx)
{
  typedef void *(*op_new_fn)(size_t sz);
  typedef void (*op_del_fn)(void *p);
  typedef void (*mutex_fn)(void *mtx);
  typedef void *(*factory_create_fn)(void *factory);

  SjAddCompSlot *sl = &g_addcomp_slots[slot_idx];
  uint8_t *ent, *sim, *mgr, *comp = NULL, *cproxy = NULL, *ud_pay = NULL;
  void *ud_gc = NULL;
  uint32_t guid, step;
  cTValue *inst_tv;
  GCtab *inst_tab, *ents;
  GCstr *comp_gstr;
  int use_slab;
  int need_rehash = 0;
  int need_rehash_committed = 0;

  if (!g_opt_r28_71a || !proxy_ptr || !L)
    return NULL;
  if (G(L) != g_addcomp_ref_g) return NULL;
  comp_gstr = sj_binding_key(L, g_addcomp_name_refs[slot_idx],
      *(const char *const *)(g_opt_pie + sl->cn_rva));
  ents = sj_current_plain_ents(L, g_ents_key_ref);
  if (!ents || !sj_binding_matches_mt(L, g_addcomp_mt_refs[slot_idx], comp_gstr))
    return NULL;

  SJ_RESOLVE_ENTITY_PROXY(proxy_ptr, ent);
  if (!ent)
    return NULL; /* Dead entity -> stock pushes nil. */

  sim = (uint8_t *)sj_abi_rd_ptr(ent, SJ_ENT_OFF_SIM);
  mgr = sim ? (uint8_t *)sj_abi_rd_ptr(sim, SJ_SIM_OFF_ENTITY_MGR) : NULL;
  if (!mgr)
    return NULL;

  guid = SJ_ABI_RD(uint32_t, ent, SJ_ENT_OFF_GUID);
  inst_tv = sj_lj_tab_getu32_fast(ents, guid);
  inst_tab = (inst_tv && tvistab(inst_tv)) ? tabV(inst_tv) : NULL;

  /* Pre-mutation check: ALL caches warm, Ents[guid] table exists.
     Opt 74E-2: When STARVEJIT_HAS_R32_BRIDGE_HELPERS is available, allow full
     inst_tab hash rehash via starvejit_tab_setstr_udata_nothrow BEFORE creating
     the C++ component (eliminating Entity:Add* hash-full trace exits with 0 leak!). */
  {
    int allow_rehash = 0;
#ifdef STARVEJIT_HAS_R32_BRIDGE_HELPERS
    allow_rehash = g_opt_opt74e_r33;
#endif
    if (!sj_dir_addcomp_precheck_r33(
            ents != NULL,
            ents != NULL && tabref(ents->metatable) != NULL,
            inst_tab != NULL,
            inst_tab ? starvejit_tab_can_setstr_norehash(inst_tab, comp_gstr) : 0,
            allow_rehash,
            g_addcomp_mt_refs[slot_idx] != LUA_NOREF,
            (mgr == sl->cached_mgr && sl->cached_factory != NULL && sl->cached_complist != NULL),
            &need_rehash)) {
      return NULL;
    }
  }

  /* Check if entity already has this component (O(1) cached ptrs or vtable scan). */
  comp = sj_ent_lookup_existing_comp_lin(ent, slot_idx, sl->type_id, 1);

#if SJ_DST_CONTRACT_ADDCOMP_REUSES_PROXY
  if (comp) {
    /* DST 768999+: Reuse existing Ents[guid][comp_cn] userdata if raw-present;
       otherwise deopt cleanly to sj_ent_add_comp_fast before any allocation/rehash. */
    cTValue *existing = sj_lj_tab_getstr_fast(inst_tab, comp_gstr);
    if (existing && tvisudata(existing))
      return udataV(existing);
    return NULL;
  }
#endif

  /* Pre-allocate cproxy + GCudata* BEFORE allocating/attaching C++ component! */
  use_slab = g_opt_spawn_entity_v2 &&
      ((slot_idx < 5) ? g_slab_cproxy_active : g_slab_cproxy_r18_active);
  cproxy = use_slab ? (uint8_t *)sj_slab_alloc(&g_slab_cproxy32) : NULL;
  if (!cproxy)
    cproxy = (uint8_t *)((op_new_fn)(g_opt_pie + DST_OFF_OP_NEW))(sizeof(SjComponentProxy));
  if (!cproxy)
    return NULL;

  ud_gc = starvejit_newuserdata_mt_nothrow(L, sizeof(SjLunaUserdata),
                                           g_addcomp_mt_refs[slot_idx],
                                           (void **)&ud_pay);
  if (!ud_gc || !ud_pay) {
    if (!use_slab || !sj_slab_free(&g_slab_cproxy32, cproxy))
      ((op_del_fn)(g_opt_pie + DST_OFF_OP_DELETE))(cproxy);
    return NULL;
  }
  /* Safe __gc zero-state until committed. */
  memset(ud_pay, 0, sizeof(SjLunaUserdata));

#ifdef STARVEJIT_HAS_R32_BRIDGE_HELPERS
  /* Opt 74E-2: Pre-rehash & insert into inst_tab BEFORE C++ component creation
     so OOM cleanly bails with zero C++ leak and zero table mutation. */
  if (need_rehash) {
    if (!starvejit_tab_setstr_udata_nothrow(L, inst_tab, comp_gstr, ud_gc)) {
      if (!use_slab || !sj_slab_free(&g_slab_cproxy32, cproxy))
        ((op_del_fn)(g_opt_pie + DST_OFF_OP_DELETE))(cproxy);
      return NULL;
    }
    need_rehash_committed = 1;
  }
#else
  (void)need_rehash;
#endif

  if (!comp) {
    void *factory = sl->cached_factory;
    if (g_opt_main_tid_valid && pthread_equal(pthread_self(), g_opt_main_tid)) {
      comp = (uint8_t *)((factory_create_fn)(*(void *const *const *)factory)[SJ_L20B_FACTORY_VSLOT_CREATE])(factory);
    } else {
      ((mutex_fn)(g_opt_pie + DST_OFF_MUTEX_LOCK))(mgr + SJ_EM_LIN_OFF_FACTORY_MUTEX);
      comp = (uint8_t *)((factory_create_fn)(*(void *const *const *)factory)[SJ_L20B_FACTORY_VSLOT_CREATE])(factory);
      ((mutex_fn)(g_opt_pie + DST_OFF_MUTEX_UNLOCK))(mgr + SJ_EM_LIN_OFF_FACTORY_MUTEX);
    }
    if (!comp) {
      if (need_rehash_committed) {
        cTValue *slot_tv = sj_lj_tab_getstr_fast(inst_tab, comp_gstr);
        if (slot_tv) setnilV((TValue *)slot_tv);
      }
      if (!use_slab || !sj_slab_free(&g_slab_cproxy32, cproxy))
        ((op_del_fn)(g_opt_pie + DST_OFF_OP_DELETE))(cproxy);
      return NULL;
    }

    sj_ent_attach_and_list_push_lin(mgr, ent, comp, sl->cached_complist, sl->type_id, slot_idx);
  }

  /* Infallible commit: populate cproxy, GCudata payload, and Ents[guid][comp_cn] = ud_gc. */
  step = SJ_ABI_RD(uint32_t, sim, SJ_SIM_OFF_SIM_STEP);
  sj_fill_comp_proxy_and_ud_lin(cproxy, sl->proxy_vtbl_rva, comp, sim, guid, step,
                                ud_pay, sl->cn_rva, sl->cnt_rva);

  if (!need_rehash_committed)
    (void)starvejit_tab_setstr_udata_norehash(L, inst_tab, comp_gstr, ud_gc);
  return ud_gc;
}

#define DEFINE_DIR_ADDCOMP_R28(idx) \
  static void *sj_dir_ent_add_comp_r28_##idx(void *proxy, lua_State *L) { \
    return sj_dir_ent_add_comp_r28_common(proxy, L, idx); \
  }
DEFINE_DIR_ADDCOMP_R28(0) DEFINE_DIR_ADDCOMP_R28(1) DEFINE_DIR_ADDCOMP_R28(2)
DEFINE_DIR_ADDCOMP_R28(3) DEFINE_DIR_ADDCOMP_R28(4) DEFINE_DIR_ADDCOMP_R28(5)
DEFINE_DIR_ADDCOMP_R28(6) DEFINE_DIR_ADDCOMP_R28(7) DEFINE_DIR_ADDCOMP_R28(8)
#undef DEFINE_DIR_ADDCOMP_R28

static void *const k_dir_addcomp_r28_fns[SJ_ADDCOMP_NUM_SLOTS] = {
  (void *)sj_dir_ent_add_comp_r28_0, (void *)sj_dir_ent_add_comp_r28_1,
  (void *)sj_dir_ent_add_comp_r28_2, (void *)sj_dir_ent_add_comp_r28_3,
  (void *)sj_dir_ent_add_comp_r28_4, (void *)sj_dir_ent_add_comp_r28_5,
  (void *)sj_dir_ent_add_comp_r28_6, (void *)sj_dir_ent_add_comp_r28_7,
  (void *)sj_dir_ent_add_comp_r28_8
};
#endif /* STARVEJIT_HAS_DIRECT_CFUNC_R12 && STARVEJIT_HAS_UDATA_HELPERS && STARVEJIT_HAS_R28_BRIDGE_HELPERS */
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
#if !SJ_DST_CONTRACT_ADDCOMP_REUSES_PROXY
  static const uint8_t p_getcomp[8] = {
    0xf3,0x0f,0x1e,0xfa, 0x55,0x53,0x48,0x89
  };
#endif
  static const uint8_t endbr64[4] = { 0xf3, 0x0f, 0x1e, 0xfa };
  static ent_addnet_lua_fn const k_hooks[8] = {
    sj_ent_add_transform_hook,
    sj_ent_add_animstate_hook,
    sj_ent_add_sound_hook,
    sj_ent_add_physics_hook,
    sj_ent_add_follower_hook,
    sj_ent_add_minimap_hook,
    sj_ent_add_light_hook,
    sj_ent_add_dynshadow_hook
  };
  int i, installed = 0;
  int n_hooks = g_opt_spawn_r18 ? 8 : 4;

  if (!ensure_em_dtor_hooked() ||
      !ensure_em_clear_hooked() ||
#if !SJ_DST_CONTRACT_ADDCOMP_REUSES_PROXY
      !opt_verify_bytes(DST_OFF_ENT_GETCOMP_BY_ID, p_getcomp, sizeof(p_getcomp), "ent_getcomp_by_id") ||
#endif
      !opt_verify_bytes(DST_OFF_ENT_ATTACH_COMP, endbr64, 4, "ent_attach_comp_r9") ||
      !opt_verify_bytes(DST_OFF_ENT_COMPLIST_PUSH, endbr64, 4, "ent_complist_push_r9") ||
      !opt_verify_bytes(DST_OFF_MUTEX_LOCK, endbr64, 4, "mutex_lock_r9") ||
      !opt_verify_bytes(DST_OFF_MUTEX_UNLOCK, endbr64, 4, "mutex_unlock_r9"))
    return 1; /* Native tag early-exit remains active */

  for (i = 0; i < n_hooks; i++) {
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
** Opt 36 + Opt 41: Native SimProxy::SpawnPrefab and cEntity::PostSpawn
** ========================================================================= */

#ifndef STARVEJIT_OPT_UNIT_TEST
typedef int (*sim_proxy_spawn_fn)(void *sim_proxy, lua_State *L);
static sim_proxy_spawn_fn g_orig_sim_proxy_spawn_prefab = NULL;

static int sj_rethrow_lua_err(lua_State *L)
{
  return lua_error(L);
}

static int sj_sim_proxy_spawn_prefab_hook(void *sim_proxy, lua_State *L)
{
  typedef uint8_t (*sim_call_lua_ret_fn)(void *sim, int nargs, int nres);
  typedef ptrdiff_t (*luaL_checkint_fn)(lua_State *L, int narg);
  typedef void (*rm3_ref_fn)(void *rm, void *rep, uint8_t flag);

  uint8_t *sim = *(uint8_t **)sim_proxy;
  uint8_t *sim_state;
  lua_State *mainL;

  if (!sim)
    return g_orig_sim_proxy_spawn_prefab(sim_proxy, L);
  mainL = (lua_State *)sj_abi_rd_ptr(sim, SJ_SIM_OFF_LUA_STATE);
  if (L != mainL)
    return g_orig_sim_proxy_spawn_prefab(sim_proxy, L);

  sim_state = (uint8_t *)sj_abi_rd_ptr(sim, SJ_SIM_OFF_GAME_PTR);
  if (sim_state && SJ_ABI_RD(int, sim_state, SJ_L20B_GAME_LIN_OFF_SHUTDOWN_STATE) == 2) {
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

      if (g_opt_direct_r17 && L == (lua_State *)sj_abi_rd_ptr(sim, SJ_SIM_OFF_LUA_STATE)) {
        int err_ref = SJ_ABI_RD(int, sim, SJ_L20B_SIM_LIN_OFF_ERR_REF);
        int err_idx = top + 1;
        int rc;
        lua_rawgeti(L, LUA_REGISTRYINDEX, err_ref);
        lua_getfield(L, LUA_GLOBALSINDEX, "SpawnPrefabFromSim");
        lua_pushvalue(L, 1);
        rc = lua_pcall(L, 1, 1, err_idx);
        if (__builtin_expect(rc == 0, 1)) {
          if (lua_isnumber(L, -1))
            guid = (uint32_t)lua_tointeger(L, -1);
          else
            guid = (uint32_t)((luaL_checkint_fn)(g_opt_pie + DST_OFF_LUAL_CHECKINTEGER))(L, -1);
          lua_settop(L, top);
        } else {
          /* Re-throw the exact already-formatted error through cSimulation::CallLuaFunction
             so Klei's fatal error logger (0x1a0470) runs without re-running SpawnPrefabFromSim. */
          lua_remove(L, err_idx);
          lua_pushcfunction(L, sj_rethrow_lua_err);
          lua_insert(L, -2);
          (void)((sim_call_lua_ret_fn)(g_opt_pie + DST_OFF_SIM_CALL_LUA))(sim, 1, 0);
          lua_settop(L, top);
          lua_pushnil(L);
          return 1;
        }
      } else {
        lua_getfield(L, LUA_GLOBALSINDEX, "SpawnPrefabFromSim");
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
      }

      ent = (uint8_t *)sj_get_entity_by_guid(sj_abi_rd_ptr(sim, SJ_SIM_OFF_ENTITY_MGR), guid);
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
      if (nm && SJ_ABI_RD(uint8_t, nm, SJ_L20B_NETMGR_LIN_OFF_IS_SERVER) != 0) {
        uint8_t *net = (uint8_t *)sj_abi_rd_ptr(ent, SJ_ENT_OFF_NET_COMP);
        if (net && sj_abi_rd_ptr(net, SJ_L20B_NETCOMP_OFF_REPLICA_MGR) == NULL) {
          void *rm = sj_abi_rd_ptr(nm, SJ_L20B_NETMGR_LIN_OFF_RM3);
          ((rm3_ref_fn)(g_opt_pie + DST_OFF_RM3_REFERENCE))(
              rm, SJ_ABI_PTR(uint8_t, net, SJ_NETCOMP_OFF_REPLICA_SUBOBJ), 0);
        }
      }

      lua_pushnumber(L, (lua_Number)SJ_ABI_RD(uint32_t, ent, SJ_ENT_OFF_GUID));
      return 1;
    }
  }

  return g_orig_sim_proxy_spawn_prefab(sim_proxy, L);
}

/* Opt 72C: Zero-stack-shift SimProxy:SpawnPrefab called directly from
   sj_luna_thunk_dispatch (base[0]=self, base[1]=name, base[2..5]=nil).
   Returns >= 0 (Lua return count) if handled, or -1 to fall back to stock. */
#ifdef STARVEJIT_HAS_DIRECT_CFUNC
static int sj_sim_spawn_prefab_luna_r29(void *sim_proxy, lua_State *L)
{
  typedef uint8_t (*sim_call_lua_ret_fn)(void *sim, int nargs, int nret);
  typedef void (*rm3_ref_fn)(void *rm, void *replica, int broadcast);
  typedef ptrdiff_t (*luaL_checkint_fn)(lua_State *L, int narg);
  uint8_t *sim, *sim_state;
  TValue *base, *top;
  int nargs, k, tail_nil = 1, state_val;

  if (!g_opt_spawnprefab_r29 || !g_opt_direct_r17 || !sim_proxy || !L)
    return -1;
  sim = *(uint8_t *const *)sim_proxy;
  if (!sim)
    return -1;
  sim_state = (uint8_t *)sj_abi_rd_ptr(sim, SJ_SIM_OFF_GAME_PTR);
  if (!sim_state)
    return -1;
  state_val = SJ_ABI_RD(int, sim_state, SJ_L20B_GAME_LIN_OFF_SHUTDOWN_STATE);
  base = L->base;
  top  = L->top;
  if (state_val == 2) {
    setnilV(base);
    L->top = base + 1;
    return 1;
  }
  if (L != (lua_State *)sj_abi_rd_ptr(sim, SJ_SIM_OFF_LUA_STATE))
    return -1;
  nargs = (int)(top - base) - 1;
  if (nargs < 1 || nargs > 5 || !tvisstr(&base[1]))
    return -1;
  for (k = 2; k <= nargs; k++) {
    if (!tvisnil(&base[k])) {
      tail_nil = 0;
      break;
    }
  }
  if (!sj_sim_spawnprefab_args_ok_r29(nargs, 1, tail_nil, state_val))
    return -1;

  {
    int err_ref = SJ_ABI_RD(int, sim, SJ_L20B_SIM_LIN_OFF_ERR_REF);
    int rc;
    uint32_t guid;
    uint8_t *ent, *nm;
    /* Resolve the live Lua closure on every spawn. A registry reference
       cannot detect a mod replacing this global after warmup. */
    L->top = base + 2;
    lua_rawgeti(L, LUA_REGISTRYINDEX, err_ref);
    lua_getfield(L, LUA_GLOBALSINDEX, "SpawnPrefabFromSim");
    lua_pushvalue(L, 2);
    rc = lua_pcall(L, 1, 1, 3);
    if (__builtin_expect(rc == 0, 1)) {
      TValue *res = L->top - 1;
      if (tvisnum(res))
        guid = (uint32_t)(int64_t)numV(res);
      else if (tvisint(res))
        guid = (uint32_t)intV(res);
      else
        guid = (uint32_t)((luaL_checkint_fn)(g_opt_pie + DST_OFF_LUAL_CHECKINTEGER))(L, -1);
      L->top = L->base + 2;
    } else {
      lua_remove(L, 3);
      lua_pushcfunction(L, sj_rethrow_lua_err);
      lua_insert(L, -2);
      (void)((sim_call_lua_ret_fn)(g_opt_pie + DST_OFF_SIM_CALL_LUA))(sim, 1, 0);
      L->top = L->base;
      setnilV(L->top);
      L->top++;
      return 1;
    }

    ent = (uint8_t *)sj_get_entity_by_guid(sj_abi_rd_ptr(sim, SJ_SIM_OFF_ENTITY_MGR), guid);
    if (!ent) {
      L->top = L->base;
      setnilV(L->top);
      L->top++;
      return 1;
    }

#ifdef STARVEJIT_HAS_DIRECT_CFUNC
    sj_ent_post_spawn_fast(ent);
#else
    ((ent_void_fn)(g_opt_pie + DST_OFF_ENT_POST_SPAWN_FN))(ent);
#endif

    nm = *(uint8_t **)(g_opt_pie + DST_OFF_NM_GLOBAL_PTR);
    if (nm && SJ_ABI_RD(uint8_t, nm, SJ_L20B_NETMGR_LIN_OFF_IS_SERVER) != 0) {
      uint8_t *net = (uint8_t *)sj_abi_rd_ptr(ent, SJ_ENT_OFF_NET_COMP);
      if (net && sj_abi_rd_ptr(net, SJ_L20B_NETCOMP_OFF_REPLICA_MGR) == NULL) {
        void *rm = sj_abi_rd_ptr(nm, SJ_L20B_NETMGR_LIN_OFF_RM3);
        ((rm3_ref_fn)(g_opt_pie + DST_OFF_RM3_REFERENCE))(
            rm, SJ_ABI_PTR(uint8_t, net, SJ_NETCOMP_OFF_REPLICA_SUBOBJ), 0);
      }
    }

    base = L->base;
    setnumV(base, (lua_Number)SJ_ABI_RD(uint32_t, ent, SJ_ENT_OFF_GUID));
    L->top = base + 1;
    return 1;
  }
}
#endif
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
static global_State *g_ce_g = NULL;
static int g_ce_mt_ref = LUA_NOREF;
static int g_ce_ent_str_ref = LUA_NOREF;

static int sj_ce_ensure_refs(lua_State *L)
{
  if (G(L) != g_ce_g) {
    g_ce_g = G(L);
    g_ce_mt_ref = g_ce_ent_str_ref = LUA_NOREF;
  }
  sj_ensure_ents_key(L);
  if (!sj_current_plain_ents(L, g_ents_key_ref)) return 0;
  if (g_ce_mt_ref == LUA_NOREF) {
    const char *cn = *(const char *const *)(g_opt_pie + DST_OFF_DB_ENTITY_CN);
    if (!cn || strcmp(cn, "Entity")) return 0;
    lua_pushliteral(L, "Entity");
    lua_rawget(L, LUA_REGISTRYINDEX);
    if (!lua_istable(L, -1)) {
      lua_pop(L, 1);
      return 0;
    }
    g_ce_mt_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    lua_pushliteral(L, "Entity");
    g_ce_ent_str_ref = luaL_ref(L, LUA_REGISTRYINDEX);
  }
  return sj_binding_matches_mt(L, g_ce_mt_ref,
                               sj_binding_key(L, g_ce_ent_str_ref, "Entity"));
}

/* Opt 69E: 32B EntityProxy slab + 80B cTransformMotionState slab +
   cAnimState::OnAttach zero-vcall UITransform search. */
static SjSlabPool g_slab_ent_proxy32;
static int g_slab_ent_proxy_active = 0;
static SjSlabPool g_slab_tmotion80;
static int g_slab_tmotion_active = 0;

static inline uint32_t sj_fill_entity_proxy_and_ud_lin(uint8_t *ent, uint8_t *proxy,
                                                       uint8_t *ud)
{
  uint8_t *ent_sim = (uint8_t *)sj_abi_rd_ptr(ent, SJ_ENT_OFF_SIM);
  uint32_t guid = SJ_ABI_RD(uint32_t, ent, SJ_ENT_OFF_GUID);
  uint32_t step = SJ_ABI_RD(uint32_t, ent_sim, SJ_SIM_OFF_SIM_STEP);
  uint32_t cnt = *(uint32_t *)(g_opt_pie + DST_OFF_ENTITY_PROXY_COUNTER) + 1u;
  SjEntityProxy *ep = (SjEntityProxy *)proxy;
  SjLunaUserdata *lud = (SjLunaUserdata *)ud;
  ep->ent = ent;
  ep->sim = ent_sim;
  ep->guid = guid;
  ep->sim_step = step;
  lud->obj = proxy;
  lud->class_tag = (const char *const *)(g_opt_pie + DST_OFF_DB_ENTITY_CN);
  lud->gc_collect = 1u;
  lud->alloc_seq = cnt;
  *(uint32_t *)(g_opt_pie + DST_OFF_ENTITY_PROXY_COUNTER) = cnt;
  return guid;
}

static int sj_sim_proxy_create_entity_hook(void *sim_proxy, lua_State *L)
{
  typedef void *(*em_create_ent_fn)(void *mgr, int arg);
  typedef void *(*op_new_fn)(size_t sz);
  uint8_t *sim, *ent, *proxy, *ud;
  uint32_t guid;
  int ud_idx;

  if (!g_opt_spawn_entity_v2 || !sim_proxy || !L)
    return g_orig_sim_proxy_create_entity(sim_proxy, L);
  sim = *(uint8_t **)sim_proxy;
  if (!sim || !sj_ce_ensure_refs(L))
    return g_orig_sim_proxy_create_entity(sim_proxy, L);

  ent = (uint8_t *)((em_create_ent_fn)(g_opt_pie + DST_OFF_EM_CREATE_ENTITY))(
      sj_abi_rd_ptr(sim, SJ_SIM_OFF_ENTITY_MGR), 0);
  proxy = (g_opt_spawn_r26 && g_slab_ent_proxy_active)
      ? (uint8_t *)sj_slab_alloc(&g_slab_ent_proxy32)
      : NULL;
  if (!proxy)
    proxy = (uint8_t *)((op_new_fn)(g_opt_pie + DST_OFF_OP_NEW))(sizeof(SjEntityProxy));
  if (!ent || !proxy)
    return luaL_error(L, "CreateEntity allocation failed");

  /* lua_newuserdata may run finalizers. Bind by name afterwards. */
  ud = (uint8_t *)lua_newuserdata(L, sizeof(SjLunaUserdata));
  guid = sj_fill_entity_proxy_and_ud_lin(ent, proxy, ud);
  luaL_setmetatable(L, "Entity");

  ud_idx = lua_gettop(L);

  /* Ents[guid] = { Entity = ud } (Opt 69E: 1-slot table since EntityScript
     overwrites Ents[guid] 3 lines later -> saves ~390 KB dead Spawn alloc!). */
  lua_getfield(L, LUA_GLOBALSINDEX, "Ents");
  lua_createtable(L, 0, g_opt_spawn_r26 ? 1 : 16);
  lua_pushliteral(L, "Entity");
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

#if defined(STARVEJIT_HAS_DIRECT_CFUNC_R12) && defined(STARVEJIT_HAS_UDATA_HELPERS) && defined(STARVEJIT_HAS_R28_BRIDGE_HELPERS)
/* Opt 71A-Part2: Direct-Bridge SJ_DRET_UDATA leaf for Sim:CreateEntity()!
   Strictly pre-mutation safe: checks em->mNextGuid capacity in Ents via
   starvejit_tab_can_setint_norehash AND pre-allocates proxy, GCudata*, and 1-KV
   { Entity = ud } table BEFORE calling cEntityManager::CreateEntity(em, 0)! */
static void *sj_dir_sim_create_entity_r28(void *sim_proxy, lua_State *L)
{
  typedef void *(*em_create_ent_fn)(void *mgr, int arg);
  typedef void *(*op_new_fn)(size_t sz);
  typedef void (*op_del_fn)(void *p);
  uint8_t *sim, *em, *ent, *proxy = NULL, *ud_pay = NULL;
  void *ud_gc = NULL, *ent_tab = NULL;
  uint32_t next_guid, guid;
  GCtab *ents;
  GCstr *entity_key;
  int use_slab;

  if (!g_opt_r28_71a || !g_opt_spawn_entity_v2 || !sim_proxy || !L)
    return NULL;
  if (G(L) != g_ce_g) return NULL;
  ents = sj_current_plain_ents(L, g_ents_key_ref);
  entity_key = sj_binding_key(L, g_ce_ent_str_ref, "Entity");
  if (!ents || !sj_binding_matches_mt(L, g_ce_mt_ref, entity_key))
    return NULL;
  sim = *(uint8_t **)sim_proxy;
  em = sim ? (uint8_t *)sj_abi_rd_ptr(sim, SJ_SIM_OFF_ENTITY_MGR) : NULL;
  if (!em)
    return NULL;

  next_guid = SJ_ABI_RD(uint32_t, em, SJ_EM_OFF_NEXT_GUID);
  if (!sj_dir_createent_precheck_r28(
          ents != NULL,
          ents != NULL && tabref(ents->metatable) != NULL,
          next_guid,
          (ents && next_guid <= (uint32_t)INT32_MAX)
              ? starvejit_tab_can_setint_norehash(ents, (int32_t)next_guid)
              : 0,
          g_ce_mt_ref != LUA_NOREF,
          entity_key != NULL)) {
    return NULL;
  }

  use_slab = (g_opt_spawn_r26 && g_slab_ent_proxy_active) ? 1 : 0;
  proxy = use_slab ? (uint8_t *)sj_slab_alloc(&g_slab_ent_proxy32) : NULL;
  if (!proxy)
    proxy = (uint8_t *)((op_new_fn)(g_opt_pie + DST_OFF_OP_NEW))(sizeof(SjEntityProxy));
  if (!proxy)
    return NULL;

  ud_gc = starvejit_newuserdata_mt_nothrow(L, sizeof(SjLunaUserdata), g_ce_mt_ref,
                                           (void **)&ud_pay);
  if (!ud_gc || !ud_pay) {
    if (!use_slab || !sj_slab_free(&g_slab_ent_proxy32, proxy))
      ((op_del_fn)(g_opt_pie + DST_OFF_OP_DELETE))(proxy);
    return NULL;
  }
  /* Safe __gc zero-state until committed. */
  memset(ud_pay, 0, sizeof(SjLunaUserdata));

  ent_tab = starvejit_tab_new_1kv_nothrow(L, entity_key, ud_gc);
  if (!ent_tab) {
    if (!use_slab || !sj_slab_free(&g_slab_ent_proxy32, proxy))
      ((op_del_fn)(g_opt_pie + DST_OFF_OP_DELETE))(proxy);
    return NULL;
  }

  ent = (uint8_t *)((em_create_ent_fn)(g_opt_pie + DST_OFF_EM_CREATE_ENTITY))(em, 0);
  if (!ent) {
    if (!use_slab || !sj_slab_free(&g_slab_ent_proxy32, proxy))
      ((op_del_fn)(g_opt_pie + DST_OFF_OP_DELETE))(proxy);
    return NULL;
  }

  guid = sj_fill_entity_proxy_and_ud_lin(ent, proxy, ud_pay);

  (void)starvejit_tab_setint_tab_norehash(L, ents, (int32_t)guid, ent_tab);
  return ud_gc;
}

static int sj_verify_r28_71a_direct(void)
{
  static const uint8_t endbr64[4] = { 0xf3, 0x0f, 0x1e, 0xfa };
  int count = 0;
  int i;
  g_direct_bridge_r28_71a_ok = 0;

  if (!g_opt_r28_71a || !g_opt_pie)
    return 0;

  /* Verify all 9 Entity:Add* hooks are installed + Sim:CreateEntity reg entry. */
  for (i = 0; i < SJ_ADDCOMP_NUM_SLOTS; i++) {
    if (g_orig_ent_add_comp[i] != NULL)
      count++;
  }
  if (g_orig_sim_proxy_create_entity != NULL) {
    const char *sim_cn = *(const char *const *)(g_opt_pie + DST_OFF_DB_SIM_CN);
    const SjLunaRegSysV *ce_reg =
        (const SjLunaRegSysV *)(g_opt_pie + DST_OFF_DB_SIM_CREATEENT);
    if (opt_verify_bytes(DST_OFF_DB_SIM_THUNK, endbr64, 4, "sim_ce_thunk_71a") &&
        sim_cn && strcmp(sim_cn, "Sim") == 0 &&
        ce_reg->name && strcmp(ce_reg->name, "CreateEntity") == 0 &&
        ce_reg->mfunc_ptr_or_voff == g_opt_pie + DST_OFF_SIM_PROXY_CREATE_ENTITY &&
        ce_reg->mfunc_this_adj == 0) {
      count++;
    }
  }
  if (count > 0)
    g_direct_bridge_r28_71a_ok = 1;
  return count;
}

static int sj_register_r28_71a_direct(struct lua_State *L)
{
  int i, reg_ok = 0;
  if (!L || !g_opt_pie || !g_opt_r28_71a)
    return 0;

  /* 1. Register ALL 9 Entity:Add* bare lua_CFunction leaves (SJ_DRET_UDATA). */
  for (i = 0; i < SJ_ADDCOMP_NUM_SLOTS; i++) {
    SJDirectCFuncDesc d;
    if (g_orig_ent_add_comp[i] == NULL)
      continue;
    memset(&d, 0, sizeof(d));
    d.lua_cfunc = (lua_CFunction)(g_opt_pie + g_addcomp_slots[i].fn_rva);
    d.match_uv0_lud = 0;
    d.native_fn = k_dir_addcomp_r28_fns[i];
    d.nlua_args = 1;
    d.nnative_args = 2;
    d.arg_kinds[0] = SJ_DARG_SELF_THIS;  d.arg_lua_pos[0] = 1;
    d.arg_kinds[1] = SJ_DARG_LUA_STATE;  d.arg_lua_pos[1] = 0;
    d.ret_kind = SJ_DRET_UDATA;
    d.flags = 0;
    d.ud_mt_name = "Entity";
    d.min_ud_len = 24u;
    d.tag_ofs = 8u;
    d.this_ofs = 0u;
    d.expected_tag = (void *)(g_opt_pie + DST_OFF_DB_ENTITY_CN);
    if (starvejit_register_direct_cfunc(L, &d) == 0)
      reg_ok++;
  }

  /* 2. Register Sim:CreateEntity() Lunar method leaf (SJ_DRET_UDATA). */
  if (g_orig_sim_proxy_create_entity != NULL) {
    SJDirectCFuncDesc d;
    memset(&d, 0, sizeof(d));
    d.lua_cfunc = (lua_CFunction)(g_opt_pie + DST_OFF_DB_SIM_THUNK);
    d.match_uv0_lud = 1;
    d.expected_uv0_lud = (void *)(g_opt_pie + DST_OFF_DB_SIM_CREATEENT);
    d.native_fn = (void *)sj_dir_sim_create_entity_r28;
    d.nlua_args = 1;
    d.nnative_args = 2;
    d.arg_kinds[0] = SJ_DARG_SELF_THIS;  d.arg_lua_pos[0] = 1;
    d.arg_kinds[1] = SJ_DARG_LUA_STATE;  d.arg_lua_pos[1] = 0;
    d.ret_kind = SJ_DRET_UDATA;
    d.flags = 0;
    d.ud_mt_name = "Sim";
    d.min_ud_len = 24u;
    d.tag_ofs = 8u;
    d.this_ofs = 0u;
    d.expected_tag = (void *)(g_opt_pie + DST_OFF_DB_SIM_CN);
    if (starvejit_register_direct_cfunc(L, &d) == 0)
      reg_ok++;
  }
  return reg_ok;
}
#elif defined(STARVEJIT_HAS_R28_BRIDGE_HELPERS)
static int sj_verify_r28_71a_direct(void) { return 0; }
static int sj_register_r28_71a_direct(struct lua_State *L) { (void)L; return 0; }
#endif

#if defined(STARVEJIT_HAS_DIRECT_TAB_RET) && defined(STARVEJIT_HAS_DIRECT_CFUNC_R12)
/* Item #9b: Direct-Bridge SJ_DRET_TAB leaf for Sim:FindEntities(x,y,z,r[,must[,cant[,oneof]]]).
   Bypasses C-call frame setup, Luna thunk, and lua_createtable/GC checks via
   starvejit_tab_new_array_nothrow. Returns NULL to deopt cleanly pre-call. */
static void *sj_dir_sim_find_entities(void *sim_proxy, lua_State *L,
                                      double x, double y, double z, double r_d,
                                      void *must_tab, void *cant_tab, void *oneof_tab)
{
  uint8_t *sim, *em, *sh;
  float qx, qy, qz, r, cell_sz;
  float f_x0, f_z0, f_x1, f_z1;
  uint32_t must[SJ_FIND_ENT_MAX_TAGS], cant[SJ_FIND_ENT_MAX_TAGS], oneof[SJ_FIND_ENT_MAX_TAGS];
  uint32_t n_must = 0, n_cant = 0, n_oneof = 0;
  const GCtab *et;
  SjFindEntItem stack_items[1024];
  SjFindEntItem *items = stack_items;
  int items_is_scratch = 0;
  size_t total;
  GCtab *res;

  if (!g_opt_find_ent_v2 || !sim_proxy || !L)
    return NULL;

  sim = *(uint8_t **)sim_proxy;
  em  = sim ? (uint8_t *)sj_abi_rd_ptr(sim, SJ_SIM_OFF_ENTITY_MGR) : NULL;
  sh  = em  ? (uint8_t *)sj_abi_rd_ptr(em, SJ_EM_OFF_SPATIAL_HASH) : NULL;
  if (!sh)
    return NULL;

  qx = (float)x;
  qy = (float)y;
  qz = (float)z;
  r  = (float)r_d;
  cell_sz = SJ_ABI_RD(float, sh, SJ_SH_OFF_CELL_SIZE);
  if (!(cell_sz > 0.0f) || !(r >= 0.0f) ||
      !(fabsf(qx) < 1e20f && fabsf(qy) < 1e20f && fabsf(qz) < 1e20f && r < 1e20f))
    return NULL;

  f_x0 = (qx - r) / cell_sz;
  f_z0 = (qz - r) / cell_sz;
  f_x1 = (qx + r) / cell_sz;
  f_z1 = (qz + r) / cell_sz;
  if (!(f_x0 >= -8388608.0f && f_x1 < 8388608.0f &&
        f_z0 >= -8388608.0f && f_z1 < 8388608.0f))
    return NULL;

  if (must_tab) {
    TValue tv;
    settabV(L, &tv, (GCtab *)must_tab);
    if (!sj_fe_parse_tag_arg(&tv, must, &n_must, SJ_FIND_ENT_MAX_TAGS))
      return NULL;
  }
  if (cant_tab) {
    TValue tv;
    settabV(L, &tv, (GCtab *)cant_tab);
    if (!sj_fe_parse_tag_arg(&tv, cant, &n_cant, SJ_FIND_ENT_MAX_TAGS - 1u))
      return NULL;
  }
  if (oneof_tab) {
    TValue tv;
    settabV(L, &tv, (GCtab *)oneof_tab);
    if (!sj_fe_parse_tag_arg(&tv, oneof, &n_oneof, SJ_FIND_ENT_MAX_TAGS))
      return NULL;
  }

  sj_find_ent_apply_classified_rule(must, n_must, cant, &n_cant,
                                    SJ_FIND_ENT_MAX_TAGS, oneof, n_oneof);

  et = sj_current_plain_ents(L, g_ents_key_ref);
  if (!et)
    return NULL;

  {
    const SjSpatialCell *cells_beg = (const SjSpatialCell *)sj_abi_rd_ptr(sh, SJ_SH_OFF_CELLS_BEGIN);
    const SjSpatialCell *cells_end = (const SjSpatialCell *)sj_abi_rd_ptr(sh, SJ_SH_OFF_CELLS_END);
    SjFindEntBuffer local = { NULL, 0 };
    SjFindEntBuffer *spill = (g_opt_misc_r28 && !g_fe_scratch_in_use)
                               ? &g_fe_scratch : &local;
    total = sj_find_ent_scan_cells_grow(cells_beg, cells_end, cell_sz,
                                        qx, qy, qz, r,
                                        must, n_must, cant, n_cant, oneof, n_oneof,
                                        stack_items, sizeof(stack_items) / sizeof(stack_items[0]),
                                        spill);
    if (total == SIZE_MAX) {
      free(local.items);
      return NULL;
    }
    if (spill->items) {
      items = spill->items;
      if (spill == &g_fe_scratch)
        g_fe_scratch_in_use = items_is_scratch = 1;
    }
  }

  if (total == 0u) {
    if (items_is_scratch) g_fe_scratch_in_use = 0;
    else if (items != stack_items) free(items);
    return starvejit_tab_new_array_nothrow(L, 0u);
  }

  if (total > (size_t)INT32_MAX) {
    if (items_is_scratch) g_fe_scratch_in_use = 0;
    else if (items != stack_items) free(items);
    return NULL;
  }

  if (total > 1u)
    sj_find_ent_sort_items(items, total);

  res = (GCtab *)starvejit_tab_new_array_nothrow(L, (uint32_t)total);
  if (!res || res->asize <= (uint32_t)total) {
    if (items_is_scratch) g_fe_scratch_in_use = 0;
    else if (items != stack_items) free(items);
    return NULL;
  }

  {
    TValue *res_arr = tvref(res->array);
    uint32_t hm = et->hmask;
    uint32_t hmod;
    uint64_t inv;
    size_t i;
    if (hm != g_fe_ents_hmask || g_fe_ents_hmod == 0u) {
      g_fe_ents_hmask = hm;
      g_fe_ents_hmod  = hm | 1u;
      g_fe_ents_inv   = sj_fastmod_u32_compute_inv(g_fe_ents_hmod);
    }
    hmod = g_fe_ents_hmod;
    inv  = g_fe_ents_inv;
    for (i = 0u; i < total; i++) {
      if (i + 8u < total)
        sj_lj_tab_prefetch_u32_fastmod(et, items[i + 8u].guid, inv, hmod);
      {
        cTValue *tv = sj_lj_tab_getu32_fastmod(et, items[i].guid, inv, hmod);
        if (tv)
          res_arr[i + 1u].u64 = tv->u64;
        else
          setnilV(&res_arr[i + 1u]);
      }
    }
  }

  if (items_is_scratch) g_fe_scratch_in_use = 0;
  else if (items != stack_items) free(items);
  return (void *)res;
}

/* Item #9b: Direct-Bridge SJ_DRET_TAB leaf for Sim:FindEntities_Registered(x,y,z,r,reg_id). */
static void *sj_dir_sim_find_entities_reg(void *sim_proxy, lua_State *L,
                                          double x, double y, double z,
                                          double r_d, double reg_d)
{
  typedef void *(*op_new_fn)(size_t sz);
  typedef void (*op_del_fn)(void *ptr);
  typedef void (*em_find_reg_fn)(void *em, const float *pos3, uint32_t reg_id,
                                 SjStdEntVec *out_vec, float radius);
  uint8_t *sim, *em;
  const GCtab *et;
  float pos[3], r;
  uint16_t reg_id;
  SjStdEntVec local_vec;
  SjStdEntVec *vec;
  int use_persist = 0;
  size_t total;
  GCtab *res;

  if (!g_opt_findents_reg_fast || !sim_proxy || !L)
    return NULL;

  sim = *(uint8_t **)sim_proxy;
  em  = sim ? (uint8_t *)sj_abi_rd_ptr(sim, SJ_SIM_OFF_ENTITY_MGR) : NULL;
  if (!em)
    return NULL;

  et = sj_current_plain_ents(L, g_ents_key_ref);
  if (!et)
    return NULL;

  pos[0] = (float)x;
  pos[1] = (float)y;
  pos[2] = (float)z;
  r      = (float)r_d;
  reg_id = sj_find_ent_reg_id_from_double(reg_d);

  if (reg_id < *(const uint16_t *)(g_opt_pie + DST_OFF_FIND_TAG_REG_COUNT)) {
    const uint8_t *sh = (const uint8_t *)sj_abi_rd_ptr(em, SJ_EM_OFF_SPATIAL_HASH);
    const uint8_t *clock = (const uint8_t *)sj_abi_rd_ptr(em, SJ_EM_OFF_SIM);
    if (sh && clock) {
      float seconds = (float)SJ_ABI_RD(uint32_t, clock, SJ_SIM_OFF_SIM_TICK) * SJ_FU_TICK_DT
                      + SJ_ABI_RD(float, clock, SJ_L20B_SIM_LIN_OFF_SIM_SUBTICK);
      int minute = _mm_cvttss_si32(_mm_set_ss(seconds)) / 60;
      if (sj_registered_query_empty((const SjSpatialCell *)sj_abi_rd_ptr(sh, SJ_SH_OFF_CELLS_BEGIN),
                                    (const SjSpatialCell *)sj_abi_rd_ptr(sh, SJ_SH_OFF_CELLS_END),
                                    SJ_ABI_RD(float, sh, SJ_SH_OFF_CELL_SIZE), pos, r,
                                    reg_id, (uint8_t)minute)) {
        return starvejit_tab_new_array_nothrow(L, 0u);
      }
    }
  }

  if (!g_fer_in_use) {
    g_fer_in_use = 1;
    use_persist = 1;
    if (!g_fer_vec.beg) {
      void **mem = (void **)((op_new_fn)(g_opt_pie + DST_OFF_OP_NEW))(64u * sizeof(void *));
      if (mem) {
        g_fer_vec.beg = mem;
        g_fer_vec.end = mem;
        g_fer_vec.cap = mem + 64u;
      }
    } else {
      g_fer_vec.end = g_fer_vec.beg;
    }
    vec = &g_fer_vec;
  } else {
    local_vec.beg = local_vec.end = local_vec.cap = NULL;
    vec = &local_vec;
  }

  ((em_find_reg_fn)(g_opt_pie + DST_OFF_EM_FIND_ENTS_REG_FN))(
      em, pos, (uint32_t)reg_id, vec, r);

  total = (vec->beg && vec->end >= vec->beg) ? (size_t)(vec->end - vec->beg) : 0u;
  if (total == 0u) {
    if (use_persist) {
      g_fer_vec.end = g_fer_vec.beg;
      g_fer_in_use = 0;
    } else if (local_vec.beg) {
      ((op_del_fn)(g_opt_pie + DST_OFF_OP_DELETE))(local_vec.beg);
    }
    return starvejit_tab_new_array_nothrow(L, 0u);
  }

  if (total > (size_t)INT32_MAX) {
    if (use_persist) {
      g_fer_vec.end = g_fer_vec.beg;
      g_fer_in_use = 0;
    } else if (local_vec.beg) {
      ((op_del_fn)(g_opt_pie + DST_OFF_OP_DELETE))(local_vec.beg);
    }
    return NULL;
  }

  res = (GCtab *)starvejit_tab_new_array_nothrow(L, (uint32_t)total);
  if (!res || res->asize <= (uint32_t)total) {
    if (use_persist) {
      g_fer_vec.end = g_fer_vec.beg;
      g_fer_in_use = 0;
    } else if (local_vec.beg) {
      ((op_del_fn)(g_opt_pie + DST_OFF_OP_DELETE))(local_vec.beg);
    }
    return NULL;
  }

  {
    TValue *res_arr = tvref(res->array);
    uint32_t hm = et->hmask;
    uint32_t hmod;
    uint64_t inv;
    size_t i;
    if (hm != g_fe_ents_hmask || g_fe_ents_hmod == 0u) {
      g_fe_ents_hmask = hm;
      g_fe_ents_hmod  = hm | 1u;
      g_fe_ents_inv   = sj_fastmod_u32_compute_inv(g_fe_ents_hmod);
    }
    hmod = g_fe_ents_hmod;
    inv  = g_fe_ents_inv;
    for (i = 0u; i < total; i++) {
      uint32_t guid = SJ_ABI_RD(uint32_t, vec->beg[i], SJ_ENT_OFF_GUID);
      cTValue *tv = sj_lj_tab_getu32_fastmod(et, guid, inv, hmod);
      if (tv)
        res_arr[i + 1u].u64 = tv->u64;
      else
        setnilV(&res_arr[i + 1u]);
    }
  }

  if (use_persist) {
    g_fer_vec.end = g_fer_vec.beg;
    g_fer_in_use = 0;
  } else if (local_vec.beg) {
    ((op_del_fn)(g_opt_pie + DST_OFF_OP_DELETE))(local_vec.beg);
  }
  return (void *)res;
}

static int sj_verify_findents_direct(void)
{
  static const uint8_t endbr64[4] = { 0xf3, 0x0f, 0x1e, 0xfa };
  int count = 0;
  const char *sim_cn;
  g_direct_bridge_findent_ok = 0;
  g_direct_bridge_findent_reg_ok = 0;
  if (!g_opt_pie)
    return 0;
  if (!opt_verify_bytes(DST_OFF_DB_SIM_THUNK, endbr64, 4, "sim_fe_thunk"))
    return 0;
  sim_cn = *(const char *const *)(g_opt_pie + DST_OFF_DB_SIM_CN);
  if (!sim_cn || strcmp(sim_cn, "Sim") != 0)
    return 0;

  if (g_opt_find_ent_v2 && g_orig_sim_proxy_find_ent != NULL) {
    const SjLunaRegSysV *fe_reg = (const SjLunaRegSysV *)(g_opt_pie + DST_OFF_DB_SIM_FINDENT);
    if (fe_reg->name && strcmp(fe_reg->name, "FindEntities") == 0 &&
        fe_reg->mfunc_ptr_or_voff == g_opt_pie + DST_OFF_SIM_PROXY_FIND_ENTITIES &&
        fe_reg->mfunc_this_adj == 0) {
      g_direct_bridge_findent_ok = 1;
      count++;
    }
  }

  if (g_opt_findents_reg_fast && g_orig_sim_find_ents_reg != NULL) {
    const SjLunaRegSysV *fer_reg = (const SjLunaRegSysV *)(g_opt_pie + DST_OFF_DB_SIM_FINDENT_REG);
    if (opt_verify_bytes(DST_OFF_EM_FIND_ENTS_REG_FN, endbr64, 4, "em_find_ents_reg") &&
        fer_reg->name && strcmp(fer_reg->name, "FindEntities_Registered") == 0 &&
        fer_reg->mfunc_ptr_or_voff == g_opt_pie + DST_OFF_SIM_FIND_ENTS_REG_M &&
        fer_reg->mfunc_this_adj == 0) {
      g_direct_bridge_findent_reg_ok = 1;
      count++;
    }
  }
  return count;
}

static int sj_register_findents_direct(struct lua_State *L)
{
  int reg_ok = 0;
  if (!L || !g_opt_pie)
    return 0;

  sj_ensure_ents_key(L);

  if (g_direct_bridge_findent_ok) {
    SJDirectCFuncDesc d;
    memset(&d, 0, sizeof(d));
    d.lua_cfunc        = (lua_CFunction)(g_opt_pie + DST_OFF_DB_SIM_THUNK);
    d.match_uv0_lud    = 1;
    d.expected_uv0_lud = (void *)(g_opt_pie + DST_OFF_DB_SIM_FINDENT);
    d.native_fn        = (void *)sj_dir_sim_find_entities;
    d.nlua_args        = 8;
    d.min_lua_args     = 5;
    d.nnative_args     = 9;
    d.arg_kinds[0] = SJ_DARG_SELF_THIS;   d.arg_lua_pos[0] = 1;
    d.arg_kinds[1] = SJ_DARG_LUA_STATE;   d.arg_lua_pos[1] = 0;
    d.arg_kinds[2] = SJ_DARG_NUM;         d.arg_lua_pos[2] = 2;
    d.arg_kinds[3] = SJ_DARG_NUM;         d.arg_lua_pos[3] = 3;
    d.arg_kinds[4] = SJ_DARG_NUM;         d.arg_lua_pos[4] = 4;
    d.arg_kinds[5] = SJ_DARG_NUM;         d.arg_lua_pos[5] = 5;
    d.arg_kinds[6] = SJ_DARG_OPT_TAB_PTR; d.arg_lua_pos[6] = 6;
    d.arg_kinds[7] = SJ_DARG_OPT_TAB_PTR; d.arg_lua_pos[7] = 7;
    d.arg_kinds[8] = SJ_DARG_OPT_TAB_PTR; d.arg_lua_pos[8] = 8;
    d.ret_kind         = SJ_DRET_TAB;
    d.flags            = SJ_DCALL_NO_TAB_MUT;
    d.ud_mt_name       = "Sim";
    d.min_ud_len       = 24u;
    d.tag_ofs          = 8u;
    d.this_ofs         = 0u;
    d.expected_tag     = (void *)(g_opt_pie + DST_OFF_DB_SIM_CN);
    if (starvejit_register_direct_cfunc(L, &d) == 0)
      reg_ok++;
  }

  if (g_direct_bridge_findent_reg_ok) {
    SJDirectCFuncDesc d;
    memset(&d, 0, sizeof(d));
    d.lua_cfunc        = (lua_CFunction)(g_opt_pie + DST_OFF_DB_SIM_THUNK);
    d.match_uv0_lud    = 1;
    d.expected_uv0_lud = (void *)(g_opt_pie + DST_OFF_DB_SIM_FINDENT_REG);
    d.native_fn        = (void *)sj_dir_sim_find_entities_reg;
    d.nlua_args        = 6;
    d.min_lua_args     = 6;
    d.nnative_args     = 7;
    d.arg_kinds[0] = SJ_DARG_SELF_THIS; d.arg_lua_pos[0] = 1;
    d.arg_kinds[1] = SJ_DARG_LUA_STATE; d.arg_lua_pos[1] = 0;
    d.arg_kinds[2] = SJ_DARG_NUM;       d.arg_lua_pos[2] = 2;
    d.arg_kinds[3] = SJ_DARG_NUM;       d.arg_lua_pos[3] = 3;
    d.arg_kinds[4] = SJ_DARG_NUM;       d.arg_lua_pos[4] = 4;
    d.arg_kinds[5] = SJ_DARG_NUM;       d.arg_lua_pos[5] = 5;
    d.arg_kinds[6] = SJ_DARG_NUM;       d.arg_lua_pos[6] = 6;
    d.ret_kind         = SJ_DRET_TAB;
    d.flags            = SJ_DCALL_NO_TAB_MUT;
    d.ud_mt_name       = "Sim";
    d.min_ud_len       = 24u;
    d.tag_ofs          = 8u;
    d.this_ofs         = 0u;
    d.expected_tag     = (void *)(g_opt_pie + DST_OFF_DB_SIM_CN);
    if (starvejit_register_direct_cfunc(L, &d) == 0)
      reg_ok++;
  }
  return reg_ok;
}
#elif defined(STARVEJIT_HAS_DIRECT_TAB_RET)
static int sj_verify_findents_direct(void) { return 0; }
static int sj_register_findents_direct(struct lua_State *L) { (void)L; return 0; }
#endif
#endif

static void sj_ent_proxy_free_hook(void *p)
{
  typedef void (*op_del_fn)(void *ptr);
#ifndef STARVEJIT_OPT_UNIT_TEST
  if (g_slab_ent_proxy_active && sj_slab_free(&g_slab_ent_proxy32, p))
    return;
#endif
  ((op_del_fn)(g_opt_pie + DST_OFF_OP_DELETE))(p);
}

static void *sj_tmotion_alloc_hook(size_t sz)
{
  typedef void *(*op_new_fn)(size_t s);
#ifndef STARVEJIT_OPT_UNIT_TEST
  if (sz == SJ_L20B_TMOTION_LIN_ALLOC_SIZE && g_slab_tmotion_active) {
    void *p = sj_slab_alloc(&g_slab_tmotion80);
    if (p) return p;
  }
#endif
  return ((op_new_fn)(g_opt_pie + DST_OFF_OP_NEW))(sz);
}

static void sj_tmotion_del_dtor_hook(void *p)
{
  typedef void (*op_del_fn)(void *ptr);
#ifndef STARVEJIT_OPT_UNIT_TEST
  if (g_slab_tmotion_active && sj_slab_free(&g_slab_tmotion80, p))
    return;
#endif
  ((op_del_fn)(g_opt_pie + DST_OFF_OP_DELETE))(p);
}

static void *sj_ent_find_comp_by_tid_r26(void *ent_ptr, uint32_t target_tid)
{
  typedef uint32_t (*comp_tid_vfn)(const void *c);
  const SjGccVec *comps;
  void *const *cbeg, *const *cend;
  if (!ent_ptr) return NULL;
  comps = SJ_ABI_CPTR(SjGccVec, ent_ptr, SJ_ENT_OFF_COMPS_BEGIN);
  cbeg = (void *const *)comps->begin;
  cend = (void *const *)comps->end;
  for (; cbeg < cend; cbeg++) {
    void *c = *cbeg;
    uintptr_t cvt = *(const uintptr_t *)c;
    uint32_t ctid = sj_ent_comp_vtable_to_tid_r25(cvt, g_opt_pie);
    if (ctid == 0u)
      ctid = ((comp_tid_vfn)((void *const *)cvt)[SJ_L20B_COMP_VSLOT_GET_TYPE_ID])(c);
    if (ctid == target_tid)
      return c;
  }
  return NULL;
}

static int install_opt_spawn_r26(void)
{
  static const uint8_t p_ep_del[5] = {
    0xe8, SJ_REL32_BYTES(DST_OFF_OP_DELETE, DST_OFF_ENT_PROXY_GC_DEL_CALL + 5UL)
  };
  static const uint8_t p_tm_new[5] = {
    0xe8, SJ_REL32_BYTES(DST_OFF_OP_NEW, DST_OFF_PHYS_TMOTION_NEW_CALL + 5UL)
  };
  static const uint8_t p_anim_find[16] = { SJ_LIN_SIG_ANIM_ONATTACH_FIND };
  void *old_tm_dtor = NULL;
  int ok = 0;

#ifndef STARVEJIT_OPT_UNIT_TEST
  sj_slab_init(&g_slab_ent_proxy32, 32u, 2048u);
#endif
  if (opt_patch_call_rel32(DST_OFF_ENT_PROXY_GC_DEL_CALL, p_ep_del,
                           (void *)sj_ent_proxy_free_hook, "ent_proxy_gc_del_69e")) {
#ifndef STARVEJIT_OPT_UNIT_TEST
    g_slab_ent_proxy_active = 1;
#endif
    ok |= 1;
  }

#ifndef STARVEJIT_OPT_UNIT_TEST
  sj_slab_init(&g_slab_tmotion80, 80u, 1024u);
#endif
  if (opt_patch_vtable_slot(DST_OFF_TMOTION_VTBL + SJ_L20B_VTBL_OFF_DEL_DTOR,
                            DST_OFF_TMOTION_DEL_DTOR,
                            (void *)sj_tmotion_del_dtor_hook, &old_tm_dtor,
                            "tmotion_del_dtor_69e") &&
      opt_patch_call_rel32(DST_OFF_PHYS_TMOTION_NEW_CALL, p_tm_new,
                           (void *)sj_tmotion_alloc_hook, "tmotion_new_69e")) {
#ifndef STARVEJIT_OPT_UNIT_TEST
    g_slab_tmotion_active = 1;
#endif
    ok |= 2;
  }

  if (opt_verify_bytes(DST_OFF_ANIM_ONATTACH_FIND_SITE, p_anim_find,
                       sizeof(p_anim_find), "anim_onattach_find_69e")) {
    uint8_t *stub = opt_tramp_alloc(32);
    if (stub) {
      uintptr_t fn_find = (uintptr_t)sj_ent_find_comp_by_tid_r26;
      uint32_t ui_tid = DST_COMP_TYPEID_UITRANSFORM;
      intptr_t rel_end = (intptr_t)((g_opt_pie + DST_OFF_ANIM_ONATTACH_FIND_END) -
                                    (uintptr_t)(stub + 25));
      if (rel_end >= INT32_MIN && rel_end <= INT32_MAX) {
        int32_t r_end = (int32_t)rel_end;
        memset(stub, 0x90, 32);
        stub[0] = 0x4c; stub[1] = 0x89; stub[2] = 0xff;
        stub[3] = 0xbe;
        memcpy(stub + 4, &ui_tid, sizeof(ui_tid));
        stub[8] = 0x48; stub[9] = 0xb8;
        memcpy(stub + 10, &fn_find, sizeof(fn_find));
        stub[18] = 0xff; stub[19] = 0xd0;
        stub[20] = 0xe9;
        memcpy(stub + 21, &r_end, sizeof(r_end));
        if (opt_patch_mid_jmp(DST_OFF_ANIM_ONATTACH_FIND_SITE, p_anim_find,
                              sizeof(p_anim_find), stub, 5, "anim_onattach_find_69e"))
          ok |= 4;
      }
    }
  }
  return ok;
}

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
      if (!opt_verify_vtable_slot(vtbls[i] + SJ_L20B_VTBL_OFF_DEL_DTOR, dtors[i], names[i])) {
        all_ok = 0;
        break;
      }
    }
    if (all_ok) {
      for (i = 0; i < 5; i++) {
        if (!opt_patch_vtable_slot(vtbls[i] + SJ_L20B_VTBL_OFF_DEL_DTOR, dtors[i],
                                   (void *)sj_cproxy_del_dtor_hook, NULL, names[i])) {
          all_ok = 0;
          break;
        }
      }
      if (all_ok) {
        sj_slab_init(&g_slab_cproxy32, sizeof(SjComponentProxy), 4096u);
        g_slab_cproxy_active = 1;
        ok |= 2;

        /* Opt 61A-4: Extend 32B cComponentProxy slab to Follower/MiniMap/Light/DynShadow. */
        if (g_opt_spawn_r18) {
          static const uintptr_t vtbls_r18[4] = {
            DST_OFF_COMP_PROXY_VTBL_FOL,
            DST_OFF_COMP_PROXY_VTBL_MM,
            DST_OFF_COMP_PROXY_VTBL_LT,
            DST_OFF_COMP_PROXY_VTBL_DS
          };
          static const uintptr_t dtors_r18[4] = {
            DST_OFF_COMP_PROXY_DTOR1_FOL,
            DST_OFF_COMP_PROXY_DTOR1_MM,
            DST_OFF_COMP_PROXY_DTOR1_LT,
            DST_OFF_COMP_PROXY_DTOR1_DS
          };
          static const char *const names_r18[4] = {
            "cproxy_dtor_fol", "cproxy_dtor_mm", "cproxy_dtor_lt", "cproxy_dtor_ds"
          };
          int r18_ok = 1;
          for (i = 0; i < 4; i++) {
            if (!opt_verify_vtable_slot(vtbls_r18[i] + SJ_L20B_VTBL_OFF_DEL_DTOR,
                                        dtors_r18[i], names_r18[i])) {
              r18_ok = 0;
              break;
            }
          }
          if (r18_ok) {
            for (i = 0; i < 4; i++) {
              if (!opt_patch_vtable_slot(vtbls_r18[i] + SJ_L20B_VTBL_OFF_DEL_DTOR,
                                         dtors_r18[i],
                                         (void *)sj_cproxy_del_dtor_hook, NULL, names_r18[i])) {
                r18_ok = 0;
                break;
              }
            }
            if (r18_ok)
              g_slab_cproxy_r18_active = 1;
          }
        }
      }
    }
  }
#endif
  return ok;
}

static int install_opt_postspawn(int ok_fast_spawn_sim)
{
#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_DIRECT_CFUNC)
  static const uint8_t p_ps_noop[5] = { 0xf3,0x0f,0x1e,0xfa,0xc3 };
  g_opt_postspawn_fast = ok_fast_spawn_sim &&
    opt_verify_bytes(DST_OFF_COMP_POSTSPAWN_NOOP, p_ps_noop, sizeof(p_ps_noop),
                     "comp_postspawn_noop");
  return g_opt_postspawn_fast;
#else
  (void)ok_fast_spawn_sim;
  return 0;
#endif
}

/* =========================================================================
** Opt 60E: Cold-Run kleiloadlua / libzip / DiskFS / GetFileModificationTime
** ========================================================================= */

/* Zero-allocation FNV-1a lookup matching libzip's zip_hashtable_lookup (0x41cd90).
   Stock allocates a heap std::string copy of `name` for every path > 15 bytes! */
SJ_OPT_API int32_t sj_zip_ht_lookup_raw(const void *ht, const char *name)
{
  const uint8_t *h;
  const uint8_t *const *beg;
  const uint8_t *const *end;
  size_t n_buckets, len;
  uint32_t hash = 0x811c9dc5u;
  const unsigned char *p;
  const uint8_t *node;

  if (!ht || !name)
    return -1;
  h = (const uint8_t *)ht;
  beg = (const uint8_t *const *)sj_abi_rd_ptr(h, SJ_L20B_ZIPHT_OFF_BUCKETS_BEGIN);
  end = (const uint8_t *const *)sj_abi_rd_ptr(h, SJ_L20B_ZIPHT_OFF_BUCKETS_END);
  if (!beg || end <= beg)
    return -1;
  n_buckets = (size_t)(end - beg);

  for (p = (const unsigned char *)name; *p; p++) {
    hash ^= (uint32_t)(*p);
    hash *= 0x01000193u;
  }
  len = (size_t)(p - (const unsigned char *)name);

  node = beg[(uint64_t)hash % (uint64_t)n_buckets];
  while (node) {
    size_t nlen = SJ_ABI_RD(size_t, node, SJ_L20B_ZIPNODE_OFF_LEN);
    if (nlen == len) {
      if (len == 0 ||
          memcmp(sj_abi_rd_ptr(node, SJ_L20B_ZIPNODE_OFF_KEY), name, len) == 0)
        return SJ_ABI_RD(int32_t, node, SJ_L20B_ZIPNODE_OFF_IDX);
    }
    node = (const uint8_t *)sj_abi_rd_ptr(node, SJ_L20B_ZIPNODE_OFF_NEXT);
  }
  return -1;
}

/* Conservative relative-path validator for fast DiskFS ENOENT & GetFileModTime:
   accepts plain relative ASCII paths like "scripts/prefabs/hound.lua" with no
   leading '/', no '\\', no "..", no "//", no control chars, len in [1, 255].
   Any unusual path falls back cleanly to stock Klei path validation. */
SJ_OPT_API int sj_path_is_simple_safe_rel(const char *path, size_t *out_len)
{
  size_t i = 0;
  unsigned char prev = '/';

  if (!path || path[0] == '\0' || path[0] == '/')
    return 0;
  for (; path[i] != '\0'; i++) {
    unsigned char c = (unsigned char)path[i];
    if (i >= 255u)
      return 0;
    if (c < 0x20u || c >= 0x7fu || c == '\\' || c == ':')
      return 0;
    if (c == '/' && prev == '/')
      return 0;
    if (c == '.' && prev == '.')
      return 0;
    if (c == '.' && prev == '/' && (path[i + 1] == '/' || path[i + 1] == '\0'))
      return 0;
    prev = c;
  }
  if (out_len)
    *out_len = i;
  return 1;
}

#ifndef STARVEJIT_OPT_UNIT_TEST
typedef uint8_t (*zip_fs_open_fn)(void *fs, void *file);
typedef uint8_t (*disk_fs_open_fn)(void *fs, void *file);
typedef int (*sim_get_mtime_fn)(void *sim_proxy, lua_State *L);

static zip_fs_open_fn   g_orig_zip_fs_open_file = NULL;
static disk_fs_open_fn  g_orig_disk_fs_open_file = NULL;
static sim_get_mtime_fn g_orig_sim_get_file_mod_time = NULL;

/* Opt 63A: Mmap + MADV_WILLNEED ZIP index & reusable raw-DEFLATE inflate stream.
   Matches Build 765779 embedded zlib 1.2.3 LP64 z_stream layout (0x70 bytes). */
typedef struct SjZStream {
  const uint8_t *next_in;
  uint32_t       avail_in;
  uint32_t       pad0;
  unsigned long  total_in;
  uint8_t       *next_out;
  uint32_t       avail_out;
  uint32_t       pad1;
  unsigned long  total_out;
  const char    *msg;
  void          *state;
  void          *zalloc;
  void          *zfree;
  void          *opaque;
  int            data_type;
  int            pad2;
  unsigned long  adler;
  unsigned long  reserved;
} SjZStream;

_Static_assert(sizeof(SjZStream) == 0x70u, "SjZStream ABI mismatch");

#define SJ_MMAP_ZIP_MAX_SLOTS 16u

typedef struct SjMmapZipSlot {
  void          *za;
  uint8_t       *map_ptr;
  size_t         map_size;
  int            state; /* 0 = unused, 1 = mapped+indexed, -1 = unsupported */
  SjMmapZipIndex idx;
} SjMmapZipSlot;

typedef int (*zip_close_fn)(void *za);
static zip_close_fn g_orig_zip_close = NULL;
static int g_loadlua_v2_ok = 0;
static pthread_mutex_t g_mmap_zip_mu = PTHREAD_MUTEX_INITIALIZER;
static SjMmapZipSlot g_mmap_zip_slots[SJ_MMAP_ZIP_MAX_SLOTS];
static SjZStream g_mmap_zs;
static int g_mmap_zs_inited = 0;

static int sj_zip_close_hook(void *za)
{
  if (za) {
    uint32_t i;
    pthread_mutex_lock(&g_mmap_zip_mu);
    for (i = 0; i < SJ_MMAP_ZIP_MAX_SLOTS; i++) {
      if (g_mmap_zip_slots[i].state != 0 && g_mmap_zip_slots[i].za == za) {
        if (g_mmap_zip_slots[i].state == 1) {
          sj_mmap_zip_free(&g_mmap_zip_slots[i].idx);
          if (g_mmap_zip_slots[i].map_ptr && g_mmap_zip_slots[i].map_size > 0)
            munmap(g_mmap_zip_slots[i].map_ptr, g_mmap_zip_slots[i].map_size);
        }
        memset(&g_mmap_zip_slots[i], 0, sizeof(g_mmap_zip_slots[i]));
        break;
      }
    }
    pthread_mutex_unlock(&g_mmap_zip_mu);
  }
  return g_orig_zip_close(za);
}

static SjMmapZipSlot *sj_mmap_zip_get_or_init_locked(void *za)
{
  uint32_t i;
  SjMmapZipSlot *free_slot = NULL;
  const char *zn;
  int fd;
  struct stat st;
  void *mp;

  for (i = 0; i < SJ_MMAP_ZIP_MAX_SLOTS; i++) {
    if (g_mmap_zip_slots[i].state != 0) {
      if (g_mmap_zip_slots[i].za == za)
        return (g_mmap_zip_slots[i].state == 1) ? &g_mmap_zip_slots[i] : NULL;
    } else if (!free_slot) {
      free_slot = &g_mmap_zip_slots[i];
    }
  }
  if (!free_slot)
    return NULL;

  /* struct zip->zn is strdup'd archive path at offset 0x00 (verified 0x419674 / 0x418e86). */
  zn = *(const char *const *)za;
  if (!zn || zn[0] == '\0') {
    free_slot->za = za;
    free_slot->state = -1;
    return NULL;
  }
  fd = open(zn, O_RDONLY | O_CLOEXEC);
  if (fd < 0) {
    free_slot->za = za;
    free_slot->state = -1;
    return NULL;
  }
  if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) ||
      st.st_size < 22 || (uint64_t)st.st_size > (512ULL * 1024ULL * 1024ULL)) {
    close(fd);
    free_slot->za = za;
    free_slot->state = -1;
    return NULL;
  }
  mp = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
  close(fd);
  if (mp == MAP_FAILED) {
    free_slot->za = za;
    free_slot->state = -1;
    return NULL;
  }
  /* Warm entire archive into kernel page cache asynchronously at boot/first open! */
  (void)madvise(mp, (size_t)st.st_size, MADV_WILLNEED);

  if (!sj_mmap_zip_parse_index((const uint8_t *)mp, (size_t)st.st_size, &free_slot->idx)) {
    munmap(mp, (size_t)st.st_size);
    free_slot->za = za;
    free_slot->state = -1;
    return NULL;
  }
  free_slot->za = za;
  free_slot->map_ptr = (uint8_t *)mp;
  free_slot->map_size = (size_t)st.st_size;
  free_slot->state = 1;
  return free_slot;
}

/* Returns: 1 = loaded, 0 = definitely not found, -1 = fallback to libzip. */
static int sj_mmap_zip_try_open(void *za, const char *rel, uint8_t *f)
{
  typedef void *(*op_new_arr_fn)(size_t sz);
  typedef void (*op_del_arr_fn)(void *p);
  typedef const char *(*zlib_ver_fn)(void);
  typedef int (*inflate_init2_fn)(SjZStream *s, int wbits, const char *ver, int sz);
  typedef int (*inflate_reset_fn)(SjZStream *s);
  typedef int (*inflate_fn)(SjZStream *s, int flush);

  SjMmapZipSlot *slot;
  const SjMmapZipEntry *ent;
  const uint8_t *cdata = NULL;
  uint32_t csz = 0u, usz;
  uint8_t *buf;
  size_t rel_len = strlen(rel);
  int rc = -1;

  pthread_mutex_lock(&g_mmap_zip_mu);
  slot = sj_mmap_zip_get_or_init_locked(za);
  if (!slot) {
    pthread_mutex_unlock(&g_mmap_zip_mu);
    return -1;
  }
  ent = sj_mmap_zip_lookup(&slot->idx, rel, rel_len);
  if (!ent) {
    pthread_mutex_unlock(&g_mmap_zip_mu);
    SJ_ABI_WR(int, f, SJ_L20B_CFILE_OFF_STATUS, 6); /* not found */
    return 0;
  }
  if (!sj_mmap_zip_resolve_data(&slot->idx, ent, &cdata, &csz)) {
    pthread_mutex_unlock(&g_mmap_zip_mu);
    return -1;
  }
  usz = ent->uncomp_size;
  buf = (uint8_t *)((op_new_arr_fn)(g_opt_pie + DST_OFF_OP_NEW_ARR))(
      (size_t)usz + 1u);
  if (!buf) {
    pthread_mutex_unlock(&g_mmap_zip_mu);
    return -1;
  }
  if (ent->method == 0u) {
    if (usz > 0u)
      memcpy(buf, cdata, usz);
    rc = 1;
  } else if (ent->method == 8u) {
    int zrc;
    if (!g_mmap_zs_inited) {
      const char *zver = ((zlib_ver_fn)(g_opt_pie + DST_OFF_ZLIB_VERSION))();
      memset(&g_mmap_zs, 0, sizeof(g_mmap_zs));
      zrc = ((inflate_init2_fn)(g_opt_pie + DST_OFF_ZLIB_INFLATE_INIT2))(
          &g_mmap_zs, -15, zver, (int)sizeof(g_mmap_zs));
      if (zrc == 0)
        g_mmap_zs_inited = 1;
    } else {
      zrc = ((inflate_reset_fn)(g_opt_pie + DST_OFF_ZLIB_INFLATE_RESET))(&g_mmap_zs);
    }
    if (g_mmap_zs_inited && zrc == 0) {
      g_mmap_zs.next_in   = cdata;
      g_mmap_zs.avail_in  = csz;
      g_mmap_zs.next_out  = buf;
      g_mmap_zs.avail_out = usz;
      zrc = ((inflate_fn)(g_opt_pie + DST_OFF_ZLIB_INFLATE))(&g_mmap_zs, 4 /* Z_FINISH */);
      if (zrc == 1 /* Z_STREAM_END */ && g_mmap_zs.total_out == (unsigned long)usz)
        rc = 1;
    }
  }
  pthread_mutex_unlock(&g_mmap_zip_mu);

  if (rc == 1) {
    buf[usz] = '\0';
    SJ_ABI_WR(uint8_t, f, SJ_L20B_CFILE_OFF_OWNS_DATA, 1u);
    sj_abi_wr_ptr(f, SJ_L20B_CFILE_OFF_DATA, buf);
    SJ_ABI_WR(int32_t, f, SJ_L20B_CFILE_OFF_SIZE, (int32_t)usz);
    SJ_ABI_WR(int, f, SJ_L20B_CFILE_OFF_STATUS, 3); /* loaded */
    return 1;
  }
  ((op_del_arr_fn)(g_opt_pie + DST_OFF_OP_DEL_ARR))(buf);
  return -1;
}

static int32_t sj_zip_ht_lookup_hook(const void *ht, const char *name)
{
  return sj_zip_ht_lookup_raw(ht, name);
}

/* Opt 60E-2: cZipFileSystem::OpenFile (0x329e40).
   Stock calls zip_fopen (zip_name_locate + zip_fopen_index) and THEN zip_stat
   (zip_name_locate AGAIN + zip_stat_index). Resolve index ONCE via
   zip_name_locate, then zip_stat_index + zip_fopen_index + zip_fread + zip_fclose. */
static uint8_t sj_zip_fs_open_file_hook(void *fs, void *file)
{
  typedef int64_t (*zip_name_locate_fn)(void *za, const char *name, int flags);
  typedef int (*zip_stat_index_fn)(void *za, uint64_t idx, int flags, void *st);
  typedef void *(*zip_fopen_index_fn)(void *za, uint64_t idx, int flags);
  typedef int64_t (*zip_fread_fn)(void *zf, void *buf, uint64_t nbytes);
  typedef int (*zip_fclose_fn)(void *zf);
  typedef void *(*op_new_arr_fn)(size_t sz);

  uint8_t *f = (uint8_t *)file;
  void *za;
  const char *rel;
  int64_t idx;
  uint8_t st_buf[SJ_L20B_ZIPSTAT_BUF_SIZE];
  uint64_t fsize;
  void *zf;
  uint8_t *buf;
  int64_t nread;

  if (!g_opt_loadlua_fast || !fs || !file)
    return g_orig_zip_fs_open_file(fs, file);
  /* If a completion callback is attached (rare async path), use stock verbatim. */
  if (sj_abi_rd_ptr(f, SJ_L20B_CFILE_OFF_CB0) != NULL ||
      sj_abi_rd_ptr(f, SJ_L20B_CFILE_OFF_CB1) != NULL)
    return g_orig_zip_fs_open_file(fs, file);

  za = sj_abi_rd_ptr(fs, SJ_L20B_ZIPFS_OFF_ARCHIVE);
  if (!za)
    return g_orig_zip_fs_open_file(fs, file);
  rel = SJ_ABI_CPTR(char, f, SJ_L20B_CFILE_OFF_REL_PATH);

  SJ_ABI_WR(int, f, SJ_L20B_CFILE_OFF_STATUS, 2); /* loading */

  /* Opt 63A: Mmap + MADV_WILLNEED + O(1) CD index + reusable raw-DEFLATE inflate. */
  if (g_opt_loadlua_v2 && g_loadlua_v2_ok) {
    int mrc = sj_mmap_zip_try_open(za, rel, f);
    if (mrc >= 0)
      return (uint8_t)mrc;
  }

  idx = ((zip_name_locate_fn)(g_opt_pie + DST_OFF_ZIP_NAME_LOCATE))(za, rel, 0);
  if (idx < 0) {
    SJ_ABI_WR(int, f, SJ_L20B_CFILE_OFF_STATUS, 6); /* not found */
    return 0;
  }

  memset(st_buf, 0, sizeof(st_buf));
  if (((zip_stat_index_fn)(g_opt_pie + DST_OFF_ZIP_STAT_INDEX))(
          za, (uint64_t)idx, 0, st_buf) != 0) {
    return 0;
  }
  zf = ((zip_fopen_index_fn)(g_opt_pie + DST_OFF_ZIP_FOPEN_INDEX))(
      za, (uint64_t)idx, 0);
  if (!zf) {
    SJ_ABI_WR(int, f, SJ_L20B_CFILE_OFF_STATUS, 6);
    return 0;
  }

  fsize = SJ_ABI_RD(uint64_t, st_buf, SJ_L20B_ZIPSTAT_OFF_SIZE);
  buf = (uint8_t *)((op_new_arr_fn)(g_opt_pie + DST_OFF_OP_NEW_ARR))(
      (size_t)(fsize + 1ULL));
  SJ_ABI_WR(uint8_t, f, SJ_L20B_CFILE_OFF_OWNS_DATA, 1u);
  sj_abi_wr_ptr(f, SJ_L20B_CFILE_OFF_DATA, buf);
  buf[fsize] = '\0';

  nread = ((zip_fread_fn)(g_opt_pie + DST_OFF_ZIP_FREAD))(zf, buf, fsize);
  SJ_ABI_WR(int32_t, f, SJ_L20B_CFILE_OFF_SIZE, (int32_t)nread);
  ((zip_fclose_fn)(g_opt_pie + DST_OFF_ZIP_FCLOSE))(zf);

  if ((uint64_t)(uint32_t)SJ_ABI_RD(int32_t, f, SJ_L20B_CFILE_OFF_SIZE) != fsize) {
    SJ_ABI_WR(int, f, SJ_L20B_CFILE_OFF_STATUS, 7); /* read error */
    return 0;
  }
  SJ_ABI_WR(int, f, SJ_L20B_CFILE_OFF_STATUS, 3); /* loaded */
  return 1;
}

/* Opt 60E-3: cDiskFileSystem::OpenFile (0x32b6b0).
   During kleiloadlua, every scripts.zip require probes DiskFS first; stock
   allocates 5 heap std::strings + cAutoProfile just to get ENOENT from fopen.
   Fast-check stack-assembled path with stat(): on ENOENT, set status=6 and
   return 0 with zero heap allocations. Any existing loose/mod file delegates
   verbatim to stock cDiskFileSystem::OpenFile! */
static uint8_t sj_disk_fs_open_file_hook(void *fs, void *file)
{
  uint8_t *f = (uint8_t *)file;
  int mode;
  size_t rel_len = 0;

  if (!g_opt_loadlua_fast || !fs || !file)
    return g_orig_disk_fs_open_file(fs, file);

  mode = SJ_ABI_RD(int, f, SJ_L20B_CFILE_OFF_MODE);
  if ((mode == 0 || mode == 1) &&
      sj_abi_rd_ptr(f, SJ_L20B_CFILE_OFF_CB0) == NULL &&
      sj_abi_rd_ptr(f, SJ_L20B_CFILE_OFF_CB1) == NULL) {
    const SjGccSsoStr *base_s = SJ_ABI_CPTR(SjGccSsoStr, fs, SJ_L20B_DISKFS_OFF_BASE_STR);
    const char *base_ptr = base_s->data;
    size_t base_len = base_s->len;
    const char *rel = SJ_ABI_CPTR(char, f, SJ_L20B_CFILE_OFF_REL_PATH);
    if (base_ptr && base_len > 0 && base_len < 256u &&
        sj_path_is_simple_safe_rel(rel, &rel_len) &&
        base_len + rel_len < 510u) {
      char path_buf[512];
      struct stat st;
      memcpy(path_buf, base_ptr, base_len);
      memcpy(path_buf + base_len, rel, rel_len);
      path_buf[base_len + rel_len] = '\0';
      if (stat(path_buf, &st) != 0 && errno == ENOENT) {
        SJ_ABI_WR(int, f, SJ_L20B_CFILE_OFF_STATUS, 6);
        return 0;
      }
    }
  }
  return g_orig_disk_fs_open_file(fs, file);
}

/* Opt 60E-4: SimProxy::GetFileModificationTime (0x1cc240).
   scripts/main.lua:145 calls TheSim:GetFileModificationTime(filename) on every
   require(). Stock calls 0x1c58e0 -> 0x32f9f0 (heap std::string + std::vector
   tokenization) before stat(). For simple safe relative paths, call stat()
   directly with exact "%016lx" / nil+strerror formatting! */
static int sj_sim_get_file_mod_time_hook(void *sim_proxy, lua_State *L)
{
  if (g_opt_loadlua_fast && L && lua_gettop(L) >= 1 &&
      lua_type(L, 1) == LUA_TSTRING) {
    const char *fname = lua_tostring(L, 1);
    if (fname && sj_path_is_simple_safe_rel(fname, NULL)) {
      struct stat st;
      if (stat(fname, &st) == 0) {
        char buf[32];
        snprintf(buf, sizeof(buf), "%016lx", (unsigned long)st.st_mtime);
        lua_pushstring(L, buf);
        return 1;
      }
      lua_pushnil(L);
      lua_pushfstring(L, "cannot obtain information from file '%s': %s",
                      fname, strerror(errno));
      return 2;
    }
  }
  return g_orig_sim_get_file_mod_time(sim_proxy, L);
}

static int install_opt_loadlua_fast(void)
{
  static const uint8_t p_zip_ht[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x56,0x41,0x55,0x41,0x54,0x55,0x53,0x48,0x83,0xec,0x40
  };
  static const uint8_t p_zip_open[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x55,0x4c,0x8d,0x6e,0x0c,0x31,0xd2,0x41,0x54,0x55,0x48
  };
  static const uint8_t p_disk_open[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x4c,0x8d,0x66,0x0c
  };
  static const uint8_t p_get_mtime[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x54,0x31,0xd2,0x55,0x48,0x89,0xf5,0xbe,0x01,0x00,0x00
  };
  static const uint8_t endbr64[4] = { 0xf3, 0x0f, 0x1e, 0xfa };
  void *o_zip = NULL, *o_disk = NULL, *o_mtime = NULL;
  int mask = 0;

  if (!g_opt_loadlua_fast)
    return 0;

  /* 60E-1: zip_hashtable_lookup (0x41cd90) zero-alloc drop-in. */
  if (opt_install_dropin(DST_OFF_ZIP_HT_LOOKUP, p_zip_ht, sizeof(p_zip_ht),
                         (void *)sj_zip_ht_lookup_hook, "zip_ht_lookup_60e"))
    mask |= 1;

  /* 60E-2: cZipFileSystem::OpenFile (0x329e40) single-locate path (8B stolen). */
  if (opt_verify_bytes(DST_OFF_ZIP_NAME_LOCATE, endbr64, 4, "zip_name_locate_60e") &&
      opt_verify_bytes(DST_OFF_ZIP_STAT_INDEX, endbr64, 4, "zip_stat_index_60e") &&
      opt_verify_bytes(DST_OFF_ZIP_FOPEN_INDEX, endbr64, 4, "zip_fopen_index_60e") &&
      opt_verify_bytes(DST_OFF_ZIP_FREAD, endbr64, 4, "zip_fread_60e") &&
      opt_verify_bytes(DST_OFF_ZIP_FCLOSE, endbr64, 4, "zip_fclose_60e") &&
      opt_verify_bytes(DST_OFF_OP_NEW_ARR, endbr64, 4, "op_new_arr_60e") &&
      opt_install_callorig(DST_OFF_ZIP_FS_OPEN_FILE, p_zip_open, 8,
                           (void *)sj_zip_fs_open_file_hook, &o_zip,
                           "zip_fs_open_60e")) {
    g_orig_zip_fs_open_file = (zip_fs_open_fn)o_zip;
    mask |= 2;
  }

  /* 60E-3: cDiskFileSystem::OpenFile (0x32b6b0) zero-alloc ENOENT fast-path (6B stolen). */
  if (opt_install_callorig(DST_OFF_DISK_FS_OPEN_FILE, p_disk_open, 6,
                           (void *)sj_disk_fs_open_file_hook, &o_disk,
                           "disk_fs_open_60e")) {
    g_orig_disk_fs_open_file = (disk_fs_open_fn)o_disk;
    mask |= 4;
  }

  /* 60E-4: SimProxy::GetFileModificationTime (0x1cc240) direct stat fast-path (8B stolen). */
  if (opt_install_callorig(DST_OFF_SIM_GET_FILE_MOD_TIME, p_get_mtime, 8,
                           (void *)sj_sim_get_file_mod_time_hook, &o_mtime,
                           "sim_get_mtime_60e")) {
    g_orig_sim_get_file_mod_time = (sim_get_mtime_fn)o_mtime;
    mask |= 8;
  }

  /* Opt 63A: Mmap + MADV_WILLNEED + reusable raw-DEFLATE inflate + zip_close hook. */
  if (g_opt_loadlua_v2 && (mask & 2)) {
    static const uint8_t p_zip_close[16] = {
      0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x55,0x53,0x48,0x81
    };
    void *o_zclose = NULL;
    if (opt_verify_bytes(DST_OFF_ZLIB_INFLATE_INIT2, endbr64, 4, "zlib_init2_63a") &&
        opt_verify_bytes(DST_OFF_ZLIB_INFLATE_RESET, endbr64, 4, "zlib_reset_63a") &&
        opt_verify_bytes(DST_OFF_ZLIB_INFLATE, endbr64, 4, "zlib_inflate_63a") &&
        opt_verify_bytes(DST_OFF_ZLIB_INFLATE_END, endbr64, 4, "zlib_end_63a") &&
        opt_verify_bytes(DST_OFF_ZLIB_VERSION, endbr64, 4, "zlib_ver_63a") &&
        opt_verify_bytes(DST_OFF_OP_DEL_ARR, endbr64, 4, "op_del_arr_63a") &&
        opt_install_callorig(DST_OFF_ZIP_CLOSE, p_zip_close, 6,
                             (void *)sj_zip_close_hook, &o_zclose,
                             "zip_close_63a")) {
      g_orig_zip_close = (zip_close_fn)o_zclose;
      g_loadlua_v2_ok = 1;
      mask |= 16;
    }
  }
  return mask;
}
#else
static int install_opt_loadlua_fast(void) { return 0; }
#endif

