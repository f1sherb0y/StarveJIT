/* =========================================================================
** Opt 17: Bullet Step Pipeline Fast (bullet-step-fast: applyDamping,
**         predictIntegratedTransform, createPredictiveContacts, sortIslands)
** ========================================================================= */

/* Opt 17-1: Bit-exact 8-slot direct-mapped cache for powf(1.0f - damp, dt) */
SJ_SRV_API float sj_srv_bt_damping_factor_cached(SjSrvBtDampCache *c,
                                                 float damp, float dt)
{
  return sj_common_bt_damping_factor_cached(c, damp, dt);
}

/* Opt 17-2: Zero-angular-velocity fast path for btRigidBody::predictIntegratedTransform */
SJ_SRV_API int sj_srv_bt_predict_integrated_zero_angvel(const uint8_t *body,
                                                        float dt, uint8_t *out_tr)
{
  return sj_common_bt_predict_integrated_zero_angvel(body, dt, out_tr);
}

/* Opt 17-4: O(N) path-compression + already-sorted check + counting sort
   replacing O(N log N) quicksort in btUnionFind::sortIslands (0x3c1b00). */
SJ_SRV_API int sj_srv_bt_uf_sort_islands_kernel(SjSrvBtUfElem *elems, int n,
                                                int32_t *counts,
                                                SjSrvBtUfElem *tmp)
{
  return sj_common_bt_uf_sort_islands_kernel(elems, n, counts, tmp);
}

typedef void (*srv_bt_apply_damp_fn)(void *body, float dt);
typedef void (*srv_bt_pred_integ_fn)(const void *body, float dt, void *out_tr);
typedef void (*srv_bt_create_pred_fn)(void *world, float dt);
typedef void (*srv_bt_uf_sort_fn)(void *uf);

static srv_bt_apply_damp_fn  g_srv_orig_bt_apply_damp  = NULL;
static srv_bt_pred_integ_fn  g_srv_orig_bt_pred_integ  = NULL;
static srv_bt_create_pred_fn g_srv_orig_bt_create_pred = NULL;
static srv_bt_uf_sort_fn     g_srv_orig_bt_uf_sort     = NULL;
static SjSrvBtDampCache      g_srv_bt_damp_cache;
static int32_t              *g_srv_bt_uf_counts        = NULL;
static SjSrvBtUfElem        *g_srv_bt_uf_tmp           = NULL;
static int                   g_srv_bt_uf_cap           = 0;

static void sj_srv_bt_apply_damping_hook(void *body_ptr, float dt)
{
  uint8_t *body = (uint8_t *)body_ptr;
  float lin_d, ang_d;
  if (!body || body[SJ_BT_BODY_WIN_OFF_ADDITIONAL_DAMPING] != 0u) {
    g_srv_orig_bt_apply_damp(body_ptr, dt);
    return;
  }
  lin_d = SJ_ABI_RD(float, body, SJ_BT_BODY_WIN_OFF_LINEAR_DAMPING);
  ang_d = SJ_ABI_RD(float, body, SJ_BT_BODY_WIN_OFF_ANGULAR_DAMPING);
  if (lin_d != 0.0f) {
    float f = sj_srv_bt_damping_factor_cached(&g_srv_bt_damp_cache, lin_d, dt);
    float *lv = SJ_ABI_PTR(float, body, SJ_BT_BODY_WIN_OFF_LINEAR_VELOCITY);
    lv[0] *= f;
    lv[1] *= f;
    lv[2] *= f;
  }
  if (ang_d != 0.0f) {
    float f = sj_srv_bt_damping_factor_cached(&g_srv_bt_damp_cache, ang_d, dt);
    float *av = SJ_ABI_PTR(float, body, SJ_BT_BODY_WIN_OFF_ANGULAR_VELOCITY);
    av[0] *= f;
    av[1] *= f;
    av[2] *= f;
  }
}

static void sj_srv_bt_pred_integ_hook(const void *body_ptr, float dt, void *out_tr)
{
  if (sj_srv_bt_predict_integrated_zero_angvel((const uint8_t *)body_ptr, dt, (uint8_t *)out_tr))
    return;
  g_srv_orig_bt_pred_integ(body_ptr, dt, out_tr);
}

static void sj_srv_bt_create_pred_contacts_hook(void *world_ptr, float dt)
{
  uint8_t *world = (uint8_t *)world_ptr;
  int32_t n, i;
  uint8_t **bodies;
  uint8_t use_ccd;

  if (!world ||
      SJ_ABI_RD(int32_t, world, SJ_WIN_BT_WORLD_OFF_PRED_MANIFOLDS_SZ) > 0 ||
      *SJ_ABI_PTR(void *const, world, SJ_WIN_BT_WORLD_OFF_PRED_MANIFOLDS_DATA) != NULL) {
    g_srv_orig_bt_create_pred(world_ptr, dt);
    return;
  }

  world[SJ_WIN_BT_WORLD_OFF_PRED_MANIFOLDS_OWN] = 1u;
  SJ_ABI_WR(void *, world, SJ_WIN_BT_WORLD_OFF_PRED_MANIFOLDS_DATA, NULL);
  SJ_ABI_WR(uint32_t, world, SJ_WIN_BT_WORLD_OFF_PRED_MANIFOLDS_SZ, 0u);
  SJ_ABI_WR(uint32_t, world, SJ_WIN_BT_WORLD_OFF_PRED_MANIFOLDS_CAP, 0u);

  n = SJ_ABI_RD(int32_t, world, SJ_BT_WORLD_WIN_OFF_NON_STATIC_BODIES_COUNT);
  if (n <= 0)
    return;
  bodies = *SJ_ABI_PTR(uint8_t **const, world, SJ_BT_WORLD_WIN_OFF_NON_STATIC_BODIES_DATA);
  use_ccd = world[SJ_BT_WORLD_WIN_OFF_DISPATCH_INFO_CCD];
  for (i = 0; i < n; i++) {
    uint8_t *body = bodies[i];
    SJ_ABI_WR(float, body, SJ_BT_BODY_WIN_OFF_HIT_FRACTION, 1.0f);
    if (use_ccd) {
      int32_t act = SJ_ABI_RD(int32_t, body, SJ_BT_BODY_WIN_OFF_ACTIVATION_STATE);
      if (act != 5 && act != 2 && (body[SJ_BT_BODY_WIN_OFF_COLLISION_FLAGS] & 3u) == 0u) {
        float ccd = SJ_ABI_RD(float, body, SJ_BT_BODY_WIN_OFF_CCD_MOTION_THRESHOLD);
        if (!(ccd * ccd == 0.0f)) {
          g_srv_orig_bt_create_pred(world_ptr, dt);
          return;
        }
      }
    }
  }
}

static void sj_srv_bt_uf_sort_islands_hook(void *uf_ptr)
{
  uint8_t *uf = (uint8_t *)uf_ptr;
  int n;
  SjSrvBtUfElem *elems;

  if (!uf) {
    g_srv_orig_bt_uf_sort(uf_ptr);
    return;
  }
  n = SJ_ABI_RD(int32_t, uf, SJ_WIN_BT_ARR_OFF_SIZE);
  if (n <= 0)
    return;
  elems = *SJ_ABI_PTR(SjSrvBtUfElem *const, uf, SJ_WIN_BT_ARR_OFF_DATA);
  if (!elems)
    return;
  if (n > g_srv_bt_uf_cap) {
    int new_cap = (n < 2048) ? 2048 : (n + (n >> 1));
    int32_t *nc = (int32_t *)realloc(g_srv_bt_uf_counts, (size_t)new_cap * sizeof(int32_t));
    SjSrvBtUfElem *nt = (SjSrvBtUfElem *)realloc(g_srv_bt_uf_tmp, (size_t)new_cap * sizeof(SjSrvBtUfElem));
    if (nc) g_srv_bt_uf_counts = nc;
    if (nt) g_srv_bt_uf_tmp = nt;
    if (nc && nt) {
      g_srv_bt_uf_cap = new_cap;
    } else {
      g_srv_orig_bt_uf_sort(uf_ptr);
      return;
    }
  }
  if (!sj_srv_bt_uf_sort_islands_kernel(elems, n, g_srv_bt_uf_counts, g_srv_bt_uf_tmp))
    g_srv_orig_bt_uf_sort(uf_ptr);
}

static int sj_srv_install_opt17_bt_step_fast(void)
{
  static const uint8_t sig_damp[16] = {
    0x40, 0x53, 0x48, 0x81, 0xec, 0x80, 0x00, 0x00,
    0x00, 0x0f, 0x29, 0x74, 0x24, 0x70, 0x44, 0x0f
  };
  static const uint8_t sig_pred_i[16] = {
    0x48, 0x83, 0xec, 0x38, 0x49, 0x8b, 0xc0, 0x48,
    0x8d, 0x91, 0x60, 0x01, 0x00, 0x00, 0x4c, 0x8d
  };
  static const uint8_t sig_pred_c[16] = {
    0x40, 0x53, 0x56, 0x57, 0x41, 0x54, 0x41, 0x57,
    0x48, 0x81, 0xec, 0x30, 0x03, 0x00, 0x00, 0x45
  };
  static const uint8_t sig_uf[16] = {
    0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0x48, 0x63,
    0x59, 0x04, 0x45, 0x33, 0xc0, 0x4c, 0x8b, 0xd1
  };
  uintptr_t orig = 0;
  int n = 0;

  memset(&g_srv_bt_damp_cache, 0, sizeof(g_srv_bt_damp_cache));
  if (sj_srv_install_detour(g_srv_rvas->bullet.apply_damping, sig_damp, sizeof(sig_damp), 9,
                            (uintptr_t)sj_srv_bt_apply_damping_hook, &orig,
                            "btRigidBody::applyDamping")) {
    g_srv_orig_bt_apply_damp = (srv_bt_apply_damp_fn)orig;
    n++;
  }
  orig = 0;
  if (sj_srv_install_detour(g_srv_rvas->bullet.predict_integrated, sig_pred_i, sizeof(sig_pred_i), 7,
                            (uintptr_t)sj_srv_bt_pred_integ_hook, &orig,
                            "btRigidBody::predictIntegratedTransform")) {
    g_srv_orig_bt_pred_integ = (srv_bt_pred_integ_fn)orig;
    n++;
  }
  orig = 0;
  if (sj_srv_install_detour(g_srv_rvas->bullet.create_pred_cont, sig_pred_c, sizeof(sig_pred_c), 8,
                            (uintptr_t)sj_srv_bt_create_pred_contacts_hook, &orig,
                            "btDiscreteDynamicsWorld::createPredictiveContacts")) {
    g_srv_orig_bt_create_pred = (srv_bt_create_pred_fn)orig;
    n++;
  }
  orig = 0;
  if (sj_srv_install_detour(g_srv_rvas->bullet.uf_sort_islands, sig_uf, sizeof(sig_uf), 6,
                            (uintptr_t)sj_srv_bt_uf_sort_islands_hook, &orig,
                            "btUnionFind::sortIslands")) {
    g_srv_orig_bt_uf_sort = (srv_bt_uf_sort_fn)orig;
    n++;
  }
  return n;
}

/* =========================================================================
** Opt 18: Bullet Integration & Activation Fast (bt-integ-fast, MSVC x64)
**   - Fused btDiscreteDynamicsWorld::integrateTransforms (0x376740)
**   - btRigidBody::updateInertiaTensor identity-basis fast path (0x374720)
**   - Fused btDiscreteDynamicsWorld::updateActivationState (0x376500)
** ========================================================================= */

SJ_SRV_API int sj_srv_bt_integrate_body_zero_angvel(uint8_t *body, float dt,
                                                    int use_ccd)
{
  return sj_common_bt_integrate_body_zero_angvel(body, dt, use_ccd);
}

SJ_SRV_API int sj_srv_bt_update_inertia_tensor_fast(uint8_t *body)
{
  return sj_common_bt_update_inertia_tensor_fast(body);
}

static inline void sj_srv_bt_set_act_state_inline(uint8_t *body, int32_t new_state)
{
  sj_common_bt_set_act_state_inline(body, new_state);
}

SJ_SRV_API void sj_srv_bt_update_activation_body(uint8_t *body, float dt,
                                                 uint8_t disable_deact,
                                                 float deact_time)
{
  sj_common_bt_update_activation_body(body, dt, disable_deact, deact_time);
}

typedef void (*srv_bt_integ_tr_fn)(void *world, float dt);
typedef void (*srv_bt_upd_inert_fn)(void *body);
typedef void (*srv_bt_upd_act_fn)(void *world, float dt);
typedef void (*srv_bt_proceed_fn)(void *body, const uint8_t *tr);

static srv_bt_integ_tr_fn  g_srv_orig_bt_integ_tr   = NULL;
static srv_bt_upd_inert_fn g_srv_orig_bt_upd_inert  = NULL;
static srv_bt_upd_act_fn   g_srv_orig_bt_upd_act    = NULL;

typedef void (*sj_srv_bt_task_fn)(int worker_idx, int num_threads, void *ctx);

struct SjSrvBtPool;

typedef struct SjSrvBtWorkerArg {
  struct SjSrvBtPool *pool;
  int                 worker_idx;
} SjSrvBtWorkerArg;

typedef struct SjSrvBtPool {
  int                num_threads;
  int                inited;
  int                stop;
  uint64_t           gen;
  int                active_workers;
  sj_srv_bt_task_fn  task_fn;
  void              *task_ctx;
  SRWLOCK            lock;
  CONDITION_VARIABLE work_cv;
  CONDITION_VARIABLE done_cv;
  HANDLE             threads[SJ_COMMON_BT_POOL_MAX_THREADS];
  SjSrvBtWorkerArg   wargs[SJ_COMMON_BT_POOL_MAX_THREADS];
} SjSrvBtPool;

SJ_SRV_API void sj_srv_bt_pool_run(SjSrvBtPool *pool, sj_srv_bt_task_fn fn, void *ctx);
static struct SjSrvBtPool *sj_srv_bt_get_active_pool(void);
static int sj_srv_bt_try_parallel_pred_uncon(struct SjSrvBtPool *pool,
                                             uint8_t **bodies, int32_t n,
                                             float dt,
                                             srv_bt_apply_damp_fn apply_damp,
                                             srv_bt_pred_integ_fn pred_tr);
static int sj_srv_bt_try_parallel_integrate(struct SjSrvBtPool *pool,
                                            uint8_t **bodies, int32_t n,
                                            float dt, int use_ccd);
static int sj_srv_bt_try_parallel_activation(struct SjSrvBtPool *pool,
                                             uint8_t **bodies, int32_t n,
                                             float dt, uint8_t disable_deact,
                                             float deact_time);
static int sj_srv_bt_try_parallel_sync_motion(struct SjSrvBtPool *pool,
                                              void *world, uint8_t *w,
                                              int sync_all,
                                              const void *motion_vtbl,
                                              int use_base_dt, float base_dt,
                                              float local_time,
                                              void (*sync_single)(void *, void *),
                                              void (*set_pos)(void *, const float[3]));
static int sj_srv_bt_try_parallel_dbvt_all_overlap(struct SjSrvBtPool *pool,
                                                   const uint8_t *pairs,
                                                   int32_t cnt,
                                                   int32_t start_idx,
                                                   int32_t num_clean);
SJ_SRV_API void sj_srv_bt_compound_calc_inertia_cached(const void *shape,
                                                       int32_t n_children,
                                                       const float local_aabb_min[3],
                                                       const float local_aabb_max[3],
                                                       float margin, float mass,
                                                       float out_inertia[3],
                                                       int *out_hit);
static int sj_srv_install_opt59d_sync_single(void);

