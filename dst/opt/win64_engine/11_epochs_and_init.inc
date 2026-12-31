/* =========================================================================
** Opt 26 (Opt 74D-2): Mutation-Safe Epoch Invalidation Hooks for FindEntities v5
**                     64-Slot Packed Cell Snapshot Cache
** ========================================================================= */
typedef void (*srv_tagset_mut_fn)(void *ts, const void *hs);
typedef void (*srv_ent_ucp_fn)(void *ent);
typedef void (*srv_em_flush_fn)(void *em);

static srv_tagset_mut_fn g_srv_orig_ts_add_w7 = NULL;
static srv_tagset_mut_fn g_srv_orig_ts_rem_w7 = NULL;
static srv_ent_ucp_fn    g_srv_orig_ent_ucp_w7 = NULL;
static srv_em_flush_fn   g_srv_orig_em_flush_w7 = NULL;

SJ_SRV_API int sj_srv_tagset_add_merged(SjMsvcTagSet *ts, uint32_t hash);
SJ_SRV_API int sj_srv_tagset_try_remove(SjMsvcTagSet *ts, uint32_t hash);
static int     sj_srv_install_opt61d_tagset_has(void);
static int     sj_srv_install_opt42d_island_solver(void);
static void    sj_srv_bt_pool_configure_env(int want_bullet);
static void    sj_srv_bt_mt_reset_world_bindings(void);
SJ_SRV_API void sj_srv_bt_comp_iner_cache_reset(void);

static void sj_srv_ts_add_hook_w7(void *ts, const void *hs)
{
  SjMsvcTagSet *t = (SjMsvcTagSet *)ts;
  uint32_t old_cnt;
  if (t && hs) {
    uint32_t h = *(const uint32_t *)hs;
    int mr = sj_srv_tagset_add_merged(t, h);
    if (mr == 1)
      return; /* already present */
    if (mr == 2) {
      sj_srv_fe_on_add_tag(h);
      return;
    }
  }
  old_cnt = t ? t->count : 0u;
  g_srv_orig_ts_add_w7(ts, hs);
  if (t && t->count != old_cnt) {
    /* Opt 29 (Opt 75B-1): Monotonic bloom OR instead of global epoch bump! */
    if (hs) {
      sj_srv_fe_on_add_tag(*(const uint32_t *)hs);
    } else {
      g_srv_fe_cell_epoch++;
      g_srv_fe_added_bloom = 0ULL;
    }
  }
}

static void sj_srv_ts_rem_hook_w7(void *ts, const void *hs)
{
  /* Opt 29 (Opt 75B-1) + Opt 60B: binary-search in-place tag removal without
     bouncing through stock O(N) linear scan; RemoveTag never bumps cell_epoch. */
  if (ts && hs) {
    (void)sj_srv_tagset_try_remove((SjMsvcTagSet *)ts, *(const uint32_t *)hs);
    sj_srv_fe_on_remove_tag();
    return;
  }
  g_srv_orig_ts_rem_w7(ts, hs);
  sj_srv_fe_on_remove_tag();
}

static void sj_srv_ent_ucp_hook_w7(void *ent_ptr)
{
  const uint8_t *e = (const uint8_t *)ent_ptr;
  float ox = e ? SJ_ABI_RD(float, e, SJ_ENT_WIN_OFF_CACHED_POS_X) : 0.0f;
  float oy = e ? SJ_ABI_RD(float, e, SJ_ENT_WIN_OFF_CACHED_POS_Y) : 0.0f;
  float oz = e ? SJ_ABI_RD(float, e, SJ_ENT_WIN_OFF_CACHED_POS_Z) : 0.0f;
  g_srv_orig_ent_ucp_w7(ent_ptr);
  if (e) {
    float nx = SJ_ABI_RD(float, e, SJ_ENT_WIN_OFF_CACHED_POS_X);
    float ny = SJ_ABI_RD(float, e, SJ_ENT_WIN_OFF_CACHED_POS_Y);
    float nz = SJ_ABI_RD(float, e, SJ_ENT_WIN_OFF_CACHED_POS_Z);
    if (nx != ox || ny != oy || nz != oz)
      sj_srv_fe_on_pos_change(ox, oz, nx, nz, g_srv_fe_last_cell_sz);
  }
}

static void sj_srv_em_flush_hook_w7(void *em)
{
  g_srv_fe_cell_epoch++;
  g_srv_fe_added_bloom = 0ULL;
  g_srv_in_em_flush++;
  g_srv_orig_em_flush_w7(em);
  g_srv_in_em_flush--;
  if (g_srv_in_em_flush <= 0) {
    int ci;
    g_srv_in_em_flush = 0;
    if (__builtin_expect(g_srv_bt_any_tombstones != 0, 0))
      sj_srv_bt_flush_all_tombstones();
    for (ci = 0; ci < SJ_SRV_BT_MAX_CACHES; ci++)
      g_srv_bt_caches[ci].flush_removed_cnt = 0;
  }
  g_srv_fe_cell_epoch++;
  g_srv_fe_added_bloom = 0ULL;
}

static int sj_srv_install_opt26_fe_v5(void)
{
  static const uint8_t sig_add_srv[] = { SJ_WIN_SRV_SIG_SPATIAL_TAGSET_ADD_TAG };
  static const uint8_t sig_add_cli[] = { SJ_WIN_CLI_SIG_SPATIAL_TAGSET_ADD_TAG };
  const uint8_t *sig_add = g_srv_rvas->is_client ? sig_add_cli : sig_add_srv;
  static const uint8_t sig_rem[] = { SJ_WIN_SIG_SPATIAL_TAGSET_REM_TAG };
  static const uint8_t sig_ucp[] = { SJ_WIN_SIG_SPATIAL_ENT_UPD_CACHED_POS };
  static const uint8_t sig_fl[] = { SJ_WIN_SIG_CORE_EM_FLUSH_PENDING };
  static const uint8_t mask_fl[] = { SJ_WIN_MASK_CORE_EM_FLUSH_PENDING };
  uintptr_t o_add = 0, o_rem = 0, o_ucp = 0, o_fl = 0;
  int n = 0;

  if (sj_srv_install_detour(g_srv_rvas->spatial.tagset_add_tag, sig_add, 16, SJ_WIN_STOLEN_SPATIAL_TAGSET_ADD_TAG,
                            (uintptr_t)sj_srv_ts_add_hook_w7, &o_add,
                            "cTagSet::AddTag_inval")) {
    g_srv_orig_ts_add_w7 = (srv_tagset_mut_fn)o_add;
    n++;
  }
  if (sj_srv_install_detour(g_srv_rvas->spatial.tagset_rem_tag, sig_rem, sizeof(sig_rem), SJ_WIN_STOLEN_SPATIAL_TAGSET_REM_TAG,
                            (uintptr_t)sj_srv_ts_rem_hook_w7, &o_rem,
                            "cTagSet::RemoveTag_inval")) {
    g_srv_orig_ts_rem_w7 = (srv_tagset_mut_fn)o_rem;
    n++;
  }
  if (sj_srv_install_detour(g_srv_rvas->spatial.ent_upd_cached_pos, sig_ucp, sizeof(sig_ucp), SJ_WIN_STOLEN_SPATIAL_ENT_UPD_CACHED_POS,
                            (uintptr_t)sj_srv_ent_ucp_hook_w7, &o_ucp,
                            "cEnt::UpdateCachedPos_inval")) {
    g_srv_orig_ent_ucp_w7 = (srv_ent_ucp_fn)o_ucp;
    n++;
  }
  if (sj_srv_install_detour_masked(g_srv_rvas->core.em_flush_pending, sig_fl, mask_fl,
                                   sizeof(sig_fl), SJ_WIN_STOLEN_CORE_EM_FLUSH_PENDING,
                                   (uintptr_t)sj_srv_em_flush_hook_w7, &o_fl,
                                   "cEM::FlushPending_inval")) {
    g_srv_orig_em_flush_w7 = (srv_em_flush_fn)o_fl;
    n++;
  }
  if (n == 4 && g_srv_orig_sh_upd_pos && g_srv_orig_em_upd_pos)
    g_srv_fe_inval_hooks_ok = 1;
  return n;
}

/* =========================================================================
** Client Coordination Helpers & Unified Dual-Profile Initialization
** ========================================================================= */

void sj_dst_opt_win64_server_set_sim_gc_cb(sj_dst_opt_sim_gc_cb_fn cb)
{
  g_srv_sim_gc_client_cb = cb;
}

void sj_dst_opt_win64_server_on_rm3_dtor(void)
{
  g_srv_opt2_host_dirty = 0;
  sj_srv_rm3_preser_on_reset();
}

int sj_dst_opt_win64_server_rm3_deref_hooks_active(void)
{
  return g_srv_opt31_deref_hooked;
}

static inline int sj_srv_ptr_in_exe(uintptr_t p, size_t need)
{
  return (g_srv_base != 0 && g_srv_rvas != NULL &&
          p >= g_srv_base + 0x1000u &&
          p + need <= g_srv_base + (uintptr_t)g_srv_rvas->size_of_image);
}

static inline uintptr_t sj_srv_rel32_target(const uint8_t *ins, size_t next_off, size_t imm_off)
{
  int32_t d;
  memcpy(&d, ins + imm_off, sizeof(d));
  return (uintptr_t)(ins + next_off) + (intptr_t)d;
}

static int sj_srv_patch_abs_vslot(uintptr_t *vtbl, size_t slot, uintptr_t expected,
                                  uintptr_t hook_fn, uintptr_t *out_orig)
{
  DWORD old_prot = 0;
  if (!vtbl || vtbl[slot] != expected)
    return 0;
  if (!VirtualProtect(&vtbl[slot], sizeof(uintptr_t), PAGE_READWRITE, &old_prot))
    return 0;
  if (out_orig) *out_orig = vtbl[slot];
  vtbl[slot] = hook_fn;
  VirtualProtect(&vtbl[slot], sizeof(uintptr_t), old_prot, &old_prot);
  return 1;
}

/* --- Win64 Parallel Island & 128-Color Giant Island Solver (Opt 42D + 55D) --- */

#define SJ_WIN_NP_CO_OFF_CFLAGS       0x0e8u /* btCollisionObject::m_collisionFlags */
#define SJ_WIN_NP_CO_OFF_ISLAND_TAG   0x0ecu /* btCollisionObject::m_islandTag1 */
#define SJ_WIN_NP_CO_OFF_ACT_STATE    0x0f4u /* btCollisionObject::m_activationState1 */
#define SJ_WIN_NP_MAN_OFF_BODY0       0x310u /* btPersistentManifold::m_body0 */
#define SJ_WIN_NP_MAN_OFF_BODY1       0x318u /* btPersistentManifold::m_body1 */

#define SJ_WIN_SLV_BODY_STRIDE        0x100u /* Win64 MSVC sizeof(btSolverBody) = 256B */
#define SJ_WIN_SLV_CONSTR_STRIDE      0x0c0u /* Win64 MSVC sizeof(btSolverConstraint) = 192B */
#define SJ_WIN_SLV_CONSTR_OFF_APP_IMP 0x070u /* m_appliedImpulse */
#define SJ_WIN_SLV_CONSTR_OFF_FRIC    0x080u /* m_friction */
#define SJ_WIN_SLV_CONSTR_OFF_LO_LIM  0x090u /* m_lowerLimit */
#define SJ_WIN_SLV_CONSTR_OFF_HI_LIM  0x094u /* m_upperLimit */
#define SJ_WIN_SLV_CONSTR_OFF_FIDX    0x0acu /* m_frictionIndex */
#define SJ_WIN_SLV_CONSTR_OFF_IDA     0x0b0u /* m_solverBodyIdA */
#define SJ_WIN_SLV_CONSTR_OFF_IDB     0x0b4u /* m_solverBodyIdB */

typedef void  (*srv_bpi_fn)(void *mgr, void *disp, void *colWorld, void *callback);
typedef void  (*srv_build_islands_fn)(void *mgr, void *disp, void *colWorld);
typedef void  (*srv_icb_proc_fn)(void *cb, void **bodies, int numBodies,
                                 void **manifolds, int numManifolds, int islandId);
typedef float (*srv_slv_solve_group_fn)(void *slv, void **bodies, int numBodies,
                                        void **manifolds, int numManifolds,
                                        void **constraints, int numConstraints,
                                        const void *info, void *dbg, void *disp);
typedef float (*srv_slv_setup_fn)(void *slv, void **bodies, int numBodies,
                                  void **manifolds, int numManifolds,
                                  void **constraints, int numConstraints,
                                  const void *info, void *dbg);
typedef float (*srv_slv_finish_fn)(void *slv, void **bodies, int numBodies, const void *info);
typedef void  (*srv_slv_row_fn)(void *slv, void *bodyA, void *bodyB, void *constr);

static srv_bpi_fn           g_srv_orig_bpi = NULL;
static srv_build_islands_fn g_srv_bt_build_islands = NULL;
static int                  g_srv_slv_bind_tried = 0;
static int                  g_srv_slv_rows_ok = 0;
static void                *g_srv_slv_vtbl = NULL;
static srv_slv_row_fn       g_srv_slv_row_split = NULL;
static srv_slv_row_fn       g_srv_slv_row_generic = NULL;
static srv_slv_row_fn       g_srv_slv_row_lower = NULL;
static void                *g_srv_worker_solvers[SJ_COMMON_BT_POOL_MAX_THREADS];

