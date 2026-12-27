#ifndef SJ_BULLET_ADJ_UNIT_TEST
/* =========================================================================
** Opt 3: Client Strictly-FIFO Frame-Budgeted OnFramePacket Pacing
** ========================================================================= */

typedef struct SjRakNetGUID {
  uint64_t g;
  uint16_t system_index;
  uint8_t  pad[6];
} SjRakNetGUID; /* 16 bytes */

typedef struct SjRakBitStream {
  uint32_t number_of_bits_used;      /* +0x00 */
  uint32_t number_of_bits_allocated; /* +0x04 */
  uint32_t read_offset;              /* +0x08 */
  uint32_t pad0c;                    /* +0x0c */
  uint8_t *data;                     /* +0x10 */
  uint8_t  copy_data;                /* +0x18 */
  uint8_t  stack_data[256];          /* +0x19 .. +0x118 */
  uint8_t  pad[7];                   /* total 0x120 bytes */
} SjRakBitStream;

typedef struct SjRM3World {
  void   **conn_items;    /* +0x00 */
  uint32_t conn_size;     /* +0x08 */
  uint32_t conn_cap;      /* +0x0c */
  void   **replica_items; /* +0x10 */
  uint32_t replica_size;  /* +0x18 */
  uint32_t replica_cap;   /* +0x1c */
  uint8_t  world_id;      /* +0x20 */
  uint8_t  pad21[7];      /* +0x21 */
  void    *net_id_mgr;    /* +0x28 */
} SjRM3World;

typedef struct SjPtrList1 {
  void   **items;
  uint32_t size;
  uint32_t cap;
} SjPtrList1;

/* Hooked original function types */
typedef int   (*rm3_on_frame_packet_fn)(void *rm, void *pkt, uint8_t *data,
                                        uint32_t length, const SjRakNetGUID *guid,
                                        uint8_t ignore_bytes, uint8_t world_id,
                                        uint64_t timestamp, uint8_t has_construction);
typedef void *(*rakpeer_receive_fn)(void *peer);
typedef void  (*rm3_on_closed_conn_fn)(void *rm, const void *sys_addr,
                                       const SjRakNetGUID *guid, int reason);
typedef void  (*rm3_dtor_fn)(void *rm);

/* Direct DST binary helper function types (verified RVAs) */
typedef uint8_t (*rm3_check_flow_fn)(void *rm, uint8_t arg1);
typedef void    (*raknet_guid_init_fn)(SjRakNetGUID *out);
typedef void    (*bs_init_default_fn)(SjRakBitStream *bs);
typedef void    (*bs_init_buf_fn)(SjRakBitStream *bs, uint8_t *data,
                                  uint32_t len_bytes, uint8_t copy_data);
typedef void    (*bs_dtor_fn)(SjRakBitStream *bs);
typedef void    (*bs_reset_fn)(SjRakBitStream *bs);
typedef uint8_t (*bs_read_bit_fn)(SjRakBitStream *bs);
typedef uint8_t (*bs_read_bits_fn)(SjRakBitStream *bs, uint8_t *out,
                                   uint32_t num_bits, uint8_t align_right);
typedef void    (*bs_ignore_bits_fn)(SjRakBitStream *bs, uint32_t num_bits);
typedef void    (*bs_ignore_bytes_fn)(SjRakBitStream *bs, uint32_t num_bytes);
typedef uint8_t (*bs_read_bs_fn)(SjRakBitStream *src, SjRakBitStream *dst,
                                 uint32_t num_bits);
typedef uint32_t (*bs_unread_bits_fn)(const SjRakBitStream *bs);
typedef uint8_t (*bs_read_u32_fn)(SjRakBitStream *bs, uint32_t *out);
typedef uint8_t (*bs_read_u64_fn)(SjRakBitStream *bs, uint64_t *out);
typedef void   *(*netid_get_obj_fn)(void *net_id_mgr, uint64_t id);
typedef void    (*conn_set_constr_fn)(void *conn, void *replica, void *rm);
typedef int32_t (*rm3_ref_internal_fn)(void *rm, void *replica, uint8_t world_id);
typedef void    (*conn_add_constr_fn)(void *conn, void *replica, void *rm);
typedef void    (*conn_add_query_fn)(void *conn, void *replica, void *rm);
typedef void    (*rm3_bcast_destr_fn)(void *rm, SjPtrList1 *list,
                                      const SjRakNetGUID *excl_guid, uint8_t world_id);
typedef void    (*rm3_deref_fn)(void *rm, void *replica, uint8_t world_id);
typedef void    (*rm3_on_serialize_fn)(void *rm, SjRakBitStream *bs, void *conn,
                                       SjRM3World *world, uint64_t timestamp);

static rm3_on_frame_packet_fn g_orig_on_frame_packet = NULL;
static rakpeer_receive_fn     g_orig_rakpeer_receive = NULL;
static rm3_on_closed_conn_fn  g_orig_on_closed_conn = NULL;
static rm3_dtor_fn            g_orig_rm3_dtor = NULL;

static rm3_check_flow_fn      g_rm3_check_flow = NULL;
static raknet_guid_init_fn    g_raknet_guid_init = NULL;
static bs_init_default_fn     g_bs_init_default = NULL;
static bs_init_buf_fn         g_bs_init_buf = NULL;
static bs_dtor_fn             g_bs_dtor = NULL;
static bs_reset_fn            g_bs_reset = NULL;
static bs_read_bit_fn         g_bs_read_bit = NULL;
static bs_read_bits_fn        g_bs_read_bits = NULL;
static bs_ignore_bits_fn      g_bs_ignore_bits = NULL;
static bs_ignore_bytes_fn     g_bs_ignore_bytes = NULL;
static bs_read_bs_fn          g_bs_read_bs = NULL;
static bs_unread_bits_fn      g_bs_unread_bits = NULL;
static bs_read_u32_fn         g_bs_read_u32 = NULL;
static bs_read_u64_fn         g_bs_read_u64 = NULL;
static netid_get_obj_fn       g_netid_get_obj = NULL;
static conn_set_constr_fn     g_conn_set_constr = NULL;
static rm3_ref_internal_fn    g_rm3_ref_internal = NULL;
static conn_add_constr_fn     g_conn_add_constr = NULL;
static conn_add_query_fn      g_conn_add_query = NULL;
static rm3_bcast_destr_fn     g_rm3_bcast_destr = NULL;
static rm3_deref_fn           g_rm3_deref = NULL;
static rm3_on_serialize_fn    g_rm3_on_serialize = NULL;
static uint32_t              *g_destruct_min_bits_ptr = NULL;

typedef void (*phys_rigid_body_fn)(void *phys);
typedef void (*phys_dtor_fn)(void *phys);
typedef void (*bt_set_com_xform_fn)(void *body, const float *xform16);

static phys_rigid_body_fn  g_orig_phys_add_body = NULL;
static phys_rigid_body_fn  g_orig_phys_remove_body = NULL;
static phys_dtor_fn        g_orig_phys_dtor = NULL;
static bt_set_com_xform_fn g_bt_set_com_xform = NULL;

static int    g_opt3_ready = 0;
static int    g_opt3_phys_defer = 0;
static int    g_in_paced_construct = 0;
static int    g_in_paced_serialize = 0;
static double g_client_net_budget_ms = 5.0;

enum {
  SJ_PHASE_CONSTRUCT = 0,
  SJ_PHASE_POST_CONSTRUCT = 1,
  SJ_PHASE_DESTRUCT = 2,
  SJ_PHASE_SERIALIZE = 3,
  SJ_PHASE_PHYSICS_WAKE = 4,
  SJ_PHASE_DONE = 5
};

typedef struct SjPhysMapSlot {
  void    *ptr;
  uint32_t idx;
  uint32_t pad;
} SjPhysMapSlot;

typedef struct SjPendingFrame {
  int            active;
  int            phase;
  void          *rm;
  void          *peer;
  void          *pkt;
  SjRM3World    *world;
  void          *conn;
  SjRakNetGUID   conn_guid;
  SjRakNetGUID   creating_guid;
  uint8_t        world_id;
  uint64_t       timestamp;
  SjRakBitStream bs;
  SjRakBitStream temp_bs;
  uint32_t       construct_count;
  uint32_t       destruct_count;
  uint32_t       idx;
  uint64_t       last_net_id;
  void         **replicas;
  uint64_t      *net_ids;
  uint8_t       *is_new;
  void         **deferred_phys;
  uint32_t       deferred_cnt;
  uint32_t       deferred_cap;
  SjPhysMapSlot *deferred_map;
  uint32_t       deferred_map_cap;
  uint32_t       deferred_map_mask;
} SjPendingFrame;

static SjPendingFrame g_pending;

static inline uint32_t sj_ptr_hash(const void *p)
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