static void sj_srv_bt_integrate_transforms_hook(void *world_ptr, float dt)
{
  uint8_t *w = (uint8_t *)world_ptr;
  int32_t n = SJ_ABI_RD(int32_t, w, SJ_BT_WORLD_WIN_OFF_NON_STATIC_BODIES_COUNT);
  uint8_t **bodies;
  int32_t i;
  int use_ccd;

  if (n <= 0)
    return;
  if (w[SJ_WIN_BT_WORLD_OFF_SPEC_CONTACT_REST] != 0u &&
      SJ_ABI_RD(int32_t, w, SJ_WIN_BT_WORLD_OFF_PRED_MANIFOLDS_SZ) > 0) {
    g_srv_orig_bt_integ_tr(world_ptr, dt);
    return;
  }

  bodies = *SJ_ABI_PTR(uint8_t **const, w, SJ_BT_WORLD_WIN_OFF_NON_STATIC_BODIES_DATA);
  use_ccd = (w[SJ_BT_WORLD_WIN_OFF_DISPATCH_INFO_CCD] != 0u) ? 1 : 0;

  if (sj_srv_bt_try_parallel_integrate(sj_srv_bt_get_active_pool(),
                                       bodies, n, dt, use_ccd))
    return;

  for (i = 0; i < n; i++) {
    uint8_t *body = bodies[i];
    int32_t act;
    if (i + 2 < n)
      __builtin_prefetch(bodies[i + 2], 1, 1);
    SJ_ABI_WR(float, body, SJ_BT_BODY_WIN_OFF_HIT_FRACTION, 1.0f);
    act = SJ_ABI_RD(int32_t, body, SJ_BT_BODY_WIN_OFF_ACTIVATION_STATE);
    if (act == 5 || act == 2 ||
        (SJ_ABI_RD(uint32_t, body, SJ_BT_BODY_WIN_OFF_COLLISION_FLAGS) & 3u) != 0u)
      continue;
    if (sj_srv_bt_integrate_body_zero_angvel(body, dt, use_ccd))
      continue;
    {
      uint8_t pred_tr[64];
      if (g_srv_orig_bt_pred_integ)
        g_srv_orig_bt_pred_integ(body, dt, pred_tr);
      else
        ((srv_bt_pred_integ_fn)(g_srv_base + g_srv_rvas->bullet.predict_integrated))(body, dt, pred_tr);
      ((srv_bt_proceed_fn)(g_srv_base + g_srv_rvas->bullet.proceed_to_tr))(body, pred_tr);
    }
  }
}

static void sj_srv_bt_update_inertia_hook(void *body_ptr)
{
  if (sj_srv_bt_update_inertia_tensor_fast((uint8_t *)body_ptr))
    return;
  g_srv_orig_bt_upd_inert(body_ptr);
}

static void sj_srv_bt_update_activation_hook(void *world_ptr, float dt)
{
  uint8_t *w = (uint8_t *)world_ptr;
  int32_t n = SJ_ABI_RD(int32_t, w, SJ_BT_WORLD_WIN_OFF_NON_STATIC_BODIES_COUNT);
  uint8_t **bodies;
  uint8_t disable_deact;
  float deact_time;
  int32_t i;

  if (n <= 0)
    return;
  bodies = *SJ_ABI_PTR(uint8_t **const, w, SJ_BT_WORLD_WIN_OFF_NON_STATIC_BODIES_DATA);
  disable_deact = *(const uint8_t *)(g_srv_base + g_srv_rvas->bullet.disable_deact_b);
  deact_time = *(const float *)(g_srv_base + g_srv_rvas->bullet.deact_time_f32);

  if (sj_srv_bt_try_parallel_activation(sj_srv_bt_get_active_pool(),
                                        bodies, n, dt, disable_deact, deact_time))
    return;

  for (i = 0; i < n; i++) {
    uint8_t *body = bodies[i];
    if (i + 2 < n)
      __builtin_prefetch(bodies[i + 2], 1, 1);
    if (!body)
      continue;
    sj_srv_bt_update_activation_body(body, dt, disable_deact, deact_time);
  }
}

static int sj_srv_install_opt18_bt_integ_fast(void)
{
  static const uint8_t sig_integ[16] = {
    0x48, 0x8b, 0xc4, 0x48, 0x89, 0x58, 0x08, 0x48,
    0x89, 0x68, 0x10, 0x48, 0x89, 0x70, 0x18, 0x57
  };
  static const uint8_t sig_proceed[5] = {
    0xe9, 0x0b, 0xfa, 0xff, 0xff
  };
  static const uint8_t sig_inert[16] = {
    0x48, 0x8b, 0xc4, 0x48, 0x81, 0xec, 0xd8, 0x00,
    0x00, 0x00, 0x0f, 0x29, 0x70, 0xe8, 0x0f, 0x29
  };
  static const uint8_t sig_act[16] = {
    0x48, 0x89, 0x6c, 0x24, 0x18, 0x48, 0x89, 0x7c,
    0x24, 0x20, 0x41, 0x54, 0x48, 0x83, 0xec, 0x60
  };
  uintptr_t orig = 0;
  int n = 0;

  if (sj_srv_verify_bytes(g_srv_rvas->bullet.proceed_to_tr, sig_proceed, sizeof(sig_proceed),
                          "btRigidBody::proceedToTransform") &&
      sj_srv_install_detour(g_srv_rvas->bullet.integ_transforms, sig_integ, sizeof(sig_integ), 11,
                            (uintptr_t)sj_srv_bt_integrate_transforms_hook, &orig,
                            "btDDW::integrateTransforms")) {
    g_srv_orig_bt_integ_tr = (srv_bt_integ_tr_fn)orig;
    n++;
  }
  orig = 0;
  if (sj_srv_install_detour(g_srv_rvas->bullet.update_inertia, sig_inert, sizeof(sig_inert), 10,
                            (uintptr_t)sj_srv_bt_update_inertia_hook, &orig,
                            "btRigidBody::updateInertiaTensor")) {
    g_srv_orig_bt_upd_inert = (srv_bt_upd_inert_fn)orig;
    n++;
  }
  orig = 0;
  if (sj_srv_install_detour(g_srv_rvas->bullet.update_act_state, sig_act, sizeof(sig_act), 10,
                            (uintptr_t)sj_srv_bt_update_activation_hook, &orig,
                            "btDDW::updateActivationState")) {
    g_srv_orig_bt_upd_act = (srv_bt_upd_act_fn)orig;
    n++;
  }
  return n;
}

/* =========================================================================
** Opt 19: Physics SetShape & Compound Inertia Fast (phys-setshape-fast)
**   - 19A: cPhysicsComponent::SetShape (0x09bc0b) 39B duplicate inertia /
**          setMassProps / updateInertiaTensor elimination (inline CF_STATIC_OBJECT)
**   - 19B: btCompoundShape::calculateLocalInertia (vtable slot 7) cached
**          m_localAabbMin (+0x40), m_localAabbMax (+0x50), m_collisionMargin (+0x6c)
** ========================================================================= */

#ifdef STARVEJIT_WIN64_SRV_UNIT_TEST
SJ_SRV_API uint32_t sj_srv_phys_setshape_fix_flags(uint32_t cur_flags, float mass)
{
  return sj_common_phys_setshape_fix_flags(cur_flags, mass);
}
#endif

SJ_SRV_API void sj_srv_bt_compound_calc_inertia(const float local_aabb_min[3],
                                                const float local_aabb_max[3],
                                                float margin, float mass,
                                                float out_inertia[3])
{
  sj_common_bt_compound_calc_inertia(local_aabb_min, local_aabb_max,
                                     margin, mass, out_inertia);
}

typedef void (*srv_bt_comp_calc_iner_fn)(const void *shape, float mass, float *out_inertia);
static srv_bt_comp_calc_iner_fn g_srv_orig_bt_comp_calc_iner = NULL;

static void sj_srv_bt_compound_calc_inertia_hook(const void *shape, float mass,
                                                 float *out_inertia)
{
  const uint8_t *s = (const uint8_t *)shape;
  const uintptr_t *vt = *(const uintptr_t *const *)s;
  int32_t n_children = SJ_ABI_RD(int32_t, s, SJ_WIN_BT_CSHAPE_OFF_CHILDREN_SZ);

  if (n_children > 0 &&
      vt[1] == (g_srv_base + g_srv_rvas->bullet.comp_get_aabb) &&
      vt[11] == (g_srv_base + g_srv_rvas->bullet.comp_get_margin)) {
    sj_srv_bt_compound_calc_inertia_cached(
        shape, n_children,
        SJ_ABI_CPTR(float, s, SJ_WIN_BT_CSHAPE_OFF_LOCAL_AABB_MIN),
        SJ_ABI_CPTR(float, s, SJ_WIN_BT_CSHAPE_OFF_LOCAL_AABB_MAX),
        SJ_ABI_RD(float, s, SJ_WIN_BT_CSHAPE_OFF_MARGIN),
        mass, out_inertia, NULL);
    return;
  }
  g_srv_orig_bt_comp_calc_iner(shape, mass, out_inertia);
}

static int sj_srv_install_opt19_phys_setshape_fast(void)
{
#if SJ_DST_WIN64_PHYS_SETSHAPE_DUP_LEN == 46u
  static const uint8_t exp_dup_tmpl[46] = {
    0x48, 0x8b, 0x8b, (uint8_t)SJ_PHYS_WIN_OFF_SHAPE, 0x00, 0x00, 0x00, /* mov rcx, [rbx+0xc8] */
    0x48, 0x8b, 0x01,                                                   /* mov rax, [rcx] */
    0xff, 0x50, 0x38,                                                   /* call [rax+0x38] */
    0x48, 0x8b, 0x8b, (uint8_t)SJ_PHYS_WIN_OFF_BODY, 0x00, 0x00, 0x00,  /* mov rcx, [rbx+0xb8] */
    0x4c, 0x8d, 0x44, 0x24, 0x20,                                       /* lea r8, [rsp+0x20] */
    0x41, 0x0f, 0x28, 0xc9,                                             /* movaps xmm1, xmm9 */
    0xe8, 0x00, 0x00, 0x00, 0x00,                                       /* call btRigidBody::setMassProps (masked) */
    0x48, 0x8b, 0x8b, (uint8_t)SJ_PHYS_WIN_OFF_BODY, 0x00, 0x00, 0x00,  /* mov rcx, [rbx+0xb8] */
    0xe8, 0x00, 0x00, 0x00, 0x00                                        /* call btRigidBody::updateInertiaTensor (computed) */
  };
  static const uint8_t mask_dup[46] = {
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
    0xff, 0xff, 0xff,
    0xff, 0xff, 0xff,
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
    0xff, 0xff, 0xff, 0xff, 0xff,
    0xff, 0xff, 0xff, 0xff,
    0xff, 0x00, 0x00, 0x00, 0x00,
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
    0xff, 0xff, 0xff, 0xff, 0xff
  };
  uint8_t exp_dup[46];
  int32_t rel_upd_iner;
  static const uint8_t patch_dup[46] = {
    0x48, 0x8b, 0x8b, (uint8_t)SJ_PHYS_WIN_OFF_BODY, 0x00, 0x00, 0x00, /* mov rcx, [rbx+0xb8] */
    0x8b, 0x81, 0xe8, 0x00, 0x00, 0x00,                                /* mov eax, [rcx+0xe8] */
    0x83, 0xe0, 0xfe,                                                  /* and eax, -2 */
    0x66, 0x0f, 0xef, 0xc0,                                            /* pxor xmm0, xmm0 */
    0x44, 0x0f, 0x2e, 0xc8,                                            /* ucomiss xmm9, xmm0 */
    0x7a, 0x05,                                                        /* jp +5 (NaN -> clear bit 0) */
    0x75, 0x03,                                                        /* jne +3 */
    0x83, 0xc8, 0x01,                                                  /* or eax, 1 */
    0x89, 0x81, 0xe8, 0x00, 0x00, 0x00,                                /* mov [rcx+0xe8], eax */
    0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90               /* 9 NOPs */
  };
#else
  static const uint8_t exp_dup_tmpl[39] = {
    0x48, 0x8b, 0x8b, 0x88, 0x00, 0x00, 0x00, /* mov rcx, [rbx+0x88] */
    0x48, 0x8b, 0x01,                         /* mov rax, [rcx] */
    0xff, 0x50, 0x38,                         /* call [rax+0x38] */
    0x48, 0x8b, 0x4b, 0x78,                   /* mov rcx, [rbx+0x78] */
    0x4c, 0x8d, 0x44, 0x24, 0x20,             /* lea r8, [rsp+0x20] */
    0x0f, 0x28, 0xcf,                         /* movaps xmm1, xmm7 */
    0xe8, 0x00, 0x00, 0x00, 0x00,             /* call btRigidBody::setMassProps (masked) */
    0x48, 0x8b, 0x4b, 0x78,                   /* mov rcx, [rbx+0x78] */
    0xe8, 0x00, 0x00, 0x00, 0x00              /* call btRigidBody::updateInertiaTensor (computed) */
  };
  static const uint8_t mask_dup[39] = {
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
    0xff, 0xff, 0xff,
    0xff, 0xff, 0xff,
    0xff, 0xff, 0xff, 0xff,
    0xff, 0xff, 0xff, 0xff, 0xff,
    0xff, 0xff, 0xff,
    0xff, 0x00, 0x00, 0x00, 0x00,
    0xff, 0xff, 0xff, 0xff,
    0xff, 0xff, 0xff, 0xff, 0xff
  };
  uint8_t exp_dup[39];
  int32_t rel_upd_iner;
  static const uint8_t patch_dup[39] = {
    0x48, 0x8b, 0x4b, 0x78,                   /* mov rcx, [rbx+0x78] */
    0x8b, 0x81, 0xe8, 0x00, 0x00, 0x00,       /* mov eax, [rcx+0xe8] */
    0x83, 0xe0, 0xfe,                         /* and eax, -2 */
    0x66, 0x0f, 0xef, 0xc0,                   /* pxor xmm0, xmm0 */
    0x0f, 0x2e, 0xf8,                         /* ucomiss xmm7, xmm0 */
    0x7a, 0x05,                               /* jp +5 (NaN -> clear bit 0) */
    0x75, 0x03,                               /* jne +3 */
    0x83, 0xc8, 0x01,                         /* or eax, 1 */
    0x89, 0x81, 0xe8, 0x00, 0x00, 0x00,       /* mov [rcx+0xe8], eax */
    0x90, 0x90, 0x90, 0x90, 0x90, 0x90        /* 6 NOPs */
  };
#endif
  uintptr_t orig = 0;
  int n = 0;

  memcpy(exp_dup, exp_dup_tmpl, sizeof(exp_dup));
  rel_upd_iner = (int32_t)((intptr_t)g_srv_rvas->bullet.update_inertia -
                           (intptr_t)(g_srv_rvas->bullet.phys_setshape_dup + SJ_DST_WIN64_PHYS_SETSHAPE_DUP_LEN));
  memcpy(exp_dup + SJ_DST_WIN64_PHYS_SETSHAPE_DUP_LEN - 4u, &rel_upd_iner, 4);

  if (sj_srv_patch_bytes_masked(g_srv_rvas->bullet.phys_setshape_dup, exp_dup, mask_dup,
                                sizeof(exp_dup), 0, patch_dup, sizeof(patch_dup),
                                "cPhysics::SetShape_dup"))
    n++;

  if (sj_srv_verify_vtable_slot(g_srv_rvas->bullet.comp_shape_vtbl, 1,
                                g_srv_rvas->bullet.comp_get_aabb, "btCompound::getAabb") &&
      sj_srv_verify_vtable_slot(g_srv_rvas->bullet.comp_shape_vtbl, 11,
                                g_srv_rvas->bullet.comp_get_margin, "btCompound::getMargin") &&
      sj_srv_patch_vtable_slot(g_srv_rvas->bullet.comp_shape_vtbl, 7,
                               g_srv_rvas->bullet.comp_calc_iner,
                               (uintptr_t)sj_srv_bt_compound_calc_inertia_hook,
                               &orig, "btCompound::calcLocalInertia")) {
    g_srv_orig_bt_comp_calc_iner = (srv_bt_comp_calc_iner_fn)orig;
    n++;
  }
  return n;
}

/* =========================================================================
** Opt 20: Bullet Physics Wave 5 (bt-phys-w5, MSVC x64)
**   - 20A: btDiscreteDynamicsWorld::predictUnconstrainedMotion (vtable slot 22)
**          powf skip + memo + inline zero-angVel predictIntegratedTransform
**   - 20B: cEntityManager::UpdateEntityPosition (0x117810) root fast path +
**          SpatialHash::UpdateEntityPosition (0x116880) O(1) same-cell skip
**   - 20C: btDbvtBroadphase::collide cleanup loop (0x391c88 -> 0x391d17)
**          SSE2 AABB overlap + branchless modular increment (eliminates idiv)
** ========================================================================= */