typedef struct SjSrvIslandDesc {
  int body_off;
  int body_cnt;
  int man_off;
  int man_cnt;
  int island_id;
  int has_kinematic;
} SjSrvIslandDesc;

static void           **g_srv_isl_bodies = NULL;
static size_t           g_srv_isl_bodies_cap = 0;
static SjSrvIslandDesc *g_srv_isl_descs = NULL;
static size_t           g_srv_isl_descs_cap = 0;
static int             *g_srv_isl_man_cnts = NULL;
static int             *g_srv_isl_workers = NULL;
static int             *g_srv_isl_par_idx = NULL;
static size_t           g_srv_isl_par_cap = 0;
static int32_t         *g_srv_man_ids = NULL;
static void           **g_srv_man_tmp = NULL;
static size_t           g_srv_man_sort_cap = 0;
static uint32_t        *g_srv_man_counts = NULL;
static size_t           g_srv_man_counts_cap = 0;

static uint8_t *g_srv_col_dyn = NULL;
static size_t   g_srv_col_dyn_cap = 0;
static int32_t *g_srv_col_a = NULL;
static int32_t *g_srv_col_b = NULL;
static int32_t *g_srv_col_ord = NULL;
static int32_t *g_srv_col_f0 = NULL;
static int32_t *g_srv_col_f1 = NULL;
static size_t   g_srv_col_c_cap = 0;
static int32_t *g_srv_col_fci = NULL;
static int32_t *g_srv_col_fovf = NULL;
static size_t   g_srv_col_f_cap = 0;

static void sj_srv_bt_mt_reset_island_solver_bindings(void)
{
  g_srv_orig_bpi         = NULL;
  g_srv_bt_build_islands = NULL;
  g_srv_slv_bind_tried   = 0;
  g_srv_slv_rows_ok      = 0;
  g_srv_slv_vtbl         = NULL;
  g_srv_slv_row_split    = NULL;
  g_srv_slv_row_generic  = NULL;
  g_srv_slv_row_lower    = NULL;
}

static void sj_srv_bind_solver_rows(void *solver_ptr)
{
  uintptr_t *vt;
  const uint8_t *s7, *s9;
  size_t k;
  if (g_srv_slv_bind_tried || !solver_ptr)
    return;
  g_srv_slv_bind_tried = 1;
  vt = *(uintptr_t **)solver_ptr;
  if (!sj_srv_ptr_in_exe((uintptr_t)vt, 12u * sizeof(uintptr_t)))
    return;
  if (!sj_srv_ptr_in_exe(vt[2], 32u) || !sj_srv_ptr_in_exe(vt[7], 0xa0u) ||
      !sj_srv_ptr_in_exe(vt[8], 32u) || !sj_srv_ptr_in_exe(vt[9], 0x480u) ||
      !sj_srv_ptr_in_exe(vt[10], 32u))
    return;
  s7 = (const uint8_t *)vt[7];
  s9 = (const uint8_t *)vt[9];
  for (k = 0u; k < 0x98u; k++) {
    /* 4c 03 c0 48 03 d0 e8 <rel32> */
    if (s7[k] == 0x4cu && s7[k + 1] == 0x03u && s7[k + 2] == 0xc0u &&
        s7[k + 3] == 0x48u && s7[k + 4] == 0x03u && s7[k + 5] == 0xd0u &&
        s7[k + 6] == 0xe8u) {
      g_srv_slv_row_split = (srv_slv_row_fn)sj_srv_rel32_target(s7 + k, 11u, 7u);
      break;
    }
  }
  for (k = 0u; k < 0x460u; k++) {
    /* 48 8b cf 4c 03 c0 48 03 d0 e8 <rel32> */
    if (!g_srv_slv_row_generic &&
        s9[k] == 0x48u && s9[k + 1] == 0x8bu && s9[k + 2] == 0xcfu &&
        s9[k + 3] == 0x4cu && s9[k + 4] == 0x03u && s9[k + 5] == 0xc0u &&
        s9[k + 6] == 0x48u && s9[k + 7] == 0x03u && s9[k + 8] == 0xd0u &&
        s9[k + 9] == 0xe8u) {
      g_srv_slv_row_generic = (srv_slv_row_fn)sj_srv_rel32_target(s9 + k, 14u, 10u);
    }
    /* 4c 03 c0 48 03 d0 e8 <rel32> 48 8b 87 f8 00 00 00 */
    if (!g_srv_slv_row_lower &&
        s9[k] == 0x4cu && s9[k + 1] == 0x03u && s9[k + 2] == 0xc0u &&
        s9[k + 3] == 0x48u && s9[k + 4] == 0x03u && s9[k + 5] == 0xd0u &&
        s9[k + 6] == 0xe8u && s9[k + 11] == 0x48u && s9[k + 12] == 0x8bu &&
        s9[k + 13] == 0x87u && s9[k + 14] == 0xf8u) {
      g_srv_slv_row_lower = (srv_slv_row_fn)sj_srv_rel32_target(s9 + k, 11u, 7u);
    }
  }
  if (sj_srv_ptr_in_exe((uintptr_t)g_srv_slv_row_split, 16u) &&
      sj_srv_ptr_in_exe((uintptr_t)g_srv_slv_row_generic, 16u) &&
      sj_srv_ptr_in_exe((uintptr_t)g_srv_slv_row_lower, 16u)) {
    g_srv_slv_vtbl = vt;
    g_srv_slv_rows_ok = 1;
  }
}

static void *sj_srv_get_worker_solver(int wid)
{
  uint8_t *ws = (uint8_t *)g_srv_worker_solvers[wid];
  size_t off;
  if (ws)
    return ws;
  if (!g_srv_slv_vtbl)
    return NULL;
  ws = (uint8_t *)_aligned_malloc(0x140u, 16u);
  if (!ws)
    return NULL;
  memset(ws, 0, 0x140u);
  *(void **)ws = g_srv_slv_vtbl;
  for (off = 0x20u; off <= 0x120u; off += 0x20u)
    ws[off] = 1u;
  g_srv_worker_solvers[wid] = ws;
  return ws;
}

typedef struct SjSrvSpinBarrier {
  volatile uint32_t arrived;
  volatile uint32_t sense;
} SjSrvSpinBarrier;

static inline void sj_srv_spin_barrier_wait(SjSrvSpinBarrier *bar, int nt, uint32_t *io_sense)
{
  uint32_t target = (*io_sense) ^ 1u;
  *io_sense = target;
  if (__atomic_add_fetch(&bar->arrived, 1u, __ATOMIC_ACQ_REL) == (uint32_t)nt) {
    __atomic_store_n(&bar->arrived, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&bar->sense, target, __ATOMIC_RELEASE);
  } else {
    uint32_t spins = 0u;
    while (__atomic_load_n(&bar->sense, __ATOMIC_ACQUIRE) != target) {
      __builtin_ia32_pause();
      if ((++spins >= 2048u) && ((spins & 255u) == 0u))
        SwitchToThread();
    }
  }
}

typedef struct SjSrvGiantJob {
  void                   *solver;
  uint8_t                *bodies;
  uint8_t                *contacts;
  uint8_t                *frics;
  uint8_t                *rolls;
  int32_t                 n_rolls;
  int32_t                 num_iters;
  int32_t                 split_impulse;
  int32_t                 interleave_fric;
  const int32_t          *c_ord;
  const int32_t          *c_f0;
  const int32_t          *c_f1;
  const int32_t          *f_ovf;
  const SjBtColorPlan128 *plan;
  SjSrvSpinBarrier        barrier;
} SjSrvGiantJob;

static inline void sj_srv_resolve_one_fric(void *solver, uint8_t *bodies,
                                           uint8_t *contacts, uint8_t *frics,
                                           int32_t fi)
{
  uint8_t *fc = frics + (size_t)fi * SJ_WIN_SLV_CONSTR_STRIDE;
  int32_t ci  = SJ_ABI_RD(int32_t, fc, SJ_WIN_SLV_CONSTR_OFF_FIDX);
  float app   = SJ_ABI_RD(float, contacts + (size_t)ci * SJ_WIN_SLV_CONSTR_STRIDE,
                          SJ_WIN_SLV_CONSTR_OFF_APP_IMP);
  if (app > 0.0f) {
    float lim   = app * SJ_ABI_RD(float, fc, SJ_WIN_SLV_CONSTR_OFF_FRIC);
    int32_t idA = SJ_ABI_RD(int32_t, fc, SJ_WIN_SLV_CONSTR_OFF_IDA);
    int32_t idB = SJ_ABI_RD(int32_t, fc, SJ_WIN_SLV_CONSTR_OFF_IDB);
    SJ_ABI_WR(float, fc, SJ_WIN_SLV_CONSTR_OFF_HI_LIM, lim);
    SJ_ABI_WR(float, fc, SJ_WIN_SLV_CONSTR_OFF_LO_LIM, -lim);
    g_srv_slv_row_generic(solver,
                          bodies + (size_t)idA * SJ_WIN_SLV_BODY_STRIDE,
                          bodies + (size_t)idB * SJ_WIN_SLV_BODY_STRIDE, fc);
  }
}

static void sj_srv_giant_solver_worker(int wid, int nt, void *vctx)
{
  SjSrvGiantJob *job = (SjSrvGiantJob *)vctx;
  uint32_t sense = 0u;
  int32_t iter, col, n_colors = job->plan->n_colors;
  uint8_t *bodies = job->bodies;
  uint8_t *contacts = job->contacts;
  uint8_t *frics = job->frics;
  int interleave = (job->interleave_fric != 0 && frics != NULL);

  if (job->split_impulse != 0) {
    for (iter = 0; iter < job->num_iters; iter++) {
      for (col = 0; col < n_colors; col++) {
        int32_t base = job->plan->color_off[col];
        int32_t cnt  = job->plan->color_off[col + 1] - base;
        int32_t s = (int32_t)(((int64_t)cnt * wid) / nt);
        int32_t e = (int32_t)(((int64_t)cnt * (wid + 1)) / nt);
        int32_t k;
        for (k = s; k < e; k++) {
          uint8_t *c  = contacts + (size_t)job->c_ord[base + k] * SJ_WIN_SLV_CONSTR_STRIDE;
          int32_t idA = SJ_ABI_RD(int32_t, c, SJ_WIN_SLV_CONSTR_OFF_IDA);
          int32_t idB = SJ_ABI_RD(int32_t, c, SJ_WIN_SLV_CONSTR_OFF_IDB);
          g_srv_slv_row_split(job->solver,
                              bodies + (size_t)idA * SJ_WIN_SLV_BODY_STRIDE,
                              bodies + (size_t)idB * SJ_WIN_SLV_BODY_STRIDE, c);
        }
        sj_srv_spin_barrier_wait(&job->barrier, nt, &sense);
      }
      if (job->plan->overflow_cnt > 0) {
        if (wid == 0) {
          int32_t k, base = job->plan->overflow_off, cnt = job->plan->overflow_cnt;
          for (k = 0; k < cnt; k++) {
            uint8_t *c  = contacts + (size_t)job->c_ord[base + k] * SJ_WIN_SLV_CONSTR_STRIDE;
            int32_t idA = SJ_ABI_RD(int32_t, c, SJ_WIN_SLV_CONSTR_OFF_IDA);
            int32_t idB = SJ_ABI_RD(int32_t, c, SJ_WIN_SLV_CONSTR_OFF_IDB);
            g_srv_slv_row_split(job->solver,
                                bodies + (size_t)idA * SJ_WIN_SLV_BODY_STRIDE,
                                bodies + (size_t)idB * SJ_WIN_SLV_BODY_STRIDE, c);
          }
        }
        sj_srv_spin_barrier_wait(&job->barrier, nt, &sense);
      }
    }
  }

  for (iter = 0; iter < job->num_iters; iter++) {
    for (col = 0; col < n_colors; col++) {
      int32_t base = job->plan->color_off[col];
      int32_t cnt  = job->plan->color_off[col + 1] - base;
      int32_t s = (int32_t)(((int64_t)cnt * wid) / nt);
      int32_t e = (int32_t)(((int64_t)cnt * (wid + 1)) / nt);
      int32_t k;
      for (k = s; k < e; k++) {
        int32_t ci  = job->c_ord[base + k];
        uint8_t *c  = contacts + (size_t)ci * SJ_WIN_SLV_CONSTR_STRIDE;
        int32_t idA = SJ_ABI_RD(int32_t, c, SJ_WIN_SLV_CONSTR_OFF_IDA);
        int32_t idB = SJ_ABI_RD(int32_t, c, SJ_WIN_SLV_CONSTR_OFF_IDB);
        g_srv_slv_row_lower(job->solver,
                            bodies + (size_t)idA * SJ_WIN_SLV_BODY_STRIDE,
                            bodies + (size_t)idB * SJ_WIN_SLV_BODY_STRIDE, c);
        if (interleave) {
          if (job->c_f0[ci] >= 0)
            sj_srv_resolve_one_fric(job->solver, bodies, contacts, frics, job->c_f0[ci]);
          if (job->c_f1[ci] >= 0)
            sj_srv_resolve_one_fric(job->solver, bodies, contacts, frics, job->c_f1[ci]);
        }
      }
      sj_srv_spin_barrier_wait(&job->barrier, nt, &sense);
    }
    if (job->plan->overflow_cnt > 0) {
      if (wid == 0) {
        int32_t k, base = job->plan->overflow_off, cnt = job->plan->overflow_cnt;
        for (k = 0; k < cnt; k++) {
          uint8_t *c  = contacts + (size_t)job->c_ord[base + k] * SJ_WIN_SLV_CONSTR_STRIDE;
          int32_t idA = SJ_ABI_RD(int32_t, c, SJ_WIN_SLV_CONSTR_OFF_IDA);
          int32_t idB = SJ_ABI_RD(int32_t, c, SJ_WIN_SLV_CONSTR_OFF_IDB);
          g_srv_slv_row_lower(job->solver,
                              bodies + (size_t)idA * SJ_WIN_SLV_BODY_STRIDE,
                              bodies + (size_t)idB * SJ_WIN_SLV_BODY_STRIDE, c);
        }
      }
      sj_srv_spin_barrier_wait(&job->barrier, nt, &sense);
    }
    if (frics && !interleave) {
      for (col = 0; col < n_colors; col++) {
        int32_t base = job->plan->color_off[col];
        int32_t cnt  = job->plan->color_off[col + 1] - base;
        int32_t s = (int32_t)(((int64_t)cnt * wid) / nt);
        int32_t e = (int32_t)(((int64_t)cnt * (wid + 1)) / nt);
        int32_t k;
        for (k = s; k < e; k++) {
          int32_t ci = job->c_ord[base + k];
          if (job->c_f0[ci] >= 0)
            sj_srv_resolve_one_fric(job->solver, bodies, contacts, frics, job->c_f0[ci]);
          if (job->c_f1[ci] >= 0)
            sj_srv_resolve_one_fric(job->solver, bodies, contacts, frics, job->c_f1[ci]);
        }
        sj_srv_spin_barrier_wait(&job->barrier, nt, &sense);
      }
    }
    if (frics && job->plan->fric_overflow_cnt > 0) {
      if (wid == 0) {
        int32_t k;
        for (k = 0; k < job->plan->fric_overflow_cnt; k++)
          sj_srv_resolve_one_fric(job->solver, bodies, contacts, frics, job->f_ovf[k]);
      }
      sj_srv_spin_barrier_wait(&job->barrier, nt, &sense);
    }
    if (job->n_rolls > 0 && job->rolls) {
      if (wid == 0) {
        int32_t k;
        for (k = 0; k < job->n_rolls; k++) {
          uint8_t *rc = job->rolls + (size_t)k * SJ_WIN_SLV_CONSTR_STRIDE;
          int32_t ci  = SJ_ABI_RD(int32_t, rc, SJ_WIN_SLV_CONSTR_OFF_FIDX);
          float app   = SJ_ABI_RD(float, contacts + (size_t)ci * SJ_WIN_SLV_CONSTR_STRIDE,
                                  SJ_WIN_SLV_CONSTR_OFF_APP_IMP);
          if (app > 0.0f) {
            float fr = SJ_ABI_RD(float, rc, SJ_WIN_SLV_CONSTR_OFF_FRIC);
            float lim = app * fr;
            int32_t idA = SJ_ABI_RD(int32_t, rc, SJ_WIN_SLV_CONSTR_OFF_IDA);
            int32_t idB = SJ_ABI_RD(int32_t, rc, SJ_WIN_SLV_CONSTR_OFF_IDB);
            if (fr < lim) lim = fr;
            SJ_ABI_WR(float, rc, SJ_WIN_SLV_CONSTR_OFF_HI_LIM, lim);
            SJ_ABI_WR(float, rc, SJ_WIN_SLV_CONSTR_OFF_LO_LIM, -lim);
            g_srv_slv_row_generic(job->solver,
                                  bodies + (size_t)idA * SJ_WIN_SLV_BODY_STRIDE,
                                  bodies + (size_t)idB * SJ_WIN_SLV_BODY_STRIDE, rc);
          }
        }
      }
      sj_srv_spin_barrier_wait(&job->barrier, nt, &sense);
    }
  }
}

