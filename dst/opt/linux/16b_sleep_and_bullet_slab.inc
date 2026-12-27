/* =========================================================================
** Opt 66A: Thread-Safe 16B-Aligned Bullet Size-Class Slab Allocator
**          Swaps sAlignedAllocFunc (0x531c68) & sAlignedFreeFunc (0x531c60)
** ========================================================================= */

#define SJ_GCC_MAP_LIN_OFF_HEADER          0x08u /* _Rb_tree_header after 8B _M_key_compare */
#define SJ_GCC_MAP_LIN_OFF_LEFTMOST        0x18u /* header._M_left */
#define SJ_CONN_CLIENT_NODE_LIN_OFF_VAL    0x30u /* SjGccRbNode(0x20) + SystemAddress key(0x10) */
#define SJ_SLEEP_PRED_LIN_OFF_EM           0x10u /* ServerSleepPred::mEntityManager (0x2747c0) */
#define SJ_SLEEP_PRED_LIN_OFF_FORCE        0x18u /* uint8_t ServerSleepPred::mForce */
#define SJ_COMP_LIN_VSLOT_ON_WAKE          14u   /* vtbl[0x70 / 8]: cComponent::OnEntityWake */
#define SJ_REPLICA3_LIN_OFF_VIS_MASK       (SJ_NETCOMP_LIN_OFF_VIS_MASK - SJ_NETCOMP_LIN_OFF_REPLICA_SUBOBJ)

#ifndef STARVEJIT_OPT_UNIT_TEST
typedef void *(*bt_aligned_alloc_fn)(size_t size, int alignment);
typedef void  (*bt_aligned_free_fn)(void *memblock);

static bt_aligned_alloc_fn g_orig_bt_aligned_alloc = NULL;
static bt_aligned_free_fn  g_orig_bt_aligned_free  = NULL;
static SjBtAlignedSlab     g_bt_aligned_slab;

static void *sj_bt_aligned_alloc_hook(size_t size, int alignment)
{
  if (g_opt_bt_aligned_slab) {
    void *p = sj_bt_slab_alloc(&g_bt_aligned_slab, size, alignment);
    if (p)
      return p;
  }
  return g_orig_bt_aligned_alloc(size, alignment);
}

static void sj_bt_aligned_free_hook(void *memblock)
{
  if (!memblock)
    return;
  if (sj_bt_slab_free(&g_bt_aligned_slab, memblock))
    return;
  g_orig_bt_aligned_free(memblock);
}

static int install_opt_bt_aligned_slab(void)
{
  void **alloc_slot = (void **)(g_opt_pie + DST_OFF_BT_ALIGNED_ALLOC_PTR);
  void **free_slot  = (void **)(g_opt_pie + DST_OFF_BT_ALIGNED_FREE_PTR);
  void *exp_alloc   = (void *)(g_opt_pie + DST_OFF_BT_ALIGNED_ALLOC_DEF);
  void *exp_free    = (void *)(g_opt_pie + DST_OFF_BT_ALIGNED_FREE_DEF);

  if (*alloc_slot != exp_alloc || *free_slot != exp_free)
    return 0;

  sj_bt_slab_init(&g_bt_aligned_slab);
  g_orig_bt_aligned_alloc = (bt_aligned_alloc_fn)exp_alloc;
  g_orig_bt_aligned_free  = (bt_aligned_free_fn)exp_free;
  __atomic_store_n(free_slot,  (void *)sj_bt_aligned_free_hook,  __ATOMIC_RELEASE);
  __atomic_store_n(alloc_slot, (void *)sj_bt_aligned_alloc_hook, __ATOMIC_RELEASE);
  return 1;
}
#else
static int install_opt_bt_aligned_slab(void) { return 0; }
#endif

/* =========================================================================
** Opt 20A + Opt 46A: C-Level OnPhysicsWake Fast-Skip (0x1295c8) &
**                    Per-Flush Batch Cache + Component-MT Cache
** ========================================================================= */

#ifndef STARVEJIT_OPT_UNIT_TEST
#define SJ_PW_MT_CACHE_SIZE 256u