SJ_SRV_API int sj_srv_bt_predict_unconstrained_body(uint8_t *body, float dt,
                                                    SjSrvBtDampCache *dc)
{
  return sj_common_bt_predict_unconstrained_body(body, dt, dc);
}

/* Opt 25 (Opt 74B-1): Check whether every child in cEntity::mChildren is a
   transformless, lightless classified child (e.g., inventoryitem_classified)
   skipped by UpdateWorldTransform (ch->mTransform == NULL) and free of
   grandchildren, platform children, light/scene node, and platform_walk tag. */
SJ_SRV_API int sj_srv_ent_children_all_classified(const uint8_t *ent)
{
  return sj_common_ent_children_all_classified(ent);
}

SJ_SRV_API int sj_srv_em_update_pos_can_fast(const uint8_t *ent,
                                             uint8_t em_wake_enabled,
                                             float dx, float dy, float dz)
{
  return sj_common_em_update_pos_can_fast(ent, em_wake_enabled, dx, dy, dz, 1);
}

SJ_SRV_API int sj_srv_bt_dbvt_aabb_overlap_sse2(const float a_min[4],
                                                const float a_max[4],
                                                const float b_min[4],
                                                const float b_max[4])
{
  return sj_common_bt_dbvt_aabb_overlap_sse2(a_min, a_max, b_min, b_max);
}

SJ_SRV_API int32_t sj_srv_bt_dbvt_next_idx(int32_t idx, int32_t cnt)
{
  return sj_common_bt_dbvt_next_idx(idx, cnt);
}

typedef void (*srv_bt_pred_uncon_fn)(void *world, float dt);
typedef void (*srv_em_upd_pos_fn)(void *em, void *ent,
                                  const float *old_pos, const float *new_pos);
typedef void (*srv_sh_upd_pos_fn)(void *sh, void *ent, const float *xz);

static srv_bt_pred_uncon_fn g_srv_orig_bt_pred_uncon = NULL;
static srv_em_upd_pos_fn    g_srv_orig_em_upd_pos    = NULL;
static srv_sh_upd_pos_fn    g_srv_orig_sh_upd_pos    = NULL;
static SjSrvBtDampCache     g_srv_bt_pred_damp_cache;

static void sj_srv_bt_predict_uncon_hook(void *world, float dt)
{
  uint8_t *w = (uint8_t *)world;
  int32_t n, i;
  uint8_t **bodies;
  srv_bt_apply_damp_fn apply_damp;
  srv_bt_pred_integ_fn pred_tr;

  if (!w) {
    g_srv_orig_bt_pred_uncon(world, dt);
    return;
  }
  n = SJ_ABI_RD(int32_t, w, SJ_BT_WORLD_WIN_OFF_NON_STATIC_BODIES_COUNT);
  if (n <= 0)
    return;
  bodies = *SJ_ABI_PTR(uint8_t **const, w, SJ_BT_WORLD_WIN_OFF_NON_STATIC_BODIES_DATA);
  if (!bodies)
    return;
  apply_damp = g_srv_orig_bt_apply_damp
      ? g_srv_orig_bt_apply_damp
      : (srv_bt_apply_damp_fn)(g_srv_base + g_srv_rvas->bullet.apply_damping);
  pred_tr = g_srv_orig_bt_pred_integ
      ? g_srv_orig_bt_pred_integ
      : (srv_bt_pred_integ_fn)(g_srv_base + g_srv_rvas->bullet.predict_integrated);

  if (sj_srv_bt_try_parallel_pred_uncon(sj_srv_bt_get_active_pool(),
                                        bodies, n, dt, apply_damp, pred_tr))
    return;

  for (i = 0; i < n; i++) {
    uint8_t *body = bodies[i];
    if (i + 2 < n)
      __builtin_prefetch(bodies[i + 2], 1, 1);
    if (!body || (SJ_ABI_RD(uint32_t, body, SJ_BT_BODY_WIN_OFF_COLLISION_FLAGS) & 3u) != 0u)
      continue;
    if (!sj_srv_bt_predict_unconstrained_body(body, dt, &g_srv_bt_pred_damp_cache)) {
      apply_damp(body, dt);
      pred_tr(body, dt, SJ_ABI_PTR(uint8_t, body, SJ_BT_BODY_WIN_OFF_INTERP_WORLD_TRANSFORM));
    }
  }
}

static void sj_srv_sh_update_ent_pos_hook(void *sh_ptr, void *ent, const float *xz)
{
  const uint8_t *sh = (const uint8_t *)sh_ptr;
  float cell_sz;
  int32_t cx, cz;
  const SjMsvcTreeHeader *tree;
  const SjMsvcMapNode16 *head;

  if (!sh || !ent || !xz) {
    g_srv_orig_sh_upd_pos(sh_ptr, ent, xz);
    return;
  }
  cell_sz = SJ_ABI_RD(float, sh, SJ_SH_WIN_OFF_CELL_SIZE);
  cx = (int32_t)floorf(xz[0] / cell_sz);
  cz = (int32_t)floorf(xz[1] / cell_sz);

  /* VC9 x64 std::map<cEntity*, pair<int,int>> lower_bound via SjMsvcMapNode16 (sj_dst_abi.h). */
  tree = SJ_ABI_CPTR(SjMsvcTreeHeader, sh, SJ_SH_WIN_OFF_ENT_MAP);
  head = (const SjMsvcMapNode16 *)tree->head;
  if (head) {
    const SjMsvcMapNode16 *lb = head;
    const SjMsvcMapNode16 *node = (const SjMsvcMapNode16 *)head->links.parent;
    while (!sj_msvc_tree_is_nil(&node->links, SJ_MSVC_MAP16_ISNIL_OFF)) {
      if (SJ_ABI_RD(const void *, node->val, 0u) < ent) {
        node = (const SjMsvcMapNode16 *)node->links.right;
      } else {
        lb = node;
        node = (const SjMsvcMapNode16 *)node->links.left;
      }
    }
    if (lb != head && SJ_ABI_RD(const void *, lb->val, 0u) == ent) {
      uint64_t packed = SJ_ABI_RD(uint64_t, lb->val, sizeof(void *));
      if ((int32_t)packed == cx && (int32_t)(packed >> 32) == cz)
        return; /* Same SpatialHash cell -> O(1) instant return! */
    }
  }
  g_srv_fe_cell_epoch++;
  g_srv_orig_sh_upd_pos(sh_ptr, ent, xz);
}

static void sj_srv_em_update_ent_pos_hook(void *em, void *ent,
                                          const float *old_pos,
                                          const float *new_pos)
{
  static const float k_eps = 1.1920928955078125e-07f; /* FLT_EPSILON */
  uint8_t *m = (uint8_t *)em;
  uint8_t *e = (uint8_t *)ent;
  float dx, dy, dz;

  if (!m || !e || !old_pos || !new_pos) {
    g_srv_fe_cell_epoch++;
    g_srv_orig_em_upd_pos(em, ent, old_pos, new_pos);
    return;
  }
  if (e[SJ_ENT_WIN_OFF_IN_SPATIAL_HASH] == 0u)
    return;
  dx = new_pos[0] - old_pos[0];
  dy = new_pos[1] - old_pos[1];
  dz = new_pos[2] - old_pos[2];
  if (fabsf(dx) <= k_eps && fabsf(dy) <= k_eps && fabsf(dz) <= k_eps)
    return;

  sj_srv_fe_on_pos_change(old_pos[0], old_pos[2], new_pos[0], new_pos[2],
                          g_srv_fe_last_cell_sz);
  if (g_srv_orig_sh_upd_pos &&
      sj_srv_em_update_pos_can_fast(e, m[SJ_EM_WIN_OFF_SLEEP_ON], dx, dy, dz)) {
    void *sh = *SJ_ABI_PTR(void *const, m, SJ_EM_WIN_OFF_SPATIAL_HASH);
    if (sh) {
      float xz[2];
      xz[0] = SJ_ABI_RD(float, e, SJ_ENT_WIN_OFF_CACHED_POS_X);
      xz[1] = SJ_ABI_RD(float, e, SJ_ENT_WIN_OFF_CACHED_POS_Z);
      sj_srv_sh_update_ent_pos_hook(sh, ent, xz);
      return;
    }
  }
  g_srv_orig_em_upd_pos(em, ent, old_pos, new_pos);
}

#include "sj_asm_bridge_stencils.h"

typedef void (*srv_bt_calc_pairs_fn)(void *bp, void *disp);
static srv_bt_calc_pairs_fn g_srv_orig_calc_overlapping_pairs = NULL;
static int                  g_srv_dbvt_clean_midjmp_ok = 0;
static int                  g_srv_skip_dbvt_cleanup_once = 0;
static int                  g_srv_stage_set_needclean = 0;

static int sj_srv_bt_run_premasked_dbvt_collide(uint8_t *bp, uint8_t *pc,
                                                int32_t *out_added);

static void sj_srv_bt_dbvt_cleanup_pairs(uint8_t *bp, uint8_t *pc_arr,
                                         void *disp, int32_t num_clean)
{
  typedef void (*rem_pair_fn)(void *pc, void *p0, void *p1, void *disp);
  int32_t cnt, cid, done = 0, idx;
  void *pc;

  if (__builtin_expect(g_srv_bt_any_tombstones != 0, 0))
    sj_srv_bt_flush_all_tombstones();

  cnt = SJ_ABI_RD(int32_t, pc_arr, SJ_WIN_BT_ARR_OFF_SIZE);
  cid = SJ_ABI_RD(int32_t, bp, SJ_WIN_BT_DBVT_BP_OFF_CID);

  if (cnt <= 0) {
    SJ_ABI_WR(int32_t, bp, SJ_WIN_BT_DBVT_BP_OFF_CID, 0);
    return;
  }
  if (num_clean <= 0) {
    SJ_ABI_WR(int32_t, bp, SJ_WIN_BT_DBVT_BP_OFF_CID, (cid + num_clean) % cnt);
    return;
  }

  idx = cid % cnt;
  if (idx < 0) idx += cnt;

  if (num_clean <= cnt &&
      sj_srv_bt_try_parallel_dbvt_all_overlap(
          sj_srv_bt_get_active_pool(),
          *SJ_ABI_PTR(const uint8_t *const, pc_arr, SJ_WIN_BT_ARR_OFF_DATA),
          cnt, idx, num_clean)) {
    SJ_ABI_WR(int32_t, bp, SJ_WIN_BT_DBVT_BP_OFF_CID, (cid + num_clean) % cnt);
    return;
  }

  /* Single-pass bulk pair tombstone compaction when >= 64 pairs separate on a
     stock btHashedOverlappingPairCache (e.g. 52,164 loot pairs on T_fell+2..4). */
  pc = *SJ_ABI_PTR(void *const, bp, SJ_WIN_BT_DBVT_BP_OFF_PAIRCACHE);
  if (num_clean >= SJ_COMMON_BT_BULK_PAIR_THRESH && num_clean <= cnt &&
      sj_srv_bt_can_bulk_tombstone(pc)) {
    SjSrvBtPair *pairs = *SJ_ABI_PTR(SjSrvBtPair *const, pc_arr, SJ_WIN_BT_ARR_OFF_DATA);
    int32_t sep_idx[SJ_COMMON_BT_BULK_PAIR_THRESH];
    void   *sep_p0[SJ_COMMON_BT_BULK_PAIR_THRESH];
    void   *sep_p1[SJ_COMMON_BT_BULK_PAIR_THRESH];
    int32_t sep_cnt = 0;
    int32_t step = 0;
    int32_t cur = idx;

    while (step < num_clean) {
      SjSrvBtPair *pair = &pairs[cur];
      uint8_t *p0 = (uint8_t *)pair->p0;
      uint8_t *p1 = (uint8_t *)pair->p1;
      const uint8_t *n0 = SJ_ABI_RD(const uint8_t *, p0, SJ_WIN_BT_DBVT_PROXY_OFF_LEAF);
      const uint8_t *n1 = SJ_ABI_RD(const uint8_t *, p1, SJ_WIN_BT_DBVT_PROXY_OFF_LEAF);
      int32_t next_idx = sj_srv_bt_dbvt_next_idx(cur, cnt);
      if (step + 1 < num_clean) {
        const SjSrvBtPair *npair = &pairs[next_idx];
        __builtin_prefetch(npair, 0, 1);
        __builtin_prefetch(npair->p0, 0, 1);
        __builtin_prefetch(npair->p1, 0, 1);
      }
      if (!sj_srv_bt_dbvt_aabb_overlap_sse2(
              SJ_ABI_CPTR(float, n0, SJ_WIN_BT_DBVT_NODE_OFF_VOLUME_MIN),
              SJ_ABI_CPTR(float, n0, SJ_WIN_BT_DBVT_NODE_OFF_VOLUME_MAX),
              SJ_ABI_CPTR(float, n1, SJ_WIN_BT_DBVT_NODE_OFF_VOLUME_MIN),
              SJ_ABI_CPTR(float, n1, SJ_WIN_BT_DBVT_NODE_OFF_VOLUME_MAX))) {
        sep_idx[sep_cnt] = cur;
        sep_p0[sep_cnt]  = p0;
        sep_p1[sep_cnt]  = p1;
        sep_cnt++;
        if (sep_cnt == SJ_COMMON_BT_BULK_PAIR_THRESH) {
          int32_t k, total_sep = sep_cnt, new_cnt;
          SjSrvBtAdj *adj;
          for (k = 0; k < sep_cnt; k++) {
            SjSrvBtPair *pr = &pairs[sep_idx[k]];
            if (pr->algorithm != NULL)
              g_srv_bt_clean_pair(pc, pr, disp);
            pr->p0 = NULL;
            pr->p1 = NULL;
            pr->algorithm = NULL;
            pr->internal_info1 = NULL;
          }
          cur = next_idx;
          step++;
          for (; step < num_clean; step++) {
            SjSrvBtPair *pr = &pairs[cur];
            uint8_t *q0 = (uint8_t *)pr->p0;
            uint8_t *q1 = (uint8_t *)pr->p1;
            const uint8_t *m0 = SJ_ABI_RD(const uint8_t *, q0, SJ_WIN_BT_DBVT_PROXY_OFF_LEAF);
            const uint8_t *m1 = SJ_ABI_RD(const uint8_t *, q1, SJ_WIN_BT_DBVT_PROXY_OFF_LEAF);
            next_idx = sj_srv_bt_dbvt_next_idx(cur, cnt);
            if (step + 1 < num_clean) {
              const SjSrvBtPair *npair = &pairs[next_idx];
              __builtin_prefetch(npair, 0, 1);
              __builtin_prefetch(npair->p0, 0, 1);
              __builtin_prefetch(npair->p1, 0, 1);
            }
            if (!sj_srv_bt_dbvt_aabb_overlap_sse2(
                    SJ_ABI_CPTR(float, m0, SJ_WIN_BT_DBVT_NODE_OFF_VOLUME_MIN),
                    SJ_ABI_CPTR(float, m0, SJ_WIN_BT_DBVT_NODE_OFF_VOLUME_MAX),
                    SJ_ABI_CPTR(float, m1, SJ_WIN_BT_DBVT_NODE_OFF_VOLUME_MIN),
                    SJ_ABI_CPTR(float, m1, SJ_WIN_BT_DBVT_NODE_OFF_VOLUME_MAX))) {
              if (pr->algorithm != NULL)
                g_srv_bt_clean_pair(pc, pr, disp);
              pr->p0 = NULL;
              pr->p1 = NULL;
              pr->algorithm = NULL;
              pr->internal_info1 = NULL;
              total_sep++;
            }
            cur = next_idx;
          }
          /* Note: stock removeOverlappingPair does NOT touch gOverlappingPairs. */
          new_cnt = sj_common_bt_paircache_compact_and_rehash(pc);
          adj = sj_srv_bt_get_sidecar(pc, 0);
          if (adj)
            (void)sj_srv_bt_rebuild_sidecar(adj, (const SjSrvBtHashedCache *)pc);
          if (new_cnt <= 0) {
            SJ_ABI_WR(int32_t, bp, SJ_WIN_BT_DBVT_BP_OFF_CID, 0);
          } else {
            int32_t rem_clean = num_clean - total_sep;
            if (rem_clean < 0) rem_clean = 0;
            cid = SJ_ABI_RD(int32_t, bp, SJ_WIN_BT_DBVT_BP_OFF_CID);
            SJ_ABI_WR(int32_t, bp, SJ_WIN_BT_DBVT_BP_OFF_CID, (cid + rem_clean) % new_cnt);
          }
          return;
        }
      }
      cur = next_idx;
      step++;
    }

    if (sep_cnt == 0) {
      SJ_ABI_WR(int32_t, bp, SJ_WIN_BT_DBVT_BP_OFF_CID, (cid + num_clean) % cnt);
      return;
    }
    {
      void *const *pc_vtbl = *(void *const *const *)pc;
      rem_pair_fn rem_fn = (rem_pair_fn)pc_vtbl[2];
      int32_t k;
      for (k = 0; k < sep_cnt; k++)
        rem_fn(pc, sep_p0[k], sep_p1[k], disp);
      cnt = SJ_ABI_RD(int32_t, pc_arr, SJ_WIN_BT_ARR_OFF_SIZE);
      if (cnt <= 0) {
        SJ_ABI_WR(int32_t, bp, SJ_WIN_BT_DBVT_BP_OFF_CID, 0);
      } else {
        int32_t rem_clean = num_clean - sep_cnt;
        cid = SJ_ABI_RD(int32_t, bp, SJ_WIN_BT_DBVT_BP_OFF_CID);
        SJ_ABI_WR(int32_t, bp, SJ_WIN_BT_DBVT_BP_OFF_CID, (cid + rem_clean) % cnt);
      }
      return;
    }
  }

  while (done < num_clean) {
    uint8_t *pairs = *SJ_ABI_PTR(uint8_t *const, pc_arr, SJ_WIN_BT_ARR_OFF_DATA);
    uint8_t *pair = pairs + (size_t)idx * SJ_WIN_BT_PAIR_STRIDE;
    uint8_t *p0 = *SJ_ABI_PTR(uint8_t *const, pair, SJ_WIN_BT_PAIR_OFF_P0);
    uint8_t *p1 = *SJ_ABI_PTR(uint8_t *const, pair, SJ_WIN_BT_PAIR_OFF_P1);
    const uint8_t *n0 = SJ_ABI_RD(const uint8_t *, p0, SJ_WIN_BT_DBVT_PROXY_OFF_LEAF);
    const uint8_t *n1 = SJ_ABI_RD(const uint8_t *, p1, SJ_WIN_BT_DBVT_PROXY_OFF_LEAF);
    int32_t next_idx = sj_srv_bt_dbvt_next_idx(idx, cnt);
    if (done + 1 < num_clean) {
      uint8_t *npair = pairs + (size_t)next_idx * SJ_WIN_BT_PAIR_STRIDE;
      __builtin_prefetch(npair, 0, 1);
      __builtin_prefetch(*SJ_ABI_PTR(void *const, npair, SJ_WIN_BT_PAIR_OFF_P0), 0, 1);
      __builtin_prefetch(*SJ_ABI_PTR(void *const, npair, SJ_WIN_BT_PAIR_OFF_P1), 0, 1);
    }
    if (sj_srv_bt_dbvt_aabb_overlap_sse2(
            SJ_ABI_CPTR(float, n0, SJ_WIN_BT_DBVT_NODE_OFF_VOLUME_MIN),
            SJ_ABI_CPTR(float, n0, SJ_WIN_BT_DBVT_NODE_OFF_VOLUME_MAX),
            SJ_ABI_CPTR(float, n1, SJ_WIN_BT_DBVT_NODE_OFF_VOLUME_MIN),
            SJ_ABI_CPTR(float, n1, SJ_WIN_BT_DBVT_NODE_OFF_VOLUME_MAX))) {
      done++;
      idx = next_idx;
    } else {
      void *pc = *SJ_ABI_PTR(void *const, bp, SJ_WIN_BT_DBVT_BP_OFF_PAIRCACHE);
      void *const *pc_vtbl = *(void *const *const *)pc;
      /* MSVC btOverlappingPairCache::removeOverlappingPair is vtbl slot 2 (+0x10). */
      ((rem_pair_fn)pc_vtbl[2])(pc, p0, p1, disp);
      num_clean--;
      cnt = SJ_ABI_RD(int32_t, pc_arr, SJ_WIN_BT_ARR_OFF_SIZE);
      if (done >= num_clean || cnt <= 0)
        break;
      cid = SJ_ABI_RD(int32_t, bp, SJ_WIN_BT_DBVT_BP_OFF_CID);
      idx = (cid + done) % cnt;
      if (idx < 0) idx += cnt;
    }
  }
  if (cnt <= 0) {
    SJ_ABI_WR(int32_t, bp, SJ_WIN_BT_DBVT_BP_OFF_CID, 0);
  } else {
    cid = SJ_ABI_RD(int32_t, bp, SJ_WIN_BT_DBVT_BP_OFF_CID);
    SJ_ABI_WR(int32_t, bp, SJ_WIN_BT_DBVT_BP_OFF_CID, (cid + num_clean) % cnt);
  }
}