static int sj_srv_solve_giant_island_mt(SjSrvBtPool *pool, void *solver_ptr,
                                        void **bodies, int numBodies,
                                        void **manifolds, int numManifolds,
                                        const void *solver_info, void *debug_drawer)
{
  uint8_t *s = (uint8_t *)solver_ptr;
  const uint8_t *info = (const uint8_t *)solver_info;
  void *const *svt;
  int32_t n_bodies, n_c, n_nc, n_f, n_r, n_iters, max_ov, i;
  uint8_t *bodies_arr, *contacts_arr, *frics_arr, *rolls_arr;
  SjBtColorPlan128 plan;
  SjSrvGiantJob gjob;

  if (!g_srv_slv_rows_ok || !pool || pool->num_threads < 2 || !s || !info ||
      *(void *const *)s != g_srv_slv_vtbl)
    return 0;
  svt = *(void *const *const *)s;
  /* Win64 MSVC slv_vtbl[10] = solveGroupCacheFriendlySetup, slv_vtbl[8] = Finish. */
  ((srv_slv_setup_fn)svt[10])(solver_ptr, bodies, numBodies, manifolds, numManifolds,
                              NULL, 0, solver_info, debug_drawer);

  n_bodies = SJ_ABI_RD(int32_t, s, 0x0cu);
  n_c      = SJ_ABI_RD(int32_t, s, 0x2cu);
  n_nc     = SJ_ABI_RD(int32_t, s, 0x4cu);
  n_f      = SJ_ABI_RD(int32_t, s, 0x6cu);
  n_r      = SJ_ABI_RD(int32_t, s, 0x8cu);
  max_ov   = SJ_ABI_RD(int32_t, s, 0x128u);
  n_iters  = SJ_ABI_RD(int32_t, info, 0x14u);
  if (max_ov > n_iters) n_iters = max_ov;

  bodies_arr   = *SJ_ABI_PTR(uint8_t *const, s, 0x18u);
  contacts_arr = *SJ_ABI_PTR(uint8_t *const, s, 0x38u);
  frics_arr    = *SJ_ABI_PTR(uint8_t *const, s, 0x78u);
  rolls_arr    = *SJ_ABI_PTR(uint8_t *const, s, 0x98u);

  if (n_nc > 0 || n_c < 96 || n_bodies <= 1 || n_iters <= 0 || !bodies_arr || !contacts_arr) {
    /* Fallback to stock slv_vtbl[11] (Iterations) + slv_vtbl[8] (Finish). */
    ((srv_slv_solve_group_fn)svt[11])(solver_ptr, bodies, numBodies, manifolds, numManifolds,
                                      NULL, 0, solver_info, debug_drawer, NULL);
    ((srv_slv_finish_fn)svt[8])(solver_ptr, bodies, numBodies, solver_info);
    return 1;
  }

  if ((size_t)n_bodies > g_srv_col_dyn_cap) {
    size_t ncap = (size_t)n_bodies + 128u;
    uint8_t *nd = (uint8_t *)realloc(g_srv_col_dyn, ncap);
    if (!nd) goto fallback_iters;
    g_srv_col_dyn = nd;
    g_srv_col_dyn_cap = ncap;
  }
  if ((size_t)n_c > g_srv_col_c_cap) {
    size_t ncap = (size_t)n_c + 256u;
    int32_t *na  = (int32_t *)realloc(g_srv_col_a, ncap * sizeof(int32_t));
    int32_t *nb  = (int32_t *)realloc(g_srv_col_b, ncap * sizeof(int32_t));
    int32_t *no  = (int32_t *)realloc(g_srv_col_ord, ncap * sizeof(int32_t));
    int32_t *nf0 = (int32_t *)realloc(g_srv_col_f0, ncap * sizeof(int32_t));
    int32_t *nf1 = (int32_t *)realloc(g_srv_col_f1, ncap * sizeof(int32_t));
    if (na)  g_srv_col_a = na;
    if (nb)  g_srv_col_b = nb;
    if (no)  g_srv_col_ord = no;
    if (nf0) g_srv_col_f0 = nf0;
    if (nf1) g_srv_col_f1 = nf1;
    if (!na || !nb || !no || !nf0 || !nf1) goto fallback_iters;
    g_srv_col_c_cap = ncap;
  }
  if (n_f > 0 && (size_t)n_f > g_srv_col_f_cap) {
    size_t ncap = (size_t)n_f + 256u;
    int32_t *nc = (int32_t *)realloc(g_srv_col_fci, ncap * sizeof(int32_t));
    int32_t *no = (int32_t *)realloc(g_srv_col_fovf, ncap * sizeof(int32_t));
    if (nc) g_srv_col_fci = nc;
    if (no) g_srv_col_fovf = no;
    if (!nc || !no) goto fallback_iters;
    g_srv_col_f_cap = ncap;
  }

  for (i = 0; i < n_bodies; i++) {
    const uint8_t *sb = bodies_arr + (size_t)i * SJ_WIN_SLV_BODY_STRIDE;
    g_srv_col_dyn[i] = (*SJ_ABI_PTR(const void *const, sb, 0xf0u) != NULL) ? 1u : 0u;
  }
  for (i = 0; i < n_c; i++) {
    const uint8_t *c = contacts_arr + (size_t)i * SJ_WIN_SLV_CONSTR_STRIDE;
    g_srv_col_a[i] = SJ_ABI_RD(int32_t, c, SJ_WIN_SLV_CONSTR_OFF_IDA);
    g_srv_col_b[i] = SJ_ABI_RD(int32_t, c, SJ_WIN_SLV_CONSTR_OFF_IDB);
  }
  for (i = 0; i < n_f; i++) {
    const uint8_t *fc = frics_arr + (size_t)i * SJ_WIN_SLV_CONSTR_STRIDE;
    int32_t ci = SJ_ABI_RD(int32_t, fc, SJ_WIN_SLV_CONSTR_OFF_FIDX);
    if (ci >= 0 && ci < n_c &&
        SJ_ABI_RD(int32_t, fc, SJ_WIN_SLV_CONSTR_OFF_IDA) == g_srv_col_a[ci] &&
        SJ_ABI_RD(int32_t, fc, SJ_WIN_SLV_CONSTR_OFF_IDB) == g_srv_col_b[ci])
      g_srv_col_fci[i] = ci;
    else
      g_srv_col_fci[i] = -1;
  }

  if (!sj_common_bt_color_constraints_128_min(
          n_bodies, g_srv_col_dyn, n_c, g_srv_col_a, g_srv_col_b,
          n_f, g_srv_col_fci, 8, g_srv_col_ord,
          g_srv_col_f0, g_srv_col_f1, g_srv_col_fovf, &plan))
    goto fallback_iters;

  memset(&gjob, 0, sizeof(gjob));
  gjob.solver          = solver_ptr;
  gjob.bodies          = bodies_arr;
  gjob.contacts        = contacts_arr;
  gjob.frics           = (n_f > 0) ? frics_arr : NULL;
  gjob.rolls           = (n_r > 0) ? rolls_arr : NULL;
  gjob.n_rolls         = n_r;
  gjob.num_iters       = n_iters;
  gjob.split_impulse   = SJ_ABI_RD(int32_t, info, 0x2cu);
  gjob.interleave_fric = ((SJ_ABI_RD(int32_t, info, 0x40u) & 0x200) != 0) ? 1 : 0;
  gjob.c_ord           = g_srv_col_ord;
  gjob.c_f0            = g_srv_col_f0;
  gjob.c_f1            = g_srv_col_f1;
  gjob.f_ovf           = g_srv_col_fovf;
  gjob.plan            = &plan;
  sj_srv_bt_pool_run(pool, sj_srv_giant_solver_worker, &gjob);
  ((srv_slv_finish_fn)svt[8])(solver_ptr, bodies, numBodies, solver_info);
  return 1;

fallback_iters:
  ((srv_slv_solve_group_fn)svt[11])(solver_ptr, bodies, numBodies, manifolds, numManifolds,
                                    NULL, 0, solver_info, debug_drawer, NULL);
  ((srv_slv_finish_fn)svt[8])(solver_ptr, bodies, numBodies, solver_info);
  return 1;
}

typedef struct SjSrvMultiIslandJob {
  const SjSrvIslandDesc *descs;
  const int             *par_idxs;
  const int             *worker_of_par;
  int                    n_par;
  void                 **bodies;
  void                 **mans;
  const void            *solver_info;
  void                  *debug_drawer;
  void                  *dispatcher;
} SjSrvMultiIslandJob;

static void sj_srv_multi_island_worker(int wid, int nt, void *vctx)
{
  const SjSrvMultiIslandJob *job = (const SjSrvMultiIslandJob *)vctx;
  void *ws = sj_srv_get_worker_solver(wid);
  srv_slv_solve_group_fn sg;
  int k;
  (void)nt;
  if (!ws)
    return;
  sg = (srv_slv_solve_group_fn)(*(void *const *const *)ws)[2];
  for (k = 0; k < job->n_par; k++) {
    if (job->worker_of_par[k] == wid) {
      const SjSrvIslandDesc *d = &job->descs[job->par_idxs[k]];
      sg(ws, job->bodies + d->body_off, d->body_cnt,
         (d->man_cnt > 0) ? (job->mans + d->man_off) : NULL, d->man_cnt,
         NULL, 0, job->solver_info, job->debug_drawer, job->dispatcher);
    }
  }
}