static int sj_deferred_phys_grow_map(uint32_t min_cap)
{
  uint32_t new_cap = g_pending.deferred_map_cap ? (g_pending.deferred_map_cap * 2U) : 256U;
  uint32_t new_mask, i;
  SjPhysMapSlot *new_map;

  while (new_cap < min_cap) {
    if (new_cap > 0x40000000U)
      return 0;
    new_cap *= 2U;
  }
  new_map = (SjPhysMapSlot *)calloc(new_cap, sizeof(SjPhysMapSlot));
  if (!new_map)
    return 0;
  new_mask = new_cap - 1U;
  if (g_pending.deferred_map) {
    for (i = 0; i < g_pending.deferred_map_cap; i++) {
      if (g_pending.deferred_map[i].ptr != NULL) {
        uint32_t pos = sj_ptr_hash(g_pending.deferred_map[i].ptr) & new_mask;
        while (new_map[pos].ptr != NULL)
          pos = (pos + 1U) & new_mask;
        new_map[pos] = g_pending.deferred_map[i];
      }
    }
    free(g_pending.deferred_map);
  }
  g_pending.deferred_map = new_map;
  g_pending.deferred_map_cap = new_cap;
  g_pending.deferred_map_mask = new_mask;
  return 1;
}

static int sj_deferred_phys_contains(const void *phys)
{
  uint32_t mask, pos;

  if (!phys || !g_pending.deferred_map || g_pending.deferred_cnt == 0)
    return 0;
  mask = g_pending.deferred_map_mask;
  pos = sj_ptr_hash(phys) & mask;
  while (g_pending.deferred_map[pos].ptr != NULL) {
    if (g_pending.deferred_map[pos].ptr == phys)
      return 1;
    pos = (pos + 1U) & mask;
  }
  return 0;
}

static int sj_deferred_phys_add(void *phys)
{
  uint32_t mask, pos, idx;

  if (!phys)
    return 0;
  if (g_pending.deferred_map && g_pending.deferred_cnt > 0) {
    mask = g_pending.deferred_map_mask;
    pos = sj_ptr_hash(phys) & mask;
    while (g_pending.deferred_map[pos].ptr != NULL) {
      if (g_pending.deferred_map[pos].ptr == phys)
        return 1; /* already deferred (deduplicated) */
      pos = (pos + 1U) & mask;
    }
  }
  if (g_pending.deferred_cnt >= g_pending.deferred_cap) {
    uint32_t new_cap = g_pending.deferred_cap ? (g_pending.deferred_cap * 2U) : 128U;
    void **new_arr;
    if (new_cap < g_pending.deferred_cap)
      return 0;
    new_arr = (void **)realloc(g_pending.deferred_phys, (size_t)new_cap * sizeof(void *));
    if (!new_arr)
      return 0;
    g_pending.deferred_phys = new_arr;
    g_pending.deferred_cap = new_cap;
  }
  if (!g_pending.deferred_map ||
      (uint64_t)(g_pending.deferred_cnt + 1U) * 4ULL >=
      (uint64_t)g_pending.deferred_map_cap * 3ULL) {
    if (!sj_deferred_phys_grow_map(g_pending.deferred_map_cap
                                   ? (g_pending.deferred_map_cap * 2U) : 256U))
      return 0;
  }
  mask = g_pending.deferred_map_mask;
  pos = sj_ptr_hash(phys) & mask;
  while (g_pending.deferred_map[pos].ptr != NULL)
    pos = (pos + 1U) & mask;
  idx = g_pending.deferred_cnt++;
  g_pending.deferred_phys[idx] = phys;
  g_pending.deferred_map[pos].ptr = phys;
  g_pending.deferred_map[pos].idx = idx;
  return 1;
}

/* Linear-probing backward-shift erase (Knuth Algorithm R, zero tombstones). */
static void sj_deferred_phys_map_erase_pos(uint32_t pos)
{
  uint32_t mask = g_pending.deferred_map_mask;
  uint32_t hole = pos;
  uint32_t cur = (hole + 1U) & mask;

  while (g_pending.deferred_map[cur].ptr != NULL) {
    uint32_t home = sj_ptr_hash(g_pending.deferred_map[cur].ptr) & mask;
    if (((cur - home) & mask) >= ((cur - hole) & mask)) {
      g_pending.deferred_map[hole] = g_pending.deferred_map[cur];
      hole = cur;
    }
    cur = (cur + 1U) & mask;
  }
  g_pending.deferred_map[hole].ptr = NULL;
  g_pending.deferred_map[hole].idx = 0;
}

static int sj_deferred_phys_remove(const void *phys)
{
  uint32_t mask, pos, idx, last_idx;

  if (!phys || !g_pending.deferred_map || g_pending.deferred_cnt == 0)
    return 0;
  mask = g_pending.deferred_map_mask;
  pos = sj_ptr_hash(phys) & mask;
  while (g_pending.deferred_map[pos].ptr != NULL) {
    if (g_pending.deferred_map[pos].ptr == phys) {
      idx = g_pending.deferred_map[pos].idx;
      last_idx = --g_pending.deferred_cnt;
      sj_deferred_phys_map_erase_pos(pos);
      if (idx != last_idx) {
        void *moved = g_pending.deferred_phys[last_idx];
        uint32_t mpos = sj_ptr_hash(moved) & mask;
        g_pending.deferred_phys[idx] = moved;
        while (g_pending.deferred_map[mpos].ptr != NULL) {
          if (g_pending.deferred_map[mpos].ptr == moved) {
            g_pending.deferred_map[mpos].idx = idx;
            break;
          }
          mpos = (mpos + 1U) & mask;
        }
      }
      return 1;
    }
    pos = (pos + 1U) & mask;
  }
  return 0;
}

static void *sj_deferred_phys_pop(void)
{
  void *phys;
  uint32_t mask, pos;

  if (g_pending.deferred_cnt == 0)
    return NULL;
  phys = g_pending.deferred_phys[--g_pending.deferred_cnt];
  if (g_pending.deferred_map) {
    mask = g_pending.deferred_map_mask;
    pos = sj_ptr_hash(phys) & mask;
    while (g_pending.deferred_map[pos].ptr != NULL) {
      if (g_pending.deferred_map[pos].ptr == phys) {
        sj_deferred_phys_map_erase_pos(pos);
        break;
      }
      pos = (pos + 1U) & mask;
    }
  }
  return phys;
}

/* Exact mirror of PhysicsComponent::UpdateWorldMembership (0x1400a5850..0x1400a58a4). */
static int sj_phys_should_be_in_world(const uint8_t *phys)
{
  const uint8_t *body = SJ_ABI_RD(const uint8_t *, phys, SJ_PHYS_WIN_OFF_BODY);
  const uint8_t *ent;

  if (!body)
    return 0;
  if (*SJ_ABI_PTR(void *const, body, SJ_BT_BODY_WIN_OFF_BROADPHASE_HANDLE) != NULL)
    return 0; /* already has m_broadphaseHandle */
  if (SJ_ABI_RD(uint8_t, phys, SJ_PHYS_WIN_OFF_ACTIVE) == 0)
    return 0; /* m_active == false */
  ent = SJ_ABI_RD(const uint8_t *, phys, SJ_PHYS_WIN_OFF_OWNER_ENT);
  if (!ent)
    return 0;
  if (SJ_ABI_RD(uint16_t, phys, SJ_PHYS_WIN_OFF_WAKE_CNT) == 0 &&
      SJ_ABI_RD(uint8_t, ent, SJ_ENT_WIN_OFF_SLEEPING) != 0 &&
      SJ_ABI_RD(uint8_t, phys, SJ_PHYS_WIN_OFF_KEEP_ON_SLEEP) == 0)
    return 0; /* entity sleeping and not force-active / dontRemoveOnSleep */
  if (*SJ_ABI_PTR(void *const, ent, SJ_ENT_WIN_OFF_PARENT) != NULL)
    return 0; /* entity attached to parent (e.g. inventory/container) */
  return 1;
}

/* Ensure btRigidBody::m_worldTransform matches TransformComponent local pos
   (ITransform::vt[0x30] = trans + SJ_TR_WIN_OFF_LOCAL_POS_X) before adding to
   Bullet. In practice TransformComponent::Deserialize already calls
   PhysicsComponent::Teleport (0x1400a61b0), which updates m_motionState +
   m_worldTransform even when m_broadphaseHandle == NULL; this guards any
   direct Transform::SetPosition. */
static void sj_phys_sync_transform_if_needed(uint8_t *phys, uint8_t *body)
{
  const uint8_t *trans = SJ_ABI_RD(const uint8_t *, phys, SJ_PHYS_WIN_OFF_TRANSFORM);
  const float *tpos;
  const float *bpos;

  if (!trans || !g_bt_set_com_xform)
    return;
  tpos = SJ_ABI_CPTR(float, trans, SJ_TR_WIN_OFF_LOCAL_POS_X);
  bpos = SJ_ABI_CPTR(float, body, SJ_WCLI_BT_BODY_OFF_WORLD_ORIGIN);
  if (bpos[0] != tpos[0] || bpos[1] != tpos[1] || bpos[2] != tpos[2]) {
    uint8_t *motion = *SJ_ABI_PTR(uint8_t *const, phys, SJ_PHYS_WIN_OFF_MOTION_STATE);
#ifdef _MSC_VER
    __declspec(align(16)) float xform[16];
#else
    __attribute__((aligned(16))) float xform[16];
#endif
    if (motion) {
      float *morg = SJ_ABI_PTR(float, motion, SJ_WCLI_BT_MSTATE_OFF_WORLD_ORIGIN);
      morg[0] = tpos[0];
      morg[1] = tpos[1];
      morg[2] = tpos[2];
      morg[3] = 0.0f;
    }
    memcpy(xform, SJ_ABI_CPTR(uint8_t, body, SJ_BT_BODY_WIN_OFF_WORLD_TRANSFORM),
           12 * sizeof(float));
    xform[12] = tpos[0];
    xform[13] = tpos[1];
    xform[14] = tpos[2];
    xform[15] = 0.0f;
    g_bt_set_com_xform(body, xform);
  }
}