typedef struct SjPwMtSlot {
  const void *mt;
  uint32_t epoch;
  uint8_t status; /* 0 = empty, 1 = SAFE, 2 = UNSAFE, 3 = PROP (Class(props)) */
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

#if defined(STARVEJIT_OPT_UNIT_TEST) || defined(STARVEJIT_HAS_R12_TABLE_HELPERS)
/* Opt 51A + Opt 54A + A-01: 256-slot direct-mapped MT caches for zero-stack GCtab*
   component checks with O(1) epoch invalidation (zero memset on Lua callbacks!). */
static const void *g_pw_r12_mt_ptrs[SJ_PW_MT_CACHE_SIZE];
static uint8_t     g_pw_r12_mt_states[SJ_PW_MT_CACHE_SIZE];
static const void *g_ew_r12_mt_ptrs[SJ_PW_MT_CACHE_SIZE];
static uint8_t     g_ew_r12_mt_states[SJ_PW_MT_CACHE_SIZE];
static uint32_t    g_ew_r12_mt_gen[SJ_PW_MT_CACHE_SIZE];
static uint32_t    g_ew_r12_mt_epoch = 1u;
static const void *g_es_r12_mt_ptrs[SJ_PW_MT_CACHE_SIZE];
static uint8_t     g_es_r12_mt_states[SJ_PW_MT_CACHE_SIZE];
static uint32_t    g_es_r12_mt_gen[SJ_PW_MT_CACHE_SIZE];
static uint32_t    g_es_r12_mt_epoch = 1u;
static uint32_t    g_r12_api_mt_epoch = 1u;
static uint32_t    g_pw_r12_api_last_epoch = 0u;
static uint32_t    g_ew_r12_api_last_epoch = 0u;
static uint32_t    g_es_r12_api_last_epoch = 0u;

static inline void sj_r12_api_mt_sync_epoch(uint8_t *mt_states, size_t n_states,
                                            uint32_t *last_epoch)
{
  if (*last_epoch != g_r12_api_mt_epoch) {
    memset(mt_states, 0, n_states);
    *last_epoch = g_r12_api_mt_epoch;
  }
}
#endif

#if defined(STARVEJIT_HAS_ENTITY_SKIP_PROBES) && defined(STARVEJIT_HAS_R12_TABLE_HELPERS)
static int g_es_verified_ok = 0; /* 0=unverified, 1=stock ok, -1=custom */
static int g_ew_verified_ok = 0; /* Opt 71B: separate wake verifier flag */
#endif

static void sj_pw_mt_cache_invalidate_global(void)
{
  sj_pw_mt_cache_invalidate(&g_pw_mt_cache);
#if defined(STARVEJIT_OPT_UNIT_TEST) || defined(STARVEJIT_HAS_R12_TABLE_HELPERS)
  sj_ro_mt_epoch_bump(&g_ew_r12_mt_epoch, g_ew_r12_mt_gen, SJ_PW_MT_CACHE_SIZE);
  sj_ro_mt_epoch_bump(&g_es_r12_mt_epoch, g_es_r12_mt_gen, SJ_PW_MT_CACHE_SIZE);
  if (++g_r12_api_mt_epoch == 0u) {
    g_r12_api_mt_epoch = 1u;
    g_pw_r12_api_last_epoch = 0u;
    g_ew_r12_api_last_epoch = 0u;
    g_es_r12_api_last_epoch = 0u;
  }
#endif
#if defined(STARVEJIT_OPT_UNIT_TEST) || defined(STARVEJIT_HAS_DIRECT_CFUNC)
  sj_ro_mt_epoch_bump(&g_ps_ro_mt_epoch, g_ps_ro_mt_gen, SJ_PS_RO_MT_CACHE_SIZE);
  sj_ro_mt_epoch_bump(&g_pw_ro_batch_mt_epoch, g_pw_ro_batch_mt_gen, SJ_PS_RO_MT_CACHE_SIZE);
#endif
}

static void sj_flush_batch_invalidate_lua(void)
{
  g_flush_client_snap.valid = 0;
#if defined(STARVEJIT_HAS_ENTITY_SKIP_PROBES) && defined(STARVEJIT_HAS_R12_TABLE_HELPERS)
  g_es_verified_ok = 0;
  g_ew_verified_ok = 0;
#endif
  if (g_opt_empu_v2) {
    if (g_flush_wake_batch) {
      g_flush_wake_batch->ew_verified = 0;
      g_flush_wake_batch->ew_recheck = 0;
      g_flush_wake_batch->es_verified = 0;
      g_flush_wake_batch->es_recheck = 0;
      g_flush_wake_batch->pw_recheck = 1;
      g_flush_wake_batch->ents_verified = 0;
    }
    sj_pw_mt_cache_invalidate_global();
    return;
  }
  if (g_flush_wake_batch) {
    g_flush_wake_batch->ew_verified = 0;
    g_flush_wake_batch->ew_recheck = 0;
    g_flush_wake_batch->pw_verified = 0;
    g_flush_wake_batch->pw_recheck = 0;
    g_flush_wake_batch->es_verified = 0;
    g_flush_wake_batch->es_recheck = 0;
    g_flush_wake_batch->ents_verified = 0;
  }
  sj_pw_mt_cache_invalidate_global();
}

/* =========================================================================
** Opt 71B: Hoisted ServerSleepPred::operator() (0x2747c0) + Fast
**          cEntity::SetSleeping Wake Loop (0x1aa760, skips 43/46 OnWake noop)
** ========================================================================= */
typedef int (*server_sleep_pred_fn)(void *pred, void *ent);
static server_sleep_pred_fn g_orig_server_sleep_pred = NULL;

static void sj_flush_snapshot_clients_r28(void)
{
  typedef void *(*get_clients_fn)(void *nm);
  uint8_t *nm, *cmap;
  const SjRbNode *hdr, *it;
  uint32_t cnt = 0u;

  g_flush_client_snap.valid = 0;
  g_flush_client_snap.count = 0u;
  g_flush_client_snap_overflow = 0;
  if (!g_opt_pie || !g_orig_server_sleep_pred)
    return;
  nm = *(uint8_t **)(g_opt_pie + DST_OFF_NM_GLOBAL_PTR);
  if (!nm)
    return;
  cmap = (uint8_t *)((get_clients_fn)(g_opt_pie + DST_OFF_GET_CONN_CLIENTS_FN))(nm);
  if (!cmap)
    return;
  hdr = SJ_ABI_CPTR(SjRbNode, cmap, SJ_GCC_MAP_LIN_OFF_HEADER);
  it  = (const SjRbNode *)sj_abi_rd_ptr(cmap, SJ_GCC_MAP_LIN_OFF_LEFTMOST);
  while (it && it != hdr) {
    const uint8_t *r8 = (const uint8_t *)sj_abi_rd_ptr(it, SJ_CONN_CLIENT_NODE_LIN_OFF_VAL);
    if (r8) {
      const uint8_t *net_c = (const uint8_t *)sj_abi_rd_ptr(r8, SJ_SLEEP_CLIENT_LIN_OFF_NET_COMP);
      if (net_c) {
        const uint8_t *pent = (const uint8_t *)sj_abi_rd_ptr(net_c, SJ_NETCOMP_OFF_OWNER_ENT);
        if (pent) {
          if (cnt >= SJ_FLUSH_CLIENT_SNAP_MAX) {
            g_flush_client_snap.valid = 0;
            g_flush_client_snap_overflow = 1;
            return;
          }
          g_flush_client_snap.entries[cnt].player_ent = pent;
          g_flush_client_snap.entries[cnt].px = SJ_ABI_RD(float, pent, SJ_ENT_OFF_CACHED_POS_X);
          g_flush_client_snap.entries[cnt].pz = SJ_ABI_RD(float, pent, SJ_ENT_OFF_CACHED_POS_Z);
          g_flush_client_snap.entries[cnt].client_bit = SJ_ABI_RD(uint64_t, r8, SJ_SLEEP_CLIENT_LIN_OFF_BITMASK);
          cnt++;
        }
      }
    }
    it = sj_rb_next(it);
  }
  g_flush_client_snap.count = cnt;
  g_flush_client_snap.valid = 1;
}

static int sj_ent_is_descendant_of_r28(const void *ent_p, const void *anc)
{
  const void *cur = ent_p;
  while (cur) {
    if (cur == anc)
      return 1;
    cur = sj_abi_rd_ptr(cur, SJ_ENT_OFF_PARENT);
  }
  return 0;
}

static inline void sj_call_em_set_sleeping_r3(void *em, void *ent, uint8_t sleeping)
{
  typedef void (*em_set_sleep_fn)(void *em, void *ent, uint8_t sleeping);
  SjFlushWakeBatch *saved_b = g_flush_wake_batch;
  uint32_t seq0 = g_ew_es_lua_ran_seq;
  int hooked = sleeping ? g_sleep_branch_hooked : g_wake_branch_hooked;
  if (__builtin_expect(!hooked, 0)) {
    sj_flush_batch_invalidate_lua();
    g_flush_wake_batch = NULL;
  }
  ((em_set_sleep_fn)(g_opt_pie + DST_OFF_EM_SET_SLEEPING))(em, ent, sleeping);
  if (__builtin_expect(!hooked || g_ew_es_lua_ran_seq != seq0, 0)) {
    g_flush_wake_batch = saved_b;
    sj_flush_batch_invalidate_lua();
  }
}

static inline int sj_call_orig_server_sleep_pred_r3(void *pred_ptr, void *ent_ptr)
{
  SjFlushWakeBatch *saved_b = g_flush_wake_batch;
  uint32_t seq0 = g_ew_es_lua_ran_seq;
  int hooked = (g_sleep_branch_hooked && g_wake_branch_hooked);
  int r;
  if (__builtin_expect(!hooked, 0)) {
    sj_flush_batch_invalidate_lua();
    g_flush_wake_batch = NULL;
  }
  r = g_orig_server_sleep_pred(pred_ptr, ent_ptr);
  if (__builtin_expect(!hooked || g_ew_es_lua_ran_seq != seq0, 0)) {
    g_flush_wake_batch = saved_b;
    sj_flush_batch_invalidate_lua();
  }
  return r;
}

static int sj_server_sleep_pred_hook(void *pred_ptr, void *ent_ptr)
{
  typedef void (*net_set_vismask_fn)(void *net, uint8_t flag, uint64_t mask);
  uint8_t *pred = (uint8_t *)pred_ptr;
  uint8_t *ent = (uint8_t *)ent_ptr;
  uint8_t *em, *net;
  const uint8_t *root;
  uint64_t awake_mask = 0ULL;
  uint8_t should_sleep = 1u, ent_slp;

  if (!g_opt_empu_phase_a_r28 || !pred || !ent)
    return sj_call_orig_server_sleep_pred_r3(pred_ptr, ent_ptr);
  if (!g_flush_client_snap.valid) {
    if (g_opt_empu_emwu_r30 && !g_flush_client_snap_overflow && g_flush_wake_batch != NULL)
      sj_flush_snapshot_clients_r28();
    if (!g_flush_client_snap.valid)
      return sj_call_orig_server_sleep_pred_r3(pred_ptr, ent_ptr);
  }

  em  = (uint8_t *)sj_abi_rd_ptr(pred, SJ_SLEEP_PRED_LIN_OFF_EM);
  net = (uint8_t *)sj_abi_rd_ptr(ent, SJ_ENT_OFF_NET_COMP);
  if (SJ_ABI_RD(uint8_t, ent, SJ_ENT_OFF_CAN_SLEEP) == 0u ||
      SJ_ABI_RD(uint8_t, ent, SJ_ENT_OFF_IN_SPATIAL_HASH) == 0u) {
    sj_call_em_set_sleeping_r3(em, ent, 0u);
    if (net && SJ_ABI_RD(uint64_t, net, SJ_NETCOMP_LIN_OFF_CLIENT_SLEEP_MASK) != 0ULL)
      ((net_set_vismask_fn)(g_opt_pie + DST_OFF_NETCOMP_SET_VISMASK_FN))(net, 0u, UINT64_MAX);
    return 1;
  }

  root = ent;
  for (;;) {
    const uint8_t *p = (const uint8_t *)sj_abi_rd_ptr(root, SJ_ENT_OFF_PLATFORM);
    if (p) { root = p; continue; }
    p = (const uint8_t *)sj_abi_rd_ptr(root, SJ_ENT_OFF_PARENT);
    if (p) { root = p; continue; }
    break;
  }

  ent_slp = SJ_ABI_RD(uint8_t, ent, SJ_ENT_OFF_SLEEPING);
  if (!sj_server_sleep_pred_eval_r28(
          &g_flush_client_snap, ent, root,
          SJ_ABI_RD(float, root, SJ_ENT_OFF_CACHED_POS_X),
          SJ_ABI_RD(float, root, SJ_ENT_OFF_CACHED_POS_Z),
          net != NULL ? 1 : 0,
          net ? SJ_ABI_RD(uint64_t, net, SJ_NETCOMP_LIN_OFF_CLIENT_SLEEP_MASK) : 0ULL,
          ent_slp,
          sj_ent_is_descendant_of_r28,
          &awake_mask, &should_sleep))
    return sj_call_orig_server_sleep_pred_r3(pred_ptr, ent_ptr);

  if (net && SJ_ABI_RD(uint64_t, net, SJ_NETCOMP_LIN_OFF_CLIENT_SLEEP_MASK) != ~awake_mask)
    ((net_set_vismask_fn)(g_opt_pie + DST_OFF_NETCOMP_SET_VISMASK_FN))(net, 0u, awake_mask);

  if (SJ_ABI_RD(uint8_t, pred, SJ_SLEEP_PRED_LIN_OFF_FORCE) != 0u || should_sleep != ent_slp)
    sj_call_em_set_sleeping_r3(em, ent, should_sleep);
  return 1;
}

static void sj_ent_wake_comps_r28(void *ent_ptr)
{
  typedef void (*comp_onwake_vfn)(void *comp);
  void **it = sj_abi_vec_begin(ent_ptr, SJ_ENT_OFF_COMPS_BEGIN);
  void *noop = (void *)(g_opt_pie + DST_OFF_COMP_ONWAKE_NOOP);
  while (it < sj_abi_vec_end(ent_ptr, SJ_ENT_OFF_COMPS_END)) {
    void *c = *it++;
    void *fn70 = (*(void *const *const *)c)[SJ_COMP_LIN_VSLOT_ON_WAKE];
    if (fn70 != noop)
      ((comp_onwake_vfn)fn70)(c);
  }
}

static int install_opt_empu_phase_a_r28(void)
{
  /* 71B-3: 0x2747c0: endbr64; push r15(2); push r14(2); push r13(2); mov rdi, r13(3) -> 9B stolen */
  static const uint8_t p_ssp[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x41,0x56,0x41,0x55,0x49,0x89,0xfd, 0x41,0x54,0x55
  };
  /* 71B-4: 0x1aa760: cmp 0xd8(%rbx), %rbp (7B); je 0x1aa787 (2B); nopl 0(%rax) (7B) */
  static const uint8_t p_wloop[16] = {
    0x48,0x3b,0xab,0xd8,0x00,0x00,0x00, 0x74,0x1e, 0x0f,0x1f,0x80,0x00,0x00,0x00,0x00
  };
  static const uint8_t p_noop[5] = { 0xf3,0x0f,0x1e,0xfa, 0xc3 };
  static const uint8_t endbr64[4] = { 0xf3,0x0f,0x1e,0xfa };
  void *orig = NULL;
  int ok = 0;

  if (opt_verify_bytes(DST_OFF_GET_CONN_CLIENTS_FN, endbr64, 4, "get_conn_clients_71b") &&
      opt_verify_bytes(DST_OFF_NETCOMP_SET_VISMASK_FN, endbr64, 4, "net_set_vismask_71b") &&
      opt_verify_bytes(DST_OFF_EM_SET_SLEEPING, endbr64, 4, "em_set_sleep_71b") &&
      opt_install_callorig(DST_OFF_SERVER_SLEEP_PRED_FN, p_ssp, 9,
                           (void *)sj_server_sleep_pred_hook, &orig,
                           "server_sleep_pred_71b")) {
    g_orig_server_sleep_pred = (server_sleep_pred_fn)orig;
    ok |= 1;
  }

  if (opt_verify_bytes(DST_OFF_COMP_ONWAKE_NOOP, p_noop, sizeof(p_noop), "comp_onwake_noop_71b") &&
      opt_verify_bytes(DST_OFF_ENT_WAKE_COMPS_LOOP, p_wloop, sizeof(p_wloop), "ent_wake_loop_71b")) {
    uint8_t *stub = opt_tramp_alloc(32);
    if (stub) {
      uintptr_t fn_addr = (uintptr_t)sj_ent_wake_comps_r28;
      intptr_t rel_dst = (intptr_t)((g_opt_pie + DST_OFF_ENT_WAKE_BRANCH) -
                                    (uintptr_t)(stub + 20));
      if (rel_dst >= INT32_MIN && rel_dst <= INT32_MAX) {
        int32_t r_dst = (int32_t)rel_dst;
        memset(stub, 0x90, 32);
        stub[0] = 0x48; stub[1] = 0x89; stub[2] = 0xdf;
        stub[3] = 0x48; stub[4] = 0xb8;
        memcpy(stub + 5, &fn_addr, sizeof(fn_addr));
        stub[13] = 0xff; stub[14] = 0xd0;
        stub[15] = 0xe9;
        memcpy(stub + 16, &r_dst, sizeof(r_dst));
        if (opt_patch_mid_jmp(DST_OFF_ENT_WAKE_COMPS_LOOP, p_wloop,
                              sizeof(p_wloop), stub, 7, "ent_wake_loop_71b"))
          ok |= 2;
      }
    }
  }
  return ok;
}

/* Opt 72B-2: Fast ReplicaManager3::SetVisibilityMask (0x27dc80) drop-in. */
static void sj_rm3_set_vismask_r29_hook(void *rm_ptr, void *replica,
                                        uint64_t new_mask, uint64_t changed_bits)
{
  typedef uint8_t (*vis_rem_fn)(void *list, void **rep_ptr);
  typedef void (*vis_ins_fn)(void *list, void **rep_ptr, void **rep_ptr2);
  vis_rem_fn rem_fn = (vis_rem_fn)(g_opt_pie + DST_OFF_RM3_VIS_REMOVE_FN);
  vis_ins_fn ins_fn = (vis_ins_fn)(g_opt_pie + DST_OFF_RM3_VIS_INSERT_FN);
  uint64_t rem = changed_bits;
  void *rep_local = replica;

  SJ_ABI_WR(uint64_t, replica, SJ_REPLICA3_LIN_OFF_VIS_MASK, new_mask);
  while (rem != 0ULL) {
    int b = __builtin_ctzll(rem);
    uint64_t bit = 1ULL << b;
    uint8_t *slot = SJ_ABI_PTR(uint8_t, rm_ptr,
                               SJ_RM3_LIN_OFF_PEND_VIS_MAPS + (size_t)b * SJ_RM3_VIS_MAP_STRIDE);
    rem &= rem - 1ULL;
    if ((new_mask & bit) != 0ULL) {
      if (SJ_ABI_RD(uint32_t, slot, SJ_RAK_LIST_LIN_OFF_SIZE) != 0u)
        (void)rem_fn(slot, &rep_local);
    } else {
      ins_fn(slot, &rep_local, &rep_local);
    }
  }
}

static int install_opt_empu_flush_r29(void)
{
  static const uint8_t p_vm[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57, 0x41,0xbf,0x01,0x00,0x00,0x00, 0x41,0x56, 0x49,0x89
  };
  static const uint8_t endbr64[4] = { 0xf3, 0x0f, 0x1e, 0xfa };
  int ok = 1;
  if (!g_opt_empu_flush_r29)
    return 0;
  if (!g_opt_vismask_on &&
      opt_verify_bytes(DST_OFF_RM3_VIS_REMOVE_FN, endbr64, 4, "rm3_vis_rem_72b") &&
      opt_verify_bytes(DST_OFF_RM3_VIS_INSERT_FN, endbr64, 4, "rm3_vis_ins_72b") &&
      opt_install_dropin(DST_OFF_RM3_SET_VISMASK_FN, p_vm, sizeof(p_vm),
                         (void *)sj_rm3_set_vismask_r29_hook, "rm3_set_vismask_72b")) {
    g_rm3_vismask_r29_hooked = 1;
    ok |= 2;
  }
  return ok;
}

#if defined(STARVEJIT_HAS_TABLE_HELPERS)

static lua_State    *g_pw_L = NULL;
static global_State *g_pw_g = NULL;
static const void   *g_pw_stock_fn_ptr = NULL;
static int           g_pw_class_idx_found = 0;
static int           g_pw_class_idx_ref = LUA_NOREF;
static const void   *g_pw_class_idx_ptr = NULL;
static int           g_pw_str_onpw_ref = LUA_NOREF;
static int           g_pw_str_onps_ref = LUA_NOREF;
static int           g_pw_str_ents_ref = LUA_NOREF;
static int           g_pw_str_comps_ref = LUA_NOREF;
static int           g_pw_str_index_ref = LUA_NOREF;
static int           g_pw_str_under_ref = LUA_NOREF;
static int           g_pw_str_metatable_ref = LUA_NOREF;
static int           g_pw_str_refs_ready = 0;
static lua_State    *g_flush_ents_L = NULL;
static global_State *g_flush_ents_g = NULL;
static const void   *g_flush_ents_ptr = NULL;
static int           g_flush_ents_ref = LUA_NOREF;
static const GCstr  *g_flush_str_ents = NULL;
static int           g_flush_str_ents_ref = LUA_NOREF;

static void sj_pw_reset_state(void)
{
  g_pw_L = NULL; g_pw_g = NULL;
  g_pw_stock_fn_ptr = NULL; g_pw_class_idx_ptr = NULL;
  g_pw_class_idx_found = 0; g_pw_class_idx_ref = LUA_NOREF;
  g_pw_str_onpw_ref = LUA_NOREF; g_pw_str_onps_ref = LUA_NOREF;
  g_pw_str_ents_ref = LUA_NOREF; g_pw_str_comps_ref = LUA_NOREF;
  g_pw_str_index_ref = LUA_NOREF; g_pw_str_under_ref = LUA_NOREF;
  g_pw_str_metatable_ref = LUA_NOREF; g_pw_str_refs_ready = 0;
  sj_pw_mt_cache_invalidate_global();
#ifdef STARVEJIT_HAS_DIRECT_CFUNC
  g_pw_ro_L = NULL; g_pw_ro_ents = NULL;
  g_pw_ro_str_ents = NULL; g_pw_ro_str_onpw = NULL; g_ps_ro_str_onps = NULL;
  g_pw_ro_str_comps = NULL; g_pw_ro_str_index = NULL;
  g_pw_ro_str_under = NULL; g_pw_ro_str_metatable = NULL;
  g_pw_ro_stock_fn = NULL; g_ps_ro_stock_fn = NULL; g_pw_ro_class_idx = NULL;
  g_pw_ro_ents_ref = LUA_NOREF; g_pw_ro_s_ents_ref = LUA_NOREF;
  g_pw_ro_s_onpw_ref = LUA_NOREF; g_ps_ro_s_onps_ref = LUA_NOREF;
  g_pw_ro_s_comps_ref = LUA_NOREF; g_pw_ro_s_index_ref = LUA_NOREF;
  g_pw_ro_s_under_ref = LUA_NOREF; g_pw_ro_s_metatable_ref = LUA_NOREF;
  memset(g_ps_ro_mt_states, 0, sizeof(g_ps_ro_mt_states));
#endif
}

static void sj_pw_ensure_state(lua_State *L)
{
  global_State *g = L ? G(L) : NULL;
  if (L != g_pw_L || g != g_pw_g) {
    sj_pw_reset_state();
    g_pw_L = L;
    g_pw_g = g;
  }
}

static int sj_pw_ensure_str_refs(lua_State *L)
{
  static const char *const k_names[7] = {
    "OnPhysicsWake", "OnPhysicsSleep", "Ents",
    "components", "__index", "_", "__metatable"
  };
  int *const refs[7] = {
    &g_pw_str_onpw_ref, &g_pw_str_onps_ref, &g_pw_str_ents_ref,
    &g_pw_str_comps_ref, &g_pw_str_index_ref, &g_pw_str_under_ref,
    &g_pw_str_metatable_ref
  };
  SjFlushWakeBatch *saved_b;
  int i;
  sj_pw_ensure_state(L);
  if (g_pw_str_refs_ready)
    return 1;
  if (!lua_checkstack(L, 4))
    return 0;
  saved_b = g_flush_wake_batch;
  g_flush_wake_batch = NULL;
  for (i = 0; i < 7; i++) {
    if (*refs[i] == LUA_NOREF) {
      lua_pushstring(L, k_names[i]);
      *refs[i] = luaL_ref(L, LUA_REGISTRYINDEX);
    }
  }
  g_flush_wake_batch = saved_b;
  if (saved_b)
    sj_flush_batch_invalidate_lua();
  g_pw_str_refs_ready = 1;
  return 1;
}

#ifdef STARVEJIT_HAS_DIRECT_CFUNC
static const GCstr *sj_pw_reg_str(lua_State *L, int ref)
{
  const GCstr *s;
  if (ref == LUA_NOREF)
    return NULL;
  lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
  s = tvisstr(L->top - 1) ? strV(L->top - 1) : NULL;
  lua_pop(L, 1);
  return s;
}
#endif

static int sj_pw_check_components_cached(lua_State *L, int ents_idx,
                                         uint32_t guid, int class_idx)
{
  int top, comps_idx;

#ifdef STARVEJIT_HAS_R12_TABLE_HELPERS
  if (g_opt_empu_v2) {
    int in_batch = (g_flush_wake_batch != NULL) ? 1 : 0;
    if (in_batch)
      sj_r12_api_mt_sync_epoch(g_pw_r12_mt_states, sizeof(g_pw_r12_mt_states),
                               &g_pw_r12_api_last_epoch);
    return starvejit_check_components_no_field(
        L, ents_idx, guid, "OnPhysicsWake", 13u,
        g_pw_class_idx_ptr,
        in_batch ? g_pw_r12_mt_ptrs : NULL,
        in_batch ? g_pw_r12_mt_states : NULL,
        SJ_PW_MT_CACHE_SIZE - 1u);
  }
#endif

  top = lua_gettop(L);

  if (!sj_pw_ensure_str_refs(L)) {
    lua_settop(L, top);
    return -1;
  }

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
    if (lua_getmetatable(L, -2)) {
      lua_settop(L, top);
      return -1;
    }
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
      SjPwMtCache *mc = g_flush_wake_batch ? &g_pw_mt_cache : NULL;
      uint8_t st = sj_pw_mt_cache_lookup(mc, mt_ptr);
      if (st == 0u) {
        st = SJ_COMP_MT_UNSAFE;
        if (lua_istable(L, mt_idx)) {
          lua_rawgeti(L, LUA_REGISTRYINDEX, g_pw_str_index_ref);
          lua_rawget(L, mt_idx);
          if (lua_rawequal(L, -1, mt_idx)) {
            lua_pop(L, 1);
            lua_rawgeti(L, LUA_REGISTRYINDEX, g_pw_str_onpw_ref);
            lua_rawget(L, mt_idx);
            st = lua_isnil(L, -1) ? SJ_COMP_MT_SAFE : SJ_COMP_MT_UNSAFE;
            lua_pop(L, 1);
            if (st == SJ_COMP_MT_SAFE && lua_getmetatable(L, mt_idx)) {
              lua_rawgeti(L, LUA_REGISTRYINDEX, g_pw_str_index_ref);
              lua_rawget(L, -2);
              if (!lua_isnil(L, -1))
                st = SJ_COMP_MT_UNSAFE;
              lua_pop(L, 2);
            }
          } else if (class_idx != 0 && lua_rawequal(L, -1, class_idx)) {
            lua_pop(L, 1);
            lua_rawgeti(L, LUA_REGISTRYINDEX, g_pw_str_metatable_ref);
            lua_rawget(L, mt_idx);
            if (!lua_isnil(L, -1)) {
              lua_pop(L, 1);
              st = SJ_COMP_MT_UNSAFE;
            } else {
              lua_pop(L, 1);
              lua_rawgeti(L, LUA_REGISTRYINDEX, g_pw_str_onpw_ref);
              lua_rawget(L, mt_idx);
              st = lua_isnil(L, -1) ? SJ_COMP_MT_PROP : SJ_COMP_MT_UNSAFE;
              lua_pop(L, 1);
            }
            if (st == SJ_COMP_MT_PROP && lua_getmetatable(L, mt_idx)) {
              lua_rawgeti(L, LUA_REGISTRYINDEX, g_pw_str_index_ref);
              lua_rawget(L, -2);
              if (!lua_isnil(L, -1))
                st = SJ_COMP_MT_UNSAFE;
              lua_pop(L, 2);
            }
          } else if (lua_isnil(L, -1)) {
            lua_pop(L, 1);
            st = SJ_COMP_MT_SAFE;
          } else {
            lua_pop(L, 1);
          }
        }
        sj_pw_mt_cache_store(mc, mt_ptr, st);
      }
      lua_pop(L, 1);

      if (st == SJ_COMP_MT_UNSAFE) {
        lua_settop(L, top);
        return 0;
      }
      if (st == SJ_COMP_MT_PROP) {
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
        } else {
          lua_settop(L, top);
          return 0;
        }
        lua_pop(L, 1);
      }
    }
    lua_pop(L, 1);
  }

  lua_settop(L, top);
  return 1;
}