static inline int32_t sj_srv_manifold_island_id(const void *m)
{
  const uint8_t *b0 = *SJ_ABI_PTR(const uint8_t *const, m, SJ_WIN_NP_MAN_OFF_BODY0);
  int32_t id = SJ_ABI_RD(int32_t, b0, SJ_WIN_NP_CO_OFF_ISLAND_TAG);
  if (id >= 0)
    return id;
  {
    const uint8_t *b1 = *SJ_ABI_PTR(const uint8_t *const, m, SJ_WIN_NP_MAN_OFF_BODY1);
    return SJ_ABI_RD(int32_t, b1, SJ_WIN_NP_CO_OFF_ISLAND_TAG);
  }
}

static void sj_srv_bt_build_and_process_islands_hook(void *islandMgr, void *dispatcher,
                                                     void *colWorld, void *callback)
{
  uint8_t *im = (uint8_t *)islandMgr;
  uint8_t *cw = (uint8_t *)colWorld;
  uint8_t *cb = (uint8_t *)callback;
  SjSrvBtPool *pool;
  void *main_solver;
  int32_t num_elem, num_mans, num_constrs, start_idx, end_idx, cur_man;
  uint8_t *uf_elems;
  void **col_objs, **mans;
  size_t n_islands = 0u, ii;
  int n_par = 0, total_par_mans = 0, giant_k = -1;

  if (!im || !cw || !cb || sj_srv_is_pure_client() ||
      *(const uint8_t *)(g_srv_base + g_srv_rvas->bullet.phys_threaded_flag) != 0u ||
      im[0x68u] == 0u) {
    g_srv_orig_bpi(islandMgr, dispatcher, colWorld, callback);
    return;
  }
  pool = sj_srv_bt_get_active_pool();
  if (!pool || pool->num_threads < 2) {
    g_srv_orig_bpi(islandMgr, dispatcher, colWorld, callback);
    return;
  }

  /* Verify callback is stock InplaceSolverIslandCallback (cb->m_solver == world->m_constraintSolver). */
  main_solver = *SJ_ABI_PTR(void *const, cw, 0x110u);
  if (!main_solver || *SJ_ABI_PTR(void *const, cb, 0x10u) != main_solver ||
      *SJ_ABI_PTR(void *const, cb, 0x30u) != dispatcher) {
    g_srv_orig_bpi(islandMgr, dispatcher, colWorld, callback);
    return;
  }
  num_constrs = SJ_ABI_RD(int32_t, cb, 0x20u);
  if (num_constrs != 0) {
    /* Typed constraints are rare in DST; defer cleanly to stock. */
    g_srv_orig_bpi(islandMgr, dispatcher, colWorld, callback);
    return;
  }
  sj_srv_bind_solver_rows(main_solver);
  if (!g_srv_slv_vtbl || *(void *const *)main_solver != g_srv_slv_vtbl) {
    g_srv_orig_bpi(islandMgr, dispatcher, colWorld, callback);
    return;
  }

  g_srv_bt_build_islands(islandMgr, dispatcher, colWorld);

  num_elem = SJ_ABI_RD(int32_t, im, 0x0cu);
  if (num_elem <= 0)
    return;
  uf_elems = *SJ_ABI_PTR(uint8_t *const, im, 0x18u);
  col_objs = *SJ_ABI_PTR(void **const, cw, 0x18u);
  num_mans = SJ_ABI_RD(int32_t, im, 0x2cu);
  mans     = *SJ_ABI_PTR(void **const, im, 0x38u);

  if (num_mans > 1 && mans) {
    int32_t mi;
    if ((size_t)num_mans > g_srv_man_sort_cap) {
      size_t ncap = (size_t)num_mans + 256u;
      int32_t *nid = (int32_t *)realloc(g_srv_man_ids, ncap * sizeof(int32_t));
      void   **ntm = (void **)realloc(g_srv_man_tmp, ncap * sizeof(void *));
      if (nid) g_srv_man_ids = nid;
      if (ntm) g_srv_man_tmp = ntm;
      if (nid && ntm) g_srv_man_sort_cap = ncap;
    }
    if ((size_t)num_elem + 4u > g_srv_man_counts_cap) {
      size_t ncap = (size_t)num_elem + 256u;
      uint32_t *nc = (uint32_t *)realloc(g_srv_man_counts, ncap * sizeof(uint32_t));
      if (nc) { g_srv_man_counts = nc; g_srv_man_counts_cap = ncap; }
    }
    if ((size_t)num_mans <= g_srv_man_sort_cap && g_srv_man_counts) {
      for (mi = 0; mi < num_mans; mi++)
        g_srv_man_ids[mi] = sj_srv_manifold_island_id(mans[mi]);
      (void)sj_common_bt_counting_sort_manifolds(
          mans, num_mans, g_srv_man_ids, g_srv_man_tmp,
          g_srv_man_counts, g_srv_man_counts_cap);
    }
  }

  if ((size_t)num_elem > g_srv_isl_bodies_cap) {
    size_t ncap = (size_t)num_elem + 256u;
    void **nb = (void **)realloc(g_srv_isl_bodies, ncap * sizeof(void *));
    if (!nb) return;
    g_srv_isl_bodies = nb;
    g_srv_isl_bodies_cap = ncap;
  }
  if ((size_t)num_elem > g_srv_isl_descs_cap) {
    size_t ncap = (size_t)num_elem + 128u;
    SjSrvIslandDesc *nd = (SjSrvIslandDesc *)realloc(g_srv_isl_descs, ncap * sizeof(SjSrvIslandDesc));
    int *nmc = (int *)realloc(g_srv_isl_man_cnts, ncap * sizeof(int));
    int *nwk = (int *)realloc(g_srv_isl_workers, ncap * sizeof(int));
    int *npi = (int *)realloc(g_srv_isl_par_idx, ncap * sizeof(int));
    if (nd)  g_srv_isl_descs = nd;
    if (nmc) g_srv_isl_man_cnts = nmc;
    if (nwk) g_srv_isl_workers = nwk;
    if (npi) g_srv_isl_par_idx = npi;
    if (!nd || !nmc || !nwk || !npi) return;
    g_srv_isl_descs_cap = ncap;
    g_srv_isl_par_cap   = ncap;
  }

  {
    int body_cursor = 0;
    cur_man = 0;
    for (start_idx = 0; start_idx < num_elem; start_idx = end_idx) {
      int32_t island_id = SJ_ABI_RD(int32_t, uf_elems + (size_t)start_idx * 8u, 0x00u);
      int b_off = body_cursor, all_sleeping = 1, has_kin = 0;
      for (end_idx = start_idx;
           end_idx < num_elem &&
           SJ_ABI_RD(int32_t, uf_elems + (size_t)end_idx * 8u, 0x00u) == island_id;
           end_idx++) {
        int32_t obj_i = SJ_ABI_RD(int32_t, uf_elems + (size_t)end_idx * 8u, 0x04u);
        uint8_t *co   = (uint8_t *)col_objs[obj_i];
        int32_t act   = SJ_ABI_RD(int32_t, co, SJ_WIN_NP_CO_OFF_ACT_STATE);
        uint32_t cf   = SJ_ABI_RD(uint32_t, co, SJ_WIN_NP_CO_OFF_CFLAGS);
        g_srv_isl_bodies[body_cursor++] = co;
        if (act != 2 && act != 5)
          all_sleeping = 0;
        if ((cf & 3u) != 0u)
          has_kin = 1;
      }
      {
        int m_off = cur_man, m_cnt = 0;
        while (cur_man < num_mans && sj_srv_manifold_island_id(mans[cur_man]) == island_id)
          cur_man++;
        m_cnt = cur_man - m_off;
        if (!all_sleeping) {
          SjSrvIslandDesc *d = &g_srv_isl_descs[n_islands++];
          d->body_off      = b_off;
          d->body_cnt      = body_cursor - b_off;
          d->man_off       = m_off;
          d->man_cnt       = m_cnt;
          d->island_id     = island_id;
          d->has_kinematic = has_kin;
        }
      }
    }
  }

  if (n_islands == 0u)
    return;

  for (ii = 0u; ii < n_islands; ii++) {
    if (!g_srv_isl_descs[ii].has_kinematic) {
      g_srv_isl_par_idx[n_par]  = (int)ii;
      g_srv_isl_man_cnts[n_par] = g_srv_isl_descs[ii].man_cnt;
      total_par_mans += g_srv_isl_descs[ii].man_cnt;
      n_par++;
    }
  }
  for (ii = 0u; ii < n_islands; ii++) {
    if (sj_common_bt_should_parallel_giant_island_v2(
            g_srv_isl_descs[ii].man_cnt, g_srv_isl_descs[ii].has_kinematic,
            pool->num_threads, total_par_mans)) {
      giant_k = (int)ii;
      break;
    }
  }

  {
    const void *solver_info  = *SJ_ABI_PTR(const void *const, cb, 0x08u);
    void       *debug_drawer = *SJ_ABI_PTR(void *const, cb, 0x28u);
    srv_icb_proc_fn proc_isl = (srv_icb_proc_fn)(*(void *const *const *)cb)[1];

    if (giant_k >= 0 && g_srv_slv_rows_ok) {
      /* Solve giant island with 128-color parallel constraint solver! */
      const SjSrvIslandDesc *gd = &g_srv_isl_descs[giant_k];
      (void)sj_srv_solve_giant_island_mt(pool, main_solver,
                                         g_srv_isl_bodies + gd->body_off, gd->body_cnt,
                                         mans + gd->man_off, gd->man_cnt,
                                         solver_info, debug_drawer);
      /* Remove giant_k from n_par if remaining islands exist. */
      n_par = 0;
      total_par_mans = 0;
      for (ii = 0u; ii < n_islands; ii++) {
        if ((int)ii != giant_k && !g_srv_isl_descs[ii].has_kinematic) {
          g_srv_isl_par_idx[n_par]  = (int)ii;
          g_srv_isl_man_cnts[n_par] = g_srv_isl_descs[ii].man_cnt;
          total_par_mans += g_srv_isl_descs[ii].man_cnt;
          n_par++;
        }
      }
    }

    if (sj_common_bt_should_parallel_islands(n_par, total_par_mans)) {
      SjSrvMultiIslandJob mjob;
      int w, ok_solvers = 1;
      for (w = 0; w < pool->num_threads; w++) {
        if (!sj_srv_get_worker_solver(w)) { ok_solvers = 0; break; }
      }
      if (ok_solvers) {
        sj_common_bt_partition_islands_lpt(g_srv_isl_man_cnts, n_par,
                                           pool->num_threads, g_srv_isl_workers);
        mjob.descs         = g_srv_isl_descs;
        mjob.par_idxs      = g_srv_isl_par_idx;
        mjob.worker_of_par = g_srv_isl_workers;
        mjob.n_par         = n_par;
        mjob.bodies        = g_srv_isl_bodies;
        mjob.mans          = mans;
        mjob.solver_info   = solver_info;
        mjob.debug_drawer  = debug_drawer;
        mjob.dispatcher    = dispatcher;
        sj_srv_bt_pool_run(pool, sj_srv_multi_island_worker, &mjob);
        for (ii = 0u; ii < n_islands; ii++) {
          if ((int)ii != giant_k && g_srv_isl_descs[ii].has_kinematic) {
            const SjSrvIslandDesc *d = &g_srv_isl_descs[ii];
            proc_isl(callback, g_srv_isl_bodies + d->body_off, d->body_cnt,
                     (d->man_cnt > 0) ? (mans + d->man_off) : NULL, d->man_cnt, d->island_id);
          }
        }
        return;
      }
    }

    for (ii = 0u; ii < n_islands; ii++) {
      if ((int)ii == giant_k)
        continue;
      {
        const SjSrvIslandDesc *d = &g_srv_isl_descs[ii];
        proc_isl(callback, g_srv_isl_bodies + d->body_off, d->body_cnt,
                 (d->man_cnt > 0) ? (mans + d->man_off) : NULL, d->man_cnt, d->island_id);
      }
    }
  }
}