static void sj_phys_add_rigid_body_hook(void *phys)
{
  if (g_opt3_phys_defer && g_pending.active && phys != NULL) {
    if (g_in_paced_construct) {
      const uint8_t *body = SJ_ABI_RD(const uint8_t *, phys, SJ_PHYS_WIN_OFF_BODY);
      if (body != NULL && *SJ_ABI_PTR(void *const, body, SJ_BT_BODY_WIN_OFF_BROADPHASE_HANDLE) == NULL) {
        if (sj_deferred_phys_add(phys))
          return;
      }
    } else if (g_in_paced_serialize) {
      /* NetworkComponent::Deserialize (0x1400a9270) runs Transform::Deserialize
         before PhysicsComponent::Deserialize, so entity is already at real (x,y,z). */
      if (g_pending.deferred_cnt > 0 && sj_deferred_phys_remove(phys)) {
        uint8_t *body = *SJ_ABI_PTR(uint8_t *const, phys, SJ_PHYS_WIN_OFF_BODY);
        if (body != NULL)
          sj_phys_sync_transform_if_needed((uint8_t *)phys, body);
      }
    } else if (g_pending.deferred_cnt > 0) {
      if (g_pending.phase == SJ_PHASE_PHYSICS_WAKE) {
        /* Between frames during PHYSICS_WAKE, CONSTRUCT..SERIALIZE have already
           completed at real world positions. If Lua/engine explicitly adds a
           still-deferred body now, erase it from deferred_phys, sync its
           transform if needed, and let Bullet add it immediately. */
        if (sj_deferred_phys_remove(phys)) {
          uint8_t *body = *SJ_ABI_PTR(uint8_t *const, phys, SJ_PHYS_WIN_OFF_BODY);
          if (body != NULL)
            sj_phys_sync_transform_if_needed((uint8_t *)phys, body);
        }
      } else if (sj_deferred_phys_contains(phys)) {
        /* Still inside CONSTRUCT..DESTRUCT before SERIALIZE positions entities. */
        return;
      }
    }
  }
  g_orig_phys_add_body(phys);
}

static void sj_phys_remove_rigid_body_hook(void *phys)
{
  if (g_pending.deferred_cnt > 0 && phys != NULL)
    sj_deferred_phys_remove(phys);
  g_orig_phys_remove_body(phys);
}

static void sj_phys_dtor_hook(void *phys)
{
  if (g_pending.deferred_cnt > 0 && phys != NULL)
    sj_deferred_phys_remove(phys);
  g_orig_phys_dtor(phys);
}

static inline uint8_t sj_rakpeer_is_active(void *peer)
{
  uint8_t (**vt)(void *) = *(uint8_t (***)(void *))peer;
  return vt[0x78 / 8](peer);
}

static inline void sj_rakpeer_dealloc_packet(void *peer, void *pkt)
{
  void (**vt)(void *, void *) = *(void (***)(void *, void *))peer;
  vt[0xc0 / 8](peer, pkt);
}

static inline void sj_rakpeer_push_back_packet(void *peer, void *pkt, uint8_t push_at_head)
{
  void (**vt)(void *, void *, uint8_t) = *(void (***)(void *, void *, uint8_t))peer;
  vt[0x240 / 8](peer, pkt, push_at_head);
}

static void sj_rakpeer_run_plugin_updates(void *peer)
{
  uint32_t i;

  for (i = 0; i < SJ_ABI_RD(uint32_t, peer, SJ_WCLI_RAKPEER_OFF_PLUGINS1_SIZE); i++) {
    void **list = *SJ_ABI_PTR(void **const, peer, SJ_WCLI_RAKPEER_OFF_PLUGINS1_DATA);
    void *plug = list[i];
    if (plug) {
      void (**vt)(void *) = *(void (***)(void *))plug;
      vt[0x18 / 8](plug);
    }
  }
  for (i = 0; i < SJ_ABI_RD(uint32_t, peer, SJ_WCLI_RAKPEER_OFF_PLUGINS2_SIZE); i++) {
    void **list = *SJ_ABI_PTR(void **const, peer, SJ_WCLI_RAKPEER_OFF_PLUGINS2_DATA);
    void *plug = list[i];
    if (plug) {
      void (**vt)(void *) = *(void (***)(void *))plug;
      vt[0x18 / 8](plug);
    }
  }
}

static void *sj_world_find_conn_by_guid(const SjRM3World *world, uint64_t guid_g)
{
  uint32_t i;
  if (!world)
    return NULL;
  for (i = 0; i < world->conn_size; i++) {
    void *c = world->conn_items[i];
    if (c && SJ_ABI_RD(uint64_t, c, SJ_WCLI_CONN_RM3_OFF_GUID) == guid_g)
      return c;
  }
  return NULL;
}

static int sj_world_has_conn(const SjRM3World *world, const void *conn)
{
  uint32_t i;
  if (!world || !conn)
    return 0;
  for (i = 0; i < world->conn_size; i++) {
    if (world->conn_items[i] == conn)
      return 1;
  }
  return 0;
}

static void *sj_resolve_replica_by_netid(void *net_id_mgr, uint64_t nid)
{
  void *obj = g_netid_get_obj(net_id_mgr, nid);
  if (obj) {
    void *(**vt)(void *) = *(void *(***)(void *))obj;
    void *parent = vt[0x30 / 8](obj);
    if (parent)
      obj = parent;
  }
  return obj;
}

/* Exact mirror of OnConstruction's 1-bit + (32-bit BE OR 10-bit LE) reader
   at 0x140392bcc..0x140392c8e and 0x140392f61..0x14039304b (x86-64 LE). */
static int sj_bs_read_range_u32(SjRakBitStream *bs, uint32_t *out)
{
  if (g_bs_unread_bits(bs) == 0)
    return 0;
  if (g_bs_read_bit(bs)) {
    return g_bs_read_u32(bs, out) != 0;
  } else {
    uint32_t tmp = 0;
    if (!g_bs_read_bits(bs, (uint8_t *)&tmp, 10, 1))
      return 0;
    *out = tmp;
    return 1;
  }
}

static void sj_pending_release(int dealloc_pkt)
{
  if (!g_pending.active)
    return;
  g_pending.active = 0;
  g_in_paced_construct = 0;
  g_in_paced_serialize = 0;
  g_bs_dtor(&g_pending.temp_bs);
  g_bs_dtor(&g_pending.bs);
  free(g_pending.replicas);
  free(g_pending.net_ids);
  free(g_pending.is_new);
  free(g_pending.deferred_phys);
  free(g_pending.deferred_map);
  g_pending.replicas          = NULL;
  g_pending.net_ids           = NULL;
  g_pending.is_new            = NULL;
  g_pending.deferred_phys     = NULL;
  g_pending.deferred_cnt      = 0;
  g_pending.deferred_cap      = 0;
  g_pending.deferred_map      = NULL;
  g_pending.deferred_map_cap  = 0;
  g_pending.deferred_map_mask = 0;
  if (dealloc_pkt && g_pending.peer && g_pending.pkt)
    sj_rakpeer_dealloc_packet(g_pending.peer, g_pending.pkt);
  g_pending.peer = NULL;
  g_pending.pkt  = NULL;
  g_pending.rm   = NULL;
  g_pending.world = NULL;
  g_pending.conn = NULL;
}

static inline int64_t sj_pace_budget_ticks(void)
{
  int64_t budget_ticks = (int64_t)(g_client_net_budget_ms * (double)g_qpc_freq / 1000.0);
  return (budget_ticks < 1) ? 1 : budget_ticks;
}

static inline int64_t sj_pace_stale_yield_ticks(void)
{
  int64_t ticks = g_qpc_freq / 100LL; /* 10ms stale-yield safety cap */
  return (ticks < 1) ? 1 : ticks;
}

/* Execute CONSTRUCT -> POST_CONSTRUCT -> DESTRUCT -> SERIALIZE atomically in
   one frame (never yielding to StaticScheduler between CONSTRUCT and SERIALIZE;
   splitting them lets tick-0 tasks like container_classified's
   RegisterNetListeners run before initial Deserialize / ReplicateEntity).
   Once SERIALIZE finishes, SJ_PHASE_PHYSICS_WAKE drains deferred Bullet rigid
   bodies in QPC-budgeted 16-body slices across frames (or synchronously to
   completion when ignore_budget != 0). Guarantees >= 1 batch of forward
   progress per call in PHYSICS_WAKE. Returns 1 when complete (or aborted by
   re-entrant teardown), 0 when yielded in PHYSICS_WAKE. */