SJ_SRV_API void sj_srv_bt_dbvt_cleanup_midjmp_entry(uint8_t *bp, void *disp,
                                                    int32_t num_clean);
SJ_SRV_API void sj_srv_emit_bt_dbvt_cleanup_midjmp(uint8_t *stub,
                                                   uintptr_t fn_addr,
                                                   uintptr_t end_addr);

SJ_SRV_API void sj_srv_bt_dbvt_cleanup_midjmp_entry(uint8_t *bp, void *disp,
                                                    int32_t num_clean)
{
  typedef uint8_t *(*get_pair_arr_fn)(void *pc);
  void *pc;
  void *const *pc_vtbl;
  uint8_t *pc_arr;
  if (!bp)
    return;
  if (__builtin_expect(g_srv_skip_dbvt_cleanup_once != 0, 0)) {
    g_srv_stage_set_needclean = 1;
    return;
  }
  pc = *SJ_ABI_PTR(void *const, bp, SJ_WIN_BT_DBVT_BP_OFF_PAIRCACHE);
  if (!pc)
    return;
  pc_vtbl = *(void *const *const *)pc;
  /* MSVC btOverlappingPairCache::getOverlappingPairArrayPtr is vtbl slot 6 (+0x30). */
  pc_arr = ((get_pair_arr_fn)pc_vtbl[6])(pc);
  if (!pc_arr)
    return;
  sj_srv_bt_dbvt_cleanup_pairs(bp, pc_arr, disp, num_clean);
}

typedef struct SjSrvDbvtStackPair {
  const uint8_t *a;
  const uint8_t *b;
} SjSrvDbvtStackPair;

typedef struct SjSrvBpCandidate {
  uint64_t key; /* ((uint64_t)(uint32_t)uid0 << 32) | (uint32_t)uid1 (uid0 <= uid1) */
  void    *p0;
  void    *p1;
} SjSrvBpCandidate;

typedef struct SjSrvBpWorkerBuf {
  SjSrvBpCandidate *items;
  size_t            cnt;
  size_t            cap;
} SjSrvBpWorkerBuf;

typedef struct SjSrvDbvtCollideJob {
  const SjSrvDbvtStackPair *work;
  size_t                    n_work;
  const void               *pair_cache;
} SjSrvDbvtCollideJob;

static SjSrvBpWorkerBuf  g_srv_bp_wbufs[SJ_COMMON_BT_POOL_MAX_THREADS];
static SjSrvBpCandidate *g_srv_bp_merged = NULL;
static size_t            g_srv_bp_merged_cap = 0;

static inline int sj_srv_dbvt_node_overlap(const uint8_t *a, const uint8_t *b)
{
  return sj_srv_bt_dbvt_aabb_overlap_sse2(
      SJ_ABI_CPTR(float, a, SJ_WIN_BT_DBVT_NODE_OFF_VOLUME_MIN),
      SJ_ABI_CPTR(float, a, SJ_WIN_BT_DBVT_NODE_OFF_VOLUME_MAX),
      SJ_ABI_CPTR(float, b, SJ_WIN_BT_DBVT_NODE_OFF_VOLUME_MIN),
      SJ_ABI_CPTR(float, b, SJ_WIN_BT_DBVT_NODE_OFF_VOLUME_MAX));
}

static size_t sj_srv_expand_dbvt_frontier(SjSrvDbvtStackPair cur_q[512],
                                          size_t n_cur, size_t target)
{
  SjSrvDbvtStackPair nxt_q[512];
  size_t i;
  int rounds;
  if (n_cur >= 512u)
    return 512u;
  for (rounds = 0; rounds < 8 && n_cur < target; rounds++) {
    size_t n_nxt = 0u;
    int any_split = 0;
    for (i = 0u; i < n_cur; i++) {
      const uint8_t *a = cur_q[i].a;
      const uint8_t *b = cur_q[i].b;
      const uint8_t *ac0, *ac1, *bc0, *bc1;
      if (n_nxt + 4u + (n_cur - 1u - i) > 512u) {
        size_t rem = n_cur - i;
        memcpy(&nxt_q[n_nxt], &cur_q[i], rem * sizeof(SjSrvDbvtStackPair));
        n_nxt += rem;
        break;
      }
      ac1 = SJ_ABI_RD(const uint8_t *, a, SJ_WIN_BT_DBVT_NODE_OFF_CHILD1);
      if (a == b) {
        if (ac1 != NULL) {
          ac0 = SJ_ABI_RD(const uint8_t *, a, SJ_WIN_BT_DBVT_NODE_OFF_CHILD0);
          nxt_q[n_nxt].a = ac0; nxt_q[n_nxt].b = ac0; n_nxt++;
          nxt_q[n_nxt].a = ac1; nxt_q[n_nxt].b = ac1; n_nxt++;
          nxt_q[n_nxt].a = ac0; nxt_q[n_nxt].b = ac1; n_nxt++;
          any_split = 1;
        }
        continue;
      }
      if (!sj_srv_dbvt_node_overlap(a, b))
        continue;
      bc1 = SJ_ABI_RD(const uint8_t *, b, SJ_WIN_BT_DBVT_NODE_OFF_CHILD1);
      if (ac1 != NULL) {
        ac0 = SJ_ABI_RD(const uint8_t *, a, SJ_WIN_BT_DBVT_NODE_OFF_CHILD0);
        if (bc1 != NULL) {
          bc0 = SJ_ABI_RD(const uint8_t *, b, SJ_WIN_BT_DBVT_NODE_OFF_CHILD0);
          nxt_q[n_nxt].a = ac0; nxt_q[n_nxt].b = bc0; n_nxt++;
          nxt_q[n_nxt].a = ac1; nxt_q[n_nxt].b = bc0; n_nxt++;
          nxt_q[n_nxt].a = ac0; nxt_q[n_nxt].b = bc1; n_nxt++;
          nxt_q[n_nxt].a = ac1; nxt_q[n_nxt].b = bc1; n_nxt++;
          any_split = 1;
        } else {
          nxt_q[n_nxt].a = ac0; nxt_q[n_nxt].b = b; n_nxt++;
          nxt_q[n_nxt].a = ac1; nxt_q[n_nxt].b = b; n_nxt++;
          any_split = 1;
        }
      } else if (bc1 != NULL) {
        bc0 = SJ_ABI_RD(const uint8_t *, b, SJ_WIN_BT_DBVT_NODE_OFF_CHILD0);
        nxt_q[n_nxt].a = a; nxt_q[n_nxt].b = bc0; n_nxt++;
        nxt_q[n_nxt].a = a; nxt_q[n_nxt].b = bc1; n_nxt++;
        any_split = 1;
      } else {
        nxt_q[n_nxt++] = cur_q[i];
      }
    }
    memcpy(cur_q, nxt_q, n_nxt * sizeof(SjSrvDbvtStackPair));
    n_cur = n_nxt;
    if (!any_split || n_cur == 0u)
      break;
  }
  return n_cur;
}

static void sj_srv_dbvt_collide_worker(int wid, int nt, void *vctx)
{
  const SjSrvDbvtCollideJob *job = (const SjSrvDbvtCollideJob *)vctx;
  SjSrvBpWorkerBuf *wb = &g_srv_bp_wbufs[wid];
  SjSrvDbvtStackPair inline_stk[1024];
  SjSrvDbvtStackPair *stk = inline_stk;
  size_t cap = 1024u, w;

  wb->cnt = 0u;
  for (w = (size_t)wid; w < job->n_work; w += (size_t)nt) {
    size_t sp = 0u;
    stk[sp++] = job->work[w];
    while (sp > 0u) {
      const uint8_t *a = stk[--sp].a;
      const uint8_t *b = stk[sp].b;
      const uint8_t *ac0, *ac1, *bc0, *bc1;

      if (sp + 4u > cap) {
        size_t ncap = cap * 2u;
        SjSrvDbvtStackPair *ns = (stk == inline_stk)
            ? (SjSrvDbvtStackPair *)malloc(ncap * sizeof(SjSrvDbvtStackPair))
            : (SjSrvDbvtStackPair *)realloc(stk, ncap * sizeof(SjSrvDbvtStackPair));
        if (!ns) break;
        if (stk == inline_stk)
          memcpy(ns, inline_stk, sp * sizeof(SjSrvDbvtStackPair));
        stk = ns;
        cap = ncap;
      }

      ac1 = SJ_ABI_RD(const uint8_t *, a, SJ_WIN_BT_DBVT_NODE_OFF_CHILD1);
      if (a == b) {
        if (ac1 != NULL) {
          ac0 = SJ_ABI_RD(const uint8_t *, a, SJ_WIN_BT_DBVT_NODE_OFF_CHILD0);
          stk[sp].a = ac0; stk[sp].b = ac0; sp++;
          stk[sp].a = ac1; stk[sp].b = ac1; sp++;
          stk[sp].a = ac0; stk[sp].b = ac1; sp++;
        }
        continue;
      }
      if (!sj_srv_dbvt_node_overlap(a, b))
        continue;
      bc1 = SJ_ABI_RD(const uint8_t *, b, SJ_WIN_BT_DBVT_NODE_OFF_CHILD1);
      if (ac1 != NULL) {
        ac0 = SJ_ABI_RD(const uint8_t *, a, SJ_WIN_BT_DBVT_NODE_OFF_CHILD0);
        if (bc1 != NULL) {
          bc0 = SJ_ABI_RD(const uint8_t *, b, SJ_WIN_BT_DBVT_NODE_OFF_CHILD0);
          stk[sp].a = ac0; stk[sp].b = bc0; sp++;
          stk[sp].a = ac1; stk[sp].b = bc0; sp++;
          stk[sp].a = ac0; stk[sp].b = bc1; sp++;
          stk[sp].a = ac1; stk[sp].b = bc1; sp++;
        } else {
          stk[sp].a = ac0; stk[sp].b = b; sp++;
          stk[sp].a = ac1; stk[sp].b = b; sp++;
        }
      } else if (bc1 != NULL) {
        bc0 = SJ_ABI_RD(const uint8_t *, b, SJ_WIN_BT_DBVT_NODE_OFF_CHILD0);
        stk[sp].a = a; stk[sp].b = bc0; sp++;
        stk[sp].a = a; stk[sp].b = bc1; sp++;
      } else {
        uint8_t *p0 = *SJ_ABI_PTR(uint8_t *const, a, SJ_WIN_BT_DBVT_NODE_OFF_CHILD0);
        uint8_t *p1 = *SJ_ABI_PTR(uint8_t *const, b, SJ_WIN_BT_DBVT_NODE_OFF_CHILD0);
        int16_t g0, m0, g1, m1;
        int32_t id0, id1;
        if (!p0 || !p1 || p0 == p1)
          continue;
        g0 = SJ_ABI_RD(int16_t, p0, SJ_BT_PROXY_WIN_OFF_COLLISION_FILTER_GROUP);
        m0 = SJ_ABI_RD(int16_t, p0, SJ_BT_PROXY_WIN_OFF_COLLISION_FILTER_MASK);
        g1 = SJ_ABI_RD(int16_t, p1, SJ_BT_PROXY_WIN_OFF_COLLISION_FILTER_GROUP);
        m1 = SJ_ABI_RD(int16_t, p1, SJ_BT_PROXY_WIN_OFF_COLLISION_FILTER_MASK);
        if ((g0 & m1) == 0 || (g1 & m0) == 0)
          continue;
        if (job->pair_cache && sj_common_bt_paircache_contains(job->pair_cache, p0, p1))
          continue;
        if (wb->cnt == wb->cap) {
          size_t ncap = (wb->cap > 0u) ? (wb->cap * 2u) : 128u;
          SjSrvBpCandidate *ni = (SjSrvBpCandidate *)realloc(
              wb->items, ncap * sizeof(SjSrvBpCandidate));
          if (!ni) continue;
          wb->items = ni;
          wb->cap = ncap;
        }
        id0 = SJ_ABI_RD(int32_t, p0, SJ_WIN_BT_PROXY_OFF_UID);
        id1 = SJ_ABI_RD(int32_t, p1, SJ_WIN_BT_PROXY_OFF_UID);
        if (id0 <= id1) {
          wb->items[wb->cnt].key = ((uint64_t)(uint32_t)id0 << 32) | (uint32_t)id1;
          wb->items[wb->cnt].p0  = p0;
          wb->items[wb->cnt].p1  = p1;
        } else {
          wb->items[wb->cnt].key = ((uint64_t)(uint32_t)id1 << 32) | (uint32_t)id0;
          wb->items[wb->cnt].p0  = p1;
          wb->items[wb->cnt].p1  = p0;
        }
        wb->cnt++;
      }
    }
  }
  if (stk != inline_stk)
    free(stk);
}