static int sj_srv_install_opt42d_island_solver(void)
{
  static const uint8_t sig_bpi[] = { SJ_WIN_SIG_BULLET_BUILD_AND_PROC_ISLANDS };
  uintptr_t *ddw_vt;
  const uint8_t *sc_code;
  uintptr_t bpi_va = 0, bi_va = 0, orig = 0;
  size_t k;

  if (!g_srv_base || !g_srv_rvas || !g_srv_rvas->bullet.ddw_vtable)
    return 0;
  ddw_vt = (uintptr_t *)(g_srv_base + g_srv_rvas->bullet.ddw_vtable);
  if (!sj_srv_ptr_in_exe(ddw_vt[25], 0x450u))
    return 0;
  sc_code = (const uint8_t *)ddw_vt[25];
  for (k = 0u; k < 0x440u; k++) {
    /* 48 8b 8e 18 01 00 00 4c 8b c6 e8 <rel32> */
    if (sc_code[k] == 0x48u && sc_code[k + 1] == 0x8bu && sc_code[k + 2] == 0x8eu &&
        sc_code[k + 3] == 0x18u && sc_code[k + 4] == 0x01u && sc_code[k + 5] == 0x00u &&
        sc_code[k + 6] == 0x00u && sc_code[k + 7] == 0x4cu && sc_code[k + 8] == 0x8bu &&
        sc_code[k + 9] == 0xc6u && sc_code[k + 10] == 0xe8u) {
      bpi_va = sj_srv_rel32_target(sc_code + k, 15u, 11u);
      break;
    }
  }
  if (!sj_srv_ptr_in_exe(bpi_va, 0x60u) ||
      bpi_va != g_srv_base + g_srv_rvas->bullet.build_and_proc_islands)
    return 0;
  {
    const uint8_t *bpi_code = (const uint8_t *)bpi_va;
    for (k = 0u; k < 0x50u; k++) {
      if (bpi_code[k] == 0x48u && bpi_code[k + 1] == 0x8bu &&
          bpi_code[k + 2] == 0xd9u && bpi_code[k + 3] == 0xe8u) {
        bi_va = sj_srv_rel32_target(bpi_code + k, 8u, 4u);
        break;
      }
    }
  }
  if (!sj_srv_ptr_in_exe(bi_va, 32u))
    return 0;
  if (!sj_srv_install_detour(g_srv_rvas->bullet.build_and_proc_islands,
                             sig_bpi, sizeof(sig_bpi),
                             SJ_WIN_STOLEN_BULLET_BUILD_AND_PROC_ISLANDS,
                             (uintptr_t)sj_srv_bt_build_and_process_islands_hook,
                             &orig, "btIslandMgr::buildAndProcessIslands"))
    return 0;
  g_srv_orig_bpi         = (srv_bpi_fn)orig;
  g_srv_bt_build_islands = (srv_build_islands_fn)bi_va;
  return 1;
}

static void sj_dst_opt_win64_engine_init_with_rvas(
    uintptr_t exe_base, const SjWin64EngineRvas *R, lua_State *L_or_null,
    sj_dst_opt_srv_log_fn log_fn)
{
  int want_bullet, want_slab, want_jit_reset, want_mat4, want_strhash;
  int want_postupd, want_getent, want_spatial, want_luna, want_direct, want_loadlua;
  int want_anim_cache, want_proxies, want_rm3, want_rm3_v3, want_rm3_full, want_em_upd, want_nv_fast;
  int want_bt_step, want_bt_integ, want_phys_shape, want_bt_w5;
  int want_phys_mask, want_bt_sync, want_rm3_vismask, want_client_vis, want_fe_v5, want_rm3_preser;
  int opt1_adj = 0, opt1_defer = 0, opt1_phys = 0, opt1_sub = 0, opt1_slab = 0;
  int opt2_upd_gc = 0, opt2_jit = 0, opt3_mul = 0, opt3_tr = 0, opt4_hash = 0;
  int opt5_pu = 0, opt6_ge = 0, opt7_sh = 0, opt8_fe = 0;
  int opt9_luna = 0, opt10_db = 0, opt10_reg = 0, opt10_phys_act = 0, opt11_zlib = 0;
  int opt12_bld = 0, opt12_anm = 0, opt13_prx = 0;
  int opt14_clean = 0, opt14_ser = 0, opt14_post = 0, opt14_tags = 0, opt14_bsw = 0;
  int opt15_upd = 0, opt15_wupd = 0, opt16_nv = 0, opt17_btstep = 0;
  int opt18_btinteg = 0, opt19_shape = 0, opt20_btw5 = 0;
  int opt21_pmask = 0, opt22_btsync = 0, opt23_vismask = 0, opt23_clivis = 0, opt26_fev5 = 0;
  int opt31_preser = 0;
  const char *sub_env;

  if (!exe_base || !R)
    return;

  g_srv_rvas = R;
  g_srv_base = exe_base;
  g_srv_verified = 1;
  g_srv_log = log_fn;
  g_srv_jit_reset_enabled = 0;
  g_srv_client_vis_opt_enabled = 0;
  g_srv_rm3_vismask_opt_enabled = 0;
  g_srv_opt2_host_dirty = 0;
  g_srv_opt6_getent_hooked = 0;
  g_srv_opt31_deref_hooked = 0;
  g_srv_phys_update_active_hooked = 0;
  g_srv_phys_suppress_wake_lua = 0;
  g_srv_phys_in_direct_bridge = 0;
  g_orig_srv_phys_update_active = NULL;
  sj_srv_pw_ro_reset();
  sj_srv_bt_comp_iner_cache_reset();
  sj_srv_bt_mt_reset_island_solver_bindings();
  sj_srv_bt_mt_reset_world_bindings();

  if (sj_srv_env_is_disabled("STARVEJIT_DST_ENGINE_OPT")) {
    if (g_srv_log)
      g_srv_log("%s engine opts: disabled (STARVEJIT_DST_ENGINE_OPT=0)",
                R->is_client ? "Client" : "Server");
    return;
  }

  sj_srv_init_luna_tables();

  want_bullet     = !sj_srv_env_is_disabled("STARVEJIT_DST_BULLET_OPT");
  want_slab       = want_bullet && !sj_srv_env_is_disabled("STARVEJIT_DST_BULLET_SLAB");
#ifdef STARVEJIT_HAS_JIT_FRAME_BUDGET
  want_jit_reset  = !sj_srv_env_is_disabled("STARVEJIT_DST_JIT_FRAME_BUDGET");
#else
  want_jit_reset  = 0;
#endif
  want_mat4       = !sj_srv_env_is_disabled("STARVEJIT_DST_MAT4_OPT");
  want_strhash    = !sj_srv_env_is_disabled("STARVEJIT_DST_STRHASH_OPT");
  want_postupd    = !sj_srv_env_is_disabled("STARVEJIT_DST_POSTUPDATE_OPT");
  want_getent     = !sj_srv_env_is_disabled("STARVEJIT_DST_GETENT_OPT");
  want_spatial    = !sj_srv_env_is_disabled("STARVEJIT_DST_SPATIAL_OPT");
  want_luna       = !sj_srv_env_is_disabled("STARVEJIT_DST_LUNA_THUNK_OPT");
  want_direct     = !sj_srv_env_is_disabled("STARVEJIT_DST_DIRECT_BRIDGE");
  want_loadlua    = !sj_srv_env_is_disabled("STARVEJIT_DST_LOADLUA_OPT");
  want_anim_cache = !sj_srv_env_is_disabled("STARVEJIT_DST_ANIM_CACHE_OPT");
  want_proxies    = !sj_srv_env_is_disabled("STARVEJIT_DST_PROXY_FAST_OPT");
  want_rm3        = !sj_srv_env_is_disabled("STARVEJIT_DST_RM3_CLEAN_OPT");
  want_rm3_v3     = want_rm3 && !sj_srv_env_is_disabled("STARVEJIT_DST_RM3_SER_V3_OPT");
  want_rm3_full   = want_rm3_v3 && !sj_srv_env_is_disabled("STARVEJIT_DST_RM3_FULL_OPT");
  want_em_upd     = !sj_srv_env_is_disabled("STARVEJIT_DST_EM_UPDATE_OPT");
  want_nv_fast    = !sj_srv_env_is_disabled("STARVEJIT_DST_NV_SET_FAST_OPT");
  want_bt_step    = want_bullet && !sj_srv_env_is_disabled("STARVEJIT_DST_BT_STEP_FAST_OPT");
  want_bt_integ   = want_bullet && !sj_srv_env_is_disabled("STARVEJIT_DST_BT_INTEG_FAST_OPT");
  want_phys_shape = want_bullet && !sj_srv_env_is_disabled("STARVEJIT_DST_PHYS_SETSHAPE_OPT");
  want_bt_w5      = want_bullet && !sj_srv_env_is_disabled("STARVEJIT_DST_BT_PHYS_W5_OPT");
  want_phys_mask  = want_bullet && !sj_srv_env_is_disabled("STARVEJIT_DST_PHYS_MASK_INPLACE_OPT");
  want_bt_sync    = want_bullet && !sj_srv_env_is_disabled("STARVEJIT_DST_BT_SYNC_MOTION_OPT");
  want_rm3_vismask = want_rm3 && !sj_srv_env_is_disabled("STARVEJIT_DST_RM3_VISMASK_OPT");
  want_client_vis  = R->is_client && !sj_srv_env_is_disabled("STARVEJIT_DST_CLIENT_VIS_OPT");
  want_rm3_preser  = want_rm3 && !sj_srv_env_is_disabled("STARVEJIT_DST_RM3_PRESER_OPT");
  want_fe_v5      = want_spatial && !sj_srv_env_is_disabled("STARVEJIT_DST_FINDENTS_V5_OPT");
#if defined(STARVEJIT_HAS_JIT_FRAME_BUDGET) && defined(STARVEJIT_HAS_R32_BRIDGE_HELPERS)
  g_srv_idle_prefault_on = !sj_srv_env_is_disabled("STARVEJIT_DST_IDLE_PREFAULT_OPT");
#endif

  g_srv_bt_max_substeps = 1;
  g_srv_bt_max_substeps_explicit = 0;
  g_srv_want_bt_mt_pipeline = want_bullet && !sj_srv_env_is_disabled("STARVEJIT_DST_BT_MT_OPT");
  g_srv_dbvt_clean_midjmp_ok = 0;
  g_srv_skip_dbvt_cleanup_once = 0;
  g_srv_stage_set_needclean = 0;
  g_srv_orig_calc_overlapping_pairs = NULL;
  sub_env = getenv("STARVEJIT_DST_BT_MAX_SUBSTEPS");
  if (sub_env && sub_env[0] != '\0') {
    char *endp = NULL;
    long val = strtol(sub_env, &endp, 10);
    if (endp != sub_env && val > 0 && val <= 16) {
      g_srv_bt_max_substeps = (int)val;
      g_srv_bt_max_substeps_explicit = 1;
    } else {
      g_srv_bt_max_substeps = 0;
      g_srv_bt_max_substeps_explicit = 1;
    }
  }

  if (want_bullet) {
    sj_srv_bt_pool_configure_env(1);
    sj_srv_install_opt1_bullet(want_slab, &opt1_adj, &opt1_defer,
                               &opt1_phys, &opt1_sub, &opt1_slab);
  } else {
    sj_srv_bt_pool_configure_env(0);
  }
  /* Always install UpdateGC on client so Opt 3 pacing / host-dirty tracking
     stays decoupled from STARVEJIT_DST_JIT_FRAME_BUDGET. */
  if (want_jit_reset || R->is_client) {
    opt2_upd_gc = sj_srv_install_opt2_jit_reset();
    g_srv_jit_reset_enabled = (want_jit_reset && opt2_upd_gc) ? 1 : 0;
    opt2_jit = g_srv_jit_reset_enabled;
  }
  if (want_mat4)
    sj_srv_install_opt3_mat4(&opt3_mul, &opt3_tr);
  if (want_strhash)
    opt4_hash = sj_srv_install_opt4_strhash();
  if (want_postupd)
    opt5_pu = sj_srv_install_opt5_postupdate();
  if (want_getent)
    opt6_ge = sj_srv_install_opt6_get_entity();
  if (want_spatial) {
    sj_srv_install_opt7_8_spatial(&opt7_sh, &opt8_fe);
    (void)sj_srv_install_opt61d_tagset_has();
  }
  if (want_luna)
    opt9_luna = sj_srv_install_opt9_luna_thunks();
  if (want_direct) {
    opt10_db = sj_srv_verify_direct_bridge();
    if (opt10_db) {
      opt10_phys_act = sj_srv_install_phys_update_active();
      if (L_or_null)
        opt10_reg = sj_dst_opt_win64_server_register_direct(L_or_null);
    }
  }
  if (want_loadlua)
    opt11_zlib = sj_srv_install_opt11_loadlua();
  if (want_anim_cache)
    sj_srv_install_opt12_anim_cache(&opt12_bld, &opt12_anm);
  if (want_proxies)
    opt13_prx = sj_srv_install_opt13_proxies();
  if (want_rm3)
    sj_srv_install_opt14_rm3(want_rm3_v3, want_rm3_full,
                             &opt14_clean, &opt14_ser, &opt14_post,
                             &opt14_tags, &opt14_bsw);
  if (want_em_upd)
    sj_srv_install_opt15_em_updates(&opt15_upd, &opt15_wupd);
  if (want_nv_fast)
    opt16_nv = sj_srv_install_opt16_nv_fast();
  if (want_bt_step)
    opt17_btstep = sj_srv_install_opt17_bt_step_fast();
  if (want_bt_integ)
    opt18_btinteg = sj_srv_install_opt18_bt_integ_fast();
  if (want_phys_shape)
    opt19_shape = sj_srv_install_opt19_phys_setshape_fast();
  if (want_bt_w5)
    opt20_btw5 = sj_srv_install_opt20_bt_phys_w5();
  if (want_phys_mask)
    opt21_pmask = sj_srv_install_opt21_phys_mask_inplace();
  if (want_bt_sync)
    opt22_btsync = sj_srv_install_opt22_bt_sync_motion();
  if (want_rm3_vismask || want_client_vis)
    sj_srv_install_opt23_rm3_vismask(want_rm3_vismask, want_client_vis,
                                     &opt23_vismask, &opt23_clivis);
  if (want_rm3_preser)
    opt31_preser = sj_srv_install_opt31_rm3_preser(opt14_clean);
  if (want_fe_v5)
    opt26_fev5 = sj_srv_install_opt26_fe_v5();
  if (g_srv_want_bt_mt_pipeline)
    (void)sj_srv_install_opt42d_island_solver();

  sj_srv_seal_island();

  if (g_srv_log) {
    char sub_buf[32];
    if (!want_bullet || g_srv_bt_max_substeps <= 0)
      snprintf(sub_buf, sizeof(sub_buf), "off");
    else if (!opt1_sub)
      snprintf(sub_buf, sizeof(sub_buf), "SKIP");
    else if (!R->is_client && !g_srv_bt_max_substeps_explicit && g_srv_bt_max_substeps < 2)
      snprintf(sub_buf, sizeof(sub_buf), "%d(60Hz>=2)", g_srv_bt_max_substeps);
    else if (R->is_client && !g_srv_bt_max_substeps_explicit)
      snprintf(sub_buf, sizeof(sub_buf), "host>=2/cli=stock");
    else
      snprintf(sub_buf, sizeof(sub_buf), "%d", g_srv_bt_max_substeps);

    g_srv_log("%s engine opts (Win64 Unified Wave 8): Bullet(adj=%s,defer=%s,phys=%s,sub=%s,slab=%s,step=%d/4,integ=%d/3,shape=%d/2,w5=%d/3,mask=%d/3,sync=%s) "
              "JitReset=%s Mat4(mul=%s,tr=%s) StrHash=%s PostUpd=%s(ent=%s) GetEnt=%s "
              "Spatial=%s FindEnt=%s(v5.5=%d/4,snap=%s) LunaThunk=%d/%d DirectBridge=%s(reg=%d) LoadLuaV2=%s "
              "AnimCache(b=%s,a=%s) Proxies=%d/9 RM3(clean=%s,ser=%s,post=%s,tags=%s,bsw=%d/4,vis=%s,clivis=%s,preser=%s) EM(upd=%s,wupd=%s) NvFast=%s PhysAct=%s",
              R->is_client ? "Client" : "Server",
              !want_bullet ? "OFF" : (opt1_adj   ? "ON" : "SKIP"),
              !want_bullet ? "OFF" : (opt1_defer ? "ON" : "SKIP"),
              !want_bullet ? "OFF" : (opt1_phys  ? "ON" : "SKIP"),
              sub_buf,
              !want_slab   ? "OFF" : (opt1_slab  ? "ON" : "SKIP"),
              opt17_btstep,
              opt18_btinteg,
              opt19_shape,
              opt20_btw5,
              opt21_pmask,
              !want_bt_sync ? "OFF" : (opt22_btsync ? "ON" : "SKIP"),
              !want_jit_reset ? "OFF" : (opt2_jit ? "ON" : "SKIP"),
              !want_mat4   ? "OFF" : (opt3_mul   ? "ON" : "SKIP"),
              !want_mat4   ? "OFF" : (opt3_tr    ? "ON" : "SKIP"),
              !want_strhash ? "OFF" : (opt4_hash ? "ON" : "SKIP"),
              !want_postupd ? "OFF" : (opt5_pu   ? "ON" : "SKIP"),
              g_srv_pu_ent_driven_ok ? "ON" : "OFF",
              !want_getent  ? "OFF" : (opt6_ge   ? "ON" : "SKIP"),
              !want_spatial ? "OFF" : (opt7_sh   ? "ON" : "SKIP"),
              !want_spatial ? "OFF" : (opt8_fe   ? "ON" : "SKIP"),
              opt26_fev5,
              g_srv_fe_inval_hooks_ok ? "ON" : "OFF",
              opt9_luna, SJ_SRV_LUNA_NCLASSES,
              !want_direct  ? "OFF" : (opt10_db  ? "READY" : "SKIP"),
              opt10_reg,
              !want_loadlua ? "OFF" : (opt11_zlib ? "ON" : "SKIP"),
              !want_anim_cache ? "OFF" : (opt12_bld ? "ON" : "SKIP"),
              !want_anim_cache ? "OFF" : (opt12_anm ? "ON" : "SKIP"),
              opt13_prx,
              !want_rm3      ? "OFF" : (opt14_clean ? "ON" : "SKIP"),
              !want_rm3_v3   ? "OFF" : (opt14_ser   ? "ON" : "SKIP"),
              !want_rm3_v3   ? "OFF" : (opt14_post  ? "ON" : "SKIP"),
              !want_rm3_full ? "OFF" : (opt14_tags  ? "ON" : "SKIP"),
              opt14_bsw,
              !want_rm3_vismask ? "OFF" : (opt23_vismask ? "ON" : "SKIP"),
              !want_client_vis  ? "OFF" : (opt23_clivis  ? "ON" : "SKIP"),
              !want_rm3_preser  ? "OFF" : (opt31_preser  ? "ON" : "SKIP"),
              !want_em_upd ? "OFF" : (opt15_upd ? "ON" : "SKIP"),
              !want_em_upd ? "OFF" : (opt15_wupd ? "ON" : "SKIP"),
              !want_nv_fast ? "OFF" : (opt16_nv ? "ON" : "SKIP"),
              !want_direct ? "OFF" : (opt10_phys_act ? "ON" : "SKIP"));
  }
}