static int sj_pending_drain(int ignore_budget, int64_t prior_ticks)
{
  int64_t start_ticks = sj_qpc_now();
  int64_t budget_ticks = sj_pace_budget_ticks();
  uint32_t work_done = 0;
  SjRM3World *world = g_pending.world;
  void *rm   = g_pending.rm;
  void *conn = g_pending.conn;

  if (prior_ticks < 0)
    prior_ticks = 0;

  while (g_pending.active && g_pending.phase != SJ_PHASE_DONE) {
    if (!ignore_budget && g_pending.phase == SJ_PHASE_PHYSICS_WAKE &&
        work_done > 0) {
      int64_t elapsed = sj_qpc_now() - start_ticks;
      if (elapsed < 0)
        elapsed = 0;
      if (prior_ticks + elapsed >= budget_ticks)
        return 0;
    }

    if (g_pending.phase == SJ_PHASE_CONSTRUCT) {
      if (g_pending.idx >= g_pending.construct_count) {
        g_pending.phase = SJ_PHASE_POST_CONSTRUCT;
        g_pending.idx = 0;
        continue;
      }

      uint32_t i = g_pending.idx;
      uint64_t nid = 0;
      void *existing;
      uint8_t is_new;
      uint32_t payload_bits = 0;

      if (!g_bs_read_bits(&g_pending.bs, (uint8_t *)&nid, 24, 1)) {
        /* Truncated construction record: drop remainder of frame cleanly. */
        uint32_t rem = g_bs_unread_bits(&g_pending.bs);
        g_pending.construct_count = i;
        g_pending.destruct_count = 0;
        if (rem > 0)
          g_bs_ignore_bits(&g_pending.bs, rem);
        g_pending.phase = SJ_PHASE_POST_CONSTRUCT;
        g_pending.idx = 0;
        continue;
      }

      g_pending.last_net_id = nid;
      existing = sj_resolve_replica_by_netid(world->net_id_mgr, nid);
      is_new = g_bs_read_bit(&g_pending.bs);
      g_pending.is_new[i] = is_new;

      if (!sj_bs_read_range_u32(&g_pending.bs, &payload_bits) ||
          payload_bits > g_bs_unread_bits(&g_pending.bs)) {
        uint32_t rem = g_bs_unread_bits(&g_pending.bs);
        g_pending.construct_count = i;
        g_pending.destruct_count = 0;
        if (rem > 0)
          g_bs_ignore_bits(&g_pending.bs, rem);
        g_pending.phase = SJ_PHASE_POST_CONSTRUCT;
        g_pending.idx = 0;
        continue;
      }

      if (is_new) {
        if (existing) {
          SJ_ABI_WR(void *, existing, SJ_WCLI_REP3_OFF_RM_PTR, rm);
          g_conn_set_constr(conn, existing, rm);
          g_bs_ignore_bits(&g_pending.bs, payload_bits);
          g_pending.replicas[i] = NULL;
          g_pending.net_ids[i] = 0;
        } else {
          void *(*alloc_rep)(void *, SjRakBitStream *, void *);
          void *rep;

          g_bs_read_bs(&g_pending.bs, &g_pending.temp_bs, payload_bits);
          g_bs_read_u64(&g_pending.temp_bs, &g_pending.creating_guid.g);

          alloc_rep = ((void *(**)(void *, SjRakBitStream *, void *))(*(void ***)conn))[0x08 / 8];
          g_in_paced_construct = 1;
          rep = alloc_rep(conn, &g_pending.temp_bs, rm);
          if (!g_pending.active) {
            g_in_paced_construct = 0;
            return 1;
          }
          if (!rep) {
            g_in_paced_construct = 0;
            g_bs_reset(&g_pending.temp_bs);
            g_pending.replicas[i] = NULL;
            g_pending.net_ids[i] = 0;
          } else {
            void **rvt = *(void ***)rep;
            uint8_t ok_q, ok_d;

            ((void (*)(void *, void *))rvt[0x08 / 8])(rep, world->net_id_mgr);
            ((void (*)(void *, uint64_t))rvt[0x20 / 8])(rep, nid);
            SJ_ABI_WR(void *, rep, SJ_WCLI_REP3_OFF_RM_PTR, rm);
            SJ_ABI_WR(uint64_t, rep, SJ_WCLI_REP3_OFF_CREATING_GUID, g_pending.creating_guid.g);
            SJ_ABI_WR(uint16_t, rep, SJ_WCLI_REP3_OFF_CREATING_SYSIDX, g_pending.creating_guid.system_index);

            ok_q = ((uint8_t (*)(void *, void *))rvt[0x50 / 8])(rep, conn);
            ok_d = (ok_q && g_pending.active)
              ? ((uint8_t (*)(void *, SjRakBitStream *, void *))rvt[0x68 / 8])(rep, &g_pending.temp_bs, conn)
              : 0;
            g_in_paced_construct = 0;
            if (!g_pending.active)
              return 1;
            if (ok_q && ok_d) {
              g_bs_reset(&g_pending.temp_bs);
              g_pending.replicas[i] = rep;
              g_pending.net_ids[i] = nid;
              g_rm3_ref_internal(rm, rep, world->world_id);
            } else {
              SJ_ABI_WR(void *, rm, SJ_WCLI_WIN_OFF_RM3_CUR_DEALLOC_REP, rep);
              ((void (*)(void *, void *))(*(void ***)rep)[0x90 / 8])(rep, conn);
              SJ_ABI_WR(void *, rm, SJ_WCLI_WIN_OFF_RM3_CUR_DEALLOC_REP, NULL);
              if (!g_pending.active)
                return 1;
              g_bs_reset(&g_pending.temp_bs);
              g_pending.replicas[i] = NULL;
              g_pending.net_ids[i] = 0;
            }
          }
        }
      } else {
        if (existing) {
          void **evt = *(void ***)existing;
          g_bs_read_bs(&g_pending.bs, &g_pending.temp_bs, payload_bits);
          ((void (*)(void *, SjRakBitStream *, void *))evt[0x78 / 8])(existing, &g_pending.temp_bs, conn);
          if (!g_pending.active)
            return 1;
          g_bs_reset(&g_pending.temp_bs);
          g_pending.replicas[i] = existing;
          g_pending.net_ids[i] = nid;
        } else {
          g_bs_ignore_bits(&g_pending.bs, payload_bits);
          g_pending.replicas[i] = NULL;
          g_pending.net_ids[i] = 0;
        }
      }

      if (!g_pending.active)
        return 1;
      g_pending.idx++;
      work_done++;
      continue;
    }

    if (g_pending.phase == SJ_PHASE_POST_CONSTRUCT) {
      /* Batch up to 16 lightweight post-construct records per QPC check. */
      uint32_t batch = 0;
      while (g_pending.active && g_pending.idx < g_pending.construct_count && batch < 16) {
        uint32_t i = g_pending.idx++;
        void *rep = g_pending.replicas[i];
        if (rep && g_pending.is_new[i]) {
          /* Verify rep is still live in NetworkIDManager across frame yield. */
          if (sj_resolve_replica_by_netid(world->net_id_mgr, g_pending.net_ids[i]) == rep) {
            uint32_t j;
            g_conn_add_constr(conn, rep, rm);
            for (j = 0; j < world->conn_size; j++) {
              void *other = world->conn_items[j];
              int qcm;
              if (!other || other == conn)
                continue;
              qcm = ((int (*)(void *))(*(void ***)other)[0x48 / 8])(other);
              if (qcm == 0 || qcm == 1) {
                uint32_t qsz = SJ_ABI_RD(uint32_t, other, SJ_WCLI_CONN_RM3_OFF_QUERY_SIZE);
                void **qitems = *SJ_ABI_PTR(void **const, other, SJ_WCLI_CONN_RM3_OFF_QUERY_DATA);
                uint32_t k;
                int found = 0;
                for (k = 0; k < qsz; k++) {
                  if (*(void **)qitems[k] == rep) {
                    found = 1;
                    break;
                  }
                }
                if (!found)
                  g_conn_add_query(other, rep, rm);
              }
            }
          }
          batch++;
        }
      }
      if (g_pending.idx >= g_pending.construct_count) {
        g_pending.phase = SJ_PHASE_DESTRUCT;
        g_pending.idx = 0;
      }
      work_done++;
      continue;
    }

    if (g_pending.phase == SJ_PHASE_DESTRUCT) {
      uint32_t min_bits;
      uint64_t nid = 0;
      void *rep;

      if (g_pending.idx >= g_pending.destruct_count) {
        g_pending.phase = SJ_PHASE_SERIALIZE;
        g_pending.idx = 0;
        continue;
      }

      min_bits = *g_destruct_min_bits_ptr;
      if (g_bs_unread_bits(&g_pending.bs) < min_bits) {
        uint32_t rem = g_bs_unread_bits(&g_pending.bs);
        if (rem > 0)
          g_bs_ignore_bits(&g_pending.bs, rem);
        g_pending.phase = SJ_PHASE_SERIALIZE;
        g_pending.idx = 0;
        continue;
      }

      if (g_bs_read_bits(&g_pending.bs, (uint8_t *)&nid, 24, 1))
        g_pending.last_net_id = nid;
      nid = g_pending.last_net_id;

      rep = sj_resolve_replica_by_netid(world->net_id_mgr, nid);
      if (!rep) {
        g_bs_ignore_bytes(&g_pending.bs, 8);
      } else {
        void **rvt;
        uint8_t relay;

        g_bs_read_u64(&g_pending.bs, SJ_ABI_PTR(uint64_t, rep, SJ_WCLI_REP3_OFF_DEALLOC_SYSIDX));
        rvt = *(void ***)rep;
        ((void (*)(void *, void *))rvt[0xc0 / 8])(rep, conn);
        rvt = *(void ***)rep;
        relay = ((uint8_t (*)(void *, void *))rvt[0x58 / 8])(rep, conn);
        if (relay) {
          SjRakNetGUID excl;
          void *item = rep;
          SjPtrList1 list1;
          memcpy(&excl, SJ_ABI_CPTR(uint8_t, conn, SJ_WCLI_CONN_RM3_OFF_GUID), sizeof(excl));
          list1.items = &item;
          list1.size = 1;
          list1.cap = 1;
          g_rm3_bcast_destr(rm, &list1, &excl, 0);
        }
        g_rm3_deref(rm, rep, 0);
        SJ_ABI_WR(void *, rm, SJ_WCLI_WIN_OFF_RM3_CUR_DEALLOC_REP, rep);
        ((void (*)(void *, void *))(*(void ***)rep)[0x90 / 8])(rep, conn);
        SJ_ABI_WR(void *, rm, SJ_WCLI_WIN_OFF_RM3_CUR_DEALLOC_REP, NULL);
      }

      if (!g_pending.active)
        return 1;
      g_pending.idx++;
      work_done++;
      continue;
    }

    if (g_pending.phase == SJ_PHASE_SERIALIZE) {
      uint32_t unread = g_bs_unread_bits(&g_pending.bs);
      uint32_t before_off;

      if (unread < 0x28U) {
        g_pending.phase = (g_pending.deferred_cnt > 0) ? SJ_PHASE_PHYSICS_WAKE : SJ_PHASE_DONE;
        g_pending.idx = 0;
        continue;
      }

      before_off = g_pending.bs.read_offset;
      g_in_paced_serialize = 1;
      g_rm3_on_serialize(rm, &g_pending.bs, conn, world, g_pending.timestamp);
      g_in_paced_serialize = 0;
      if (!g_pending.active)
        return 1;
      if (g_pending.bs.read_offset <= before_off) {
        /* Serialize record consumed no input; stop to mirror 0x140393c42. */
        g_pending.phase = (g_pending.deferred_cnt > 0) ? SJ_PHASE_PHYSICS_WAKE : SJ_PHASE_DONE;
        g_pending.idx = 0;
        continue;
      }
      work_done++;
      continue;
    }

    if (g_pending.phase == SJ_PHASE_PHYSICS_WAKE) {
      uint32_t batch = 0;
      while (g_pending.active && g_pending.deferred_cnt > 0 && batch < 16) {
        uint8_t *phys = (uint8_t *)sj_deferred_phys_pop();
        if (phys && sj_phys_should_be_in_world(phys)) {
          uint8_t *body = *SJ_ABI_PTR(uint8_t *const, phys, SJ_PHYS_WIN_OFF_BODY);
          uint8_t *pw   = *SJ_ABI_PTR(uint8_t *const, phys, SJ_PHYS_WIN_OFF_WORLD);
          if (body && pw && *SJ_ABI_PTR(void *const, pw, SJ_WCLI_PHYS_WORLD_OFF_BT_WORLD) != NULL) {
            sj_phys_sync_transform_if_needed(phys, body);
            g_orig_phys_add_body(phys);
            batch++;
          }
        }
      }
      if (g_pending.deferred_cnt == 0) {
        g_pending.phase = SJ_PHASE_DONE;
        break;
      }
      work_done++;
      continue;
    }
  }

  return 1;
}

