/* =========================================================================
** Opt 44: Zero-Copy SpatialHash::QueryTwoCircles & Fast CheckSleepers
**         (0x203a60 + 0x211923 + inlined ServerSleepCallback 0x274ba0)
** ========================================================================= */

/* ServerSleepCallback, ClientRecord & cEntity sleep-pass offsets (verified at 0x274ba0) */
#define SJ_SLEEP_CB_LIN_OFF_CUR_CLIENT        0x010u /* ClientRecord* */
#define SJ_SLEEP_CB_LIN_OFF_PROCESSED_VEC     0x018u /* SjGccVec<cEntity*> (+0x18..+0x2f) */
#define SJ_SLEEP_CB_LIN_OFF_ALL_CLIENTS       0x030u /* const SjGccVec* */
#define SJ_SLEEP_CLIENT_LIN_OFF_BITMASK       0x1b0u /* uint64_t client bitmask */
#define SJ_SLEEP_CLIENT_LIN_OFF_NET_COMP      0x1b8u /* cNetworkComponent* of player entity */
#define SJ_NETCOMP_LIN_OFF_CLIENT_SLEEP_MASK  0x1c0u /* uint64_t per-client sleep bitmask (after VIS_MASK 0x1b0) */
#define SJ_ENT_LIN_OFF_SLEEP_CHECK_STATE      0x1f8u /* int32_t mSleepCheckState (after RETIRED 0x1f4) */

/* cPhysicsWorld, cGame & Bullet broadphase/array internal offsets (0x1bfa00, 0x393380) */
#define SJ_PHYS_WORLD_LIN_OFF_BT_WORLD        0x030u /* btDiscreteDynamicsWorld* */
#define SJ_PHYS_WORLD_LIN_OFF_SIM             0x068u /* cSimulation* */
#define SJ_GAME_LIN_OFF_NETBOOK_30HZ          0x1ccu /* uint8_t cGame 30Hz physics flag (0x1bfa00) */
#define SJ_BT_WORLD_LIN_OFF_SOLVER_ITERS      0x0a4u /* int32_t btContactSolverInfo::m_numIterations */
#define SJ_BT_WORLD_LIN_VSLOT_STEP_SIM        13u    /* vtbl[0x68 / 8]: stepSimulation */
#define SJ_BT_DBVT_VTBL_OFF_CREATE_PROXY      0x010u /* btDbvtBroadphase vtable +0x10: createProxy */
#define SJ_BT_PROXY_LIN_OFF_AABB_MIN          0x01cu /* float[4] btBroadphaseProxy::m_aabbMin */
#define SJ_BT_PROXY_LIN_OFF_AABB_MAX          0x02cu /* float[4] btBroadphaseProxy::m_aabbMax */
#define SJ_BT_ARRAY_REL_CAPACITY_OFF          0x04u  /* m_capacity = m_size_off + 0x04 */
#define SJ_BT_ARRAY_REL_OWNS_MEM_OFF          0x08u  /* m_ownsMemory = m_data_off + 0x08 */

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
  float r1_out = r1 + pad, r2_out = r2 + pad;
  float r1_in  = r1 - pad, r2_in  = r2 - pad;

  if (!sj_box_intersects_circle_f32(x0, x1, z0, z1, c1x, c1z, r1_out) &&
      !sj_box_intersects_circle_f32(x0, x1, z0, z1, c2x, c2z, r2_out))
    return 0;
  if (sj_box_inside_circle_f32(x0, x1, z0, z1, c2x, c2z, r1_in) &&
      sj_box_inside_circle_f32(x0, x1, z0, z1, c1x, c1z, r2_in))
    return 0;
  return 1;
}

/* Opt 44B: Unchanged-state vector push skip decision for single-client ticks. */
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
  const uint8_t *root = ent;
  for (;;) {
    const uint8_t *next = (const uint8_t *)sj_abi_rd_ptr(root, SJ_ENT_OFF_PLATFORM);
    if (next) { root = next; continue; }
    next = (const uint8_t *)sj_abi_rd_ptr(root, SJ_ENT_OFF_PARENT);
    if (next) { root = next; continue; }
    break;
  }
  {
    float thresh = was_sleeping ? sq_sleep : sq_awake;
    float dx = SJ_ABI_RD(float, root, SJ_ENT_OFF_CACHED_POS_X) - ref_pos[0];
    float dz = SJ_ABI_RD(float, root, SJ_ENT_OFF_CACHED_POS_Z) - ref_pos[2];
    return ((dx * dx + dz * dz) > thresh) ? 1u : 0u;
  }
}

static inline void sj_sleep_cb_push_processed(uint8_t *cb, void *ent)
{
  typedef void (*vec_push_slow_fn)(void *vec, void **pos, void **elem_ptr);
  SjGccVec *pvec = SJ_ABI_PTR(SjGccVec, cb, SJ_SLEEP_CB_LIN_OFF_PROCESSED_VEC);
  void **end = pvec->end;
  if (end != pvec->cap) {
    *end = ent;
    pvec->end = end + 1;
  } else {
    void *tmp = ent;
    ((vec_push_slow_fn)(g_opt_pie + DST_OFF_VEC_ENT_PUSH_SLOW))(pvec, end, &tmp);
  }
}