static cTValue *sj_tab_rawget_cstr_gcfree(const GCtab *t, const char *lit,
                                          uint32_t len, const GCstr **out_str)
{
  uint32_t i;
  if (!t)
    return NULL;
#if defined(STARVEJIT) && LJ_GC64
  if (sj_tab_is_shaped(t)) {
    const SJShape *sh = sj_tab_shape(t);
    const TValue *slots = tvref(t->array);
    uint32_t nk = (uint32_t)sh->nkeys;
    for (i = 0; i < nk; i++) {
      const GCstr *k = sh->keys[i];
      if (k && k->len == len && memcmp(strdata(k), lit, len) == 0) {
        if (out_str && !tvisnil(&slots[i]))
          *out_str = k;
        return &slots[i];
      }
    }
    return NULL;
  }
#endif
  {
    const Node *nd = noderef(t->node);
    uint32_t hm = t->hmask;
    for (i = 0; i <= hm; i++) {
      if (!tvisnil(&nd[i].val) && tvisstr(&nd[i].key)) {
        const GCstr *k = strV(&nd[i].key);
        if (k->len == len && memcmp(strdata(k), lit, len) == 0) {
          if (out_str)
            *out_str = k;
          return &nd[i].val;
        }
      }
    }
  }
  return NULL;
}