static void      *g_pace_conn_seen = NULL;
static int        g_pace_join_complete = 0;
static int        g_pace_saw_join_burst = 0;
static int64_t    g_pace_map_done_qpc = 0;
static int64_t    g_pace_last_join_burst_qpc = 0;
static void      *g_pace_sim = NULL;
static lua_State *g_pace_sim_L = NULL;

/* Per-frame packet-boundary pacing state for cNetworkManager::Update's
   `while ((pkt = peer->Receive()) != NULL)` loop. Guarantees >= 1 complete
   atomic packet per frame while yielding between queued packets once the
   cumulative construction time in this receive pass reaches budget_ticks. */
static int        g_pace_recv_loop_active = 0;
static void      *g_pace_recv_loop_peer = NULL;
static int64_t    g_pace_recv_loop_ticks = 0;
static int64_t    g_pace_recv_loop_last_qpc = 0;
static int        g_pace_frame_yield_pending = 0;
static void      *g_pace_frame_yield_peer = NULL;
static int64_t    g_pace_frame_yield_qpc = 0;

static void sj_pace_reset_frame_budget(void)
{
  g_pace_recv_loop_active = 0;
  g_pace_recv_loop_peer = NULL;
  g_pace_recv_loop_ticks = 0;
  g_pace_recv_loop_last_qpc = 0;
  g_pace_frame_yield_pending = 0;
  g_pace_frame_yield_peer = NULL;
  g_pace_frame_yield_qpc = 0;
}

static void sj_pace_clear_sim_ref(void)
{
  g_pace_sim = NULL;
  g_pace_sim_L = NULL;
}

static void sj_pace_reset_join_state(void)
{
  g_pace_conn_seen = NULL;
  g_pace_join_complete = 0;
  g_pace_saw_join_burst = 0;
  g_pace_map_done_qpc = 0;
  g_pace_last_join_burst_qpc = 0;
  sj_pace_reset_frame_budget();
}

/* Stack-neutral, metamethod-free check of _G.ThePlayer.
   Returns 1 iff a live local player entity exists (i.e. not in lobby,
   despawned, or mid-character-switch via Celestial Portal / c_despawn). */
static int sj_client_has_local_player(void)
{
  lua_State *L;
  int has_player = 0;
  if (!g_pace_sim || !g_pace_sim_L)
    return 0;
  L = *SJ_ABI_PTR(lua_State *const, g_pace_sim, SJ_SIM_WIN_OFF_LUA_STATE);
  if (!L || L != g_pace_sim_L || !lua_checkstack(L, 2))
    return 0;
  lua_pushliteral(L, "ThePlayer");
  lua_rawget(L, LUA_GLOBALSINDEX);
  has_player = !lua_isnil(L, -1);
  lua_pop(L, 1);
  return has_player;
}