/* Fully inlined ServerSleepCallback (0x274ba0) with 1-client unchanged-state skip. */
static inline uint8_t sj_server_sleep_cb_inline(uint8_t *cb, uint8_t *ent)
{
  typedef void (*net_set_bit_fn)(void *net, uint8_t val, uint64_t mask);
  int st = SJ_ABI_RD(int32_t, ent, SJ_ENT_LIN_OFF_SLEEP_CHECK_STATE);
  uint8_t *net;
  const SjGccVec *all_cli_vec = (const SjGccVec *)sj_abi_rd_ptr(cb, SJ_SLEEP_CB_LIN_OFF_ALL_CLIENTS);
  ptrdiff_t num_clients = all_cli_vec ? (all_cli_vec->end - all_cli_vec->begin) : 0;
  float sq_sleep, sq_awake;

  if (st > 2)
    return 1;

  sq_sleep = *(const float *)(g_opt_pie + DST_OFF_SLEEP_DIST_SQ_SLEEPING);
  sq_awake = *(const float *)(g_opt_pie + DST_OFF_SLEEP_DIST_SQ_AWAKE);
  net = (uint8_t *)sj_abi_rd_ptr(ent, SJ_ENT_OFF_NET_COMP);

  /* Fast 1-client path when entity not yet visited */
  if (num_clients == 1 && st == 0) {
    int final_st;
    uint8_t ent_slp = SJ_ABI_RD(uint8_t, ent, SJ_ENT_OFF_SLEEPING);
    if (SJ_ABI_RD(uint8_t, ent, SJ_ENT_OFF_CAN_SLEEP) == 0 ||
        SJ_ABI_RD(uint8_t, ent, SJ_ENT_OFF_IN_SPATIAL_HASH) == 0) {
      final_st = 3;
      if (net && SJ_ABI_RD(uint64_t, net, SJ_NETCOMP_LIN_OFF_CLIENT_SLEEP_MASK) != 0)
        ((net_set_bit_fn)(g_opt_pie + DST_OFF_NETCOMP_SET_ALL_BITS))(net, 0, UINT64_MAX);
    } else if (net) {
      const uint8_t *cli = (const uint8_t *)sj_abi_rd_ptr(cb, SJ_SLEEP_CB_LIN_OFF_CUR_CLIENT);
      const void *cli_net = sj_abi_rd_ptr(cli, SJ_SLEEP_CLIENT_LIN_OFF_NET_COMP);
      const uint8_t *p_ent = (const uint8_t *)sj_abi_rd_ptr(cli_net, SJ_NETCOMP_OFF_OWNER_ENT);
      uint64_t cmask = SJ_ABI_RD(uint64_t, cli, SJ_SLEEP_CLIENT_LIN_OFF_BITMASK);
      const uint8_t *anc = ent;
      int is_desc = 0;
      while (anc) {
        if (anc == p_ent) { is_desc = 1; break; }
        anc = (const uint8_t *)sj_abi_rd_ptr(anc, SJ_ENT_OFF_PARENT);
      }
      if (is_desc) {
        if ((SJ_ABI_RD(uint64_t, net, SJ_NETCOMP_LIN_OFF_CLIENT_SLEEP_MASK) & cmask) != 0)
          ((net_set_bit_fn)(g_opt_pie + DST_OFF_NETCOMP_SET_CLIENT_BIT))(net, 0, cmask);
        final_st = 2;
      } else {
        uint8_t was_slp = ((SJ_ABI_RD(uint64_t, net, SJ_NETCOMP_LIN_OFF_CLIENT_SLEEP_MASK) & cmask) != 0) ? 1u : 0u;
        uint8_t now_slp = sj_should_ent_sleep_inline(
            ent, SJ_ABI_CPTR(float, p_ent, SJ_ENT_OFF_CACHED_POS_X), was_slp, sq_sleep, sq_awake);
        if (now_slp != was_slp)
          ((net_set_bit_fn)(g_opt_pie + DST_OFF_NETCOMP_SET_CLIENT_BIT))(net, now_slp, cmask);
        final_st = (now_slp && SJ_ABI_RD(uint64_t, net, SJ_NETCOMP_LIN_OFF_CLIENT_SLEEP_MASK) == UINT64_MAX) ? 1 : 2;
      }
    } else {
      const uint8_t *cli = (const uint8_t *)all_cli_vec->begin[0];
      const void *cli_net = sj_abi_rd_ptr(cli, SJ_SLEEP_CLIENT_LIN_OFF_NET_COMP);
      const uint8_t *p_ent = (const uint8_t *)sj_abi_rd_ptr(cli_net, SJ_NETCOMP_OFF_OWNER_ENT);
      uint8_t now_slp = sj_should_ent_sleep_inline(
          ent, SJ_ABI_CPTR(float, p_ent, SJ_ENT_OFF_CACHED_POS_X), ent_slp, sq_sleep, sq_awake);
      final_st = now_slp ? 4 : 3;
    }

    if (sj_sleep_unchanged_skip_decide(1, 0, final_st, ent_slp))
      return 1;
    SJ_ABI_WR(int32_t, ent, SJ_ENT_LIN_OFF_SLEEP_CHECK_STATE, final_st);
    sj_sleep_cb_push_processed(cb, ent);
    return 1;
  }

  /* General multi-client (or already-visited) exact state machine (matches 0x274ba0). */
  if (st == 0) {
    SJ_ABI_WR(int32_t, ent, SJ_ENT_LIN_OFF_SLEEP_CHECK_STATE, 1);
    sj_sleep_cb_push_processed(cb, ent);
  }

  if (SJ_ABI_RD(uint8_t, ent, SJ_ENT_OFF_CAN_SLEEP) == 0 ||
      SJ_ABI_RD(uint8_t, ent, SJ_ENT_OFF_IN_SPATIAL_HASH) == 0) {
    SJ_ABI_WR(int32_t, ent, SJ_ENT_LIN_OFF_SLEEP_CHECK_STATE, 3);
    if (net && SJ_ABI_RD(uint64_t, net, SJ_NETCOMP_LIN_OFF_CLIENT_SLEEP_MASK) != 0)
      ((net_set_bit_fn)(g_opt_pie + DST_OFF_NETCOMP_SET_ALL_BITS))(net, 0, UINT64_MAX);
    return 1;
  }

  if (net) {
    const uint8_t *cli = (const uint8_t *)sj_abi_rd_ptr(cb, SJ_SLEEP_CB_LIN_OFF_CUR_CLIENT);
    const void *cli_net = sj_abi_rd_ptr(cli, SJ_SLEEP_CLIENT_LIN_OFF_NET_COMP);
    const uint8_t *p_ent = (const uint8_t *)sj_abi_rd_ptr(cli_net, SJ_NETCOMP_OFF_OWNER_ENT);
    uint64_t cmask = SJ_ABI_RD(uint64_t, cli, SJ_SLEEP_CLIENT_LIN_OFF_BITMASK);
    const uint8_t *anc = ent;
    while (anc) {
      if (anc == p_ent) {
        if ((SJ_ABI_RD(uint64_t, net, SJ_NETCOMP_LIN_OFF_CLIENT_SLEEP_MASK) & cmask) != 0)
          ((net_set_bit_fn)(g_opt_pie + DST_OFF_NETCOMP_SET_CLIENT_BIT))(net, 0, cmask);
        SJ_ABI_WR(int32_t, ent, SJ_ENT_LIN_OFF_SLEEP_CHECK_STATE, 2);
        return 1;
      }
      anc = (const uint8_t *)sj_abi_rd_ptr(anc, SJ_ENT_OFF_PARENT);
    }
    {
      uint8_t was_slp = ((SJ_ABI_RD(uint64_t, net, SJ_NETCOMP_LIN_OFF_CLIENT_SLEEP_MASK) & cmask) != 0) ? 1u : 0u;
      uint8_t now_slp = sj_should_ent_sleep_inline(
          ent, SJ_ABI_CPTR(float, p_ent, SJ_ENT_OFF_CACHED_POS_X), was_slp, sq_sleep, sq_awake);
      if (now_slp != was_slp)
        ((net_set_bit_fn)(g_opt_pie + DST_OFF_NETCOMP_SET_CLIENT_BIT))(net, now_slp, cmask);
      if (!now_slp || SJ_ABI_RD(uint64_t, net, SJ_NETCOMP_LIN_OFF_CLIENT_SLEEP_MASK) != UINT64_MAX)
        SJ_ABI_WR(int32_t, ent, SJ_ENT_LIN_OFF_SLEEP_CHECK_STATE, 2);
    }
    return 1;
  }

  /* net == NULL: check all clients. */
  if (all_cli_vec) {
    void *const *it = all_cli_vec->begin;
    void *const *end = all_cli_vec->end;
    uint8_t ent_slp = SJ_ABI_RD(uint8_t, ent, SJ_ENT_OFF_SLEEPING);
    for (; it < end; it++) {
      const uint8_t *cli = (const uint8_t *)(*it);
      const void *cli_net = sj_abi_rd_ptr(cli, SJ_SLEEP_CLIENT_LIN_OFF_NET_COMP);
      const uint8_t *p_ent = (const uint8_t *)sj_abi_rd_ptr(cli_net, SJ_NETCOMP_OFF_OWNER_ENT);
      if (!sj_should_ent_sleep_inline(ent, SJ_ABI_CPTR(float, p_ent, SJ_ENT_OFF_CACHED_POS_X),
                                      ent_slp, sq_sleep, sq_awake)) {
        SJ_ABI_WR(int32_t, ent, SJ_ENT_LIN_OFF_SLEEP_CHECK_STATE, 3);
        return 1;
      }
    }
  }
  SJ_ABI_WR(int32_t, ent, SJ_ENT_LIN_OFF_SLEEP_CHECK_STATE, 4);
  return 1;
}