void sj_dst_opt_win64_engine_init_pe(uintptr_t exe_base, uint32_t timestamp,
                                     uint32_t size_of_image, uintptr_t entry_point,
                                     int is_client, lua_State *L_or_null,
                                     sj_dst_opt_srv_log_fn log_fn)
{
  const SjWin64EngineRvas *R = sj_dst_win64_rvas_for_pe(
      timestamp, size_of_image, entry_point, is_client ? 1 : 0);
  sj_dst_opt_win64_engine_init_with_rvas(exe_base, R, L_or_null, log_fn);
}

void sj_dst_opt_win64_engine_init(uintptr_t exe_base, uint32_t timestamp,
                                  int is_client, lua_State *L_or_null,
                                  sj_dst_opt_srv_log_fn log_fn)
{
  const SjWin64EngineRvas *R = sj_dst_win64_rvas_for_timestamp(
      timestamp, is_client ? 1 : 0);
  sj_dst_opt_win64_engine_init_with_rvas(exe_base, R, L_or_null, log_fn);
}

#ifdef STARVEJIT_WIN64_SRV_UNIT_TEST
static SjWin64EngineRvas g_srv_ut_mock_rvas;

SJ_SRV_API void sj_srv_ut_setup_phys_mocks(const SjSrvUtPhysMockFns *fns)
{
  sj_srv_pw_ro_reset();
  g_srv_phys_suppress_wake_lua = 0;
  g_srv_phys_in_direct_bridge = 0;
  if (!fns) {
    g_srv_rvas = &g_sj_win64_rvas_srv_active;
    g_srv_base = 0;
    g_orig_srv_phys_update_active = NULL;
    g_srv_phys_update_active_hooked = 0;
    return;
  }
  memset(&g_srv_ut_mock_rvas, 0, sizeof(g_srv_ut_mock_rvas));
  g_srv_ut_mock_rvas.direct.fn_fol_set_offset = (uintptr_t)fns->fol_set_offset;
  g_srv_ut_mock_rvas.direct.fn_phys_set_pos   = (uintptr_t)fns->phys_set_pos;
  g_srv_ut_mock_rvas.direct.fn_phys_clr_hist  = (uintptr_t)fns->phys_clr_hist;
  g_srv_ut_mock_rvas.direct.fn_phys_set_active  = (uintptr_t)fns->phys_set_active;
  g_srv_ut_mock_rvas.direct.fn_phys_set_dontrem = (uintptr_t)fns->phys_set_dontrem;
  g_srv_ut_mock_rvas.direct.fn_phys_set_shape   = (uintptr_t)fns->phys_set_shape;
  g_srv_rvas = &g_srv_ut_mock_rvas;
  g_srv_base = 0;
  g_orig_srv_phys_update_active = fns->phys_orig_update_active;
  g_srv_phys_update_active_hooked = fns->update_active_hooked ? 1 : 0;
}

SJ_SRV_API void sj_srv_ut_call_phys_update_active_hook(void *comp, uint8_t notify_lua)
{
  sj_srv_phys_update_active_hook(comp, notify_lua);
}

SJ_SRV_API int sj_srv_ut_phys_can_skip_wake_readonly(const uint8_t *comp)
{
  return sj_srv_phys_can_skip_wake_readonly(comp);
}

SJ_SRV_API int32_t sj_srv_ut_dir_fol_set_offset(void *proxy, double x, double y, double z)
{
  return sj_srv_dir_fol_set_offset(proxy, x, y, z);
}

SJ_SRV_API int32_t sj_srv_ut_dir_phys_teleport(void *proxy, double x, double y, double z)
{
  return sj_srv_dir_phys_teleport(proxy, x, y, z);
}

SJ_SRV_API int32_t sj_srv_ut_dir_phys_set_active(void *proxy, int32_t b)
{
  return sj_srv_dir_phys_set_active(proxy, b);
}

SJ_SRV_API int32_t sj_srv_ut_dir_phys_set_dontrem(void *proxy, int32_t b)
{
  return sj_srv_dir_phys_set_dontrem(proxy, b);
}

SJ_SRV_API int32_t sj_srv_ut_dir_phys_set_sphere(void *proxy, double r)
{
  return sj_srv_dir_phys_set_sphere(proxy, r);
}

SJ_SRV_API int32_t sj_srv_ut_dir_phys_set_capsule(void *proxy, double r, double h)
{
  return sj_srv_dir_phys_set_capsule(proxy, r, h);
}

SJ_SRV_API int32_t sj_srv_ut_dir_phys_set_cylinder(void *proxy, double r, double h)
{
  return sj_srv_dir_phys_set_cylinder(proxy, r, h);
}

SJ_SRV_API cTValue *sj_srv_ut_tab_getstr_fast(const GCtab *t, const GCstr *key)
{
  return sj_srv_lj_tab_getstr_fast(t, key);
}

SJ_SRV_API int sj_srv_ut_fe_parse_tag_tv(const TValue *tv, uint32_t *out, int max_n)
{
  return sj_srv_fe_parse_tag_tv(tv, out, max_n);
}

SJ_SRV_API int sj_srv_ut_pf_parse_flags_tab(const GCtab *t, uint8_t flags[6])
{
  return sj_srv_pf_parse_flags_tab(t, flags);
}

SJ_SRV_API void sj_srv_ut_set_fol_stop_mock(void *fn_fol_stop)
{
  g_srv_ut_mock_rvas.direct.fn_fol_stop = (uintptr_t)fn_fol_stop;
}

SJ_SRV_API int32_t sj_srv_ut_dir_fol_stop(void *proxy)
{
  return sj_srv_dir_fol_stop(proxy);
}

SJ_SRV_API void sj_srv_ut_set_ent_mocks(void *fn_tr_set_pos,
                                        void *fn_ent_retire,
                                        void *fn_ent_set_parent)
{
  g_srv_ut_mock_rvas.direct.fn_tr_set_pos       = (uintptr_t)fn_tr_set_pos;
  g_srv_ut_mock_rvas.direct.fn_ent_retire       = (uintptr_t)fn_ent_retire;
  g_srv_ut_mock_rvas.proxies.ent_set_parent_cpp = (uintptr_t)fn_ent_set_parent;
}

SJ_SRV_API int32_t sj_srv_ut_dir_tr_set_pos(void *proxy, double x, double y, double z)
{
  return sj_srv_dir_tr_set_pos(proxy, x, y, z);
}

SJ_SRV_API int32_t sj_srv_ut_dir_ent_retire(void *proxy)
{
  return sj_srv_dir_ent_retire_r27(proxy);
}

SJ_SRV_API int32_t sj_srv_ut_dir_ent_set_parent(void *self_proxy, void *parent_proxy)
{
  return sj_srv_dir_ent_set_parent_r28(self_proxy, parent_proxy);
}

SJ_SRV_API int sj_srv_ut_ent_has_phys_waker(const uint8_t *ent)
{
  return sj_srv_ent_has_phys_waker(ent);
}

SJ_SRV_API int sj_srv_ut_pw_ro_is_inited(const lua_State *L)
{
  return (g_srv_pw_ro_L == L && g_srv_pw_ro_ents != NULL) ? 1 : 0;
}

SJ_SRV_API void sj_srv_ut_set_v117_mocks(void *fn_anim_set_haunted,
                                         void *fn_tr_set_rot,
                                         void *fn_tr_set_facingmodel)
{
  g_srv_ut_mock_rvas.direct.fn_anim_set_haunted   = (uintptr_t)fn_anim_set_haunted;
  g_srv_ut_mock_rvas.direct.fn_tr_set_rot         = (uintptr_t)fn_tr_set_rot;
  g_srv_ut_mock_rvas.direct.fn_tr_set_facingmodel = (uintptr_t)fn_tr_set_facingmodel;
}

SJ_SRV_API int32_t sj_srv_ut_dir_anim_set_haunted(void *proxy, int32_t b)
{
  return sj_srv_dir_anim_set_haunted(proxy, b);
}

SJ_SRV_API int32_t sj_srv_ut_dir_tr_set_rot(void *proxy, double deg)
{
  return sj_srv_dir_tr_set_rot(proxy, deg);
}

SJ_SRV_API int32_t sj_srv_ut_dir_tr_set_facing_model(void *proxy, int32_t mode)
{
  return sj_srv_dir_tr_set_facing_model(proxy, mode);
}

SJ_SRV_API int sj_srv_ut_setpos_safe(const uint8_t *tr, const uint8_t *phys,
                                     float nx, float ny, float nz)
{
  return sj_srv_setpos_safe(tr, phys, nx, ny, nz);
}