static int sj_on_frame_packet_impl(void *rm, void *pkt, uint8_t *data,
                                   uint32_t length, const SjRakNetGUID *guid,
                                   uint8_t ignore_bytes, uint8_t world_id,
                                   uint64_t timestamp, uint8_t has_construction)
{
  SjRM3World *world;
  void *peer;
  void *conn;
  SjRakBitStream peek_bs;
  uint32_t construct_count = 0;
  uint32_t destruct_count = 0;
  uint64_t needed_bits;
  int64_t now_qpc;
  void **replicas = NULL;
  uint64_t *net_ids = NULL;
  uint8_t *is_new = NULL;

  if (!g_opt3_ready || g_pending.active || !sj_is_pure_client() ||
      g_client_net_budget_ms <= 0.0) {
    return g_orig_on_frame_packet(rm, pkt, data, length, guid,
                                  ignore_bytes, world_id, timestamp, has_construction);
  }

  /* While map loading / shard migration / world reset is in progress
     (cNetworkManager::m_doneLoadingMap == 0), reset join-completion tracking
     and always run OnFramePacket atomically. */
  if (!sj_client_done_loading_map()) {
    sj_pace_clear_sim_ref();
    if (g_pace_conn_seen != NULL || g_pace_join_complete ||
        g_pace_saw_join_burst || g_pace_map_done_qpc != 0) {
      sj_pace_reset_join_state();
    }
    return g_orig_on_frame_packet(rm, pkt, data, length, guid,
                                  ignore_bytes, world_id, timestamp, has_construction);
  }

  /* During mid-session despawn / character switch (LobbyScreen / Celestial Portal /
     c_despawn), m_doneLoadingMap stays 1 and conn is unchanged, but _G.ThePlayer
     becomes nil. Reset join-completion state and process respawn packets atomically
     so ThePlayer + player_classified + inventory_classified always construct together. */
  if (!sj_client_has_local_player()) {
    if (g_pace_join_complete || g_pace_saw_join_burst || g_pace_map_done_qpc != 0) {
      sj_pace_reset_join_state();
    }
    return g_orig_on_frame_packet(rm, pkt, data, length, guid,
                                  ignore_bytes, world_id, timestamp, has_construction);
  }

  if (!has_construction) {
    return g_orig_on_frame_packet(rm, pkt, data, length, guid,
                                  ignore_bytes, world_id, timestamp, has_construction);
  }

  peer  = *SJ_ABI_PTR(void *const, rm, SJ_WCLI_WIN_OFF_RM3_RAKPEER);
  world = *SJ_ABI_PTR(SjRM3World *const, rm,
                    SJ_WCLI_WIN_OFF_RM3_WORLDS + (size_t)world_id * SJ_WCLI_RM3_WORLDS_STRIDE);
  if (!peer || !world || !guid) {
    return g_orig_on_frame_packet(rm, pkt, data, length, guid,
                                  ignore_bytes, world_id, timestamp, has_construction);
  }
  conn = sj_world_find_conn_by_guid(world, guid->g);
  if (!conn) {
    return g_orig_on_frame_packet(rm, pkt, data, length, guid,
                                  ignore_bytes, world_id, timestamp, has_construction);
  }

  if (conn != g_pace_conn_seen) {
    sj_pace_reset_join_state();
    g_pace_conn_seen = conn;
  }

  now_qpc = sj_qpc_now();
  if (g_pace_map_done_qpc == 0)
    g_pace_map_done_qpc = now_qpc;

  if (!g_pace_join_complete && g_qpc_freq > 0) {
    if (g_pace_saw_join_burst) {
      if ((now_qpc - g_pace_last_join_burst_qpc) >= g_qpc_freq * 2LL)
        g_pace_join_complete = 1;
    } else if ((now_qpc - g_pace_map_done_qpc) >= g_qpc_freq * 5LL) {
      g_pace_join_complete = 1;
    }
  }

  /* Peek construction + destruction counts without mutating RM3 state. */
  g_bs_init_buf(&peek_bs, data, length, 0);
  g_bs_ignore_bytes(&peek_bs, ignore_bytes);
  if (g_bs_read_bit(&peek_bs))
    sj_bs_read_range_u32(&peek_bs, &construct_count);
  if (g_bs_read_bit(&peek_bs))
    sj_bs_read_range_u32(&peek_bs, &destruct_count);

  /* Exempt small ticks and the entire initial world-join snapshot burst until
     2.0s after the final initial-join burst packet (or 5.0s after DoneLoadingMap
     if no >16 burst occurred). Splitting the initial join snapshot breaks
     player_classified._parent / inventorybar / PostProcessor bloom init.
     Post-join packets with 1..16 constructions run natively (zero alloc, 100%
     atomic) while still accounting toward the per-frame packet-boundary budget
     so multi-packet construction bursts pace smoothly across frames. */
  if (construct_count <= 16) {
    int orig_ret;
    int64_t orig_start = 0;
    int track_budget = (construct_count > 0 && g_pace_join_complete &&
                        g_pace_recv_loop_active && g_pace_recv_loop_peer == peer);
    g_bs_dtor(&peek_bs);
    if (track_budget)
      orig_start = sj_qpc_now();
    orig_ret = g_orig_on_frame_packet(rm, pkt, data, length, guid,
                                      ignore_bytes, world_id, timestamp, has_construction);
    if (track_budget && orig_ret == 1 &&
        g_pace_recv_loop_active && g_pace_recv_loop_peer == peer) {
      int64_t done_qpc = sj_qpc_now();
      int64_t elapsed = done_qpc - orig_start;
      if (elapsed > 0)
        g_pace_recv_loop_ticks += elapsed;
      if (g_pace_recv_loop_ticks >= sj_pace_budget_ticks() &&
          g_pace_join_complete && g_pace_conn_seen == conn &&
          sj_is_pure_client() && sj_client_done_loading_map() &&
          sj_client_has_local_player()) {
        g_pace_frame_yield_pending = 1;
        g_pace_frame_yield_peer = peer;
        g_pace_frame_yield_qpc = done_qpc;
      }
    }
    return orig_ret;
  }
  if (!g_pace_join_complete) {
    g_pace_saw_join_burst = 1;
    g_pace_last_join_burst_qpc = now_qpc;
    g_bs_dtor(&peek_bs);
    return g_orig_on_frame_packet(rm, pkt, data, length, guid,
                                  ignore_bytes, world_id, timestamp, has_construction);
  }

  /* Verify header minimum bit budget (mirrors 0x140392d6e..0x140392d9d);
     if malformed, delegate to original so native error logging runs. */
  needed_bits = (uint64_t)destruct_count * (uint64_t)(*g_destruct_min_bits_ptr) +
                (uint64_t)construct_count * 36ULL;
  if (needed_bits > (uint64_t)g_bs_unread_bits(&peek_bs)) {
    g_bs_dtor(&peek_bs);
    return g_orig_on_frame_packet(rm, pkt, data, length, guid,
                                  ignore_bytes, world_id, timestamp, has_construction);
  }

  replicas = (void **)calloc(construct_count, sizeof(void *));
  net_ids  = (uint64_t *)calloc(construct_count, sizeof(uint64_t));
  is_new   = (uint8_t *)calloc(construct_count, sizeof(uint8_t));
  if (!replicas || !net_ids || !is_new) {
    free(replicas);
    free(net_ids);
    free(is_new);
    g_bs_dtor(&peek_bs);
    return g_orig_on_frame_packet(rm, pkt, data, length, guid,
                                  ignore_bytes, world_id, timestamp, has_construction);
  }

  /* Exact mirror of 0x140393b92 flow-control gate. */
  if (!g_rm3_check_flow(rm, 1)) {
    free(replicas);
    free(net_ids);
    free(is_new);
    g_bs_dtor(&peek_bs);
    sj_rakpeer_push_back_packet(peer, pkt, 1);
    return 3;
  }

  /* Take ownership of `pkt` for strictly-FIFO frame-budgeted draining. */
  memset(&g_pending, 0, sizeof(g_pending));
  g_pending.active          = 1;
  g_pending.phase           = SJ_PHASE_CONSTRUCT;
  g_pending.rm              = rm;
  g_pending.peer            = peer;
  g_pending.pkt             = pkt;
  g_pending.world           = world;
  g_pending.conn            = conn;
  g_pending.conn_guid       = *guid;
  g_pending.world_id        = world_id;
  g_pending.timestamp       = timestamp;
  g_pending.construct_count = construct_count;
  g_pending.destruct_count  = destruct_count;
  g_pending.replicas        = replicas;
  g_pending.net_ids         = net_ids;
  g_pending.is_new          = is_new;

  g_bs_init_buf(&g_pending.bs, data, length, 0);
  g_pending.bs.read_offset = peek_bs.read_offset;
  g_bs_dtor(&peek_bs);

  g_bs_init_default(&g_pending.temp_bs);
  g_raknet_guid_init(&g_pending.creating_guid);

  {
    int64_t drain_start = sj_qpc_now();
    int64_t prior_ticks = (g_pace_recv_loop_active && g_pace_recv_loop_peer == peer)
                          ? g_pace_recv_loop_ticks : 0;

    if (sj_pending_drain(0, prior_ticks)) {
      if (!g_pending.active)
        return 3; /* Re-entrant teardown already released/deallocated `pkt`. */
      /* Completed CONSTRUCT..SERIALIZE and all deferred physics wake: let
         caller deallocate `pkt` normally, and if the frame budget is spent,
         arm packet-boundary yield before the next Receive() in this frame. */
      sj_pending_release(0);
      if (g_pace_recv_loop_active && g_pace_recv_loop_peer == peer) {
        int64_t done_qpc = sj_qpc_now();
        int64_t elapsed = done_qpc - drain_start;
        if (elapsed > 0)
          g_pace_recv_loop_ticks += elapsed;
        if (g_pace_recv_loop_ticks >= sj_pace_budget_ticks() &&
            g_pace_join_complete && g_pace_conn_seen == conn &&
            sj_is_pure_client() && sj_client_done_loading_map() &&
            sj_client_has_local_player()) {
          g_pace_frame_yield_pending = 1;
          g_pace_frame_yield_peer = peer;
          g_pace_frame_yield_qpc = done_qpc;
        }
      }
      return 1;
    }
  }

  /* Return 3 (RR_STOP_PROCESSING): RakPeer::Receive keeps `pkt` alive and
     returns NULL immediately to yield the rest of this frame while
     SJ_PHASE_PHYSICS_WAKE drains deferred Bullet bodies on subsequent frames. */
  return 3;
}

/* One event per RM3 frame dispatch, independent of packet size,
   number of changed entities, and distance travelled. A paced join may
   finish the work on a later frame, so this is not a presentation event. */
static int sj_on_frame_packet_hook(void *rm, void *pkt, uint8_t *data,
                                   uint32_t length, const SjRakNetGUID *guid,
                                   uint8_t ignore_bytes, uint8_t world_id,
                                   uint64_t timestamp, uint8_t has_construction)
{
  int result;
  starvejit_profiler_zone_push("RM3::FramePacket", NULL, 0, 0);
  result = sj_on_frame_packet_impl(rm, pkt, data, length, guid,
                                   ignore_bytes, world_id, timestamp, has_construction);
  starvejit_profiler_zone_pop();
  return result;
}