static int sj_flush_push_ents(lua_State *L)
{
  SjFlushWakeBatch *b = g_flush_wake_batch;
  const GCtab *env;
  cTValue *etv;

  if (g_flush_ents_L == NULL || G(L) != g_flush_ents_g) {
    g_flush_ents_g = G(L);
    g_flush_str_ents = NULL;
    g_flush_str_ents_ref = LUA_NOREF;
  }
  if (L != g_flush_ents_L) {
    g_flush_ents_L = L;
    g_flush_ents_ptr = NULL;
    g_flush_ents_ref = LUA_NOREF;
  }
  if (b && b->L == (void *)L && b->ents_verified == 1 &&
      g_flush_ents_ref != LUA_NOREF) {
    if (!lua_checkstack(L, 2))
      return 0;
    lua_rawgeti(L, LUA_REGISTRYINDEX, g_flush_ents_ref);
    if (lua_istable(L, -1))
      return 1;
    lua_pop(L, 1);
    b->ents_verified = 0;
  }
  env = tabref(L->env);
  if (!env) {
    if (b && b->L == (void *)L) b->ents_verified = -1;
    return 0;
  }
  if (g_flush_str_ents) {
    etv = sj_lj_tab_getstr_fast(env, g_flush_str_ents);
  } else {
    const GCstr *found_k = NULL;
    etv = sj_tab_rawget_cstr_gcfree(env, "Ents", 4u, &found_k);
    if (found_k && lua_checkstack(L, 4)) {
      if (g_flush_str_ents_ref != LUA_NOREF)
        luaL_unref(L, LUA_REGISTRYINDEX, g_flush_str_ents_ref);
      setstrV(L, L->top, found_k);
      L->top++;
      g_flush_str_ents_ref = luaL_ref(L, LUA_REGISTRYINDEX);
      g_flush_str_ents = found_k;
    }
  }
  if (!etv || !tvistab(etv) || !lua_checkstack(L, 4)) {
    if (b && b->L == (void *)L) b->ents_verified = -1;
    return 0;
  }
  settabV(L, L->top, tabV(etv));
  L->top++;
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

static int sj_pw_try_pin_class_index_slot(lua_State *L, cTValue *val,
                                          const GCstr *s_idx)
{
  const GCtab *mt;
  cTValue *idx_tv;
  GCfunc *fn;
  const GCproto *pt;

  if (!tvistab(val))
    return 0;
  mt = tabref(tabV(val)->metatable);
  if (!mt)
    return 0;
  idx_tv = sj_lj_tab_getstr_fast(mt, s_idx);
  if (!idx_tv || !tvisfunc(idx_tv))
    return 0;
  fn = funcV(idx_tv);
  if (!isluafunc(fn))
    return 0;
  pt = funcproto(fn);
  if (pt->firstline != 28 ||
      !sj_source_is_stock_script(strdata(proto_chunkname(pt)),
                                 "scripts/class.lua"))
    return 0;
  if (!lua_checkstack(L, 4))
    return 0;
  sj_pw_ensure_state(L);
  if (g_pw_class_idx_ref != LUA_NOREF)
    luaL_unref(L, LUA_REGISTRYINDEX, g_pw_class_idx_ref);
  setfuncV(L, L->top, fn);
  L->top++;
  g_pw_class_idx_ref = luaL_ref(L, LUA_REGISTRYINDEX);
  g_pw_class_idx_ptr = (const void *)fn;
  g_pw_class_idx_found = 1;
  return 1;
}

static void sj_pw_discover_class_index_gctab(lua_State *L, const GCtab *comps)
{
  const GCstr *s_idx;
  uint32_t i, asz, hm;
  int comp_checked = 0;

  if (!L || !comps)
    return;
  sj_pw_ensure_state(L);
  s_idx = mmname_str(G(L), MM_index);
  if (!s_idx)
    return;
#if defined(STARVEJIT) && LJ_GC64
  if (sj_tab_is_shaped(comps)) {
    const SJShape *sh = sj_tab_shape(comps);
    const TValue *slots = tvref(comps->array);
    uint32_t nk = (uint32_t)sh->nkeys;
    for (i = 0; i < nk; i++) {
      if (tvisnil(&slots[i])) continue;
      if (comp_checked++ >= 32) return;
      if (sj_pw_try_pin_class_index_slot(L, &slots[i], s_idx))
        return;
    }
    return;
  }
#endif
  asz = comps->asize;
  if (asz > 0) {
    const TValue *arr = tvref(comps->array);
    for (i = 0; i < asz; i++) {
      if (tvisnil(&arr[i])) continue;
      if (comp_checked++ >= 32) return;
      if (sj_pw_try_pin_class_index_slot(L, &arr[i], s_idx))
        return;
    }
  }
  hm = comps->hmask;
  {
    const Node *nd = noderef(comps->node);
    for (i = 0; i <= hm; i++) {
      if (tvisnil(&nd[i].val)) continue;
      if (comp_checked++ >= 32) return;
      if (sj_pw_try_pin_class_index_slot(L, &nd[i].val, s_idx))
        return;
    }
  }
}

static void sj_pw_discover_class_index(lua_State *L, int ents_idx, uint32_t guid)
{
  const GCtab *ents_tab, *inst;
  cTValue *inst_tv, *comps_tv;

  if (!L || !lua_istable(L, ents_idx))
    return;
  ents_tab = (const GCtab *)lua_topointer(L, ents_idx);
  inst_tv = sj_lj_tab_getu32_fast(ents_tab, guid);
  if (!inst_tv || !tvistab(inst_tv))
    return;
  inst = tabV(inst_tv);
  comps_tv =
#ifdef STARVEJIT_HAS_DIRECT_CFUNC
      (g_pw_ro_L == L && g_pw_ro_str_comps != NULL)
      ? sj_lj_tab_getstr_fast(inst, g_pw_ro_str_comps) :
#endif
      sj_tab_rawget_cstr_gcfree(inst, "components", 10u, NULL);
  if (!comps_tv || !tvistab(comps_tv))
    return;
  sj_pw_discover_class_index_gctab(L, tabV(comps_tv));
}

static int sj_try_skip_on_physics_wake(void *phys_comp)
{
  const uint8_t *p = (const uint8_t *)phys_comp;
  const uint8_t *ent = (const uint8_t *)sj_abi_rd_ptr(p, SJ_PHYS_OFF_OWNER_ENT);
  const uint8_t *sim;
  lua_State *L;
  uint32_t guid;
  int top, ents_idx, rc;
  SjFlushWakeBatch *b = g_flush_wake_batch;
  uint64_t pw_t0 = __builtin_expect(g_opt_profile_cpp && g_prof_empu.active, 0) ? sj_prof_now_ns() : 0;

  if (__builtin_expect(pw_t0 != 0, 0)) g_prof_empu.pw_calls++;
  if (!ent) return 0;
  sim = (const uint8_t *)sj_abi_rd_ptr(ent, SJ_ENT_OFF_SIM);
  if (!sim) return 0;
  L = (lua_State *)sj_abi_rd_ptr(sim, SJ_SIM_OFF_LUA_STATE);
  if (!L) return 0;
  guid = SJ_ABI_RD(uint32_t, ent, SJ_ENT_OFF_GUID);

#ifdef STARVEJIT_HAS_DIRECT_CFUNC
  if (g_opt_empu_phase_a_r28 && g_pw_ro_L == L && g_pw_ro_ents != NULL &&
      g_pw_ro_stock_fn != NULL && g_pw_ro_class_idx != NULL &&
      (!b || (b->L == (void *)L && b->pw_verified > 0 && !b->pw_recheck))) {
    int in_batch = (b != NULL) ? 1 : 0;
    if (sj_phys_can_skip_cb_readonly(p, g_pw_ro_str_onpw, g_pw_ro_stock_fn,
                                     0,
                                     in_batch ? g_pw_ro_batch_mt_ptrs : NULL,
                                     in_batch ? g_pw_ro_batch_mt_states : NULL,
                                     in_batch ? g_pw_ro_batch_mt_gen : NULL,
                                     g_pw_ro_batch_mt_epoch)) {
      if (__builtin_expect(pw_t0 != 0, 0)) {
        g_prof_empu.ns_pw_skip += sj_prof_now_ns() - pw_t0;
        g_prof_empu.pw_skip++;
      }
      return 1;
    }
  }
#endif

  if (luaSJ_in_jit(L))
    goto run_lua;

  top = lua_gettop(L);

  sj_pw_ensure_state(L);
  if (!sj_pw_ensure_str_refs(L) || !lua_checkstack(L, 6)) {
    lua_settop(L, top);
    goto run_lua;
  }

  if (b && b->L == (void *)L && b->pw_verified != 0) {
    if (b->pw_verified < 0)
      goto run_lua;
    if (b->pw_recheck) {
      lua_rawgeti(L, LUA_REGISTRYINDEX, g_pw_str_onpw_ref);
      lua_rawget(L, LUA_GLOBALSINDEX);
      {
        const void *fn_ptr = (lua_isfunction(L, -1) &&
                              tabref(funcV(L->top - 1)->c.env) == tabref(L->env))
                             ? lua_topointer(L, -1) : NULL;
        lua_pop(L, 1);
        if (!g_pw_stock_fn_ptr || fn_ptr != g_pw_stock_fn_ptr) {
          b->pw_verified = -1;
          goto run_lua;
        }
      }
      b->pw_recheck = 0;
    }
  } else {
    lua_rawgeti(L, LUA_REGISTRYINDEX, g_pw_str_onpw_ref);
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (!lua_isfunction(L, -1) ||
        tabref(funcV(L->top - 1)->c.env) != tabref(L->env)) {
      lua_settop(L, top);
      if (b) { b->L = (void *)L; b->pw_verified = -1; }
      goto run_lua;
    }
    {
      const void *fn_ptr = lua_topointer(L, -1);
      if (!g_pw_stock_fn_ptr) {
        lua_Debug ar;
        memset(&ar, 0, sizeof(ar));
        if (!lua_getinfo(L, ">S", &ar) ||
            !sj_source_is_stock_script(ar.source, "scripts/mainfunctions.lua")) {
          lua_settop(L, top);
          if (b) { b->L = (void *)L; b->pw_verified = -1; }
          goto run_lua;
        }
        g_pw_stock_fn_ptr = fn_ptr;
      } else {
        lua_pop(L, 1);
        if (fn_ptr != g_pw_stock_fn_ptr) {
          lua_settop(L, top);
          if (b) { b->L = (void *)L; b->pw_verified = -1; }
          goto run_lua;
        }
      }
    }
    if (b) { b->L = (void *)L; b->pw_verified = 1; b->pw_recheck = 0; }
  }

  if (!sj_flush_push_ents(L)) {
    lua_settop(L, top);
    goto run_lua;
  }
  ents_idx = lua_gettop(L);

#ifdef STARVEJIT_HAS_DIRECT_CFUNC
  if (g_pw_ro_L != L && g_pw_stock_fn_ptr != NULL &&
      tvistab(L->top - 1)) {
    const GCtab *ents_t = tabV(L->top - 1);
    if (tabref(ents_t->metatable) == NULL) {
      lua_pushvalue(L, ents_idx);
      g_pw_ro_ents_ref = luaL_ref(L, LUA_REGISTRYINDEX);
      g_pw_ro_str_ents = sj_pw_reg_str(L, g_pw_str_ents_ref);
      g_pw_ro_s_ents_ref = g_pw_str_ents_ref;
      g_pw_ro_str_onpw = sj_pw_reg_str(L, g_pw_str_onpw_ref);
      g_pw_ro_s_onpw_ref = g_pw_str_onpw_ref;
      g_ps_ro_str_onps = sj_pw_reg_str(L, g_pw_str_onps_ref);
      g_ps_ro_s_onps_ref = g_pw_str_onps_ref;
      g_ps_ro_stock_fn = NULL;
      lua_rawgeti(L, LUA_REGISTRYINDEX, g_pw_str_onps_ref);
      lua_rawget(L, LUA_GLOBALSINDEX);
      if (lua_isfunction(L, -1) &&
          tabref(funcV(L->top - 1)->c.env) == tabref(L->env)) {
        const void *ps_fn = lua_topointer(L, -1);
        lua_Debug ar_ps;
        memset(&ar_ps, 0, sizeof(ar_ps));
        if (lua_getinfo(L, ">S", &ar_ps) &&
            sj_source_is_stock_script(ar_ps.source, "scripts/mainfunctions.lua")) {
          g_ps_ro_stock_fn = ps_fn;
        }
      } else {
        lua_pop(L, 1);
      }
      g_pw_ro_str_comps = sj_pw_reg_str(L, g_pw_str_comps_ref);
      g_pw_ro_s_comps_ref = g_pw_str_comps_ref;
      g_pw_ro_str_index = sj_pw_reg_str(L, g_pw_str_index_ref);
      g_pw_ro_s_index_ref = g_pw_str_index_ref;
      g_pw_ro_str_under = sj_pw_reg_str(L, g_pw_str_under_ref);
      g_pw_ro_s_under_ref = g_pw_str_under_ref;
      g_pw_ro_str_metatable = sj_pw_reg_str(L, g_pw_str_metatable_ref);
      g_pw_ro_s_metatable_ref = g_pw_str_metatable_ref;
      g_pw_ro_ents = ents_t;
      g_pw_ro_stock_fn = g_pw_stock_fn_ptr;
      g_pw_ro_L = L;
    }
  }
  if (g_pw_ro_L == L && g_pw_class_idx_ptr && !g_pw_ro_class_idx)
    g_pw_ro_class_idx = g_pw_class_idx_ptr;
#endif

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
  (void)sj_pw_discover_class_index_gctab;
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
run_lua:
  g_pw_lua_ran_seq++;
  sj_flush_batch_invalidate_lua();
  g_flush_wake_batch = NULL;
  return 0;
}

#ifdef STARVEJIT_OPT_UNIT_TEST
SJ_OPT_API int sj_opt_ut_try_skip_pw_capi_only(void *phys_comp, int in_batch,
                                               int pw_verified, int pw_recheck,
                                               int flush_fast, int empu_v2,
                                               int *pw_verified_out)
{
  const void *ent = phys_comp ? sj_abi_rd_ptr(phys_comp, SJ_PHYS_OFF_OWNER_ENT) : NULL;
  const void *sim = ent ? sj_abi_rd_ptr(ent, SJ_ENT_OFF_SIM) : NULL;
  lua_State *L = sim ? (lua_State *)sj_abi_rd_ptr(sim, SJ_SIM_OFF_LUA_STATE) : NULL;
  SjFlushWakeBatch batch;
  SjFlushWakeBatch *saved_b = g_flush_wake_batch;
  int saved_r28 = g_opt_empu_phase_a_r28;
  int saved_ff = g_opt_flush_fast;
  int saved_v2 = g_opt_empu_v2;
  int rc;
  memset(&batch, 0, sizeof(batch));
  batch.L = (void *)L;
  batch.pw_verified = pw_verified;
  batch.pw_recheck = pw_recheck;
  g_flush_wake_batch = in_batch ? &batch : NULL;
  g_opt_empu_phase_a_r28 = 0;
  g_opt_flush_fast = flush_fast;
  g_opt_empu_v2 = empu_v2;
  rc = sj_try_skip_on_physics_wake(phys_comp);
  g_flush_wake_batch = saved_b;
  g_opt_empu_phase_a_r28 = saved_r28;
  g_opt_flush_fast = saved_ff;
  g_opt_empu_v2 = saved_v2;
  if (pw_verified_out)
    *pw_verified_out = batch.pw_verified;
  return rc;
}
#endif

#ifndef STARVEJIT_OPT_UNIT_TEST
static int install_opt_phys_wake_skip(void)
{
  /* Exact 27 bytes in cPhysicsComponent::UpdateActiveState */
  static const uint8_t p_wake[27] = {
    0x48,0x8b,0x43,0x18,
    0x48,0x8d,0x15, SJ_REL32_BYTES(DST_OFF_STR_ON_PHYSICS_WAKE, DST_OFF_PHYS_WAKE_SITE + 11UL),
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
       mov rdi, rbx; movabs rax, sj_try_skip_on_physics_wake; call rax; test eax, eax;
       jnz 0x12953f; mov rax, [rbx+0x18]; movabs rdx, str_addr;
       mov rbp, [rax+0xc8]; mov rdi, [rbp+0xd8]; jmp 0x129569 */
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

  if (opt_patch_mid_jmp(DST_OFF_PHYS_WAKE_SITE, p_wake, sizeof(p_wake),
                        stub, 11, "phys_wake_skip")) {
    g_phys_wake_skip_installed = 1;
    return 1;
  }
  return 0;
}

#else

static int install_opt_phys_wake_skip(void)
{
  return 0;
}

#endif /* !STARVEJIT_OPT_UNIT_TEST */

#else

static int install_opt_phys_wake_skip(void)
{
  return 0;
}

#endif /* STARVEJIT_HAS_TABLE_HELPERS */