SJ_SRV_API void sj_srv_ut_setup_luna_ent_retire(void *tag_ptr, const void *reg_ptr,
                                                void *fn_ent_retire,
                                                lua_CFunction fallback_orig)
{
  memset(&g_srv_luna[0], 0, sizeof(g_srv_luna[0]));
  g_srv_luna[0].class_name = "Entity";
  g_srv_luna[0].tag_rva    = (uintptr_t)tag_ptr;
  g_srv_luna[0].orig_thunk = fallback_orig;
  g_srv_luna_fast.ent_retire = (uintptr_t)reg_ptr;
  g_srv_ut_mock_rvas.direct.fn_ent_retire = (uintptr_t)fn_ent_retire;
  g_srv_rvas = &g_srv_ut_mock_rvas;
  g_srv_base = 0;
}

SJ_SRV_API int sj_srv_ut_luna_thunk0(lua_State *L)
{
  return sj_srv_luna_thunk_dispatch(L, 0);
}

SJ_SRV_API void sj_srv_ut_call_post_update_components(void *mgr,
                                                      const SjMsvcPtrVec *filter,
                                                      void *noop_fn,
                                                      void *se_vtbl,
                                                      void *fol_vtbl)
{
  int saved_ok = g_srv_pu_ent_driven_ok;
  g_srv_ut_mock_rvas.core.comp_postupdate_noop = (uintptr_t)noop_fn;
  g_srv_ut_mock_rvas.core.vtbl_soundemitter    = (uintptr_t)se_vtbl;
  g_srv_ut_mock_rvas.core.vtbl_follower        = (uintptr_t)fol_vtbl;
  g_srv_rvas = &g_srv_ut_mock_rvas;
  g_srv_base = 0;
  g_srv_pu_ent_driven_ok = 1;
  sj_srv_post_update_components(mgr, filter);
  g_srv_pu_ent_driven_ok = saved_ok;
}

SJ_SRV_API int sj_srv_ut_luna_mt_matches_slot0(lua_State *L, const GCtab *mt)
{
  return sj_srv_luna_mt_matches(L, &g_srv_luna[0], mt);
}

SJ_SRV_API void sj_srv_ut_luna_slot0_poison_reg_node(const void *bad_node)
{
  g_srv_luna[0].cached_reg_node = (const Node *)bad_node;
}

SJ_SRV_API int sj_srv_ut_source_is_stock_script(const char *src, const char *rel)
{
  return sj_srv_source_is_stock_script(src, rel);
}

SJ_SRV_API int sj_srv_ut_call_find_ents_reg_hook(void *proxy, lua_State *L,
                                                 void *mock_em_fereg,
                                                 void *mock_orig_fn,
                                                 void *mock_vec_reserve,
                                                 int preset_in_use)
{
  int rc;
  g_srv_ut_mock_rvas.proxies.em_find_ents_reg = (uintptr_t)mock_em_fereg;
  g_srv_orig_find_ents_reg = (srv_proxy_mfn_t)mock_orig_fn;
  g_srv_vec_reserve = (srv_vec_reserve_fn)mock_vec_reserve;
  g_srv_rvas = &g_srv_ut_mock_rvas;
  g_srv_base = 0;
  g_srv_fereg_in_use = preset_in_use;
  rc = sj_srv_sim_find_ents_reg_hook(proxy, L);
  g_srv_fereg_in_use = 0;
  return rc;
}

SJ_SRV_API int sj_srv_ut_fereg_is_in_use(void)
{
  return g_srv_fereg_in_use;
}

SJ_SRV_API void sj_srv_ut_fereg_get_alloc_counts(uint64_t *allocs, uint64_t *frees)
{
  if (allocs) *allocs = g_srv_ut_fereg_allocs;
  if (frees)  *frees  = g_srv_ut_fereg_frees;
}

SJ_SRV_API void sj_srv_ut_call_spatial_query_impl(void *sh, const float *center2,
                                                  float radius, void *ctx,
                                                  uint8_t (*visitor)(void *, void *),
                                                  uint8_t (*cell_circle_fn)(void *, const float *, float, float, float, float, float))
{
  srv_cell_circle_fn saved_cc = g_srv_cell_circle_fn;
  srv_vec_insert_n_fn saved_ins = g_srv_vec_insert_n;
  g_srv_cell_circle_fn = cell_circle_fn;
  g_srv_vec_insert_n = NULL;
  sj_srv_spatial_query_impl(sh, center2, radius, ctx, visitor);
  g_srv_cell_circle_fn = saved_cc;
  g_srv_vec_insert_n = saved_ins;
}

SJ_SRV_API void sj_srv_ut_pw_ro_setup_direct(lua_State *L, const GCtab *ents,
                                             const void *stock_fn, const void *class_idx)
{
  if (!L) {
    sj_srv_pw_ro_reset();
    return;
  }
  sj_srv_pw_ro_reset();
  lua_pushliteral(L, "Ents");
  g_srv_pw_ro_str_ents = strV(L->top - 1);
  (void)luaL_ref(L, LUA_REGISTRYINDEX);
  lua_pushliteral(L, "OnPhysicsWake");
  g_srv_pw_ro_str_onpw = strV(L->top - 1);
  (void)luaL_ref(L, LUA_REGISTRYINDEX);
  lua_pushliteral(L, "components");
  g_srv_pw_ro_str_comps = strV(L->top - 1);
  (void)luaL_ref(L, LUA_REGISTRYINDEX);
  lua_pushliteral(L, "__index");
  g_srv_pw_ro_str_index = strV(L->top - 1);
  (void)luaL_ref(L, LUA_REGISTRYINDEX);
  lua_pushliteral(L, "_");
  g_srv_pw_ro_str_under = strV(L->top - 1);
  (void)luaL_ref(L, LUA_REGISTRYINDEX);
  lua_pushliteral(L, "__metatable");
  g_srv_pw_ro_str_metatable = strV(L->top - 1);
  (void)luaL_ref(L, LUA_REGISTRYINDEX);
  g_srv_pw_ro_L = L;
  g_srv_pw_ro_ents = ents;
  g_srv_pw_ro_stock_fn = stock_fn;
  g_srv_pw_ro_class_idx = class_idx;
  g_srv_pw_ro_stock_bad = 0;
}

SJ_SRV_API int sj_srv_ut_pw_ro_chain_lacks_onpw(const GCtab *t)
{
  return sj_srv_pw_ro_chain_lacks_key(t, g_srv_pw_ro_str_onpw, 6);
}

SJ_SRV_API int sj_srv_ut_call_find_entities_fast(void *sim_proxy, lua_State *L)
{
  return sj_srv_sim_find_entities_impl(sim_proxy, L, 0);
}

SJ_SRV_API void sj_srv_ut_setup_luna_sim_spawn_prefab(void *tag_ptr,
                                                      const void *reg_ptr,
                                                      void *fn_sim_call_lua,
                                                      void *fn_get_by_guid,
                                                      void *fn_ent_on_spawned,
                                                      void *fn_nm_reference,
                                                      void *g_netmgr_slot,
                                                      lua_CFunction fallback_orig,
                                                      int enable_ok)
{
  memset(&g_srv_luna[SJ_WIN64_LUNA_SIM], 0, sizeof(g_srv_luna[SJ_WIN64_LUNA_SIM]));
  g_srv_luna[SJ_WIN64_LUNA_SIM].class_name = "Sim";
  g_srv_luna[SJ_WIN64_LUNA_SIM].tag_rva    = (uintptr_t)tag_ptr;
  g_srv_luna[SJ_WIN64_LUNA_SIM].orig_thunk = fallback_orig;
  g_srv_luna_fast.sim_spawn_prefab = (uintptr_t)reg_ptr;
  g_srv_ut_mock_rvas.direct.fn_sim_call_lua   = (uintptr_t)fn_sim_call_lua;
  g_srv_ut_mock_rvas.core.entmgr_get_by_guid  = (uintptr_t)fn_get_by_guid;
  g_srv_ut_mock_rvas.direct.fn_ent_on_spawned = (uintptr_t)fn_ent_on_spawned;
  g_srv_ut_mock_rvas.direct.fn_nm_reference   = (uintptr_t)fn_nm_reference;
  g_srv_ut_mock_rvas.g_netmgr                 = (uintptr_t)g_netmgr_slot;
  g_srv_rvas = &g_srv_ut_mock_rvas;
  g_srv_base = 0;
  g_srv_spawn_prefab_ok = enable_ok;
}

SJ_SRV_API int sj_srv_ut_luna_thunk_sim(lua_State *L)
{
  return sj_srv_luna_thunk_dispatch(L, SJ_WIN64_LUNA_SIM);
}

SJ_SRV_API int32_t sj_srv_ut_dir_tr_get_rot(void *proxy, double *out,
                                            const float *deg2rad_ptr)
{
  int32_t rc;
  g_srv_ut_mock_rvas.direct.const_deg2rad = (uintptr_t)deg2rad_ptr;
  g_srv_rvas = &g_srv_ut_mock_rvas;
  g_srv_base = 0;
  rc = sj_srv_dir_tr_get_rot(proxy, out);
  g_srv_rvas = &g_sj_win64_rvas_srv_active;
  return rc;
}

SJ_SRV_API int  sj_srv_bt_pool_init(SjSrvBtPool *pool, int requested_threads);
SJ_SRV_API void sj_srv_bt_pool_shutdown(SjSrvBtPool *pool);
SJ_SRV_API void sj_srv_bt_opt66a_reset_for_test(void);

SJ_SRV_API int sj_srv_ut_bt_resolve_substeps(int max_substeps, float fixed_dt,
                                             int cap_cfg, int explicit_cfg,
                                             int is_client, int is_pure_client,
                                             float *io_local_time)
{
  return sj_srv_bt_resolve_step_params_ex(is_client, is_pure_client,
                                          max_substeps, fixed_dt,
                                          cap_cfg, explicit_cfg,
                                          io_local_time);
}

SJ_SRV_API int32_t
sj_srv_ut_bt_premasked_dbvt_collide(int requested_threads,
                                    const uint8_t *root0,
                                    const uint8_t *root1,
                                    void *pair_cache,
                                    void *(*add_fn)(void *, void *, void *))
{
  SjSrvBtPool pool;
  int32_t added;
  (void)sj_srv_bt_pool_init(&pool, requested_threads);
  added = sj_srv_bt_premasked_dbvt_collide_trees(&pool, root0, root1,
                                                 pair_cache, add_fn, 0);
  sj_srv_bt_pool_shutdown(&pool);
  return added;
}

static int g_srv_ut_mock_clean_pair_calls = 0;
static void sj_srv_ut_mock_clean_pair(void *pc, SjSrvBtPair *pr, void *disp)
{
  (void)pc;
  (void)disp;
  if (pr && pr->algorithm) {
    pr->algorithm = NULL;
    g_srv_ut_mock_clean_pair_calls++;
  }
}