static void *sj_rakpeer_receive_hook(void *peer)
{
  if (!g_opt3_ready || g_client_net_budget_ms <= 0.0)
    return g_orig_rakpeer_receive(peer);

  /* Packet-boundary yield: previous packet in this frame's receive pass
     completed atomically and exhausted the frame budget. Return NULL once to
     exit cNetworkManager::Update's receive loop while leaving subsequent
     packets strictly in FIFO order for the next frame. A 10ms staleness cap
     plus UpdateGC resets guarantee zero starvation even when paused. */
  if (!g_pending.active && g_pace_frame_yield_pending &&
      peer == g_pace_frame_yield_peer) {
    int64_t since_yield = sj_qpc_now() - g_pace_frame_yield_qpc;
    int64_t stale_limit = sj_pace_stale_yield_ticks();
    sj_pace_reset_frame_budget();
    if (since_yield >= 0 && since_yield < stale_limit &&
        sj_is_pure_client() && sj_client_done_loading_map() &&
        sj_client_has_local_player() && g_pace_join_complete &&
        sj_rakpeer_is_active(peer)) {
      return NULL;
    }
  }

  if (!g_pending.active) {
    void *pkt;
    int64_t now_qpc = sj_qpc_now();
    if (!g_pace_recv_loop_active || g_pace_recv_loop_peer != peer ||
        (g_pace_recv_loop_last_qpc != 0 &&
         (now_qpc - g_pace_recv_loop_last_qpc) >= sj_pace_stale_yield_ticks())) {
      g_pace_recv_loop_active = 1;
      g_pace_recv_loop_peer = peer;
      g_pace_recv_loop_ticks = 0;
      g_pace_recv_loop_last_qpc = 0;
    }
    pkt = g_orig_rakpeer_receive(peer);
    if (!pkt)
      sj_pace_reset_frame_budget();
    else if (g_pace_recv_loop_active && g_pace_recv_loop_peer == peer)
      g_pace_recv_loop_last_qpc = sj_qpc_now();
    return pkt;
  }

  if (g_pending.peer != peer)
    return g_orig_rakpeer_receive(peer);

  sj_pace_reset_frame_budget();

  if (!sj_rakpeer_is_active(peer)) {
    sj_pending_release(0);
    return NULL;
  }

  /* Validate world, connection, mode, map & live Lua simulation state before resuming drain.
     A-10: Do NOT run sj_rakpeer_run_plugin_updates(peer) before draining — on same-frame
     fallthrough g_orig_rakpeer_receive(peer) pumps plugins once cleanly; on non-fallthrough
     return NULL exits we pump plugin updates once below. */
  {
    SjRM3World *cur_world =
      *SJ_ABI_PTR(SjRM3World *const, g_pending.rm,
                SJ_WCLI_WIN_OFF_RM3_WORLDS + (size_t)g_pending.world_id * SJ_WCLI_RM3_WORLDS_STRIDE);
    int sim_live = (g_pace_sim != NULL && g_pace_sim_L != NULL &&
                    *SJ_ABI_PTR(lua_State *const, g_pace_sim, SJ_SIM_WIN_OFF_LUA_STATE) == g_pace_sim_L);
    if (cur_world != g_pending.world || !sj_world_has_conn(cur_world, g_pending.conn) ||
        !sj_is_pure_client() || !sj_client_done_loading_map() || !sim_live) {
      sj_pace_clear_sim_ref();
      sj_pace_reset_join_state();
      sj_pending_release(1);
      if (sj_rakpeer_is_active(peer))
        sj_rakpeer_run_plugin_updates(peer);
      return NULL;
    }
  }

  /* If ThePlayer went nil between frames while paused in PHYSICS_WAKE
     (e.g. Celestial Portal / c_despawn), flush any remaining deferred physics
     bodies synchronously so none are stranded, then reset join state so
     subsequent lobby/respawn packets run atomically. */
  if (!sj_client_has_local_player()) {
    (void)sj_pending_drain(1, 0);
    if (g_pending.active)
      sj_pending_release(1);
    sj_pace_reset_join_state();
    if (sj_rakpeer_is_active(peer))
      sj_rakpeer_run_plugin_updates(peer);
    return NULL;
  }

  {
    int64_t drain_start = sj_qpc_now();
    if (sj_pending_drain(0, 0) && g_pending.active) {
      int64_t done_qpc;
      int64_t elapsed;
      sj_pending_release(1);
      done_qpc = sj_qpc_now();
      elapsed = done_qpc - drain_start;
      if (elapsed < 0)
        elapsed = 0;
      /* If PHYSICS_WAKE finished with frame budget remaining, fall through to
         receive the next queued packet in the SAME frame (with drain elapsed
         time charged to this frame's receive-loop budget) instead of incurring
         an artificial 1-frame stall. g_orig_rakpeer_receive pumps plugin updates
         once cleanly here. */
      if (elapsed < sj_pace_budget_ticks() && sj_rakpeer_is_active(peer)) {
        void *pkt;
        g_pace_recv_loop_active = 1;
        g_pace_recv_loop_peer = peer;
        g_pace_recv_loop_ticks = elapsed;
        g_pace_recv_loop_last_qpc = done_qpc;
        pkt = g_orig_rakpeer_receive(peer);
        if (!pkt)
          sj_pace_reset_frame_budget();
        else if (g_pace_recv_loop_active && g_pace_recv_loop_peer == peer)
          g_pace_recv_loop_last_qpc = sj_qpc_now();
        return pkt;
      }
    }
  }

  /* Non-fallthrough return NULL (drain still active or budget exhausted):
     keep RakNet plugins / heartbeats / client outgoing updates alive ONCE. */
  if (sj_rakpeer_is_active(peer))
    sj_rakpeer_run_plugin_updates(peer);
  return NULL;
}

static void sj_on_closed_conn_hook(void *rm, const void *sys_addr,
                                   const SjRakNetGUID *guid, int reason)
{
  if (!g_opt3_ready || !g_pending.active || g_pending.rm != rm ||
      !guid || guid->g == g_pending.conn_guid.g) {
    sj_pace_clear_sim_ref();
    sj_pace_reset_join_state();
    if (g_opt3_ready && g_pending.active && g_pending.rm == rm) {
      int can_dealloc = (g_pending.peer != NULL && sj_rakpeer_is_active(g_pending.peer));
      sj_pending_release(can_dealloc);
    }
  }
  g_orig_on_closed_conn(rm, sys_addr, guid, reason);
}

static void sj_rm3_dtor_hook(void *rm)
{
  sj_pace_clear_sim_ref();
  sj_pace_reset_join_state();
  if (g_opt3_ready && g_pending.active && g_pending.rm == rm) {
    /* Never call peer->DeallocatePacket during ~ReplicaManager3 teardown. */
    sj_pending_release(0);
  }
  g_orig_rm3_dtor(rm);
  sj_dst_opt_win64_server_on_rm3_dtor();
}