static int sj_srv_bp_cand_cmp(const void *a, const void *b)
{
  uint64_t ka = ((const SjSrvBpCandidate *)a)->key;
  uint64_t kb = ((const SjSrvBpCandidate *)b)->key;
  return (ka > kb) - (ka < kb);
}

SJ_SRV_API int32_t
sj_srv_bt_premasked_dbvt_collide_trees(SjSrvBtPool *pool,
                                       const uint8_t *root0,
                                       const uint8_t *root1,
                                       void *pair_cache,
                                       void *(*add_fn)(void *pc, void *p0, void *p1),
                                       int allow_batch_raw)
{
  SjSrvDbvtStackPair cur_q[512];
  SjSrvDbvtCollideJob job;
  size_t n_cur = 0u, total_new = 0u, i;
  int nw = (pool && pool->inited && pool->num_threads >= 2) ? pool->num_threads : 1;
  int w, used_workers;
  int32_t committed = 0;

  if (!root0 || !add_fn)
    return 0;
  if (nw > SJ_COMMON_BT_POOL_MAX_THREADS)
    nw = SJ_COMMON_BT_POOL_MAX_THREADS;

  if (root1) {
    cur_q[n_cur].a = root0;
    cur_q[n_cur].b = root1;
    n_cur++;
  }
  cur_q[n_cur].a = root0;
  cur_q[n_cur].b = root0;
  n_cur++;

  if (nw >= 2) {
    size_t target = (size_t)nw * 32u;
    if (target > 256u) target = 256u;
    n_cur = sj_srv_expand_dbvt_frontier(cur_q, n_cur, target);
  }
  if (n_cur == 0u)
    return 0;

  job.work       = cur_q;
  job.n_work     = n_cur;
  job.pair_cache = pair_cache;

  if (nw >= 2 && n_cur >= 16u) {
    sj_srv_bt_pool_run(pool, sj_srv_dbvt_collide_worker, &job);
    used_workers = nw;
  } else {
    sj_srv_dbvt_collide_worker(0, 1, &job);
    used_workers = 1;
  }

  for (w = 0; w < used_workers; w++)
    total_new += g_srv_bp_wbufs[w].cnt;
  if (total_new == 0u)
    return 0;

  if (total_new > g_srv_bp_merged_cap) {
    size_t ncap = total_new + 256u;
    SjSrvBpCandidate *nm = (SjSrvBpCandidate *)realloc(
        g_srv_bp_merged, ncap * sizeof(SjSrvBpCandidate));
    if (!nm)
      return 0;
    g_srv_bp_merged = nm;
    g_srv_bp_merged_cap = ncap;
  }
  {
    size_t off = 0u;
    for (w = 0; w < used_workers; w++) {
      size_t cnt = g_srv_bp_wbufs[w].cnt;
      if (cnt > 0u) {
        memcpy(g_srv_bp_merged + off, g_srv_bp_wbufs[w].items,
               cnt * sizeof(SjSrvBpCandidate));
        off += cnt;
      }
    }
  }
  if (total_new > 1u)
    qsort(g_srv_bp_merged, total_new, sizeof(SjSrvBpCandidate), sj_srv_bp_cand_cmp);

  {
    int batch_raw = 0;
    if (allow_batch_raw && pair_cache && g_srv_orig_bt_add && total_new >= 512u) {
      int32_t old_sz = ((const SjSrvBtHashedCache *)pair_cache)->m_size;
      if ((int32_t)total_new >= (old_sz >> 1))
        batch_raw = 1;
    }
    for (i = 0u; i < total_new; i++) {
      if (i > 0u && g_srv_bp_merged[i].key == g_srv_bp_merged[i - 1u].key)
        continue;
      if (i + 4u < total_new) {
        __builtin_prefetch(g_srv_bp_merged[i + 4u].p0, 0, 1);
        __builtin_prefetch(g_srv_bp_merged[i + 4u].p1, 0, 1);
      }
      if (batch_raw)
        (void)g_srv_orig_bt_add(pair_cache, g_srv_bp_merged[i].p0, g_srv_bp_merged[i].p1);
      else
        (void)add_fn(pair_cache, g_srv_bp_merged[i].p0, g_srv_bp_merged[i].p1);
      committed++;
    }
    if (batch_raw) {
      SjSrvBtAdj *adj = sj_srv_bt_get_sidecar(pair_cache, 0);
      if (adj)
        (void)sj_srv_bt_rebuild_sidecar(adj, (const SjSrvBtHashedCache *)pair_cache);
    }
  }
  return committed;
}

static int sj_srv_bt_run_premasked_dbvt_collide(uint8_t *bp, uint8_t *pc,
                                                int32_t *out_added)
{
  typedef void *(*add_pair_fn_t)(void *pc, void *p0, void *p1);
  const uint8_t *root0 = SJ_ABI_RD(const uint8_t *, bp, SJ_WIN_BT_DBVT_BP_OFF_SET0_ROOT);
  const uint8_t *root1 = SJ_ABI_RD(const uint8_t *, bp, SJ_WIN_BT_DBVT_BP_OFF_SET1_ROOT);
  add_pair_fn_t add_fn =
      (add_pair_fn_t)(*(void *const *const *)pc)[SJ_BT_PCACHE_VSLOT_ADD_PAIR];
  int32_t added = sj_srv_bt_premasked_dbvt_collide_trees(
      sj_srv_bt_get_active_pool(), root0, root1, pc, add_fn, 1);
  if (out_added)
    *out_added = added;
  return 1;
}

/* Opt 55A (Win64): Pre-masked & parallel btDbvtBroadphase::calculateOverlappingPairs
   (dbvt_bp_vtbl[7]). Rejects 280k-1.29M ITEMS-vs-ITEMS overlapping leaf pairs at
   the btDbvt leaf test BEFORE addOverlappingPair! */
static void sj_srv_bt_calc_overlapping_pairs_hook(void *bp_ptr, void *disp)
{
  uint8_t *bp = (uint8_t *)bp_ptr;
  uint8_t *pc;

  if (!bp || !g_srv_dbvt_clean_midjmp_ok || sj_srv_is_pure_client() ||
      bp[SJ_WIN_BT_DBVT_BP_OFF_DEFER_COLLIDE] == 0u) {
    g_srv_orig_calc_overlapping_pairs(bp_ptr, disp);
    return;
  }

  pc = *SJ_ABI_PTR(uint8_t *const, bp, SJ_WIN_BT_DBVT_BP_OFF_PAIRCACHE);
  if (!pc || *(void *const *)pc != (void *)(g_srv_base + g_srv_rvas->bullet.cache_vtable) ||
      *SJ_ABI_PTR(void *const, pc, SJ_WIN_BT_PCACHE_OFF_FILTER_CB) != NULL) {
    g_srv_orig_calc_overlapping_pairs(bp_ptr, disp);
    return;
  }

  if (__builtin_expect(g_srv_bt_any_tombstones != 0, 0))
    sj_srv_bt_flush_all_tombstones();

  {
    /* 1. Run stock optimizeIncremental + stageRoots demotion with m_deferedcollide
          temporarily 0 and cleanup deferred until after collideTT. */
    uint8_t saved_needclean = bp[0x11eu];
    int32_t added_pairs = 0;

    bp[SJ_WIN_BT_DBVT_BP_OFF_DEFER_COLLIDE] = 0u;
    bp[0x11eu] = 0u;
    g_srv_skip_dbvt_cleanup_once = 1;
    g_srv_stage_set_needclean = 0;
    g_srv_orig_calc_overlapping_pairs(bp_ptr, disp);
    g_srv_skip_dbvt_cleanup_once = 0;
    bp[SJ_WIN_BT_DBVT_BP_OFF_DEFER_COLLIDE] = 1u;

    /* 2. Run pre-masked parallel/serial SSE2 btDbvt collideTT(root0, root1) +
          collideTT(root0, root0), committing new pairs in deterministic ascending
          (uid0, uid1) order. */
    (void)sj_srv_bt_run_premasked_dbvt_collide(bp, pc, &added_pairs);

    /* 3. Run separated-pair cleanup if m_needcleanup was set before or by stageRoots. */
    if (saved_needclean != 0u || g_srv_stage_set_needclean != 0) {
      SjSrvBtHashedCache *cache = (SjSrvBtHashedCache *)pc;
      int32_t cnt = cache->m_size;
      if (cnt > 0) {
        int32_t newpairs = 1 + added_pairs;
        int32_t cupdates = SJ_ABI_RD(int32_t, bp, 0xf8u);
        int32_t cupd = (int32_t)(((int64_t)cnt * (int64_t)cupdates) / 100);
        int32_t num_clean = (cupd > newpairs) ? cupd : newpairs;
        if (num_clean > cnt) num_clean = cnt;
        sj_srv_bt_dbvt_cleanup_pairs(bp, pc + 0x08u, disp, num_clean);
      }
    }
    SJ_ABI_WR(int32_t, bp, 0xfcu, 1);
    bp[0x11eu] = 0u;
  }
}

SJ_SRV_API void sj_srv_emit_bt_dbvt_cleanup_midjmp(uint8_t *stub,
                                                   uintptr_t fn_addr,
                                                   uintptr_t end_addr)
{
  _Static_assert(sizeof(sj_stencil_win64_bt_dbvt_cleanup_midjmp) <= 64,
                 "Win64 btDbvt cleanup midjmp stencil must fit in 64B island slot");
  memset(stub, 0x90, 64);
  memcpy(stub, sj_stencil_win64_bt_dbvt_cleanup_midjmp,
         sizeof(sj_stencil_win64_bt_dbvt_cleanup_midjmp));
  sj_bridge_patch_u64(stub, SJ_STENCIL_WIN64_DBVT_CLEANUP_ADDR64_FN,
                      (uint64_t)fn_addr);
  sj_bridge_patch_u64(stub, SJ_STENCIL_WIN64_DBVT_CLEANUP_ADDR64_END,
                      (uint64_t)end_addr);
}

static int sj_srv_install_opt20_bt_phys_w5(void)
{
  static const uint8_t sig_pred_u[16] = {
    0x48, 0x89, 0x5c, 0x24, 0x18, 0x56, 0x48, 0x83,
    0xec, 0x30, 0x33, 0xdb, 0x0f, 0x29, 0x74, 0x24
  };
  static const uint8_t sig_em_pos[16] = { SJ_WIN_SIG_EM_UPD_ENT_POS };
  static const uint8_t sig_sh_pos[16] = {
    0x48, 0x89, 0x54, 0x24, 0x10, 0x53, 0x55, 0x56,
    0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57
  };
  static const uint8_t sig_dbvt_cln[16] = {
    0x85, 0xf6, 0x7e, 0x6a, 0x0f, 0x1f, 0x40, 0x00,
    0x8b, 0x87, 0x14, 0x01, 0x00, 0x00, 0x03, 0xc3
  };
  uintptr_t orig = 0;
  int n = 0;

  memset(&g_srv_bt_pred_damp_cache, 0, sizeof(g_srv_bt_pred_damp_cache));

  /* 20A: btDiscreteDynamicsWorld::predictUnconstrainedMotion (vtable 0x4b9470 slot 22) */
  if (sj_srv_verify_bytes(g_srv_rvas->bullet.pred_uncon, sig_pred_u, sizeof(sig_pred_u),
                          "btDDW::predictUnconstrainedMotion") &&
      sj_srv_patch_vtable_slot(g_srv_rvas->bullet.ddw_vtable, 22, g_srv_rvas->bullet.pred_uncon,
                               (uintptr_t)sj_srv_bt_predict_uncon_hook, &orig,
                               "btDDW::predictUnconVt")) {
    g_srv_orig_bt_pred_uncon = (srv_bt_pred_uncon_fn)orig;
    n++;
  }

  /* 20B: SpatialHash::UpdateEntityPosition + cEntityManager::UpdateEntityPosition */
  orig = 0;
  if (sj_srv_install_detour(g_srv_rvas->spatial.sh_upd_ent_pos, sig_sh_pos, sizeof(sig_sh_pos), 10,
                            (uintptr_t)sj_srv_sh_update_ent_pos_hook, &orig,
                            "SpatialHash::UpdateEntityPosition")) {
    g_srv_orig_sh_upd_pos = (srv_sh_upd_pos_fn)orig;
    orig = 0;
    if (sj_srv_install_detour(g_srv_rvas->spatial.em_upd_ent_pos, sig_em_pos, sizeof(sig_em_pos),
                              SJ_WIN_STOLEN_EM_UPD_ENT_POS,
                              (uintptr_t)sj_srv_em_update_ent_pos_hook, &orig,
                              "cEntityManager::UpdateEntityPosition")) {
      g_srv_orig_em_upd_pos = (srv_em_upd_pos_fn)orig;
      n++;
    }
  }

  /* 20C: btDbvtBroadphase::collide SSE2 cleanup mid-jmp trampoline (0x391c88 -> 0x391d17) */
  if (sj_srv_verify_bytes(g_srv_rvas->bullet.dbvt_clean_site, sig_dbvt_cln,
                          sizeof(sig_dbvt_cln), "btDbvt::cleanup_site")) {
    uint8_t *stub = sj_srv_alloc_island_bytes(64);
    if (stub) {
      uint8_t *site = (uint8_t *)(g_srv_base + g_srv_rvas->bullet.dbvt_clean_site);
      intptr_t rel = (intptr_t)(stub - (site + 5));
      if (rel >= INT32_MIN && rel <= INT32_MAX) {
        uintptr_t end_addr = g_srv_base + g_srv_rvas->bullet.dbvt_clean_end;
        int32_t rel32 = (int32_t)rel;
        uint8_t jmp8[8];
        /* Checked-in Clang C stencil: aligns rsp + 32B Win64 shadow space,
           marshals (rdi=bp, r13=disp, esi=num_clean) -> Win64 C helper, and
           tail-jumps to end_addr while preserving all non-volatiles + r14 + rsp. */
        sj_srv_emit_bt_dbvt_cleanup_midjmp(
            stub, (uintptr_t)sj_srv_bt_dbvt_cleanup_midjmp_entry, end_addr);
        FlushInstructionCache(GetCurrentProcess(), stub, 64);

        jmp8[0] = 0xe9;
        memcpy(jmp8 + 1, &rel32, 4);
        jmp8[5] = 0x90; jmp8[6] = 0x90; jmp8[7] = 0x90;
        if (sj_srv_patch_bytes(g_srv_rvas->bullet.dbvt_clean_site, sig_dbvt_cln,
                               sizeof(sig_dbvt_cln), 0, jmp8, sizeof(jmp8),
                               "btDbvt::cleanup_midjmp")) {
          g_srv_dbvt_clean_midjmp_ok = 1;
          n++;
        }
      }
    }
  }

  /* 20D (Opt 55A Win64): btDbvtBroadphase::calculateOverlappingPairs (dbvt_bp_vtbl[7]) */
  if (g_srv_dbvt_clean_midjmp_ok && g_srv_rvas->bullet.dbvt_bp_vtbl != 0) {
    static const uint8_t sig_calc_pairs[10] = {
      0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83, 0xec, 0x20
    };
    uintptr_t *vt = (uintptr_t *)(g_srv_base + g_srv_rvas->bullet.dbvt_bp_vtbl);
    uintptr_t target = vt[7];
    if (target > g_srv_base + 0x1000u &&
        target + sizeof(sig_calc_pairs) < g_srv_base + g_srv_rvas->size_of_image) {
      uintptr_t calc_rva = target - g_srv_base;
      uintptr_t orig_calc = 0;
      if (sj_srv_verify_bytes(calc_rva, sig_calc_pairs, sizeof(sig_calc_pairs),
                              "btDbvt::calculateOverlappingPairs") &&
          sj_srv_patch_vtable_slot(g_srv_rvas->bullet.dbvt_bp_vtbl, 7, calc_rva,
                                   (uintptr_t)sj_srv_bt_calc_overlapping_pairs_hook,
                                   &orig_calc, "btDbvt::calcPairsVt")) {
        g_srv_orig_calc_overlapping_pairs = (srv_bt_calc_pairs_fn)orig_calc;
      }
    }
  }
  return n;
}