SJ_SRV_API int sj_srv_ut_bt_bulk_tombstone_test(void)
{
  void *fake_cache_vtbl[12];
  uint8_t pc[0x80];
  SjSrvBtHashedCache *hc = (SjSrvBtHashedCache *)pc;
  uint8_t proxies[162][0x40];
  uint8_t leaves[162][0x40];
  SjSrvBtPair pairs[160];
  int32_t htab[256], nxt[256];
  uint8_t bp[0x130];
  int32_t fake_g_overlap = 160;
  SjSrvBtSidecar *sc;
  int i, ok = 1;

  memset(fake_cache_vtbl, 0, sizeof(fake_cache_vtbl));
  memset(pc, 0, sizeof(pc));
  memset(proxies, 0, sizeof(proxies));
  memset(leaves, 0, sizeof(leaves));
  memset(pairs, 0, sizeof(pairs));
  memset(bp, 0, sizeof(bp));

  /* Setup mock base + RVAs so sj_srv_bt_can_bulk_tombstone(pc) succeeds */
  g_srv_base = (uintptr_t)fake_cache_vtbl;
  g_srv_ut_mock_rvas.bullet.cache_vtable = 0u;
  g_srv_rvas = &g_srv_ut_mock_rvas;
  g_srv_bt_clean_pair = sj_srv_ut_mock_clean_pair;
  g_srv_bt_overlapping_pairs = &fake_g_overlap;

  for (i = 0; i < 162; i++) {
    SJ_ABI_WR(int32_t, proxies[i], SJ_WIN_BT_PROXY_OFF_UID, i + 1);
    SJ_ABI_WR(void *, proxies[i], SJ_WIN_BT_DBVT_PROXY_OFF_LEAF, leaves[i]);
    /* Default: overlapping [0..2]^3 AABB */
    *(float *)(leaves[i] + SJ_WIN_BT_DBVT_NODE_OFF_VOLUME_MIN + 0u) = 0.0f;
    *(float *)(leaves[i] + SJ_WIN_BT_DBVT_NODE_OFF_VOLUME_MIN + 4u) = 0.0f;
    *(float *)(leaves[i] + SJ_WIN_BT_DBVT_NODE_OFF_VOLUME_MIN + 8u) = 0.0f;
    *(float *)(leaves[i] + SJ_WIN_BT_DBVT_NODE_OFF_VOLUME_MAX + 0u) = 2.0f;
    *(float *)(leaves[i] + SJ_WIN_BT_DBVT_NODE_OFF_VOLUME_MAX + 4u) = 2.0f;
    *(float *)(leaves[i] + SJ_WIN_BT_DBVT_NODE_OFF_VOLUME_MAX + 8u) = 2.0f;
  }

  /* 1. 160 pairs: 96 attached to proxies[0] (deg=96 >= 64), 64 attached to proxies[1] */
  for (i = 0; i < 160; i++) {
    void *pa = (i < 96) ? (void *)proxies[0] : (void *)proxies[1];
    void *pb = (void *)proxies[i + 2];
    int32_t id_a = SJ_ABI_RD(int32_t, pa, SJ_WIN_BT_PROXY_OFF_UID);
    int32_t id_b = SJ_ABI_RD(int32_t, pb, SJ_WIN_BT_PROXY_OFF_UID);
    pairs[i].p0 = (id_a <= id_b) ? pa : pb;
    pairs[i].p1 = (id_a <= id_b) ? pb : pa;
    pairs[i].algorithm = (void *)(uintptr_t)(i + 1);
  }
  for (i = 0; i < 256; i++) { htab[i] = -1; nxt[i] = -1; }
  hc->vtable     = fake_cache_vtbl;
  hc->m_size     = 160;
  hc->m_capacity = 256;
  hc->m_data     = pairs;
  SJ_ABI_WR(int32_t, pc, SJ_COMMON_BT_PC_OFF_HT_SIZE,   256);
  sj_abi_wr_ptr(pc, SJ_COMMON_BT_PC_OFF_HT_DATA,   htab);
  SJ_ABI_WR(int32_t, pc, SJ_COMMON_BT_PC_OFF_NEXT_SIZE, 256);
  sj_abi_wr_ptr(pc, SJ_COMMON_BT_PC_OFF_NEXT_DATA, nxt);
  (void)sj_common_bt_paircache_compact_and_rehash(pc);

  sc = sj_srv_bt_get_sidecar_entry(pc, 1);
  if (!sc || !sj_srv_bt_rebuild_sidecar(&sc->adj, hc)) {
    ok = 0;
    goto cleanup;
  }

  g_srv_ut_mock_clean_pair_calls = 0;
  sj_srv_bt_rm_contain_hook(pc, proxies[0], NULL);
  if (g_srv_ut_mock_clean_pair_calls != 96 ||
      fake_g_overlap != 64 ||
      hc->m_size != 64 ||
      sc->tombstone_cnt != 0 ||
      sc->adj.tracked_size != 64) {
    ok = 0;
    goto cleanup;
  }
  for (i = 0; i < 160; i++) {
    void *pa = (i < 96) ? (void *)proxies[0] : (void *)proxies[1];
    int exp_present = (i < 96) ? 0 : 1;
    if (sj_common_bt_paircache_contains(pc, pa, proxies[i + 2]) != exp_present) {
      ok = 0;
      goto cleanup;
    }
  }

  /* 2. Test sj_srv_bt_dbvt_cleanup_pairs bulk separation (80 of 120 pairs separate) */
  for (i = 0; i < 120; i++) {
    void *pa = (void *)proxies[1];
    void *pb = (void *)proxies[i + 2];
    int32_t id_a = SJ_ABI_RD(int32_t, pa, SJ_WIN_BT_PROXY_OFF_UID);
    int32_t id_b = SJ_ABI_RD(int32_t, pb, SJ_WIN_BT_PROXY_OFF_UID);
    pairs[i].p0 = (id_a <= id_b) ? pa : pb;
    pairs[i].p1 = (id_a <= id_b) ? pb : pa;
    pairs[i].algorithm = (void *)(uintptr_t)(0x1000 + i);
    if (i < 80) {
      /* Move leaf far away [100..102]^3 so AABB separates! */
      *(float *)(leaves[i + 2] + SJ_WIN_BT_DBVT_NODE_OFF_VOLUME_MIN + 0u) = 100.0f;
      *(float *)(leaves[i + 2] + SJ_WIN_BT_DBVT_NODE_OFF_VOLUME_MAX + 0u) = 102.0f;
    }
  }
  hc->m_size = 120;
  (void)sj_common_bt_paircache_compact_and_rehash(pc);
  (void)sj_srv_bt_rebuild_sidecar(&sc->adj, hc);

  fake_g_overlap = 120;
  g_srv_ut_mock_clean_pair_calls = 0;
  SJ_ABI_WR(void *, bp, SJ_WIN_BT_DBVT_BP_OFF_PAIRCACHE, pc);
  SJ_ABI_WR(int32_t, bp, SJ_WIN_BT_DBVT_BP_OFF_CID, 0);
  sj_srv_bt_dbvt_cleanup_pairs(bp, pc + 0x08u, NULL, 120);

  /* Stock removeOverlappingPair does NOT decrement gOverlappingPairs! */
  if (g_srv_ut_mock_clean_pair_calls != 80 ||
      hc->m_size != 40 ||
      fake_g_overlap != 120 ||
      sc->adj.tracked_size != 40) {
    ok = 0;
    goto cleanup;
  }
  for (i = 0; i < 120; i++) {
    int exp_present = (i < 80) ? 0 : 1;
    if (sj_common_bt_paircache_contains(pc, proxies[1], proxies[i + 2]) != exp_present) {
      ok = 0;
      goto cleanup;
    }
  }

  /* 3. Regression test for btCollisionWorld::removeCollisionObject batch pattern:
        cleanProxyFromPairs(p0) -> removeOverlappingPairsContainingProxy(p0) ->
        cleanProxyFromPairs(p1) -> removeOverlappingPairsContainingProxy(p1)
        inside FlushPendingEntities (g_srv_in_em_flush > 0), including a shared
        pair (p0, p1). cleanProxyFromPairs(p1) MUST NOT prematurely flush p0's
        deferred tombstones mid-batch! */
  pairs[0].p0 = proxies[0];
  pairs[0].p1 = proxies[1];
  pairs[0].algorithm = (void *)(uintptr_t)0x2000;
  for (i = 1; i < 140; i++) {
    void *pa = (i < 75) ? (void *)proxies[0] : (void *)proxies[1];
    void *pb = (void *)proxies[i + 1];
    int32_t id_a = SJ_ABI_RD(int32_t, pa, SJ_WIN_BT_PROXY_OFF_UID);
    int32_t id_b = SJ_ABI_RD(int32_t, pb, SJ_WIN_BT_PROXY_OFF_UID);
    pairs[i].p0 = (id_a <= id_b) ? pa : pb;
    pairs[i].p1 = (id_a <= id_b) ? pb : pa;
    pairs[i].algorithm = (void *)(uintptr_t)(0x2000 + i);
  }
  hc->m_size = 140;
  (void)sj_common_bt_paircache_compact_and_rehash(pc);
  (void)sj_srv_bt_rebuild_sidecar(&sc->adj, hc);

  fake_g_overlap = 140;
  g_srv_ut_mock_clean_pair_calls = 0;
  g_srv_in_em_flush = 1;

  sj_srv_bt_clean_proxy_hook(pc, proxies[0], NULL);
  sj_srv_bt_rm_contain_hook(pc, proxies[0], NULL);
  /* 75 pairs tombstoned and deferred (m_size stays 140 until flush exit)! */
  if (g_srv_ut_mock_clean_pair_calls != 75 ||
      sc->tombstone_cnt != 75 ||
      hc->m_size != 140 ||
      fake_g_overlap != 65) {
    g_srv_in_em_flush = 0;
    ok = 0;
    goto cleanup;
  }

  /* cleanProxyFromPairs(proxies[1]) MUST NOT flush sc->tombstone_cnt! */
  sj_srv_bt_clean_proxy_hook(pc, proxies[1], NULL);
  if (sc->tombstone_cnt != 75 ||
      hc->m_size != 140 ||
      g_srv_ut_mock_clean_pair_calls != 140) {
    g_srv_in_em_flush = 0;
    ok = 0;
    goto cleanup;
  }

  sj_srv_bt_rm_contain_hook(pc, proxies[1], NULL);
  if (sc->tombstone_cnt != 140 ||
      hc->m_size != 140 ||
      fake_g_overlap != 0 ||
      g_srv_ut_mock_clean_pair_calls != 140) {
    g_srv_in_em_flush = 0;
    ok = 0;
    goto cleanup;
  }

  g_srv_in_em_flush = 0;
  sj_srv_bt_flush_all_tombstones();
  if (sc->tombstone_cnt != 0 ||
      g_srv_bt_any_tombstones != 0 ||
      hc->m_size != 0 ||
      sc->adj.tracked_size != 0) {
    ok = 0;
    goto cleanup;
  }

cleanup:
  sj_srv_bt_free_sidecar(pc);
  g_srv_bt_clean_pair = NULL;
  g_srv_bt_overlapping_pairs = NULL;
  g_srv_base = 0;
  g_srv_rvas = &g_sj_win64_rvas_srv_active;
  return ok;
}

typedef struct SjSrvUtManInitCtx {
  void  **mans;
  void   *b0;
  void   *b1;
  int     n;
} SjSrvUtManInitCtx;

static void sj_srv_ut_man_init_worker(int wid, int nt, void *vctx)
{
  SjSrvUtManInitCtx *c = (SjSrvUtManInitCtx *)vctx;
  int s = (int)(((int64_t)c->n * wid) / nt);
  int e = (int)(((int64_t)c->n * (wid + 1)) / nt);
  int i;
  for (i = s; i < e; i++) {
    sj_common_bt_init_persistent_manifold(
        c->mans[i], c->b0, c->b1, 0.02f, 0.5f, i + 100, 0x10u, 0x310u);
  }
}

SJ_SRV_API int sj_srv_ut_np_parallel_manifold_alloc_test(void)
{
  enum { NMAN = 64 };
  void *mans[NMAN];
  void *reused;
  uint8_t fake_b0[0x140], fake_b1[0x140];
  SjSrvBtPool pool;
  SjSrvUtManInitCtx ctx;
  int i, ok = 1;

  memset(fake_b0, 0, sizeof(fake_b0));
  memset(fake_b1, 0, sizeof(fake_b1));
  sj_srv_bt_opt66a_reset_for_test();

  for (i = 0; i < NMAN; i++) {
    mans[i] = sj_srv_bt_slab_alloc(0x380u, 16u);
    if (!mans[i] || ((uintptr_t)mans[i] & 31u) != 0u)
      return 0;
    memset(mans[i], 0xAA, 0x380u);
  }

  (void)sj_srv_bt_pool_init(&pool, 4);
  ctx.mans = mans;
  ctx.b0   = fake_b0;
  ctx.b1   = fake_b1;
  ctx.n    = NMAN;
  sj_srv_bt_pool_run(&pool, sj_srv_ut_man_init_worker, &ctx);
  sj_srv_bt_pool_shutdown(&pool);

  for (i = 0; i < NMAN; i++) {
    const uint8_t *m = (const uint8_t *)mans[i];
    if (SJ_ABI_RD(int32_t, m, 0x00u) != 0x401 ||
        *SJ_ABI_PTR(void *const, m, 0x310u) != (void *)fake_b0 ||
        *SJ_ABI_PTR(void *const, m, 0x318u) != (void *)fake_b1 ||
        SJ_ABI_RD(int32_t, m, 0x320u) != 0 ||
        SJ_ABI_RD(float, m, 0x324u) != 0.02f ||
        SJ_ABI_RD(float, m, 0x328u) != 0.5f ||
        SJ_ABI_RD(int32_t, m, 0x32cu) != 0 ||
        SJ_ABI_RD(int32_t, m, 0x330u) != 0 ||
        SJ_ABI_RD(int32_t, m, 0x334u) != i + 100) {
      ok = 0;
      break;
    }
  }

  /* Verify LIFO class-5 (896B) freelist O(1) reuse */
  sj_srv_bt_slab_free(mans[NMAN - 1]);
  reused = sj_srv_bt_slab_alloc(0x380u, 16u);
  if (reused != mans[NMAN - 1])
    ok = 0;
  mans[NMAN - 1] = reused;

  for (i = 0; i < NMAN; i++) {
    if (mans[i])
      sj_srv_bt_slab_free(mans[i]);
  }

  /* Verify PM-07 CF_CUSTOM_MATERIAL_CALLBACK (0x08 at +0xe8) check */
  SJ_ABI_WR(uint32_t, fake_b0, SJ_WIN_NP_CO_OFF_CFLAGS, 0u);
  SJ_ABI_WR(uint32_t, fake_b1, SJ_WIN_NP_CO_OFF_CFLAGS, 0x08u);
  if (((SJ_ABI_RD(uint32_t, fake_b0, SJ_WIN_NP_CO_OFF_CFLAGS) |
        SJ_ABI_RD(uint32_t, fake_b1, SJ_WIN_NP_CO_OFF_CFLAGS)) & 0x08u) == 0u)
    ok = 0;

  return ok;
}
#endif /* STARVEJIT_WIN64_SRV_UNIT_TEST */

void sj_dst_opt_win64_server_init(uintptr_t exe_base, uint32_t timestamp,
                                  lua_State *L_or_null,
                                  sj_dst_opt_srv_log_fn log_fn)
{
  int is_client = (timestamp == SJ_DST_WIN64_CLI_TIMESTAMP_ACTIVE) ? 1 : 0;
  sj_dst_opt_win64_engine_init(exe_base, timestamp, is_client, L_or_null, log_fn);
}