static int sj_install_opt3_net_pacing(int *out_phys_defer)
{
  const SjWin64ClientRvas *C = g_cli_rvas;
  static const uint8_t sig_on_frame[16] = {
    0x40, 0x53, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41,
    0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x81, 0xec
  };
  static const uint8_t sig_bt_set_com[8] = {
    0x8b, 0x81, 0xe8, 0x00, 0x00, 0x00, 0xd1, 0xe8
  };

  /* Direct helper 8-byte (4-byte for bs_ignore_bits) signature table */
  const struct {
    uintptr_t rva;
    uint8_t   sig[8];
    size_t    len;
    const char *name;
  } helpers[] = {
    { C->rm3_check_flow,   {0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0x48, 0x83}, 8, "rm3_check_flow" },
    { C->raknet_guid_init, {0xb8, 0xff, 0xff, 0x00, 0x00, 0x66, 0x89, 0x41}, 8, "raknet_guid_init" },
    { C->bs_init_default,  {0x33, 0xc0, 0xc7, 0x41, 0x04, 0x00, 0x08, 0x00}, 8, "bs_init_default" },
    { C->bs_init_buf,      {0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x74}, 8, "bs_init_buf" },
    { C->bs_dtor,          {0x48, 0x83, 0xec, 0x28, 0x80, 0x79, 0x18, 0x00}, 8, "bs_dtor" },
    { C->bs_reset,         {0x33, 0xc0, 0x89, 0x01, 0x89, 0x41, 0x08, 0xc3}, 8, "bs_reset" },
    { C->bs_read_bit,      {0x44, 0x8b, 0x49, 0x08, 0x8b, 0x01, 0x4c, 0x8b}, 8, "bs_read_bit" },
    { C->bs_read_bits,     {0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x74}, 8, "bs_read_bits" },
    { C->bs_ignore_bits,   {0x01, 0x51, 0x08, 0xc3, 0x00, 0x00, 0x00, 0x00}, 4, "bs_ignore_bits" },
    { C->bs_ignore_bytes,  {0x8d, 0x04, 0xd5, 0x00, 0x00, 0x00, 0x00, 0x01}, 8, "bs_ignore_bytes" },
    { C->bs_read_bs,       {0x48, 0x83, 0xec, 0x28, 0x44, 0x8b, 0x49, 0x08}, 8, "bs_read_bs" },
    { C->bs_unread_bits,   {0x8b, 0x51, 0x08, 0x8b, 0x01, 0x3b, 0xd0, 0x76}, 8, "bs_unread_bits" },
    { C->bs_read_u32,      {0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83}, 8, "bs_read_u32" },
    { C->bs_read_u64,      {0x48, 0x89, 0x5c, 0x24, 0x18, 0x57, 0x48, 0x83}, 8, "bs_read_u64" },
    { C->netid_get_obj,    {0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83}, 8, "netid_get_obj" },
    { C->conn_set_constr,  {0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x74}, 8, "conn_set_constr" },
    { C->rm3_ref_internal, {0x48, 0x89, 0x5c, 0x24, 0x18, 0x48, 0x89, 0x54}, 8, "rm3_ref_internal" },
    { C->conn_add_constr,  {0x48, 0x89, 0x5c, 0x24, 0x18, 0x48, 0x89, 0x74}, 8, "conn_add_constr" },
    { C->conn_add_query,   {0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x6c}, 8, "conn_add_query" },
    { C->rm3_bcast_destr,  {0x4c, 0x8b, 0xdc, 0x56, 0x41, 0x54, 0x41, 0x55}, 8, "rm3_bcast_destr" },
    { C->rm3_deref,        {0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x6c}, 8, "rm3_deref" },
    { C->rm3_on_serialize, {0x48, 0x89, 0x5c, 0x24, 0x08, 0x55, 0x56, 0x57}, 8, "rm3_on_serialize" }
  };

  size_t i;
  uintptr_t o_frame = 0, o_dtor = 0, o_recv = 0, o_closed = 0;
  uintptr_t o_phys_add = 0, o_phys_rem = 0, o_phys_dtor = 0;

  *out_phys_defer = 0;

  /* Verify all 4 hook sites and all 22 helper RVAs BEFORE patching anything. */
  if (!sj_opt_verify_bytes(C->rm3_on_frame_packet, sig_on_frame, sizeof(sig_on_frame), "RM3::OnFramePacket") ||
      !sj_opt_verify_bytes(C->rm3_dtor, C->sig_rm3_dtor, sizeof(C->sig_rm3_dtor), "RM3::dtor") ||
      !sj_opt_verify_vtable_slot(C->vtbl_rakpeer, 0xb8 / 8, C->rakpeer_receive, "RakPeer::Receive") ||
      !sj_opt_verify_vtable_slot(C->vtbl_netrm, 0x38 / 8, C->netrm_on_closed_conn, "cNetworkRM::OnClosedConn")) {
    return 0;
  }
  for (i = 0; i < sizeof(helpers) / sizeof(helpers[0]); i++) {
    /* Unified engine Opt 31 already verified & detoured rm3_bcast_destr / rm3_deref
       before sj_dst_opt_win64_install runs; skip redundant raw-prologue check. */
    if ((helpers[i].rva == C->rm3_bcast_destr || helpers[i].rva == C->rm3_deref) &&
        sj_dst_opt_win64_server_rm3_deref_hooks_active()) {
      continue;
    }
    if (!sj_opt_verify_bytes(helpers[i].rva, helpers[i].sig, helpers[i].len, helpers[i].name))
      return 0;
  }

  g_rm3_check_flow        = (rm3_check_flow_fn)(g_opt_exe_base + C->rm3_check_flow);
  g_raknet_guid_init      = (raknet_guid_init_fn)(g_opt_exe_base + C->raknet_guid_init);
  g_bs_init_default       = (bs_init_default_fn)(g_opt_exe_base + C->bs_init_default);
  g_bs_init_buf           = (bs_init_buf_fn)(g_opt_exe_base + C->bs_init_buf);
  g_bs_dtor               = (bs_dtor_fn)(g_opt_exe_base + C->bs_dtor);
  g_bs_reset              = (bs_reset_fn)(g_opt_exe_base + C->bs_reset);
  g_bs_read_bit           = (bs_read_bit_fn)(g_opt_exe_base + C->bs_read_bit);
  g_bs_read_bits          = (bs_read_bits_fn)(g_opt_exe_base + C->bs_read_bits);
  g_bs_ignore_bits        = (bs_ignore_bits_fn)(g_opt_exe_base + C->bs_ignore_bits);
  g_bs_ignore_bytes       = (bs_ignore_bytes_fn)(g_opt_exe_base + C->bs_ignore_bytes);
  g_bs_read_bs            = (bs_read_bs_fn)(g_opt_exe_base + C->bs_read_bs);
  g_bs_unread_bits        = (bs_unread_bits_fn)(g_opt_exe_base + C->bs_unread_bits);
  g_bs_read_u32           = (bs_read_u32_fn)(g_opt_exe_base + C->bs_read_u32);
  g_bs_read_u64           = (bs_read_u64_fn)(g_opt_exe_base + C->bs_read_u64);
  g_netid_get_obj         = (netid_get_obj_fn)(g_opt_exe_base + C->netid_get_obj);
  g_conn_set_constr       = (conn_set_constr_fn)(g_opt_exe_base + C->conn_set_constr);
  g_rm3_ref_internal      = (rm3_ref_internal_fn)(g_opt_exe_base + C->rm3_ref_internal);
  g_conn_add_constr       = (conn_add_constr_fn)(g_opt_exe_base + C->conn_add_constr);
  g_conn_add_query        = (conn_add_query_fn)(g_opt_exe_base + C->conn_add_query);
  g_rm3_bcast_destr       = (rm3_bcast_destr_fn)(g_opt_exe_base + C->rm3_bcast_destr);
  g_rm3_deref             = (rm3_deref_fn)(g_opt_exe_base + C->rm3_deref);
  g_rm3_on_serialize      = (rm3_on_serialize_fn)(g_opt_exe_base + C->rm3_on_serialize);
  g_destruct_min_bits_ptr = (uint32_t *)(g_opt_exe_base + C->destruct_min_bits);

  if (!sj_opt_install_detour(C->rm3_on_frame_packet, sig_on_frame, sizeof(sig_on_frame), 5,
                             (uintptr_t)sj_on_frame_packet_hook, &o_frame,
                             "RM3::OnFramePacket")) {
    return 0;
  }
  g_orig_on_frame_packet = (rm3_on_frame_packet_fn)o_frame;

  if (!sj_opt_install_detour(C->rm3_dtor, C->sig_rm3_dtor, sizeof(C->sig_rm3_dtor), 6,
                             (uintptr_t)sj_rm3_dtor_hook, &o_dtor,
                             "RM3::dtor")) {
    return 0;
  }
  g_orig_rm3_dtor = (rm3_dtor_fn)o_dtor;

  if (!sj_opt_patch_vtable_slot(C->vtbl_rakpeer, 0xb8 / 8, C->rakpeer_receive,
                                (uintptr_t)sj_rakpeer_receive_hook, &o_recv,
                                "RakPeer::Receive")) {
    return 0;
  }
  g_orig_rakpeer_receive = (rakpeer_receive_fn)o_recv;

  if (!sj_opt_patch_vtable_slot(C->vtbl_netrm, 0x38 / 8, C->netrm_on_closed_conn,
                                (uintptr_t)sj_on_closed_conn_hook, &o_closed,
                                "cNetworkRM::OnClosedConn")) {
    return 0;
  }
  g_orig_on_closed_conn = (rm3_on_closed_conn_fn)o_closed;

  g_opt3_ready = 1;

  /* Verify & install PhysicsComponent deferral hooks so bodies constructed at
     (0,0,0) during multi-frame PHASE_CONSTRUCT don't stack in Bullet before
     PHASE_SERIALIZE positions them. Cleanup hooks (~PhysicsComponent inlines
     RemoveRigidBody!) are installed BEFORE AddRigidBody. */
  if (sj_opt_verify_bytes(C->phys_add_body, C->sig_phys_add, sizeof(C->sig_phys_add), "Physics::AddRigidBody") &&
      sj_opt_verify_bytes(C->phys_remove_body, C->sig_phys_remove, sizeof(C->sig_phys_remove), "Physics::RemoveRigidBody") &&
      sj_opt_verify_bytes(C->phys_dtor, C->sig_phys_dtor, sizeof(C->sig_phys_dtor), "Physics::~PhysicsComponent") &&
      sj_opt_verify_bytes(C->bt_set_com_xform, sig_bt_set_com, sizeof(sig_bt_set_com), "btRigidBody::setComXform")) {
    g_bt_set_com_xform = (bt_set_com_xform_fn)(g_opt_exe_base + C->bt_set_com_xform);
    if (sj_opt_install_detour(C->phys_remove_body, C->sig_phys_remove, sizeof(C->sig_phys_remove), 6,
                              (uintptr_t)sj_phys_remove_rigid_body_hook, &o_phys_rem,
                              "Physics::RemoveRigidBody")) {
      g_orig_phys_remove_body = (phys_rigid_body_fn)o_phys_rem;
      if (sj_opt_install_detour(C->phys_dtor, C->sig_phys_dtor, sizeof(C->sig_phys_dtor), 6,
                                (uintptr_t)sj_phys_dtor_hook, &o_phys_dtor,
                                "Physics::~PhysicsComponent")) {
        g_orig_phys_dtor = (phys_dtor_fn)o_phys_dtor;
        if (sj_opt_install_detour(C->phys_add_body, C->sig_phys_add, sizeof(C->sig_phys_add), 6,
                                  (uintptr_t)sj_phys_add_rigid_body_hook, &o_phys_add,
                                  "Physics::AddRigidBody")) {
          g_orig_phys_add_body = (phys_rigid_body_fn)o_phys_add;
          g_opt3_phys_defer = 1;
          *out_phys_defer = 1;
        }
      }
    }
  }

  return 1;
}

#endif /* !SJ_BULLET_ADJ_UNIT_TEST */