/* =========================================================================
** Opt 21: Physics In-Place Collision Mask/Group Update (phys-mask-inplace,
**         R30B Opt 73A) — eliminates RemoveFromWorld + AddToWorld O(N) pair
**         teardown & btDbvt remove/reinsert churn on mask/group toggles.
** ========================================================================= */

SJ_SRV_API int sj_srv_phys_mask_pair_matches(int16_t g0, int16_t m0,
                                             int16_t g1, int16_t m1)
{
  return sj_common_phys_mask_pair_matches(g0, m0, g1, m1);
}

SJ_SRV_API int sj_srv_phys_mask_inplace_plan(int16_t old_grp, int16_t old_msk,
                                             int16_t new_grp, int16_t new_msk,
                                             int *out_bits_cleared,
                                             int *out_bits_added)
{
  return sj_common_phys_mask_inplace_plan(old_grp, old_msk, new_grp, new_msk,
                                          out_bits_cleared, out_bits_added);
}

/* Stack-based SSE2 btDbvt::collideTV matching 0x3905d0..0x390839. */
SJ_SRV_API int sj_srv_bt_dbvt_collide_tv_sse2(const uint8_t *root,
                                              const uint8_t *self_proxy,
                                              const uint8_t *self_leaf,
                                              const float q_min[4],
                                              const float q_max[4],
                                              int32_t prev_gid,
                                              int check_filter,
                                              void **out_other_proxies,
                                              int max_out)
{
  return sj_common_bt_dbvt_collide_tv_sse2(root, self_proxy, self_leaf,
                                           q_min, q_max, prev_gid,
                                           check_filter, out_other_proxies,
                                           max_out);
}

typedef void *(*sj_srv_add_pair_fn)(void *pc, void *p0, void *p1);

static void sj_srv_bt_dbvt_collide_fallback(const uint8_t *root,
                                            uint8_t *self_proxy,
                                            const uint8_t *self_leaf,
                                            int16_t old_grp, int16_t old_msk,
                                            void *pc, sj_srv_add_pair_fn add_fn)
{
  const uint8_t *stack_buf[512];
  const uint8_t **stack = stack_buf;
  int sp = 0, cap = 512, heap = 0;
  __m128 qmin = _mm_loadu_ps(SJ_ABI_CPTR(float, self_leaf, SJ_WIN_BT_DBVT_NODE_OFF_VOLUME_MIN));
  __m128 qmax = _mm_loadu_ps(SJ_ABI_CPTR(float, self_leaf, SJ_WIN_BT_DBVT_NODE_OFF_VOLUME_MAX));

  stack[sp++] = root;
  while (sp > 0) {
    const uint8_t *nd = stack[--sp];
    __m128 nmin = _mm_loadu_ps(SJ_ABI_CPTR(float, nd, SJ_WIN_BT_DBVT_NODE_OFF_VOLUME_MIN));
    __m128 nmax = _mm_loadu_ps(SJ_ABI_CPTR(float, nd, SJ_WIN_BT_DBVT_NODE_OFF_VOLUME_MAX));
    __m128 sep = _mm_or_ps(_mm_cmpnge_ps(qmax, nmin),
                           _mm_cmpnge_ps(nmax, qmin));
    if ((_mm_movemask_ps(sep) & 0x7) != 0)
      continue;
    if (SJ_ABI_RD(const void *, nd, SJ_WIN_BT_DBVT_NODE_OFF_CHILD1) != NULL) {
      if (sp + 2 > cap) {
        int ncap = cap * 2;
        const uint8_t **ns = heap
            ? (const uint8_t **)realloc(stack, (size_t)ncap * sizeof(void *))
            : (const uint8_t **)malloc((size_t)ncap * sizeof(void *));
        if (!ns)
          break;
        if (!heap)
          memcpy(ns, stack_buf, (size_t)sp * sizeof(void *));
        stack = ns;
        cap = ncap;
        heap = 1;
      }
      stack[sp++] = SJ_ABI_RD(const uint8_t *, nd, SJ_WIN_BT_DBVT_NODE_OFF_CHILD0);
      stack[sp++] = SJ_ABI_RD(const uint8_t *, nd, SJ_WIN_BT_DBVT_NODE_OFF_CHILD1);
    } else if (nd != self_leaf) {
      uint8_t *other = *SJ_ABI_PTR(uint8_t *const, nd, SJ_WIN_BT_DBVT_NODE_OFF_CHILD0);
      if (other && other != self_proxy) {
        int16_t o_grp = SJ_ABI_RD(int16_t, other, SJ_BT_PROXY_WIN_OFF_COLLISION_FILTER_GROUP);
        int16_t o_msk = SJ_ABI_RD(int16_t, other, SJ_BT_PROXY_WIN_OFF_COLLISION_FILTER_MASK);
        if (!sj_srv_phys_mask_pair_matches(old_grp, old_msk, o_grp, o_msk))
          (void)add_fn(pc, self_proxy, other);
      }
    }
  }
  if (heap)
    free(stack);
}

static int sj_srv_phys_update_proxy_inplace(uint8_t *comp, uint8_t *body,
                                            uint8_t *proxy, int stays_in_world)
{
  uint8_t *pw, *dw, *bp, *pc;
  void *disp;
  const uint8_t *leaf;
  int16_t old_grp, old_msk, new_grp, new_msk;
  int bits_cleared = 0, bits_added = 0;

  if (!stays_in_world || !g_srv_orig_bt_add || !g_srv_orig_bt_rm)
    return 0;
  if (*SJ_ABI_PTR(void *const, comp, SJ_PHYS_WIN_OFF_SEC_WORLD_OBJ) != NULL)
    return 0; /* mConstraint present -> stock path */
  if ((SJ_ABI_RD(int32_t, body, SJ_BT_BODY_WIN_OFF_COLLISION_FLAGS) & 1) != 0)
    return 0; /* CF_STATIC_OBJECT -> stock path */

  pw = *SJ_ABI_PTR(uint8_t *const, comp, SJ_PHYS_WIN_OFF_WORLD);
  if (!pw) return 0;
  dw = *SJ_ABI_PTR(uint8_t *const, pw, SJ_WIN_PHYS_WORLD_OFF_BT_WORLD);
  if (!dw) return 0;
  bp = *SJ_ABI_PTR(uint8_t *const, dw, SJ_BT_WORLD_WIN_OFF_BROADPHASE);
  if (!bp || *(void **)bp != (void *)(g_srv_base + g_srv_rvas->bullet.dbvt_bp_vtbl))
    return 0;
  pc = *SJ_ABI_PTR(uint8_t *const, bp, SJ_WIN_BT_DBVT_BP_OFF_PAIRCACHE);
  if (!pc || *(void **)pc != (void *)(g_srv_base + g_srv_rvas->bullet.cache_vtable))
    return 0;
  if (*SJ_ABI_PTR(void *const, pc, SJ_WIN_BT_PCACHE_OFF_FILTER_CB) != NULL)
    return 0; /* custom m_overlapFilterCallback -> stock path */
  disp = *SJ_ABI_PTR(void *const, dw, SJ_WIN_BT_WORLD_OFF_DISPATCHER);
  if (!disp) return 0;
  leaf = SJ_ABI_RD(const uint8_t *, proxy, SJ_WIN_BT_DBVT_PROXY_OFF_LEAF);
  if (!leaf) return 0;

  old_grp = SJ_ABI_RD(int16_t, proxy, SJ_BT_PROXY_WIN_OFF_COLLISION_FILTER_GROUP);
  old_msk = SJ_ABI_RD(int16_t, proxy, SJ_BT_PROXY_WIN_OFF_COLLISION_FILTER_MASK);
  new_grp = SJ_ABI_RD(int16_t, comp, SJ_PHYS_WIN_OFF_CGROUP);
  new_msk = (int16_t)((uint16_t)SJ_ABI_RD(int16_t, comp, SJ_PHYS_WIN_OFF_CMASK) &
                      (uint16_t)SJ_ABI_RD(int16_t, comp, SJ_PHYS_WIN_OFF_LOCAL_CMASK));

  SJ_ABI_WR(int16_t, proxy, SJ_BT_PROXY_WIN_OFF_COLLISION_FILTER_GROUP, new_grp);
  SJ_ABI_WR(int16_t, proxy, SJ_BT_PROXY_WIN_OFF_COLLISION_FILTER_MASK, new_msk);

  if (!sj_srv_phys_mask_inplace_plan(old_grp, old_msk, new_grp, new_msk,
                                     &bits_cleared, &bits_added))
    return 1;

  if (bits_cleared) {
    if (__builtin_expect(g_srv_bt_any_tombstones != 0, 0))
      sj_srv_bt_flush_all_tombstones();
    SjSrvBtHashedCache *cache = (SjSrvBtHashedCache *)pc;
    if (cache->m_size > 0) {
      SjSrvBtAdj *adj = sj_srv_bt_get_sidecar(pc, 1);
      if (!adj) {
        SJ_ABI_WR(int16_t, proxy, SJ_BT_PROXY_WIN_OFF_COLLISION_FILTER_GROUP, old_grp);
        SJ_ABI_WR(int16_t, proxy, SJ_BT_PROXY_WIN_OFF_COLLISION_FILTER_MASK, old_msk);
        return 0;
      }
      if (!adj->valid || adj->tracked_size != cache->m_size) {
        if (!sj_srv_bt_rebuild_sidecar(adj, cache)) {
          SJ_ABI_WR(int16_t, proxy, SJ_BT_PROXY_WIN_OFF_COLLISION_FILTER_GROUP, old_grp);
          SJ_ABI_WR(int16_t, proxy, SJ_BT_PROXY_WIN_OFF_COLLISION_FILTER_MASK, old_msk);
          return 0;
        }
      }
      {
        int32_t uid = sj_srv_bt_proxy_uid(proxy);
        int32_t node = sj_srv_adj_head(adj, uid);
        void *rem_stack[256];
        int32_t idx_stack[256];
        void **rem_list = rem_stack;
        int32_t *idx_list = idx_stack;
        size_t rem_cnt = 0u, rem_cap = 256u, ri;
        int rem_heap = 0;

        while (node != -1) {
          int32_t next = adj->links[node].next;
          int32_t idx = node >> 1;
          if (idx < 0 || idx >= cache->m_size) {
            adj->valid = 0;
            if (rem_heap) {
              free(rem_list);
              free(idx_list);
            }
            SJ_ABI_WR(int16_t, proxy, SJ_BT_PROXY_WIN_OFF_COLLISION_FILTER_GROUP, old_grp);
            SJ_ABI_WR(int16_t, proxy, SJ_BT_PROXY_WIN_OFF_COLLISION_FILTER_MASK, old_msk);
            return 0;
          }
          {
            void *p0 = cache->m_data[idx].p0;
            void *p1 = cache->m_data[idx].p1;
            uint8_t *other = (uint8_t *)((p0 == proxy) ? p1 : p0);
            if (other) {
              int16_t o_grp = SJ_ABI_RD(int16_t, other, SJ_BT_PROXY_WIN_OFF_COLLISION_FILTER_GROUP);
              int16_t o_msk = SJ_ABI_RD(int16_t, other, SJ_BT_PROXY_WIN_OFF_COLLISION_FILTER_MASK);
              if (!sj_srv_phys_mask_pair_matches(new_grp, new_msk, o_grp, o_msk)) {
                if (rem_cnt == rem_cap) {
                  size_t ncap = rem_cap * 2u;
                  void **nl = rem_heap
                      ? (void **)realloc(rem_list, ncap * sizeof(void *))
                      : (void **)malloc(ncap * sizeof(void *));
                  int32_t *ni = rem_heap
                      ? (int32_t *)realloc(idx_list, ncap * sizeof(int32_t))
                      : (int32_t *)malloc(ncap * sizeof(int32_t));
                  if (!nl || !ni) {
                    if (rem_heap) {
                      free(nl ? nl : rem_list);
                      free(ni ? ni : idx_list);
                    } else {
                      free(nl);
                      free(ni);
                    }
                    SJ_ABI_WR(int16_t, proxy, SJ_BT_PROXY_WIN_OFF_COLLISION_FILTER_GROUP, old_grp);
                    SJ_ABI_WR(int16_t, proxy, SJ_BT_PROXY_WIN_OFF_COLLISION_FILTER_MASK, old_msk);
                    return 0;
                  }
                  if (!rem_heap) {
                    memcpy(nl, rem_stack, rem_cnt * sizeof(void *));
                    memcpy(ni, idx_stack, rem_cnt * sizeof(int32_t));
                  }
                  rem_list = nl;
                  idx_list = ni;
                  rem_cap = ncap;
                  rem_heap = 1;
                }
                rem_list[rem_cnt] = other;
                idx_list[rem_cnt] = idx;
                rem_cnt++;
              }
            }
          }
          node = next;
        }
        if (rem_cnt >= (size_t)SJ_COMMON_BT_BULK_PAIR_THRESH &&
            sj_srv_bt_can_bulk_tombstone(pc)) {
          int32_t *g_overlap = (int32_t *)(g_srv_base + g_srv_rvas->bullet.g_overlapping);
          for (ri = 0u; ri < rem_cnt; ri++) {
            SjSrvBtPair *pr = &cache->m_data[idx_list[ri]];
            if (pr->p0 != NULL) {
              if (pr->algorithm != NULL)
                g_srv_bt_clean_pair(pc, pr, disp);
              pr->p0 = NULL;
              pr->p1 = NULL;
              pr->algorithm = NULL;
              pr->internal_info1 = NULL;
              *g_overlap -= 1;
            }
          }
          (void)sj_common_bt_paircache_compact_and_rehash(pc);
          (void)sj_srv_bt_rebuild_sidecar(adj, cache);
        } else if (rem_cnt > 0u) {
          int32_t *g_overlap = (int32_t *)(g_srv_base + g_srv_rvas->bullet.g_overlapping);
          for (ri = 0u; ri < rem_cnt; ri++) {
            int32_t prev_sz = cache->m_size;
            (void)sj_srv_bt_rm_hook(pc, proxy, rem_list[ri], disp);
            if (cache->m_size < prev_sz)
              *g_overlap -= 1;
          }
        }
        if (rem_heap) {
          free(rem_list);
          free(idx_list);
        }
      }
    }
  }

  if (bits_added) {
    int32_t stage = SJ_ABI_RD(int32_t, proxy, SJ_WIN_BT_DBVT_PROXY_OFF_STAGE);
    int defer = (bp[SJ_WIN_BT_DBVT_BP_OFF_DEFER_COLLIDE] != 0u) ? 1 : 0;
    if (!defer || stage >= 2) {
      const uint8_t *roots[2];
      void *cand[512];
      int t_start = defer ? 1 : 0;
      int t;
      /* MSVC vtable slot 1 (+0x08) = btHashedOverlappingPairCache::addOverlappingPair */
      sj_srv_add_pair_fn add_fn =
          (sj_srv_add_pair_fn)(*(void *const *const *)pc)[SJ_BT_PCACHE_VSLOT_ADD_PAIR];
      roots[0] = SJ_ABI_RD(const uint8_t *, bp, SJ_WIN_BT_DBVT_BP_OFF_SET0_ROOT);
      roots[1] = SJ_ABI_RD(const uint8_t *, bp, SJ_WIN_BT_DBVT_BP_OFF_SET1_ROOT);
      for (t = t_start; t < 2; t++) {
        int r, k;
        if (!roots[t]) continue;
        r = sj_srv_bt_dbvt_collide_tv_sse2(
            roots[t], proxy, leaf,
            SJ_ABI_CPTR(float, leaf, SJ_WIN_BT_DBVT_NODE_OFF_VOLUME_MIN),
            SJ_ABI_CPTR(float, leaf, SJ_WIN_BT_DBVT_NODE_OFF_VOLUME_MAX),
            INT32_MAX, 1, cand, 512);
        if (r >= 0) {
          for (k = 0; k < r; k++) {
            uint8_t *other = (uint8_t *)cand[k];
            int16_t o_grp = SJ_ABI_RD(int16_t, other, SJ_BT_PROXY_WIN_OFF_COLLISION_FILTER_GROUP);
            int16_t o_msk = SJ_ABI_RD(int16_t, other, SJ_BT_PROXY_WIN_OFF_COLLISION_FILTER_MASK);
            if (!sj_srv_phys_mask_pair_matches(old_grp, old_msk, o_grp, o_msk))
              (void)add_fn(pc, proxy, other);
          }
        } else {
          sj_srv_bt_dbvt_collide_fallback(roots[t], proxy, leaf,
                                          old_grp, old_msk, pc, add_fn);
        }
      }
    }
  }
  return 1;
}