static uint8_t sj_server_sleep_cb_hook(void *cb, void *ent)
{
  return sj_server_sleep_cb_inline((uint8_t *)cb, (uint8_t *)ent);
}

/* Drop-in zero-copy replacement for SpatialHash::QueryTwoCircles (0x203a60). */
static void sj_spatial_query_two_circles_fast(void *sh_ptr,
                                              const float c1[2],
                                              const float c2[2],
                                              void *cb_ptr,
                                              float r1, float r2, float pad)
{
  uint8_t *cb = (uint8_t *)cb_ptr;
  const SjSpatialCell *cells_begin = (const SjSpatialCell *)sj_abi_rd_ptr(sh_ptr, SJ_SH_OFF_CELLS_BEGIN);
  const SjSpatialCell *cells_end   = (const SjSpatialCell *)sj_abi_rd_ptr(sh_ptr, SJ_SH_OFF_CELLS_END);
  float cs = SJ_ABI_RD(float, sh_ptr, SJ_SH_OFF_CELL_SIZE);
  float inv_cs, r1_out = r1 + pad, r2_out = r2 + pad;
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
    if (in_x1 && in_x2) { col_z_lo = min_z; col_z_hi = max_z; }
    else if (in_x1)     { col_z_lo = z1_lo; col_z_hi = z1_hi; }
    else                { col_z_lo = z2_lo; col_z_hi = z2_hi; }

    cell = sj_spatial_lower_bound(cells_begin, cells_end, cx, col_z_lo);
    for (; cell < cells_end && cell->cx == cx && cell->cz <= col_z_hi; cell++) {
      void **it, **end;
      if (cell->begin >= cell->end)
        continue;
      if (!sj_spatial_cell_in_two_circles(cell->cx, cell->cz, cs,
                                          c1[0], c1[1], c2[0], c2[1],
                                          r1, r2, pad))
        continue;
      for (it = cell->begin, end = cell->end; it < end; it++) {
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
       mov rax, [r12+0x08]; mov r12, [r12+0x10]; cmp rax, r12; je 0x2118be;
       mov [rsp+0x5c], ebx; mov rbx, rax; mov qword ptr [rsp+0x28], 0; jmp 0x2119bd */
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

/* Opt 60B-2: O(N) bulk drain of SjPhysDeferQueue. */
SJ_OPT_API size_t sj_phys_defer_drain_all(SjPhysDeferQueue *q, void **out_items,
                                          size_t max_items)
{
  size_t n;
  if (!q || q->cnt == 0)
    return 0;
  n = q->cnt;
  if (n > max_items)
    n = max_items;
  if (out_items && n > 0)
    memcpy(out_items, q->items, n * sizeof(void *));
  if (n == q->cnt) {
    q->cnt = 0;
    if (q->map && q->map_cap > 0)
      memset(q->map, 0, (size_t)q->map_cap * sizeof(SjPhysDeferSlot));
  } else {
    size_t i;
    for (i = 0; i < n; i++)
      (void)sj_phys_defer_remove(q, out_items[i]);
  }
  return n;
}

/* Opt 60B-1: Inflate dynamic proxy AABB by Bullet DBVT_BP_MARGIN (0.05f) at createProxy time. */
SJ_OPT_API void sj_bt_inflate_aabb_margin(const float in_min[4],
                                          const float in_max[4],
                                          float margin,
                                          float out_min[4],
                                          float out_max[4])
{
  out_min[0] = in_min[0] - margin;
  out_min[1] = in_min[1] - margin;
  out_min[2] = in_min[2] - margin;
  out_min[3] = in_min[3];
  out_max[0] = in_max[0] + margin;
  out_max[1] = in_max[1] + margin;
  out_max[2] = in_max[2] + margin;
  out_max[3] = in_max[3];
}

/* Opt 61C-1: Exact Bullet createProxy fat-AABB margin. */
SJ_OPT_API float sj_bt_create_proxy_margin(uint32_t cflags, float contact_thresh)
{
  if (!(contact_thresh >= 0.0f && contact_thresh < 1.0f))
    contact_thresh = 0.02f;
  return ((cflags & 0x1u) == 0u) ? (contact_thresh + 0.05f)
                                 : (contact_thresh + 0.001f);
}

/* Opt 61B: Exact zero-Lua-reentry decision kernel for Direct-Bridge Physics methods. */
SJ_OPT_API int sj_phys_direct_action_decide(int has_body, int in_world,
                                            int want_after, int notify_lua,
                                            int wake_skip_proven)
{
  if (!has_body)
    return 0;
  if (want_after) {
    if (in_world || !notify_lua)
      return 0;
    return wake_skip_proven ? 1 : -1;
  }
  if (!in_world || !notify_lua)
    return 0;
  return -1;
}

#ifndef STARVEJIT_OPT_UNIT_TEST
typedef void *(*bt_dbvt_create_proxy_fn)(void *bp, const float *aabbMin,
                                         const float *aabbMax, int shapeType,
                                         void *userPtr, int16_t group,
                                         int16_t mask, void *dispatcher,
                                         void *multiSapProxy);
static bt_dbvt_create_proxy_fn g_orig_bt_dbvt_create_proxy = NULL;

static void *sj_bt_dbvt_create_proxy_hook(void *bp, const float *aabbMin,
                                          const float *aabbMax, int shapeType,
                                          void *userPtr, int16_t group,
                                          int16_t mask, void *dispatcher,
                                          void *multiSapProxy)
{
  if (g_opt_bullet_v5 && userPtr && aabbMin && aabbMax) {
    uint32_t cflags = SJ_ABI_RD(uint32_t, userPtr, SJ_BT_BODY_OFF_COLLISION_FLAGS);
    if (g_opt_phys_empu_r18 || (cflags & 0x1u) == 0u) {
      float fat_min[4], fat_max[4];
      float margin = g_opt_phys_empu_r18
          ? sj_bt_create_proxy_margin(cflags, *(const float *)(g_opt_pie + DST_OFF_BT_CONTACT_THRESH_F32))
          : 0.05f;
      uint8_t *proxy;
      sj_bt_inflate_aabb_margin(aabbMin, aabbMax, margin, fat_min, fat_max);
      proxy = (uint8_t *)g_orig_bt_dbvt_create_proxy(
          bp, fat_min, fat_max, shapeType, userPtr, group, mask, dispatcher,
          multiSapProxy);
      if (proxy) {
        memcpy(SJ_ABI_PTR(float, proxy, SJ_BT_PROXY_LIN_OFF_AABB_MIN), aabbMin, 16);
        memcpy(SJ_ABI_PTR(float, proxy, SJ_BT_PROXY_LIN_OFF_AABB_MAX), aabbMax, 16);
      }
      return proxy;
    }
  }
  return g_orig_bt_dbvt_create_proxy(bp, aabbMin, aabbMax, shapeType, userPtr,
                                     group, mask, dispatcher, multiSapProxy);
}

static int install_opt_bullet_v5(void)
{
  void *orig_cp = NULL;
  if (!g_opt_bullet_v5)
    return 0;
  if (opt_patch_vtable_slot(DST_OFF_BT_DBVT_VTBL + SJ_BT_DBVT_VTBL_OFF_CREATE_PROXY,
                            DST_OFF_BT_DBVT_CREATE_PROXY,
                            (void *)sj_bt_dbvt_create_proxy_hook,
                            &orig_cp, "bt_dbvt_create_proxy_v5")) {
    g_orig_bt_dbvt_create_proxy = (bt_dbvt_create_proxy_fn)orig_cp;
    return 1;
  }
  return 0;
}
#else
static int install_opt_bullet_v5(void) { return 0; }
#endif

/* Exact Linux active-state check (0x1294f6..0x12952b). */
SJ_OPT_API int sj_phys_should_be_active(const uint8_t *phys)
{
  const uint8_t *ent;
  if (SJ_ABI_RD(uint8_t, phys, SJ_PHYS_OFF_ACTIVE) == 0)
    return 0;
  ent = (const uint8_t *)sj_abi_rd_ptr(phys, SJ_PHYS_OFF_OWNER_ENT);
  if (!ent)
    return 0;
  if (SJ_ABI_RD(uint16_t, phys, SJ_PHYS_OFF_WAKE_CNT) == 0 &&
      SJ_ABI_RD(uint8_t, ent, SJ_ENT_OFF_SLEEPING) != 0 &&
      SJ_ABI_RD(uint8_t, phys, SJ_PHYS_OFF_KEEP_ON_SLEEP) == 0)
    return 0;
  if (sj_abi_rd_ptr(ent, SJ_ENT_OFF_PARENT) != NULL)
    return 0;
  return 1;
}

SJ_OPT_API int sj_phys_should_be_in_world(const uint8_t *phys)
{
  const uint8_t *body = (const uint8_t *)sj_abi_rd_ptr(phys, SJ_PHYS_OFF_BODY);
  if (!body || sj_abi_rd_ptr(body, SJ_BT_BODY_OFF_BROADPHASE_HANDLE) != NULL)
    return 0;
  return sj_phys_should_be_active(phys);
}

static void sj_phys_add_to_world_hook(void *comp)
{
  const uint8_t *body = (const uint8_t *)sj_abi_rd_ptr(comp, SJ_PHYS_OFF_BODY);
  if (!body || sj_abi_rd_ptr(body, SJ_BT_BODY_OFF_BROADPHASE_HANDLE) != NULL)
    return;
  if (g_phys_flushing || !sj_phys_defer_add(&g_phys_defer, comp))
    g_orig_phys_add_to_world(comp);
}

static void sj_phys_rem_from_world_hook(void *comp)
{
  if ((uintptr_t)__builtin_return_address(0) != g_opt_pie + DST_OFF_SETSHAPE_REMOVE_CALL + 5u)
    sj_phys_defer_remove(&g_phys_defer, comp);
  g_orig_phys_rem_from_world(comp);
}

#ifndef STARVEJIT_OPT_UNIT_TEST
static int sj_phys_is_in_world_now(const uint8_t *comp)
{
  const uint8_t *body = (const uint8_t *)sj_abi_rd_ptr(comp, SJ_PHYS_OFF_BODY);
  if (!body)
    return 0;
  if (sj_abi_rd_ptr(body, SJ_BT_BODY_OFF_BROADPHASE_HANDLE) != NULL)
    return 1;
  return sj_phys_defer_contains(&g_phys_defer, comp) ? 1 : 0;
}
#endif

static void sj_phys_update_active_hook(void *comp, uint8_t notify_lua)
{
  const uint8_t *p = (const uint8_t *)comp;
  const uint8_t *body = (const uint8_t *)sj_abi_rd_ptr(p, SJ_PHYS_OFF_BODY);
  int in_bullet, in_defer, want;

  if (!body) return;
  in_bullet = (sj_abi_rd_ptr(body, SJ_BT_BODY_OFF_BROADPHASE_HANDLE) != NULL);
  in_defer  = sj_phys_defer_contains(&g_phys_defer, comp);
  want      = sj_phys_should_be_active(p);

  if (in_defer && (uintptr_t)__builtin_return_address(0) ==
                      g_opt_pie + DST_OFF_SETSHAPE_UPDATE_CALL + 5u) {
    if (!want) {
      sj_phys_defer_remove(&g_phys_defer, comp);
      return;
    }
    in_defer = 0;
    notify_lua = 1;
  }

  if (want) {
    uint8_t wake_notify;
    uint32_t pw_lua_seq0;
    SjFlushWakeBatch *saved_b;
    if (in_bullet || in_defer)
      return;
    wake_notify = g_phys_suppress_wake_lua ? 0u : notify_lua;
    pw_lua_seq0 = g_pw_lua_ran_seq;
    saved_b = g_flush_wake_batch;
    if (__builtin_expect(wake_notify && !g_phys_wake_skip_installed, 0)) {
      sj_flush_batch_invalidate_lua();
      g_flush_wake_batch = NULL;
    }
    g_orig_phys_update_active(comp, wake_notify);
    if (__builtin_expect(wake_notify && (!g_phys_wake_skip_installed || g_pw_lua_ran_seq != pw_lua_seq0), 0)) {
      g_flush_wake_batch = saved_b;
      sj_flush_batch_invalidate_lua();
    }
  } else {
    uint8_t sleep_notify = notify_lua;
    if (sj_phys_sleep_skip_mode_decide(in_bullet, in_defer, 0, 0) == 0)
      return;
#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_DIRECT_CFUNC)
    if (sleep_notify && g_opt_phys_sleep_skip &&
        sj_phys_can_skip_sleep_readonly(p))
      sleep_notify = 0u;
#endif
    if (in_bullet) {
      if (__builtin_expect(sleep_notify != 0u, 0)) {
        SjFlushWakeBatch *saved_b = g_flush_wake_batch;
        sj_flush_batch_invalidate_lua();
        g_flush_wake_batch = NULL;
        g_orig_phys_update_active(comp, sleep_notify);
        g_flush_wake_batch = saved_b;
        sj_flush_batch_invalidate_lua();
      } else {
        g_orig_phys_update_active(comp, 0u);
      }
    } else if (in_defer) {
      sj_phys_defer_remove(&g_phys_defer, comp);
#ifndef STARVEJIT_OPT_UNIT_TEST
      if (sleep_notify) {
        typedef void (*sim_call_lua_fn)(void *sim, int nargs, int nres);
        const uint8_t *ent = (const uint8_t *)sj_abi_rd_ptr(p, SJ_PHYS_OFF_OWNER_ENT);
        if (ent) {
          uint8_t *sim = (uint8_t *)sj_abi_rd_ptr(ent, SJ_ENT_OFF_SIM);
          if (sim) {
            lua_State *L = (lua_State *)sj_abi_rd_ptr(sim, SJ_SIM_OFF_LUA_STATE);
            if (L) {
              SjFlushWakeBatch *saved_b = g_flush_wake_batch;
              sj_flush_batch_invalidate_lua();
              g_flush_wake_batch = NULL;
              lua_getfield(L, LUA_GLOBALSINDEX, "OnPhysicsSleep");
              lua_pushnumber(L, (lua_Number)SJ_ABI_RD(uint32_t, ent, SJ_ENT_OFF_GUID));
              ((sim_call_lua_fn)(g_opt_pie + DST_OFF_SIM_CALL_LUA))(sim, 1, 0);
              g_flush_wake_batch = saved_b;
              sj_flush_batch_invalidate_lua();
            }
          }
        }
      }
#else
      if (sleep_notify) {
        SjFlushWakeBatch *saved_b = g_flush_wake_batch;
        sj_flush_batch_invalidate_lua();
        g_flush_wake_batch = NULL;
        g_flush_wake_batch = saved_b;
        sj_flush_batch_invalidate_lua();
      }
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
  (void)dt;

  if (cap_substeps > 0) {
    int eff_cap = cap_substeps;
    if (!is_30hz && eff_cap < 2)
      eff_cap = 2;
    if (eff_cap < max_sub)
      max_sub = eff_cap;
  }
  if (out_max_substeps) *out_max_substeps = max_sub;
  if (out_fixed_dt) *out_fixed_dt = fixed_dt;
}

static int sj_bt_bulk_flush_defer_r28(uint8_t *dw, void **batch, size_t n,
                                      uint32_t *io_dadd);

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
    uint8_t *dw = (uint8_t *)sj_abi_rd_ptr(world, SJ_PHYS_WORLD_LIN_OFF_BT_WORLD);
    if (dw != NULL && SJ_ABI_RD(int32_t, dw, SJ_BT_WORLD_LIN_OFF_SOLVER_ITERS) != g_opt_bt_iters)
      SJ_ABI_WR(int32_t, dw, SJ_BT_WORLD_LIN_OFF_SOLVER_ITERS, g_opt_bt_iters);
  }
  if (g_phys_defer.cnt > 0) {
    uint64_t dt0 = __builtin_expect(phys_t0 != 0, 0) ? sj_prof_now_ns() : 0;
    uint32_t dcnt = g_phys_defer.cnt;
    uint32_t dadd = 0;
    g_phys_flushing = 1;
    if (g_opt_bullet_v5 && world != NULL) {
      typedef void *(*bt_alloc_fn)(size_t sz, int align);
      typedef void (*bt_free_fn)(void *p);
      uint8_t *dw = (uint8_t *)sj_abi_rd_ptr(world, SJ_PHYS_WORLD_LIN_OFF_BT_WORLD);
      if (dw && g_opt_pie) {
        bt_alloc_fn bt_alloc = (bt_alloc_fn)(g_opt_pie + DST_OFF_BT_ALIGNED_ALLOC);
        bt_free_fn  bt_free  = (bt_free_fn)(g_opt_pie + DST_OFF_BT_ALIGNED_FREE);
        int32_t co_sz  = SJ_ABI_RD(int32_t, dw, SJ_BT_WORLD_OFF_COL_OBJS_COUNT);
        int32_t co_cap = SJ_ABI_RD(int32_t, dw, SJ_BT_WORLD_OFF_COL_OBJS_COUNT + SJ_BT_ARRAY_REL_CAPACITY_OFF);
        int32_t need_co = co_sz + (int32_t)dcnt;
        if (co_sz >= 0 && need_co > co_cap && need_co < (1 << 20)) {
          int32_t ncap = (co_cap > 0) ? co_cap : 64;
          while (ncap < need_co) ncap <<= 1;
          void **na = (void **)bt_alloc((size_t)ncap * sizeof(void *), 16);
          if (na) {
            void **old = (void **)sj_abi_rd_ptr(dw, SJ_BT_WORLD_OFF_COL_OBJS_DATA);
            if (old && co_sz > 0)
              memcpy(na, old, (size_t)co_sz * sizeof(void *));
            if (old && SJ_ABI_RD(uint8_t, dw, SJ_BT_WORLD_OFF_COL_OBJS_DATA + SJ_BT_ARRAY_REL_OWNS_MEM_OFF) != 0)
              bt_free(old);
            sj_abi_wr_ptr(dw, SJ_BT_WORLD_OFF_COL_OBJS_DATA, na);
            SJ_ABI_WR(int32_t, dw, SJ_BT_WORLD_OFF_COL_OBJS_COUNT + SJ_BT_ARRAY_REL_CAPACITY_OFF, ncap);
            SJ_ABI_WR(uint8_t, dw, SJ_BT_WORLD_OFF_COL_OBJS_DATA + SJ_BT_ARRAY_REL_OWNS_MEM_OFF, 1u);
          }
        }
        {
          int32_t ns_sz  = SJ_ABI_RD(int32_t, dw, SJ_BT_WORLD_OFF_NON_STATIC_BODIES_COUNT);
          int32_t ns_cap = SJ_ABI_RD(int32_t, dw, SJ_BT_WORLD_OFF_NON_STATIC_BODIES_COUNT + SJ_BT_ARRAY_REL_CAPACITY_OFF);
          int32_t need_ns = ns_sz + (int32_t)dcnt;
          if (ns_sz >= 0 && need_ns > ns_cap && need_ns < (1 << 20)) {
            int32_t ncap = (ns_cap > 0) ? ns_cap : 64;
            while (ncap < need_ns) ncap <<= 1;
            void **na = (void **)bt_alloc((size_t)ncap * sizeof(void *), 16);
            if (na) {
              void **old = (void **)sj_abi_rd_ptr(dw, SJ_BT_WORLD_OFF_NON_STATIC_BODIES_DATA);
              if (old && ns_sz > 0)
                memcpy(na, old, (size_t)ns_sz * sizeof(void *));
              if (old && SJ_ABI_RD(uint8_t, dw, SJ_BT_WORLD_OFF_NON_STATIC_BODIES_DATA + SJ_BT_ARRAY_REL_OWNS_MEM_OFF) != 0)
                bt_free(old);
              sj_abi_wr_ptr(dw, SJ_BT_WORLD_OFF_NON_STATIC_BODIES_DATA, na);
              SJ_ABI_WR(int32_t, dw, SJ_BT_WORLD_OFF_NON_STATIC_BODIES_COUNT + SJ_BT_ARRAY_REL_CAPACITY_OFF, ncap);
              SJ_ABI_WR(uint8_t, dw, SJ_BT_WORLD_OFF_NON_STATIC_BODIES_DATA + SJ_BT_ARRAY_REL_OWNS_MEM_OFF, 1u);
            }
          }
        }
      }
      {
        void *stack_batch[2048];
        void **batch = stack_batch;
        size_t bcap = 2048u;
        int bheap = 0;
        if (dcnt > bcap) {
          void **nb = (void **)malloc((size_t)dcnt * sizeof(void *));
          if (nb) { batch = nb; bcap = dcnt; bheap = 1; }
        }
        while (g_phys_defer.cnt > 0) {
          size_t n = sj_phys_defer_drain_all(&g_phys_defer, batch, bcap);
          if (g_opt_bt_bulk_r28 && n >= 16u && dw != NULL &&
              sj_bt_bulk_flush_defer_r28(dw, batch, n, &dadd))
            continue;
          {
            size_t bi;
            for (bi = n; bi > 0; bi--) {
              void *comp = batch[bi - 1u];
              if (bi >= 3u)
                __builtin_prefetch(batch[bi - 3u], 0, 1);
              if (sj_phys_should_be_in_world((const uint8_t *)comp)) {
                g_orig_phys_add_to_world(comp);
                dadd++;
              }
            }
          }
        }
        if (bheap) free(batch);
      }
    } else {
      void *comp;
      while ((comp = sj_phys_defer_pop(&g_phys_defer)) != NULL) {
        if (sj_phys_should_be_in_world((const uint8_t *)comp)) {
          g_orig_phys_add_to_world(comp);
          dadd++;
        }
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
      sim = (uint8_t *)sj_abi_rd_ptr(world, SJ_PHYS_WORLD_LIN_OFF_SIM);
      sim_state = sim ? (uint8_t *)sj_abi_rd_ptr(sim, SJ_SIM_OFF_GAME_PTR) : NULL;
      dw = (uint8_t *)sj_abi_rd_ptr(world, SJ_PHYS_WORLD_LIN_OFF_BT_WORLD);
      if (sim_state && dw) {
        int is_30hz = (SJ_ABI_RD(uint8_t, sim_state, SJ_GAME_LIN_OFF_NETBOOK_30HZ) != 0) ? 1 : 0;
        float dt_30hz = *(const float *)(g_opt_pie + DST_OFF_FLOAT_DT_30HZ);
        float dt_60hz = *(const float *)(g_opt_pie + DST_OFF_FLOAT_DT_60HZ);
        int max_sub = 2;
        float fixed_dt = dt_30hz;
        void *const *dw_vtbl = *(void *const *const *)dw;
        sj_bt_compute_substep_params(dt, is_30hz, g_opt_bt_max_substeps,
                                     dt_30hz, dt_60hz, &max_sub, &fixed_dt);
        ((step_sim_vfn)dw_vtbl[SJ_BT_WORLD_LIN_VSLOT_STEP_SIM])(dw, dt, max_sub, fixed_dt);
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
  static const uint8_t p_wupd[16] = { SJ_LIN_SIG_PHYS_WORLD_UPD };
  void *o_wupd = NULL;
  if (g_phys_world_upd_hooked)
    return 1;
  if (!opt_verify_bytes(DST_OFF_PHYS_WORLD_UPDATE, p_wupd, sizeof(p_wupd), "phys_world_upd"))
    return 0;
  if (!opt_install_callorig(DST_OFF_PHYS_WORLD_UPDATE, p_wupd, SJ_LIN_STOLEN_PHYS_WORLD_UPD,
                            (void *)sj_phys_world_update_hook, &o_wupd,
                            "phys_world_upd"))
    return 0;
  g_orig_phys_world_update = (phys_world_update_fn)o_wupd;
  g_phys_world_upd_hooked = 1;
  return 1;
}

static int install_opt_phys_defer(void)
{
#if SJ_PHYS_LIN_OFF_BODY >= 0x80u
  static const uint8_t p_add[16] = {
    0xf3,0x0f,0x1e,0xfa,0x48,0x8b,0xb7,(uint8_t)SJ_PHYS_LIN_OFF_BODY,0x00,0x00,0x00,0x48,0x85,0xf6,0x74,0x0a
  };
  static const uint8_t p_rem[16] = {
    0xf3,0x0f,0x1e,0xfa,0x48,0x8b,0xb7,(uint8_t)SJ_PHYS_LIN_OFF_BODY,0x00,0x00,0x00,0x48,0x85,0xf6,0x74,0x50
  };
  static const uint8_t p_upd[16] = {
    0xf3,0x0f,0x1e,0xfa,0x55,0x53,0x48,0x89,0xfb,0x48,0x83,0xec,0x08,0x48,0x8b,0xbf
  };
#else
  static const uint8_t p_add[16] = {
    0xf3,0x0f,0x1e,0xfa,0x48,0x8b,0x77,(uint8_t)SJ_PHYS_LIN_OFF_BODY,0x48,0x85,0xf6,0x74,0x0a,0x48,0x83,0xbe
  };
  static const uint8_t p_rem[16] = {
    0xf3,0x0f,0x1e,0xfa,0x48,0x8b,0x77,(uint8_t)SJ_PHYS_LIN_OFF_BODY,0x48,0x85,0xf6,0x74,0x4b,0x48,0x83,0xbe
  };
  static const uint8_t p_upd[16] = {
    0xf3,0x0f,0x1e,0xfa,0x55,0x53,0x48,0x89,0xfb,0x48,0x83,0xec,0x08,0x48,0x8b,0x7f
  };
#endif
  static const uint8_t p_shape_remove[5] = {
    0xe8, SJ_REL32_BYTES(DST_OFF_PHYS_REM_FROM_WORLD, DST_OFF_SETSHAPE_REMOVE_CALL + 5UL)
  };
  static const uint8_t p_shape_update[5] = {
    0xe8, SJ_REL32_BYTES(DST_OFF_PHYS_UPDATE_ACTIVE, DST_OFF_SETSHAPE_UPDATE_CALL + 5UL)
  };
  void *o_add = NULL, *o_rem = NULL, *o_upd = NULL;
  void *o_d0 = NULL, *o_d1 = NULL;

  if (!opt_verify_bytes(DST_OFF_SETSHAPE_REMOVE_CALL, p_shape_remove, sizeof(p_shape_remove), "shape_remove") ||
      !opt_verify_bytes(DST_OFF_SETSHAPE_UPDATE_CALL, p_shape_update, sizeof(p_shape_update), "shape_update") ||
      !opt_verify_bytes(DST_OFF_PHYS_ADD_TO_WORLD, p_add, sizeof(p_add), "phys_add_world") ||
      !opt_verify_bytes(DST_OFF_PHYS_REM_FROM_WORLD, p_rem, sizeof(p_rem), "phys_rem_world") ||
      !opt_verify_bytes(DST_OFF_PHYS_UPDATE_ACTIVE, p_upd, sizeof(p_upd), "phys_upd_active") ||
      !opt_verify_vtable_slot(DST_OFF_PHYS_VTBL + SJ_ITANIUM_VTBL_OFF_DTOR_D1, DST_OFF_PHYS_DTOR, "phys_dtor") ||
      !opt_verify_vtable_slot(DST_OFF_PHYS_VTBL + SJ_ITANIUM_VTBL_OFF_DTOR_D0, DST_OFF_PHYS_DEL_DTOR, "phys_del_dtor"))
    return 0;

  if (!ensure_phys_world_update_hooked())
    return 0;

  if (!opt_install_callorig(DST_OFF_PHYS_ADD_TO_WORLD, p_add, 7, (void *)sj_phys_add_to_world_hook, &o_add, "phys_add_world") ||
      !opt_install_callorig(DST_OFF_PHYS_REM_FROM_WORLD, p_rem, 7, (void *)sj_phys_rem_from_world_hook, &o_rem, "phys_rem_world") ||
      !opt_install_callorig(DST_OFF_PHYS_UPDATE_ACTIVE, p_upd, 5, (void *)sj_phys_update_active_hook, &o_upd, "phys_upd_active") ||
      !opt_patch_vtable_slot(DST_OFF_PHYS_VTBL + SJ_ITANIUM_VTBL_OFF_DTOR_D1, DST_OFF_PHYS_DTOR, (void *)sj_phys_dtor_hook, &o_d0, "phys_dtor") ||
      !opt_patch_vtable_slot(DST_OFF_PHYS_VTBL + SJ_ITANIUM_VTBL_OFF_DTOR_D0, DST_OFF_PHYS_DEL_DTOR, (void *)sj_phys_del_dtor_hook, &o_d1, "phys_del_dtor"))
    return 0;

  g_orig_phys_add_to_world   = (phys_void_hook_fn)o_add;
  g_orig_phys_rem_from_world = (phys_void_hook_fn)o_rem;
  g_orig_phys_update_active  = (phys_update_active_fn)o_upd;
  g_phys_update_active_hooked = 1;
  g_orig_phys_dtor           = (phys_void_hook_fn)o_d0;
  g_orig_phys_del_dtor       = (phys_void_hook_fn)o_d1;
  return 1;
}