static inline void sj_srv_phys_apply_filter_change(uint8_t *comp)
{
  typedef void (*phys_world_fn)(void *comp);
  uint8_t *body = *SJ_ABI_PTR(uint8_t *const, comp, SJ_PHYS_WIN_OFF_BODY);
  uint8_t *proxy;
  uint8_t *ent;
  int stays;

  if (!body) return;
  proxy = *SJ_ABI_PTR(uint8_t *const, body, SJ_BT_BODY_WIN_OFF_BROADPHASE_HANDLE);
  if (!proxy) return;
  ent = *SJ_ABI_PTR(uint8_t *const, comp, SJ_PHYS_WIN_OFF_OWNER_ENT);
  stays = (ent &&
           (SJ_ABI_RD(uint16_t, comp, SJ_PHYS_WIN_OFF_WAKE_CNT) != 0u ||
            ent[SJ_ENT_WIN_OFF_SLEEPING] == 0u ||
            comp[SJ_PHYS_WIN_OFF_KEEP_ON_SLEEP] != 0u) &&
           *SJ_ABI_PTR(void *const, ent, SJ_ENT_WIN_OFF_PARENT) == NULL) ? 1 : 0;

  if (sj_srv_phys_update_proxy_inplace(comp, body, proxy, stays))
    return;

  ((phys_world_fn)(g_srv_base + g_srv_rvas->bullet.phys_rem_from_world))(comp);
  if (stays)
    ((phys_world_fn)(g_srv_base + g_srv_rvas->bullet.phys_add_to_world))(comp);
}

static void sj_srv_phys_cpp_set_cmask_hook(void *comp_ptr, uint16_t mask)
{
  uint8_t *comp = (uint8_t *)comp_ptr;
  if (*(const uint16_t *)(comp + SJ_PHYS_WIN_OFF_CMASK) == mask)
    return;
  *(uint16_t *)(comp + SJ_PHYS_WIN_OFF_DIRTY_REP_FLAGS) |= 4u;
  *(uint16_t *)(comp + SJ_PHYS_WIN_OFF_CMASK) = mask;
  sj_srv_phys_apply_filter_change(comp);
}

static void sj_srv_phys_cpp_set_collides_hook(void *comp_ptr, uint16_t mask)
{
  uint8_t *comp = (uint8_t *)comp_ptr;
  if (*(const uint16_t *)(comp + SJ_PHYS_WIN_OFF_LOCAL_CMASK) == mask)
    return;
  *(uint16_t *)(comp + SJ_PHYS_WIN_OFF_LOCAL_CMASK) = mask;
  sj_srv_phys_apply_filter_change(comp);
}

static void sj_srv_phys_cpp_set_cgroup_hook(void *comp_ptr, uint16_t grp)
{
  uint8_t *comp = (uint8_t *)comp_ptr;
  if (*(const uint16_t *)(comp + SJ_PHYS_WIN_OFF_CGROUP) == grp)
    return;
  *(uint16_t *)(comp + SJ_PHYS_WIN_OFF_DIRTY_REP_FLAGS) |= 8u;
  *(uint16_t *)(comp + SJ_PHYS_WIN_OFF_CGROUP) = grp;
  sj_srv_phys_apply_filter_change(comp);
}

static int sj_srv_install_opt21_phys_mask_inplace(void)
{
  static const uint8_t sig_cm_srv[16] = {
    0x40,0x53, 0x48,0x83,0xec,0x20, 0x48,0x8b,0xd9, 0x66,0x39,0x91,(uint8_t)SJ_PHYS_WIN_OFF_CMASK,0x00,0x00,0x00
  };
  static const uint8_t sig_cm_cli[16] = {
    0x48,0x89,0x5c,0x24,0x08, 0x57, 0x48,0x83,0xec,0x20, 0x0f,0xb7,0xfa, 0x48,0x8b,0xd9
  };
  static const uint8_t sig_co[16] = {
    0x40,0x53, 0x48,0x83,0xec,0x20, 0x48,0x8b,0xd9, 0x66,0x39,0x91,(uint8_t)SJ_PHYS_WIN_OFF_LOCAL_CMASK,0x00,0x00,0x00
  };
  static const uint8_t sig_cg_srv[16] = {
    0x40,0x53, 0x48,0x83,0xec,0x20, 0x48,0x8b,0xd9, 0x66,0x39,0x91,(uint8_t)SJ_PHYS_WIN_OFF_CGROUP,0x00,0x00,0x00
  };
  static const uint8_t sig_cg_cli[16] = {
    0x48,0x89,0x5c,0x24,0x08, 0x57, 0x48,0x83,0xec,0x20, 0x0f,0xb7,0xfa, 0x48,0x8b,0xd9
  };
#if SJ_PHYS_WIN_OFF_BODY >= 0x80u
  static const uint8_t sig_add[16] = {
    0x40,0x53, 0x48,0x83,0xec,0x20, 0x48,0x8b,0x91,(uint8_t)SJ_PHYS_WIN_OFF_BODY,0x00,0x00,0x00, 0x48,0x8b,0xd9
  };
  static const uint8_t sig_rem[16] = {
    0x40,0x53, 0x48,0x83,0xec,0x20, 0x48,0x8b,0x81,(uint8_t)SJ_PHYS_WIN_OFF_BODY,0x00,0x00,0x00, 0x48,0x8b,0xd9
  };
#else
  static const uint8_t sig_add[16] = {
    0x40,0x53, 0x48,0x83,0xec,0x20, 0x48,0x8b,0x51,(uint8_t)SJ_PHYS_WIN_OFF_BODY, 0x48,0x8b,0xd9, 0x48,0x85,0xd2
  };
  static const uint8_t sig_rem[16] = {
    0x40,0x53, 0x48,0x83,0xec,0x20, 0x48,0x8b,0x41,(uint8_t)SJ_PHYS_WIN_OFF_BODY, 0x48,0x8b,0xd9, 0x48,0x85,0xc0
  };
#endif
  const uint8_t *sig_cm = g_srv_rvas->is_client ? sig_cm_cli : sig_cm_srv;
  const uint8_t *sig_cg = g_srv_rvas->is_client ? sig_cg_cli : sig_cg_srv;
  size_t len_cm = g_srv_rvas->is_client ? 10u : 9u;
  size_t len_cg = g_srv_rvas->is_client ? 10u : 9u;
  uintptr_t o1 = 0, o2 = 0, o3 = 0;
  int n = 0;

  if (!sj_srv_verify_bytes(g_srv_rvas->bullet.phys_add_to_world, sig_add, sizeof(sig_add), "cPhys::AddToWorld") ||
      !sj_srv_verify_bytes(g_srv_rvas->bullet.phys_rem_from_world, sig_rem, sizeof(sig_rem), "cPhys::RemoveFromWorld"))
    return 0;

  if (sj_srv_install_detour(g_srv_rvas->bullet.phys_set_cmask_cpp, sig_cm, 16, len_cm,
                            (uintptr_t)sj_srv_phys_cpp_set_cmask_hook, &o1,
                            "cPhys::SetCollisionMask"))
    n++;
  if (sj_srv_install_detour(g_srv_rvas->bullet.phys_set_collides_cpp, sig_co, sizeof(sig_co), 9,
                            (uintptr_t)sj_srv_phys_cpp_set_collides_hook, &o2,
                            "cPhys::SetCollidesMask"))
    n++;
  if (sj_srv_install_detour(g_srv_rvas->bullet.phys_set_cgroup_cpp, sig_cg, 16, len_cg,
                            (uintptr_t)sj_srv_phys_cpp_set_cgroup_hook, &o3,
                            "cPhys::SetCollisionGroup"))
    n++;
  return n;
}

/* =========================================================================
** Opt 22: Bullet SynchronizeMotionStates Fast (bt-sync-motion-fast,
**         R29B Opt 72A-4) — stationary-body skip + inline translation-only
**         4x4 affine local/world/inverse matrix update for root rigid bodies.
** ========================================================================= */

SJ_SRV_API int sj_srv_bt_sync_motion_can_skip_pos(float px, float py, float pz,
                                                  const float tr_lpos[3],
                                                  const float tr_wpos[3],
                                                  uint16_t dirty_flags,
                                                  const void *parent,
                                                  const void *plat_beg,
                                                  const void *plat_end)
{
  uint32_t ux, uy, uz, lx, ly, lz, wx, wy, wz;
  if (!tr_lpos || !tr_wpos || dirty_flags != 0u || parent != NULL || plat_beg != plat_end)
    return 0;
  memcpy(&ux, &px, 4); memcpy(&uy, &py, 4); memcpy(&uz, &pz, 4);
  memcpy(&lx, &tr_lpos[0], 4); memcpy(&ly, &tr_lpos[1], 4); memcpy(&lz, &tr_lpos[2], 4);
  memcpy(&wx, &tr_wpos[0], 4); memcpy(&wy, &tr_wpos[1], 4); memcpy(&wz, &tr_wpos[2], 4);
  return (ux == lx && uy == ly && uz == lz &&
          ux == wx && uy == wy && uz == wz) ? 1 : 0;
}

SJ_SRV_API int sj_srv_bt_transform_translate_only(uint8_t *tr, const float pos[3],
                                                  float out_old_wpos[3])
{
  return sj_common_bt_transform_translate_only(tr, pos, out_old_wpos);
}

static inline void sj_srv_bt_sync_setpos_fast(uint8_t *tr, uint8_t *ent,
                                              const float pos[3],
                                              void (*set_pos)(void *, const float[3]))
{
  typedef void (*tr_listener_fn)(void *listener, const float *mat);
  typedef void (*em_upd_pos_fn)(void *em, void *ent, const float *old_pos, const float *new_pos);

  if (ent &&
      *SJ_ABI_PTR(void *const, ent, SJ_ENT_WIN_OFF_PARENT) == NULL &&
      (*SJ_ABI_PTR(void *const, ent, SJ_ENT_WIN_OFF_CHILDREN_BEGIN) ==
       *SJ_ABI_PTR(void *const, ent, SJ_ENT_WIN_OFF_CHILDREN_END) ||
       sj_srv_ent_children_all_classified(ent)) &&
      *SJ_ABI_PTR(void *const, ent, SJ_ENT_WIN_OFF_PLATFORM_CHILDREN_BEGIN) ==
      *SJ_ABI_PTR(void *const, ent, SJ_ENT_WIN_OFF_PLATFORM_CHILDREN_END) &&
      *SJ_ABI_PTR(void *const, ent, SJ_WIN_ENT_OFF_FOLLOWERS_BEGIN) ==
      *SJ_ABI_PTR(void *const, ent, SJ_WIN_ENT_OFF_FOLLOWERS_END) &&
      *SJ_ABI_PTR(void *const, ent, SJ_ENT_WIN_OFF_POS_SOURCE_COMP) ==
      SJ_ABI_PTR(void, tr, SJ_WIN_TR_OFF_POS_PROVIDER_SUBOBJ)) {
    uint8_t *sim = *SJ_ABI_PTR(uint8_t *const, ent, SJ_ENT_WIN_OFF_SIM);
    uint8_t *em = sim ? *SJ_ABI_PTR(uint8_t *const, sim, SJ_SIM_WIN_OFF_ENTITY_MGR) : NULL;
    float old_wpos[3];
    if (em && sj_srv_bt_transform_translate_only(tr, pos, old_wpos)) {
      void *listener = *SJ_ABI_PTR(void *const, ent, SJ_ENT_WIN_OFF_SCENE_NODE);
      SJ_ABI_WR(float, ent, SJ_ENT_WIN_OFF_CACHED_POS_X, pos[0]);
      SJ_ABI_WR(float, ent, SJ_ENT_WIN_OFF_CACHED_POS_Y, pos[1]);
      SJ_ABI_WR(float, ent, SJ_ENT_WIN_OFF_CACHED_POS_Z, pos[2]);
      sj_srv_fe_on_pos_change(old_wpos[0], old_wpos[2], pos[0], pos[2],
                              g_srv_fe_last_cell_sz);
      em[SJ_EM_WIN_OFF_SLEEP_DIRTY] = 1u;
      if (listener)
        ((tr_listener_fn)(g_srv_base + g_srv_rvas->bullet.tr_set_listener))(
            listener, SJ_ABI_CPTR(float, tr, SJ_TR_WIN_OFF_LOCAL_MAT));
      ((em_upd_pos_fn)(g_srv_base + g_srv_rvas->spatial.em_upd_ent_pos))(
          em, ent, old_wpos, SJ_ABI_CPTR(float, tr, SJ_WIN_TR_OFF_WORLD_POS_X));
      return;
    }
  }
  set_pos(tr, pos);
}

static void sj_srv_bt_sync_motion_states_hook(void *world)
{
  typedef void (*sync_single_fn)(void *world, void *body);
  typedef void (*tr_setpos_fn)(void *tr, const float pos[3]);
  uint8_t *w = (uint8_t *)world;
  void *motion_vtbl = (void *)(g_srv_base + g_srv_rvas->bullet.phys_motion_vtbl);
  uint8_t threaded = *(const uint8_t *)(g_srv_base + g_srv_rvas->bullet.phys_threaded_flag);
  sync_single_fn sync_single = (sync_single_fn)(g_srv_base + g_srv_rvas->bullet.sync_single_motion);
  tr_setpos_fn set_pos = (tr_setpos_fn)(g_srv_base + g_srv_rvas->bullet.tr_setpos_inner);
  float local_time = SJ_ABI_RD(float, w, SJ_BT_WORLD_WIN_OFF_LOCAL_TIME);
  int lat_comp = (w[SJ_BT_WORLD_WIN_OFF_LATENCY_MOTION_STATE] != 0u);
  float fts = SJ_ABI_RD(float, w, SJ_WIN_BT_WORLD_OFF_FIXED_TIMESTEP);
  int use_base_dt = (lat_comp && fts != 0.0f);
  float base_dt = use_base_dt ? (local_time - fts) : local_time;

  if (!threaded &&
      sj_srv_bt_try_parallel_sync_motion(
          sj_srv_bt_get_active_pool(), world, w,
          w[SJ_BT_WORLD_WIN_OFF_SYNC_ALL_MOTION_STATES] != 0u,
          motion_vtbl, use_base_dt, base_dt, local_time,
          sync_single, set_pos))
    return;

  if (w[SJ_BT_WORLD_WIN_OFF_SYNC_ALL_MOTION_STATES] != 0u) {
    int n = SJ_ABI_RD(int32_t, w, SJ_BT_WORLD_WIN_OFF_COL_OBJS_COUNT);
    int i;
    for (i = 0; i < n; i++) {
      uint8_t **arr = *SJ_ABI_PTR(uint8_t **const, w, SJ_BT_WORLD_WIN_OFF_COL_OBJS_DATA);
      uint8_t *body = arr[i];
      uint8_t *ms;
      if (i + 2 < n)
        __builtin_prefetch(arr[i + 2], 0, 1);
      if ((body[SJ_BT_BODY_WIN_OFF_INTERNAL_TYPE] & 0x02u) == 0u) continue;
      ms = *SJ_ABI_PTR(uint8_t *const, body, SJ_BT_BODY_WIN_OFF_MOTION_STATE);
      if (!ms || (body[SJ_BT_BODY_WIN_OFF_COLLISION_FLAGS] & 0x03u) != 0u) continue;
      if (!threaded && *(void **)ms == motion_vtbl) {
        uint8_t *tr = *SJ_ABI_PTR(uint8_t *const, ms, SJ_WIN_PHYS_MSTATE_OFF_TRANSFORM);
        if (tr) {
          float dt = use_base_dt ? base_dt : (local_time * SJ_ABI_RD(float, body, SJ_BT_BODY_WIN_OFF_HIT_FRACTION));
          const float *io = SJ_ABI_CPTR(float, body, SJ_WIN_BT_BODY_OFF_INTERP_ORIGIN);
          const float *iv = SJ_ABI_CPTR(float, body, SJ_BT_BODY_WIN_OFF_INTERP_LIN_VEL);
          float pos[3];
          uint8_t *ent = *SJ_ABI_PTR(uint8_t *const, tr, SJ_TR_WIN_OFF_OWNER_ENT);
          pos[0] = io[0] + dt * iv[0];
          pos[1] = io[1] + dt * iv[1];
          pos[2] = io[2] + dt * iv[2];
          if (ent && sj_srv_bt_sync_motion_can_skip_pos(
                  pos[0], pos[1], pos[2],
                  SJ_ABI_CPTR(float, tr, SJ_TR_WIN_OFF_LOCAL_POS_X),
                  SJ_ABI_CPTR(float, tr, SJ_WIN_TR_OFF_WORLD_POS_X),
                  SJ_ABI_RD(uint16_t, tr, SJ_TR_WIN_OFF_DIRTY_REP_FLAGS),
                  *SJ_ABI_PTR(void *const, ent, SJ_ENT_WIN_OFF_PARENT),
                  *SJ_ABI_PTR(void *const, ent, SJ_ENT_WIN_OFF_PLATFORM_CHILDREN_BEGIN),
                  *SJ_ABI_PTR(void *const, ent, SJ_ENT_WIN_OFF_PLATFORM_CHILDREN_END)))
            continue;
          sj_srv_bt_sync_setpos_fast(tr, ent, pos, set_pos);
        }
      } else {
        sync_single(world, body);
      }
      n = SJ_ABI_RD(int32_t, w, SJ_BT_WORLD_WIN_OFF_COL_OBJS_COUNT);
    }
  } else {
    int n = SJ_ABI_RD(int32_t, w, SJ_BT_WORLD_WIN_OFF_NON_STATIC_BODIES_COUNT);
    int i;
    for (i = 0; i < n; i++) {
      uint8_t **arr = *SJ_ABI_PTR(uint8_t **const, w, SJ_BT_WORLD_WIN_OFF_NON_STATIC_BODIES_DATA);
      uint8_t *body = arr[i];
      int32_t act = SJ_ABI_RD(int32_t, body, SJ_BT_BODY_WIN_OFF_ACTIVATION_STATE);
      uint8_t *ms;
      if (i + 2 < n)
        __builtin_prefetch(arr[i + 2], 0, 1);
      if (act == 2 || act == 5) continue;
      ms = *SJ_ABI_PTR(uint8_t *const, body, SJ_BT_BODY_WIN_OFF_MOTION_STATE);
      if (!ms || (body[SJ_BT_BODY_WIN_OFF_COLLISION_FLAGS] & 0x03u) != 0u) continue;
      if (!threaded && *(void **)ms == motion_vtbl) {
        uint8_t *tr = *SJ_ABI_PTR(uint8_t *const, ms, SJ_WIN_PHYS_MSTATE_OFF_TRANSFORM);
        if (tr) {
          float dt = use_base_dt ? base_dt : (local_time * SJ_ABI_RD(float, body, SJ_BT_BODY_WIN_OFF_HIT_FRACTION));
          const float *io = SJ_ABI_CPTR(float, body, SJ_WIN_BT_BODY_OFF_INTERP_ORIGIN);
          const float *iv = SJ_ABI_CPTR(float, body, SJ_BT_BODY_WIN_OFF_INTERP_LIN_VEL);
          float pos[3];
          uint8_t *ent = *SJ_ABI_PTR(uint8_t *const, tr, SJ_TR_WIN_OFF_OWNER_ENT);
          pos[0] = io[0] + dt * iv[0];
          pos[1] = io[1] + dt * iv[1];
          pos[2] = io[2] + dt * iv[2];
          if (ent && sj_srv_bt_sync_motion_can_skip_pos(
                  pos[0], pos[1], pos[2],
                  SJ_ABI_CPTR(float, tr, SJ_TR_WIN_OFF_LOCAL_POS_X),
                  SJ_ABI_CPTR(float, tr, SJ_WIN_TR_OFF_WORLD_POS_X),
                  SJ_ABI_RD(uint16_t, tr, SJ_TR_WIN_OFF_DIRTY_REP_FLAGS),
                  *SJ_ABI_PTR(void *const, ent, SJ_ENT_WIN_OFF_PARENT),
                  *SJ_ABI_PTR(void *const, ent, SJ_ENT_WIN_OFF_PLATFORM_CHILDREN_BEGIN),
                  *SJ_ABI_PTR(void *const, ent, SJ_ENT_WIN_OFF_PLATFORM_CHILDREN_END)))
            continue;
          sj_srv_bt_sync_setpos_fast(tr, ent, pos, set_pos);
        }
      } else {
        sync_single(world, body);
      }
      n = SJ_ABI_RD(int32_t, w, SJ_BT_WORLD_WIN_OFF_NON_STATIC_BODIES_COUNT);
    }
  }
}

static int sj_srv_install_opt22_bt_sync_motion(void)
{
  static const uint8_t sig_sms[16] = {
    0x48,0x89,0x5c,0x24,0x08, 0x48,0x89,0x74,0x24,0x10,
    0x57, 0x48,0x83,0xec,0x20, 0x33
  };
  static const uint8_t sig_ssm[16] = {
    0x40,0x53, 0x48,0x83,0xec,0x70, 0x48,0x83,0xba,0x18,0x02,0x00,0x00,0x00, 0x48,0x8b
  };
  static const uint8_t sig_pos[16] = {
    0x48,0x89,0x5c,0x24,0x08, 0x57, 0x48,0x83,0xec,0x30,
    0xf3,0x0f,0x10,0x41,0x38, 0x33
  };
  static const uint8_t sig_lst[12] = {
    0x8b,0x02, 0x89,0x41,0x0c, 0x8b,0x42,0x04, 0x89,0x41,0x10, 0x8b
  };
  uintptr_t orig = 0;

  if (!sj_srv_verify_vtable_slot(g_srv_rvas->bullet.ddw_vtable, 7, g_srv_rvas->bullet.sync_motion_states, "btDDW::syncMotionStates_vt") ||
      !sj_srv_verify_bytes(g_srv_rvas->bullet.sync_single_motion, sig_ssm, sizeof(sig_ssm), "btDDW::syncSingleMotion") ||
      !sj_srv_verify_bytes(g_srv_rvas->bullet.tr_setpos_inner, sig_pos, sizeof(sig_pos), "cTransform::SetPos_inner") ||
      !sj_srv_verify_bytes(g_srv_rvas->bullet.tr_set_listener, sig_lst, sizeof(sig_lst), "cTransform::SetListener"))
    return 0;

  if (!sj_srv_install_detour(g_srv_rvas->bullet.sync_motion_states, sig_sms, sizeof(sig_sms), 15,
                             (uintptr_t)sj_srv_bt_sync_motion_states_hook, &orig,
                             "btDDW::synchronizeMotionStates"))
    return 0;
  (void)sj_srv_install_opt59d_sync_single();
  return 1;
}

/* =========================================================================
** Opt 23: ReplicaManager3::SetVisibilityMask Fast (rm3-vismask-fast,
**         R29B Opt 72B-2) — ctzll bit iteration + empty OrderedList elision.
** ========================================================================= */

SJ_SRV_API int sj_srv_rm3_vismask_plan(uint64_t new_mask, uint64_t changed_bits,
                                       const uint32_t slot_sizes[64],
                                       int *out_removes, int *out_inserts,
                                       int *out_skipped_empty)
{
  return sj_common_rm3_vismask_plan_ex(new_mask, changed_bits, slot_sizes,
                                       NULL, out_removes,
                                       NULL, out_inserts,
                                       out_skipped_empty);
}

typedef void (*srv_rm3_set_vismask_fn)(void *rm_ptr, void *replica,
                                       uint64_t new_mask, uint64_t changed_bits);
typedef void (*srv_rm3_remove_all_maps_fn)(void *rm_ptr, void *replica);
static srv_rm3_set_vismask_fn     g_srv_orig_rm3_set_vismask = NULL;
static srv_rm3_remove_all_maps_fn g_srv_orig_rm3_remove_all_maps = NULL;

static void sj_srv_rm3_set_vismask_hook(void *rm_ptr, void *replica,
                                        uint64_t new_mask, uint64_t changed_bits)
{
  typedef uint8_t (*vis_rem_fn)(void *list, void **rep_ptr);
  typedef void (*vis_ins_fn)(void *list, void **rep_ptr, void **rep_ptr2);
  uint8_t *rm = (uint8_t *)rm_ptr;
  uint8_t *rep = (uint8_t *)replica;
  uint8_t *nc = rep - SJ_NETCOMP_WIN_OFF_REPLICA_SUBOBJ;
  vis_rem_fn rem_fn;
  vis_ins_fn ins_fn;
  uint64_t rem;
  void *rep_local;

  /* Unified Client Opt 2 / Server Opt 23 dispatch:
     On pure client (when ClientVis is enabled), short-circuit dead OrderedList
     writes unless draining stale host entries after a host -> client transition. */
  if (g_srv_rvas->is_client) {
    if (g_srv_client_vis_opt_enabled && sj_srv_is_pure_client()) {
      if (g_srv_opt2_host_dirty) {
        if (sj_srv_opt2_rm_has_any_entries(rm_ptr)) {
          g_srv_orig_rm3_set_vismask(rm_ptr, replica, new_mask, changed_bits);
          return;
        }
        g_srv_opt2_host_dirty = 0;
      }
      SJ_ABI_WR(uint64_t, nc, SJ_NETCOMP_WIN_OFF_VIS_MASK, new_mask);
      return;
    }
    g_srv_opt2_host_dirty = 1;
    if (!g_srv_rm3_vismask_opt_enabled) {
      g_srv_orig_rm3_set_vismask(rm_ptr, replica, new_mask, changed_bits);
      return;
    }
  }

  rem_fn = (vis_rem_fn)(g_srv_base + g_srv_rvas->rm3.vis_remove);
  ins_fn = (vis_ins_fn)(g_srv_base + g_srv_rvas->rm3.vis_insert);
  rem = changed_bits;
  rep_local = replica;

  SJ_ABI_WR(uint64_t, nc, SJ_NETCOMP_WIN_OFF_VIS_MASK, new_mask);
  while (rem != 0ULL) {
    int b = __builtin_ctzll(rem);
    uint64_t bit = 1ULL << b;
    uint8_t *slot = SJ_ABI_PTR(uint8_t, rm, SJ_WCLI_WIN_OFF_RM3_VIS_MAPS_BASE) +
                    (size_t)b * SJ_WIN_RM3_OLIST_STRIDE;
    rem &= rem - 1ULL;
    if ((new_mask & bit) != 0ULL) {
      if (SJ_ABI_RD(uint32_t, slot, SJ_WIN_RM3_OLIST_OFF_SIZE) != 0u)
        (void)rem_fn(slot, &rep_local);
    } else {
      ins_fn(slot, &rep_local, &rep_local);
    }
  }
}

static void sj_srv_rm3_remove_all_maps_hook(void *rm_ptr, void *replica)
{
  if (g_srv_client_vis_opt_enabled && sj_srv_is_pure_client()) {
    if (g_srv_opt2_host_dirty) {
      if (sj_srv_opt2_rm_has_any_entries(rm_ptr)) {
        g_srv_orig_rm3_remove_all_maps(rm_ptr, replica);
        return;
      }
      g_srv_opt2_host_dirty = 0;
    }
    return;
  }
  g_srv_opt2_host_dirty = 1;
  g_srv_orig_rm3_remove_all_maps(rm_ptr, replica);
}

static int sj_srv_install_opt23_rm3_vismask(int want_rm3_vismask,
                                            int want_client_vis,
                                            int *out_vismask,
                                            int *out_clivis)
{
  static const uint8_t sig_vm[16] = {
    0x48,0x89,0x5c,0x24,0x08, 0x48,0x89,0x6c,0x24,0x18,
    0x48,0x89,0x74,0x24,0x20, 0x57
  };
  static const uint8_t sig_rm_maps[16] = {
    0x48,0x89,0x5c,0x24,0x08, 0x48,0x89,0x54,0x24,0x10,
    0x57, 0x48,0x83,0xec,0x20, 0x48
  };
  static const uint8_t sig_rem[12] = {
    0x48,0x89,0x5c,0x24,0x08, 0x48,0x89,0x74,0x24,0x10, 0x48,0x89
  };
  static const uint8_t sig_ins[12] = {
    0x48,0x89,0x5c,0x24,0x08, 0x48,0x89,0x6c,0x24,0x10, 0x48,0x89
  };
  uintptr_t orig_vm = 0, orig_rm = 0;
  int vis_ready = 0, clivis_ready = 0;
  int vm_ok = 0, rm_ok = 0;

  if (want_rm3_vismask &&
      sj_srv_verify_bytes(g_srv_rvas->rm3.vis_remove, sig_rem, sizeof(sig_rem), "RM3::VisRemove") &&
      sj_srv_verify_bytes(g_srv_rvas->rm3.vis_insert, sig_ins, sizeof(sig_ins), "RM3::VisInsert")) {
    vis_ready = 1;
  }
  if (want_client_vis && g_srv_rvas->is_client && g_srv_rvas->rm3.remove_all_maps &&
      sj_srv_verify_bytes(g_srv_rvas->rm3.remove_all_maps, sig_rm_maps, sizeof(sig_rm_maps),
                          "RemoveReplicaFromAllMaps")) {
    clivis_ready = 1;
  }

  if (vis_ready || clivis_ready) {
    if (sj_srv_install_detour(g_srv_rvas->rm3.set_vismask, sig_vm, sizeof(sig_vm), 15,
                              (uintptr_t)sj_srv_rm3_set_vismask_hook, &orig_vm,
                              "RM3::SetVisibilityMask")) {
      g_srv_orig_rm3_set_vismask = (srv_rm3_set_vismask_fn)orig_vm;
      vm_ok = 1;
    }
  }
  if (vm_ok && clivis_ready) {
    if (sj_srv_install_detour(g_srv_rvas->rm3.remove_all_maps, sig_rm_maps, sizeof(sig_rm_maps), 10,
                              (uintptr_t)sj_srv_rm3_remove_all_maps_hook, &orig_rm,
                              "RemoveReplicaFromAllMaps")) {
      g_srv_orig_rm3_remove_all_maps = (srv_rm3_remove_all_maps_fn)orig_rm;
      rm_ok = 1;
    }
  }

  g_srv_rm3_vismask_opt_enabled = (vm_ok && vis_ready) ? 1 : 0;
  g_srv_client_vis_opt_enabled  = (vm_ok && rm_ok) ? 1 : 0;
  if (out_vismask) *out_vismask = g_srv_rm3_vismask_opt_enabled;
  if (out_clivis)  *out_clivis  = g_srv_client_vis_opt_enabled;
  return (g_srv_rm3_vismask_opt_enabled || g_srv_client_vis_opt_enabled);
}

