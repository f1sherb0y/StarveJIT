/* =========================================================================
** [13] Opt 16: Scalar NetVar Apply & Value Direct-Bridge Kernels
** ========================================================================= */
static void test_netvar_fast_kernels(void)
{
  uint8_t nv[0x50];
  double out = 0.0;

  printf("[13] Testing Opt 16 scalar NetVar apply & Direct-Bridge value kernels...\n");
  memset(nv, 0, sizeof(nv));
  /* set(3.5f) from 0.0f -> dirty=1 */
  CHECK(sj_srv_nv_apply_f32(nv, 3.5f, 0) == 1, "net_float set changed -> mark dirty");
  CHECK(sj_srv_dir_nv_float_val(nv, &out) == 1 && fabs(out - 3.5) < 1e-6, "net_float value == 3.5");
  /* set(3.5f) unchanged, flags=0 -> dirty=0 */
  CHECK(sj_srv_nv_apply_f32(nv, 3.5f, 0) == 0, "net_float set unchanged -> skip dirty");
  /* set_local(7.25f) -> sets flags |= 0x0c, returns 0 */
  CHECK(sj_srv_nv_apply_f32(nv, 7.25f, 1) == 0 && (nv[0x08] & 0x0cu) == 0x0cu,
        "net_float set_local sets 0x0c");
  /* Subsequent set(7.25f) sees local-dirty bit 0x04 -> MUST mark dirty! */
  CHECK(sj_srv_nv_apply_f32(nv, 7.25f, 0) == 1, "net_float set after set_local marks dirty");
  /* When flags == 0x0b, set_local preserves 0x0b */
  nv[0x08] = 0x0bu;
  CHECK(sj_srv_nv_apply_f32(nv, 1.0f, 1) == 0 && nv[0x08] == 0x0bu,
        "net_float set_local preserves 0x0b");

  /* u8 / bool / u16 / u32 */
  memset(nv, 0, sizeof(nv));
  CHECK(sj_srv_nv_apply_u8(nv, 42, 0) == 1 && sj_srv_dir_nv_u8_val(nv, &out) == 1 && out == 42.0,
        "net_byte set & value");
  CHECK(sj_srv_nv_apply_u8(nv, 42, 0) == 0, "net_byte unchanged skip");
  CHECK(sj_srv_dir_nv_bool_val(nv) == 1, "net_bool non-zero -> true");
  CHECK(sj_srv_nv_apply_u8(nv, 0, 0) == 1 && sj_srv_dir_nv_bool_val(nv) == 0, "net_bool false");
  memset(nv, 0, sizeof(nv));
  CHECK(sj_srv_nv_apply_u16(nv, 65000u, 0) == 1 && *(uint16_t *)(nv + 0x40) == 65000u, "net_ushortint set");
  memset(nv, 0, sizeof(nv));
  CHECK(sj_srv_nv_apply_u32(nv, 0xdeadbeefu, 0) == 1 && *(uint32_t *)(nv + 0x40) == 0xdeadbeefu, "net_uint set");
}

/* =========================================================================
** [14] Opt 14 v3: RM3 Inlined PostSerialize, Uses32BitSize, & Len Header
** ========================================================================= */
static void test_rm3_v3_kernels(void)
{
  static uint8_t fake_img[0x480000];
  uintptr_t base = (uintptr_t)fake_img;
  const SjWin64Rvas_Rm3 *rm3 = &g_sj_win64_rvas_srv_active.rm3;
  uint8_t comp[0x200];
  uint8_t bs_buf[16];
  const uintptr_t all_vtbls[] = {
    rm3->vtbl_comp_dynshadow, rm3->vtbl_comp_dynshadow2, rm3->vtbl_comp_follower,
    rm3->vtbl_comp_light, rm3->vtbl_comp_minimap, rm3->vtbl_comp_transform,
    rm3->vtbl_comp_soundemit, rm3->vtbl_comp_animstate, rm3->vtbl_comp_physics,
    rm3->vtbl_comp_shardcli, rm3->vtbl_comp_lightwatch, rm3->vtbl_comp_mapexpl
  };
  size_t i;

  printf("[14] Testing Opt 14 v3 RM3 PostSerialize, Uses32BitSize, & length headers...\n");
  memset(fake_img, 0, sizeof(fake_img));
  for (i = 0; i < sizeof(all_vtbls) / sizeof(all_vtbls[0]); i++) {
    *(void **)(fake_img + all_vtbls[i] + 0x80) = (void *)(base + rm3->comp_getnet_this);
    *(void **)(fake_img + all_vtbls[i] + 0x90) =
        (all_vtbls[i] == rm3->vtbl_comp_mapexpl) ? (void *)(base + rm3->comp_uses32_true)
                                                 : (void *)(base + rm3->comp_uses32_false);
  }
  /* Non-networked component vtable at 0x440000 */
  *(void **)(fake_img + 0x440000UL + 0x80) = (void *)(base + rm3->comp_getnet_null);

  /* Uses32BitSize check */
  memset(comp, 0, sizeof(comp));
  *(void **)comp = (void *)(base + rm3->vtbl_comp_transform);
  CHECK(sj_srv_rm3_comp_uses_u32_size(comp, base) == 0, "RM3 v3 Transform uses 16-bit len");
  *(void **)comp = (void *)(base + rm3->vtbl_comp_mapexpl);
  CHECK(sj_srv_rm3_comp_uses_u32_size(comp, base) == 1, "RM3 v3 MapExplorer uses 32-bit len");
  *(void **)comp = (void *)(base + 0x440000UL);
  CHECK(sj_srv_rm3_comp_uses_u32_size(comp, base) == -1, "RM3 v3 unknown uses -1");

  /* Non-networked PostSerialize -> inline skip */
  CHECK(sj_srv_rm3_comp_postser_inline(comp, base) == 1, "RM3 v3 non-net PostSer inline");

  /* Transform PostSerialize: p30==NULL inline, p30!=NULL fallback */
  memset(comp, 0, sizeof(comp));
  *(void **)comp = (void *)(base + rm3->vtbl_comp_transform);
  *(uint16_t *)(comp + 0x1b8) = 0x0001u;
  *(uint16_t *)(comp + 0x1ba) = 0xffffu;
  CHECK(sj_srv_rm3_comp_postser_inline(comp, base) == 1, "RM3 v3 Transform PostSer inline");
  CHECK(*(uint16_t *)(comp + 0x1b8) == 0xef9fu && *(uint16_t *)(comp + 0x1ba) == 0u,
        "RM3 v3 Transform PostSer mask exact");
  *(void **)(comp + 0x30) = (void *)(uintptr_t)0x1234;
  CHECK(sj_srv_rm3_comp_postser_inline(comp, base) == 0, "RM3 v3 Transform p30!=NULL fallback");

  /* AnimState PostSerialize */
  memset(comp, 0, sizeof(comp));
  *(void **)comp = (void *)(base + rm3->vtbl_comp_animstate);
  *(uint32_t *)(comp + 0x90) = 1u; /* != 2 -> sets bit 4 when r&4==0 and comp[0x99]==0 */
  *(uint32_t *)(comp + 0x9c) = 0x00000000u;
  *(uint32_t *)(comp + 0xa0) = 0x61010021u;
  CHECK(sj_srv_rm3_comp_postser_inline(comp, base) == 1, "RM3 v3 AnimState PostSer inline");
  CHECK(*(uint32_t *)(comp + 0x9c) == 0x61010025u && *(uint32_t *)(comp + 0xa0) == 0u,
        "RM3 v3 AnimState PostSer exact bits");

  /* Physics PostSerialize */
  memset(comp, 0, sizeof(comp));
  *(void **)comp = (void *)(base + rm3->vtbl_comp_physics);
  *(uint16_t *)(comp + SJ_PHYS_WIN_OFF_PRIOR_REP_FLAGS) = 0x0401u;
  *(uint16_t *)(comp + SJ_PHYS_WIN_OFF_DIRTY_REP_FLAGS) = 0x0403u;
  CHECK(sj_srv_rm3_comp_postser_inline(comp, base) == 1, "RM3 v3 Physics PostSer inline");
  CHECK(*(uint16_t *)(comp + SJ_PHYS_WIN_OFF_PRIOR_REP_FLAGS) == 0x0002u &&
        *(uint16_t *)(comp + SJ_PHYS_WIN_OFF_DIRTY_REP_FLAGS) == 0u,
        "RM3 v3 Physics PostSer exact bits");

  /* SoundEmitter PostSerialize (MSVC offsets 0x7b/0x7a!) */
  memset(comp, 0, sizeof(comp));
  *(void **)comp = (void *)(base + rm3->vtbl_comp_soundemit);
  comp[0x7a] = 0x03u;
  comp[0x7b] = 0xffu;
  CHECK(sj_srv_rm3_comp_postser_inline(comp, base) == 1, "RM3 v3 SoundEmitter PostSer inline");
  CHECK(comp[0x7a] == 0x01u && comp[0x7b] == 0u, "RM3 v3 SoundEmitter MSVC 0x7a/0x7b exact");

  /* DynShadow / MiniMap / Light / LightWatcher / Follower / MapExplorer / ShardClient */
  memset(comp, 0, sizeof(comp));
  *(void **)comp = (void *)(base + rm3->vtbl_comp_dynshadow);
  comp[0x29] = 0x01u; comp[0x2a] = 0x05u;
  CHECK(sj_srv_rm3_comp_postser_inline(comp, base) == 1 && comp[0x29] == 0x04u && comp[0x2a] == 0u,
        "RM3 v3 DynShadow PostSer exact");

  memset(comp, 0, sizeof(comp));
  *(void **)comp = (void *)(base + rm3->vtbl_comp_minimap);
  comp[0x39] = 0x02u; comp[0x3a] = 0x07u;
  CHECK(sj_srv_rm3_comp_postser_inline(comp, base) == 1 && comp[0x39] == 0x05u && comp[0x3a] == 0u,
        "RM3 v3 MiniMap PostSer exact");

  memset(comp, 0, sizeof(comp));
  *(void **)comp = (void *)(base + rm3->vtbl_comp_light);
  comp[0x37] = 0x41u; comp[0x38] = 0x47u;
  CHECK(sj_srv_rm3_comp_postser_inline(comp, base) == 1 && comp[0x37] == 0x06u && comp[0x38] == 0u,
        "RM3 v3 Light PostSer exact");

  memset(comp, 0, sizeof(comp));
  *(void **)comp = (void *)(base + rm3->vtbl_comp_lightwatch);
  comp[0x4c] = 0x01u; comp[0x4d] = 0x06u;
  CHECK(sj_srv_rm3_comp_postser_inline(comp, base) == 1 && comp[0x4c] == 0x07u && comp[0x4d] == 0u,
        "RM3 v3 LightWatcher PostSer exact");

  memset(comp, 0, sizeof(comp));
  *(void **)comp = (void *)(base + rm3->vtbl_comp_follower);
  comp[0x20] = 0x03u;
  CHECK(sj_srv_rm3_comp_postser_inline(comp, base) == 1 && comp[0x20] == 0x01u,
        "RM3 v3 Follower PostSer exact");

  memset(comp, 0, sizeof(comp));
  *(void **)comp = (void *)(base + rm3->vtbl_comp_mapexpl);
  CHECK(sj_srv_rm3_comp_postser_inline(comp, base) == 1, "RM3 v3 MapExplorer PostSer noop");

  memset(comp, 0, sizeof(comp));
  *(void **)comp = (void *)(base + rm3->vtbl_comp_shardcli);
  CHECK(sj_srv_rm3_comp_postser_inline(comp, base) == 0, "RM3 v3 ShardClient fallback");

  /* BitStream length header writer (16-bit & 32-bit, BE & LE) */
  memset(bs_buf, 0, sizeof(bs_buf));
  sj_srv_rm3_bs_write_len_hdr(bs_buf, 0u, 0x1234u, 0, 0); /* BE 16 */
  CHECK(bs_buf[0] == 0x12u && bs_buf[1] == 0x34u, "RM3 v3 len16 BE");
  sj_srv_rm3_bs_write_len_hdr(bs_buf, 16u, 0x1234u, 0, 1); /* LE 16 */
  CHECK(bs_buf[2] == 0x34u && bs_buf[3] == 0x12u, "RM3 v3 len16 LE");
  sj_srv_rm3_bs_write_len_hdr(bs_buf, 32u, 0x12345678u, 1, 0); /* BE 32 */
  CHECK(bs_buf[4] == 0x12u && bs_buf[5] == 0x34u && bs_buf[6] == 0x56u && bs_buf[7] == 0x78u,
        "RM3 v3 len32 BE");
  sj_srv_rm3_bs_write_len_hdr(bs_buf, 64u, 0x12345678u, 1, 1); /* LE 32 */
  CHECK(bs_buf[8] == 0x78u && bs_buf[9] == 0x56u && bs_buf[10] == 0x34u && bs_buf[11] == 0x12u,
        "RM3 v3 len32 LE");
}

/* =========================================================================
** [15] Opt 17: Bullet Step Pipeline Fast (bullet-step-fast) Kernels
** ========================================================================= */
static void test_bullet_step_fast_kernels(void)
{
  SjSrvBtDampCache cache;
  uint8_t body[0x200];
  uint8_t out_tr[0x40];
  SjSrvBtUfElem elems[64], tmp[64];
  int32_t counts[64];
  uint32_t seed = 0x9e3779b9u;
  int trial, i;

  printf("[15] Testing Opt 17 Bullet Step Pipeline Fast (damping, predictInt, sortIslands)...\n");
  memset(&cache, 0, sizeof(cache));
  CHECK(sj_srv_bt_damping_factor_cached(&cache, 0.0f, 1.0f / 30.0f) == 1.0f, "bt damp=0 -> 1.0f");
  {
    float dt = 1.0f / 30.0f;
    float d1 = 0.25f;
    float ref = powf(1.0f - d1, dt);
    float f1 = sj_srv_bt_damping_factor_cached(&cache, d1, dt);
    float f2 = sj_srv_bt_damping_factor_cached(&cache, d1, dt);
    CHECK(memcmp(&f1, &ref, 4) == 0 && memcmp(&f2, &ref, 4) == 0,
          "bt damping cache bit-exact match (miss & hit)");
  }

  /* MSVC btRigidBody::predictIntegratedTransform zero-angVel fast path */
  memset(body, 0, sizeof(body));
  memset(out_tr, 0xaa, sizeof(out_tr));
  /* 3x3 identity basis at +0x10..+0x38, origin at +0x40..+0x48 */
  *(float *)(body + 0x10) = 1.0f;
  *(float *)(body + 0x24) = 2.0f;
  *(float *)(body + 0x38) = 3.0f;
  *(float *)(body + 0x40) = 10.0f;
  *(float *)(body + 0x44) = 20.0f;
  *(float *)(body + 0x48) = 30.0f;
  *(float *)(body + 0x160) = 6.0f;
  *(float *)(body + 0x164) = -3.0f;
  *(float *)(body + 0x168) = 12.0f;
  *(float *)(body + 0x170) = -0.0f; /* negative zero must still take fast path! */
  CHECK(sj_srv_bt_predict_integrated_zero_angvel(body, 0.5f, out_tr) == 1,
        "bt predictIntegrated zero-angVel fast path");
  CHECK(*(float *)(out_tr + 0x00) == 1.0f && *(float *)(out_tr + 0x14) == 2.0f &&
        *(float *)(out_tr + 0x28) == 3.0f &&
        fabsf(*(float *)(out_tr + 0x30) - 13.0f) < 1e-6f &&
        fabsf(*(float *)(out_tr + 0x34) - 18.5f) < 1e-6f &&
        fabsf(*(float *)(out_tr + 0x38) - 36.0f) < 1e-6f,
        "bt predictIntegrated MSVC offsets exact");
  /* In-place aliasing safety: out_tr == body + 0x10 */
  CHECK(sj_srv_bt_predict_integrated_zero_angvel(body, 0.5f, body + 0x10) == 1 &&
        fabsf(*(float *)(body + 0x40) - 13.0f) < 1e-6f,
        "bt predictIntegrated aliasing safe");
  /* Non-zero angular velocity -> bailout to stock */
  *(float *)(body + 0x174) = 0.01f;
  CHECK(sj_srv_bt_predict_integrated_zero_angvel(body, 0.5f, out_tr) == 0,
        "bt predictIntegrated nonzero angVel bails out");

  /* O(N) UnionFind::sortIslands: already-sorted + 500 random graphs + OOB bailout */
  for (i = 0; i < 16; i++) { elems[i].m_id = i; elems[i].m_sz = i; }
  CHECK(sj_srv_bt_uf_sort_islands_kernel(elems, 16, NULL, NULL) == 1,
        "bt UF already-sorted needs no scratch buffers");

  for (trial = 0; trial < 500; trial++) {
    int n = 2 + (int)(trial % 63);
    int64_t sum_sz_before = 0, sum_sz_after = 0;
    for (i = 0; i < n; i++) {
      seed = seed * 1664525u + 1013904223u;
      /* Valid DAG parent (parent <= i guarantees cycle-free roots) */
      elems[i].m_id = (i == 0) ? 0 : (int32_t)(seed % (uint32_t)(i + 1));
      elems[i].m_sz = i * 7 + 3;
      sum_sz_before += elems[i].m_sz;
    }
    CHECK(sj_srv_bt_uf_sort_islands_kernel(elems, n, counts, tmp) == 1,
          "bt UF random sort ok");
    for (i = 0; i < n; i++) {
      sum_sz_after += elems[i].m_sz;
      if (i > 0)
        CHECK(elems[i - 1].m_id <= elems[i].m_id, "bt UF sorted non-decreasing");
    }
    CHECK(sum_sz_before == sum_sz_after, "bt UF element payload preserved");
  }

  /* Out-of-bounds parent -> safe fallback (0) */
  elems[0].m_id = 999;
  CHECK(sj_srv_bt_uf_sort_islands_kernel(elems, 4, counts, tmp) == 0,
        "bt UF OOB parent returns 0");
}

/* =========================================================================
** [16] Opt 18: Bullet Integration & Activation Fast (bt-integ-fast) Kernels
** ========================================================================= */
static void test_bt_integ_fast_kernels(void)
{
  uint8_t body[0x240];

  printf("[16] Testing Opt 18 bt-integ-fast (integrateTransforms, updateInertiaTensor, updateActivationState)...\n");

  /* 18A: Fused zero-angVel/no-CCD integrateTransforms + proceedToTransform */
  memset(body, 0, sizeof(body));
  *(float *)(body + 0x10) = 1.0f;
  *(float *)(body + 0x24) = 1.0f;
  *(float *)(body + 0x38) = 1.0f;
  *(float *)(body + 0x40) = 5.0f;
  *(float *)(body + 0x44) = -2.0f;
  *(float *)(body + 0x48) = 10.0f;
  *(float *)(body + 0x160) = 4.0f;
  *(float *)(body + 0x164) = 6.0f;
  *(float *)(body + 0x168) = -8.0f;
  *(float *)(body + 0x170) = -0.0f; /* negative zero -> fast path */
  CHECK(sj_srv_bt_integrate_body_zero_angvel(body, 0.25f, 1) == 1,
        "bt-integ zero-angVel fast path");
  CHECK(fabsf(*(float *)(body + 0x40) - 6.0f) < 1e-6f &&
        fabsf(*(float *)(body + 0x44) - (-0.5f)) < 1e-6f &&
        fabsf(*(float *)(body + 0x48) - 8.0f) < 1e-6f &&
        fabsf(*(float *)(body + 0x80) - 6.0f) < 1e-6f &&
        fabsf(*(float *)(body + 0x84) - (-0.5f)) < 1e-6f &&
        fabsf(*(float *)(body + 0x88) - 8.0f) < 1e-6f &&
        *(float *)(body + 0x50) == 1.0f && *(float *)(body + 0x64) == 1.0f &&
        *(float *)(body + 0x78) == 1.0f &&
        *(float *)(body + 0x90) == 4.0f && *(float *)(body + 0x94) == 6.0f &&
        *(float *)(body + 0x98) == -8.0f,
        "bt-integ MSVC proceedToTransform offsets exact");
  /* CCD active -> bailout */
  *(float *)(body + 0x120) = 0.5f;
  CHECK(sj_srv_bt_integrate_body_zero_angvel(body, 0.25f, 1) == 0,
        "bt-integ CCD active bails out");
  CHECK(sj_srv_bt_integrate_body_zero_angvel(body, 0.25f, 0) == 1,
        "bt-integ CCD disabled takes fast path");
  /* Static/kinematic flag -> bailout */
  *(uint32_t *)(body + 0xe8) = 1u;
  CHECK(sj_srv_bt_integrate_body_zero_angvel(body, 0.25f, 0) == 0,
        "bt-integ static body bails out");
  *(uint32_t *)(body + 0xe8) = 0u;
  /* Non-zero angVel -> bailout */
  *(float *)(body + 0x178) = 0.1f;
  CHECK(sj_srv_bt_integrate_body_zero_angvel(body, 0.25f, 0) == 0,
        "bt-integ nonzero angVel bails out");

  /* 18B: btRigidBody::updateInertiaTensor identity-basis fast path */
  memset(body, 0xaa, sizeof(body));
  memset(body + 0x10, 0, 48u);
  *(float *)(body + 0x10) = 1.0f;
  *(float *)(body + 0x24) = 1.0f;
  *(float *)(body + 0x38) = 1.0f;
  *(float *)(body + 0x14) = -0.0f; /* -0.0f off-diag still identity */
  *(float *)(body + 0x1c0) = 0.5f;
  *(float *)(body + 0x1c4) = 1.25f;
  *(float *)(body + 0x1c8) = 2.0f;
  CHECK(sj_srv_bt_update_inertia_tensor_fast(body) == 1,
        "bt updateInertiaTensor identity fast path");
  CHECK(*(float *)(body + 0x130) == 0.5f && *(float *)(body + 0x134) == 0.0f &&
        *(float *)(body + 0x144) == 1.25f && *(float *)(body + 0x158) == 2.0f &&
        *(float *)(body + 0x154) == 0.0f,
        "bt updateInertiaTensor MSVC +0x130/+0x144/+0x158 exact");
  /* Non-identity basis -> bailout */
  *(float *)(body + 0x14) = 0.001f;
  CHECK(sj_srv_bt_update_inertia_tensor_fast(body) == 0,
        "bt updateInertiaTensor non-identity bails out");
  /* NaN invInertiaLocal -> bailout */
  *(float *)(body + 0x14) = 0.0f;
  *(float *)(body + 0x1c0) = 0.0f / 0.0f;
  CHECK(sj_srv_bt_update_inertia_tensor_fast(body) == 0,
        "bt updateInertiaTensor NaN inertia bails out");

  /* 18C: btDiscreteDynamicsWorld::updateActivationState */
  memset(body, 0, sizeof(body));
  *(int32_t *)(body + 0xf4) = 1; /* ACTIVE_TAG */
  *(float *)(body + 0x20c) = 0.8f; /* lin sleep thresh */
  *(float *)(body + 0x210) = 1.0f; /* ang sleep thresh */
  *(float *)(body + 0x160) = 0.1f; /* slow -> accumulate deactivationTime */
  *(float *)(body + 0xf8) = 1.9f;
  sj_srv_bt_update_activation_body(body, 0.2f, 0, 2.0f);
  CHECK(fabsf(*(float *)(body + 0xf8) - 2.1f) < 1e-6f &&
        *(int32_t *)(body + 0xf4) == 3, /* WANTS_DEACTIVATION */
        "bt updateActivation slow body -> WANTS_DEACTIVATION");
  /* Fast body resets deactivationTime -> ACTIVE_TAG (1) */
  *(float *)(body + 0x160) = 5.0f;
  sj_srv_bt_update_activation_body(body, 0.2f, 0, 2.0f);
  CHECK(*(float *)(body + 0xf8) == 0.0f && *(int32_t *)(body + 0xf4) == 1,
        "bt updateActivation fast body resets to ACTIVE_TAG");
  /* ISLAND_SLEEPING (2) increments +0x128 by 2 and zeroes linVel+angVel (32B @ +0x160) */
  *(int32_t *)(body + 0xf4) = 2;
  *(int32_t *)(body + 0x128) = 10;
  *(float *)(body + 0x160) = 3.0f;
  *(float *)(body + 0x170) = 4.0f;
  sj_srv_bt_update_activation_body(body, 0.2f, 0, 2.0f);
  CHECK(*(int32_t *)(body + 0x128) == 12 &&
        *(float *)(body + 0x160) == 0.0f && *(float *)(body + 0x170) == 0.0f,
        "bt updateActivation sleeping zeros velocities & bumps counter");
  /* DISABLE_DEACTIVATION (4) is never modified */
  *(int32_t *)(body + 0xf4) = 4;
  sj_srv_bt_update_activation_body(body, 0.2f, 0, 2.0f);
  CHECK(*(int32_t *)(body + 0xf4) == 4, "bt updateActivation preserves state 4");
}

/* =========================================================================
** [17] Opt 19: Physics SetShape & Compound Inertia Fast (phys-setshape-fast)
** ========================================================================= */
static void test_phys_setshape_fast_kernels(void)
{
  const float mn[3] = { -0.5f, 0.0f, -0.5f };
  const float mx[3] = {  0.5f, 2.0f,  0.5f };
  float out[3] = { 0.0f, 0.0f, 0.0f };
  float nan_v = 0.0f / 0.0f;

  printf("[17] Testing Opt 19 phys-setshape-fast (CF_STATIC_OBJECT & compound inertia)...\n");
  CHECK(sj_srv_phys_setshape_fix_flags(0x10u, 0.0f) == 0x11u, "SetShape mass==0 sets bit 0");
  CHECK(sj_srv_phys_setshape_fix_flags(0x10u, -0.0f) == 0x11u, "SetShape mass==-0 sets bit 0");
  CHECK(sj_srv_phys_setshape_fix_flags(0x11u, 10.0f) == 0x10u, "SetShape mass>0 clears bit 0");
  CHECK(sj_srv_phys_setshape_fix_flags(0x11u, nan_v) == 0x10u, "SetShape NaN clears bit 0");

  /* Box [-0.5..0.5, 0..2, -0.5..0.5] + margin 0 -> sizes (1, 2, 1), mass 12:
     m/12 = 1 -> Ix = 4+1 = 5, Iy = 1+1 = 2, Iz = 1+4 = 5 */
  sj_srv_bt_compound_calc_inertia(mn, mx, 0.0f, 12.0f, out);
  CHECK(fabsf(out[0] - 5.0f) < 1e-6f && fabsf(out[1] - 2.0f) < 1e-6f &&
        fabsf(out[2] - 5.0f) < 1e-6f,
        "btCompoundShape calcLocalInertia zero margin exact");
  /* With margin 0.5 -> sizes (2, 3, 2), mass 12 -> Ix=9+4=13, Iy=4+4=8, Iz=4+9=13 */
  sj_srv_bt_compound_calc_inertia(mn, mx, 0.5f, 12.0f, out);
  CHECK(fabsf(out[0] - 13.0f) < 1e-5f && fabsf(out[1] - 8.0f) < 1e-5f &&
        fabsf(out[2] - 13.0f) < 1e-5f,
        "btCompoundShape calcLocalInertia with margin exact");
}

/* =========================================================================
** [18] Opt 8 v4: Single-Pass SSE2 FindEntities Tag Matcher vs Scalar Ref
** ========================================================================= */
static int ref_match_tags_scalar(const uint32_t *etags, uint32_t ecnt,
                                 const uint32_t *must, uint32_t n_must,
                                 const uint32_t *cant, uint32_t n_cant,
                                 const uint32_t *oneof, uint32_t n_oneof)
{
  uint32_t j;
  for (j = 0; j < n_cant; j++)
    if (sj_srv_tagset_has_tag(etags, ecnt, cant[j])) return 0;
  for (j = 0; j < n_must; j++)
    if (!sj_srv_tagset_has_tag(etags, ecnt, must[j])) return 0;
  if (n_oneof > 0u) {
    for (j = 0; j < n_oneof; j++)
      if (sj_srv_tagset_has_tag(etags, ecnt, oneof[j])) return 1;
    return 0;
  }
  return 1;
}

static void test_find_ent_sse2_tag_matcher(void)
{
  uint32_t seed = 0x12345678u;
  int trial;

  printf("[18] Testing Opt 8 v4 FindEntities single-pass SSE2 tag matcher (500 random trials)...\n");

  /* Edge cases: empty etags, exact 4/8/12/15 chunks, large fallback (>8 cant) */
  {
    const uint32_t e0[1] = { 1u };
    const uint32_t q1[1] = { 1u };
    const uint32_t big_cant[10] = { 10, 20, 30, 40, 50, 60, 70, 80, 90, 100 };
    const uint32_t e_hit[5] = { 5, 15, 25, 90, 95 };
    const uint32_t e_ok[5]  = { 5, 15, 25, 85, 95 };
    CHECK(sj_srv_find_ent_match_tags_sse2(e0, 0, NULL, 0, NULL, 0, NULL, 0) == 1, "sse2 empty all");
    CHECK(sj_srv_find_ent_match_tags_sse2(e0, 0, q1, 1, NULL, 0, NULL, 0) == 0, "sse2 empty must");
    CHECK(sj_srv_find_ent_match_tags_sse2(e0, 0, NULL, 0, NULL, 0, q1, 1) == 0, "sse2 empty oneof");
    CHECK(sj_srv_find_ent_match_tags_sse2(e0, 0, NULL, 0, q1, 1, NULL, 0) == 1, "sse2 empty cant");
    CHECK(sj_srv_find_ent_match_tags_sse2(e_hit, 5, NULL, 0, big_cant, 10, NULL, 0) == 0, "sse2 large cant hit");
    CHECK(sj_srv_find_ent_match_tags_sse2(e_ok, 5, NULL, 0, big_cant, 10, NULL, 0) == 1, "sse2 large cant miss");
  }

  for (trial = 0; trial < 500; trial++) {
    uint32_t etags[24], must[6], cant[10], oneof[6];
    uint32_t ecnt, n_must, n_cant, n_oneof, i, k;
    int got, ref;

    seed = seed * 1664525u + 1013904223u; ecnt = seed % 20u;
    seed = seed * 1664525u + 1013904223u; n_must = seed % 6u;
    seed = seed * 1664525u + 1013904223u; n_cant = seed % 10u;
    seed = seed * 1664525u + 1013904223u; n_oneof = seed % 6u;

    /* Generate strictly sorted etags from pool [1..32] */
    {
      uint32_t cur = 1u;
      uint32_t actual = 0u;
      for (i = 0; i < ecnt && cur <= 32u; i++) {
        seed = seed * 1664525u + 1013904223u;
        cur += 1u + (seed % 3u);
        if (cur <= 32u)
          etags[actual++] = cur;
      }
      ecnt = actual;
    }
    for (k = 0; k < n_must; k++)  { seed = seed * 1664525u + 1013904223u; must[k]  = 1u + (seed % 32u); }
    for (k = 0; k < n_cant; k++)  { seed = seed * 1664525u + 1013904223u; cant[k]  = 1u + (seed % 32u); }
    for (k = 0; k < n_oneof; k++) { seed = seed * 1664525u + 1013904223u; oneof[k] = 1u + (seed % 32u); }

    got = sj_srv_find_ent_match_tags_sse2(etags, ecnt, must, n_must, cant, n_cant, oneof, n_oneof);
    ref = ref_match_tags_scalar(etags, ecnt, must, n_must, cant, n_cant, oneof, n_oneof);
    CHECK(got == ref, "sse2 tag matcher matches scalar reference");
  }
}

/* =========================================================================
** [19] Opt 9 v3 & Opt 10 v5: Luna MT-Node & Direct-Bridge Wave 5 Guards
** ========================================================================= */
static void test_wave5_luna_and_db_guards(void)
{
  int dummy_reg = 0, dummy_node = 0, dummy_str = 0, dummy_mt = 0, dummy_other = 0;
  int dummy_ent = 0, dummy_parent = 0, dummy_other_p = 0;

  printf("[19] Testing Opt 9 v3 & Opt 10 v5 Luna MT-Node & Direct-Bridge Wave 5 guards...\n");

  /* Mutation/rehash-safe cached registry MT Node* validator */
  CHECK(sj_srv_luna_cached_mt_valid(&dummy_reg, &dummy_reg, 63u, 63u,
                                    &dummy_node, &dummy_str, &dummy_str,
                                    1, &dummy_mt, &dummy_mt) == 1,
        "luna cached MT node valid");
  CHECK(sj_srv_luna_cached_mt_valid(&dummy_reg, &dummy_other, 63u, 63u,
                                    &dummy_node, &dummy_str, &dummy_str,
                                    1, &dummy_mt, &dummy_mt) == 0,
        "luna cached MT node rejects different registry");
  CHECK(sj_srv_luna_cached_mt_valid(&dummy_reg, &dummy_reg, 127u, 63u,
                                    &dummy_node, &dummy_str, &dummy_str,
                                    1, &dummy_mt, &dummy_mt) == 0,
        "luna cached MT node rejects rehashed hmask");
  CHECK(sj_srv_luna_cached_mt_valid(&dummy_reg, &dummy_reg, 63u, 63u,
                                    &dummy_node, &dummy_other, &dummy_str,
                                    1, &dummy_mt, &dummy_mt) == 0,
        "luna cached MT node rejects key mismatch");
  CHECK(sj_srv_luna_cached_mt_valid(&dummy_reg, &dummy_reg, 63u, 63u,
                                    &dummy_node, &dummy_str, &dummy_str,
                                    1, &dummy_other, &dummy_mt) == 0,
        "luna cached MT node rejects mutated MT value");

  /* Entity:Retire Lua-reentry guard */
  CHECK(sj_srv_ent_retire_is_nonreentrant(NULL, &dummy_ent, &dummy_ent,
                                          &dummy_ent, &dummy_ent) == 1,
        "ent retire leaf nonreentrant");
  CHECK(sj_srv_ent_retire_is_nonreentrant(&dummy_ent, &dummy_ent, &dummy_ent,
                                          &dummy_ent, &dummy_ent) == 0,
        "ent retire with netcomp bails out");
  CHECK(sj_srv_ent_retire_is_nonreentrant(NULL, &dummy_ent, &dummy_parent,
                                          &dummy_ent, &dummy_ent) == 0,
        "ent retire with children bails out");
  CHECK(sj_srv_ent_retire_is_nonreentrant(NULL, &dummy_ent, &dummy_ent,
                                          &dummy_ent, &dummy_parent) == 0,
        "ent retire with followers bails out");

  /* Entity:SetParent pre-flush guard */
  CHECK(sj_srv_setparent_decide(&dummy_ent, &dummy_parent, &dummy_parent, 0u) == 0,
        "setparent same parent is no-op");
  CHECK(sj_srv_setparent_decide(&dummy_ent, NULL, &dummy_parent, 0u) == -1,
        "setparent post-flush bails out (sleep/wake safety)");
  CHECK(sj_srv_setparent_decide(&dummy_ent, NULL, &dummy_ent, 1u) == -1,
        "setparent self-cycle bails out");
  CHECK(sj_srv_setparent_decide(&dummy_ent, NULL, &dummy_parent, 1u) == 1,
        "setparent pre-flush attach allowed");
  CHECK(sj_srv_setparent_decide(&dummy_ent, &dummy_parent, &dummy_other_p, 1u) == 1,
        "setparent pre-flush reparent allowed");

  /* Sim:CreateEntity zero-throw precheck */
  CHECK(sj_srv_createent_precheck(1, 0, 42u, 1, 1, 1) == 1, "createent precheck pass");
  CHECK(sj_srv_createent_precheck(1, 1, 42u, 1, 1, 1) == 0, "createent rejects Ents metatable");
  CHECK(sj_srv_createent_precheck(1, 0, 42u, 0, 1, 1) == 0, "createent rejects rehash required");
  CHECK(sj_srv_createent_precheck(1, 0, 0x80000001u, 1, 1, 1) == 0, "createent rejects >INT32_MAX guid");
}

/* =========================================================================
** [20] Opt 14 v4: RM3 Full Pipeline (PostSer Clean Skip, SerializeTags, BS Copy)
** ========================================================================= */
typedef struct SjWin64UtRm3Env {
  uintptr_t exe_base;
  int (*orig_sendser)(void *conn, void *lsr, void *sp, uint64_t cur_time,
                      uint8_t force_send, void *world, uint64_t cur_tick);
  int (*orig_nc_ser)(void *rep, void *sp);
  void (*orig_nc_postser)(void *rep);
} SjWin64UtRm3Env;

extern int sj_srv_ut_rm3_sendser(const SjWin64UtRm3Env *env,
                                 void *conn, void *lsr, void *sp,
                                 uint64_t cur_time, uint8_t force_send,
                                 void *world, uint64_t cur_tick);
extern int sj_srv_ut_rm3_netcomp_serialize(const SjWin64UtRm3Env *env,
                                           void *rep_ptr, void *sp_ptr);
extern void sj_srv_ut_rm3_netcomp_postser(const SjWin64UtRm3Env *env,
                                          void *rep_ptr);

static const SjWin64UtRm3Env *g_win64_rm3_active_env = NULL;

typedef struct MockWin64ShardCliState {
  int pending_players;
  int merged_players;
  int player_wire_dirty;
  int ser_calls;
  int postser_calls;
} MockWin64ShardCliState;

static MockWin64ShardCliState g_mock_w64_sc;

typedef struct MockWin64TrFollState {
  int tr_ser_calls;
  int tr_postser_calls;
  int foll_dirty;
  int foll_ser_bits;
} MockWin64TrFollState;

static MockWin64TrFollState g_mock_w64_tf;
static int g_mock_w64_snd_ser_calls = 0;

static void mock_w64_shardcli_serialize(void *net_if, void *bs_ptr, uint8_t full_sync)
{
  uint8_t *sc = (uint8_t *)net_if;
  uint8_t *bs = (uint8_t *)bs_ptr;
  g_mock_w64_sc.ser_calls++;
  /* Exact mirror of Win64 0x1400a5880 + 0x1400a5c80:
     when +0x41 == 0, mutates +0x41 = 1 (and runs Merge() iff +0x40 != 0);
     when +0x41 != 0, skips Merge() even if +0x40 != 0! */
  if (sc[0x41] == 0u) {
    if (sc[0x40] == 0u) {
      sc[0x41] = 1u;
      if (!full_sync)
        return; /* Quiet tick: +0x41 = 1, 0 bits written! */
    } else {
      sc[0x40] = 0u;
      sc[0x41] = 1u;
      if (g_mock_w64_sc.pending_players > 0) {
        g_mock_w64_sc.merged_players += g_mock_w64_sc.pending_players;
        g_mock_w64_sc.pending_players = 0;
        g_mock_w64_sc.player_wire_dirty = 1;
      }
    }
  }
  if (full_sync || g_mock_w64_sc.player_wire_dirty) {
    uint32_t bits = *(uint32_t *)(bs + 0x00);
    uint8_t *data = *(uint8_t **)(bs + 0x10);
    data[bits >> 3] = (uint8_t)g_mock_w64_sc.merged_players;
    *(uint32_t *)(bs + 0x00) = bits + 8u;
  }
}

static void mock_w64_shardcli_postser(void *net_if)
{
  uint8_t *sc = (uint8_t *)net_if;
  g_mock_w64_sc.postser_calls++;
  g_mock_w64_sc.player_wire_dirty = 0;
  sc[0x40] = 0u;
  sc[0x41] = 0u;
}

static void mock_w64_sound_serialize(void *net_if, void *bs_ptr, uint8_t full_sync)
{
  uint8_t *snd = (uint8_t *)net_if;
  uint8_t *bs = (uint8_t *)bs_ptr;
  g_mock_w64_snd_ser_calls++;
  if (snd[SJ_SOUND_WIN_OFF_MUTED] != 0u && !full_sync)
    return; /* Muted dirty SoundEmitter emits 0 bits! */
  *(uint32_t *)(bs + 0x00) += 8u;
}

static void mock_w64_transform_serialize(void *net_if, void *bs_ptr, uint8_t full_sync)
{
  uint8_t *tr = (uint8_t *)net_if;
  uint8_t *bs = (uint8_t *)bs_ptr;
  uint32_t saved_bits = *(uint32_t *)(bs + 0x00);
  uint16_t flags = *(uint16_t *)(tr + SJ_TR_WIN_OFF_DIRTY_REP_FLAGS);
  const uint8_t *foll = *(const uint8_t **)(tr + SJ_TR_WIN_OFF_FOLLOWER_COMP);
  if (full_sync)
    flags |= *(uint16_t *)(tr + SJ_TR_WIN_OFF_PRIOR_REP_FLAGS);
  g_mock_w64_tf.tr_ser_calls++;
  if (foll != NULL && *(void *const *)(foll + SJ_FOLLOWER_WIN_OFF_TARGET_ENT) != NULL) {
    flags &= 0xef9eu;
    if (flags == 0u && !full_sync && !g_mock_w64_tf.foll_dirty) {
      *(uint32_t *)(bs + 0x00) = saved_bits; /* 0-bit rollback while tr->dirty == 0x0001 */
      return;
    }
    if (full_sync || g_mock_w64_tf.foll_dirty) {
      *(uint32_t *)(bs + 0x00) = saved_bits + (uint32_t)g_mock_w64_tf.foll_ser_bits;
      return;
    }
  }
  if (flags != 0u)
    *(uint32_t *)(bs + 0x00) = saved_bits + 16u;
}

static void mock_w64_transform_postser(void *net_if)
{
  uint8_t *tr = (uint8_t *)net_if;
  uint16_t d = *(uint16_t *)(tr + SJ_TR_WIN_OFF_DIRTY_REP_FLAGS);
  g_mock_w64_tf.tr_postser_calls++;
  g_mock_w64_tf.foll_dirty = 0;
  *(uint16_t *)(tr + SJ_TR_WIN_OFF_PRIOR_REP_FLAGS) |= (uint16_t)(d & 0xef9fu);
  *(uint16_t *)(tr + SJ_TR_WIN_OFF_DIRTY_REP_FLAGS) = 0u;
}

static void mock_w64_anim_serialize(void *net_if, void *bs_ptr, uint8_t full_sync)
{
  uint8_t *as = (uint8_t *)net_if;
  uint8_t *bs = (uint8_t *)bs_ptr;
  uint32_t fl = *(uint32_t *)(as + SJ_ANIM_WIN_OFF_DIRTY_REP_FLAGS);
  if (full_sync)
    fl |= *(uint32_t *)(as + SJ_ANIM_WIN_OFF_PRIOR_REP_FLAGS);
  if (fl != 0u)
    *(uint32_t *)(bs + 0x00) += 16u;
}

static int mock_w64_orig_nc_serialize(void *rep_ptr, void *sp_ptr)
{
  uint8_t *rep = (uint8_t *)rep_ptr;
  uint8_t *sp = (uint8_t *)sp_ptr;
  uint8_t *nc = rep - SJ_NETCOMP_WIN_OFF_REPLICA_SUBOBJ;
  uint8_t *bs = nc + SJ_NETCOMP_WIN_OFF_BITSTREAM;
  int is_init = (*(uint64_t *)(sp + 0x150) == 0ULL) ? 1 : 0;
  uint32_t opp_mode = is_init ? 2u : 1u;
  uint32_t cur_mode = *(uint32_t *)(nc + SJ_NETCOMP_WIN_OFF_LAST_SER_MODE);
  if (cur_mode == opp_mode) {
    /* Exact 0x1400a2a2f..0x1400a2a3d: last_mode = 0; BitStream::Reset() */
    *(uint32_t *)(nc + SJ_NETCOMP_WIN_OFF_LAST_SER_MODE) = 0u;
    *(uint32_t *)(bs + 0x00) = 0u;
    *(uint32_t *)(bs + 0x08) = 0u;
    return sj_srv_ut_rm3_netcomp_serialize(g_win64_rm3_active_env, rep_ptr, sp_ptr);
  }
  if (cur_mode != 0u)
    return (*(uint32_t *)(bs + 0x00) != 0u) ? 1 : 5;
  return sj_srv_ut_rm3_netcomp_serialize(g_win64_rm3_active_env, rep_ptr, sp_ptr);
}

static int mock_w64_orig_sendser(void *conn, void *lsr, void *sp,
                                 uint64_t cur_time, uint8_t force_send,
                                 void *world, uint64_t cur_tick)
{
  uint8_t *rep = *(uint8_t **)lsr;
  (void)conn; (void)cur_time; (void)force_send; (void)world; (void)cur_tick;
  return sj_srv_ut_rm3_netcomp_serialize(g_win64_rm3_active_env, rep, sp);
}

static void test_win64_rm3_cookie_and_follower_regressions(void)
{
  const size_t img_sz = 0x680000UL;
  uint8_t *fake_img = (uint8_t *)VirtualAlloc(
      NULL, img_sz, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
  uintptr_t base;
  const SjWin64EngineRvas *rv = &g_sj_win64_rvas_srv_active;
  const SjWin64Rvas_Rm3 *rm3 = &rv->rm3;
  uint8_t mock_nm[0x340];
  uint8_t nc[0x340], ent[0x240], bs_data[256], sp_inc[0x180], sp_init[0x180];
  uint8_t lsr_inc[0x30], lsr_init[0x30];
  uint8_t comp_tr[0x200], comp_foll[0x90], comp_shd[0x60], comp_snd[0x100], comp_as[0x120];
  SjMsvcProxyVec snd_pvec;
  void *comps[3];
  uint8_t *rep, *bs;
  SjWin64UtRm3Env env;

  CHECK(fake_img != NULL, "VirtualAlloc RWX image for Win64 RM3 lifecycle regressions");
  if (!fake_img)
    return;
  base = (uintptr_t)fake_img;

  /* Tiny valid Win64 x64 stubs at stock C++ helper RVAs */
  fake_img[rm3->bs_write_bits]    = 0xc3u; /* ret */
  fake_img[rm3->ent_serialize_fn] = 0xc3u; /* ret */
  fake_img[rm3->ent_postser_fn]   = 0xc3u; /* ret */
  /* GetNetworkInterface_This: mov rax, rcx; ret */
  fake_img[rm3->comp_getnet_this + 0] = 0x48u;
  fake_img[rm3->comp_getnet_this + 1] = 0x89u;
  fake_img[rm3->comp_getnet_this + 2] = 0xc8u;
  fake_img[rm3->comp_getnet_this + 3] = 0xc3u;
  /* GetNetworkInterface_Null & Uses32BitSize_False: xor eax, eax; ret */
  fake_img[rm3->comp_getnet_null + 0]  = 0x31u;
  fake_img[rm3->comp_getnet_null + 1]  = 0xc0u;
  fake_img[rm3->comp_getnet_null + 2]  = 0xc3u;
  fake_img[rm3->comp_uses32_false + 0] = 0x31u;
  fake_img[rm3->comp_uses32_false + 1] = 0xc0u;
  fake_img[rm3->comp_uses32_false + 2] = 0xc3u;

  memset(mock_nm, 0, sizeof(mock_nm)); /* mock_nm[0x308] == 0 (server) */
  *(uint8_t **)(fake_img + rv->g_netmgr) = mock_nm;
  *(uint32_t *)(fake_img + rm3->bs_netorder_guard) = 1u;
  fake_img[rm3->bs_netorder_flag] = 1u;

  /* Populate Win64 component vtables (GetNet @ +0x80 [16], Uses32 @ +0x90 [18],
     Serialize @ +0x98 [19], PostSerialize @ +0xa8 [21]) */
  {
    void **vt_tr  = (void **)(fake_img + rm3->vtbl_comp_transform);
    void **vt_shd = (void **)(fake_img + rm3->vtbl_comp_shardcli);
    void **vt_snd = (void **)(fake_img + rm3->vtbl_comp_soundemit);
    void **vt_as  = (void **)(fake_img + rm3->vtbl_comp_animstate);

    vt_tr[16]  = (void *)(base + rm3->comp_getnet_this);
    vt_tr[18]  = (void *)(base + rm3->comp_uses32_false);
    vt_tr[19]  = (void *)(uintptr_t)mock_w64_transform_serialize;
    vt_tr[21]  = (void *)(uintptr_t)mock_w64_transform_postser;

    vt_shd[16] = (void *)(base + rm3->comp_getnet_this);
    vt_shd[18] = (void *)(base + rm3->comp_uses32_false);
    vt_shd[19] = (void *)(uintptr_t)mock_w64_shardcli_serialize;
    vt_shd[21] = (void *)(uintptr_t)mock_w64_shardcli_postser;

    vt_snd[16] = (void *)(base + rm3->comp_getnet_this);
    vt_snd[18] = (void *)(base + rm3->comp_uses32_false);
    vt_snd[19] = (void *)(uintptr_t)mock_w64_sound_serialize;

    vt_as[16]  = (void *)(base + rm3->comp_getnet_this);
    vt_as[18]  = (void *)(base + rm3->comp_uses32_false);
    vt_as[19]  = (void *)(uintptr_t)mock_w64_anim_serialize;
  }

  /* Verify Part C directly on sj_srv_rm3_comp_is_clean:
     Transform with clean +0x1ba==0 and Follower target == NULL -> clean (1),
     Transform with clean +0x1ba==0 and Follower target != NULL -> dirty (0)! */
  memset(comp_tr, 0, sizeof(comp_tr));
  memset(comp_foll, 0, sizeof(comp_foll));
  *(void **)comp_tr = (void *)(base + rm3->vtbl_comp_transform);
  *(void **)(comp_tr + SJ_TR_WIN_OFF_FOLLOWER_COMP) = comp_foll;
  CHECK(sj_srv_rm3_comp_is_clean(comp_tr, base) == 1,
        "Win64 RM3 Transform with Follower target==NULL is clean");
  *(void **)(comp_foll + SJ_FOLLOWER_WIN_OFF_TARGET_ENT) = ent;
  CHECK(sj_srv_rm3_comp_is_clean(comp_tr, base) == 0,
        "Win64 RM3 Transform with active Follower target!=NULL MUST return 0");

  memset(&env, 0, sizeof(env));
  env.exe_base = base;
  env.orig_sendser = mock_w64_orig_sendser;
  env.orig_nc_ser = mock_w64_orig_nc_serialize;
  g_win64_rm3_active_env = &env;

  memset(sp_inc, 0, sizeof(sp_inc));
  *(uint64_t *)(sp_inc + 0x150) = 100ULL;
  memset(sp_init, 0, sizeof(sp_init));
  *(uint64_t *)(sp_init + 0x150) = 0ULL;

  /* -----------------------------------------------------------------------
   * Regression 1: Multi-tick ShardClient lifecycle (xiaoweigod auto-pause bug)
   * ----------------------------------------------------------------------- */
  memset(nc, 0, sizeof(nc));
  memset(ent, 0, sizeof(ent));
  memset(bs_data, 0, sizeof(bs_data));
  memset(comp_tr, 0, sizeof(comp_tr));
  memset(comp_shd, 0, sizeof(comp_shd));
  memset(&g_mock_w64_sc, 0, sizeof(g_mock_w64_sc));
  memset(&g_mock_w64_tf, 0, sizeof(g_mock_w64_tf));

  *(void **)comp_tr  = (void *)(base + rm3->vtbl_comp_transform);
  *(void **)comp_shd = (void *)(base + rm3->vtbl_comp_shardcli);
  comps[0] = comp_tr;
  comps[1] = comp_shd;
  *(void ***)(ent + SJ_ENT_WIN_OFF_COMPS_BEGIN) = &comps[0];
  *(void ***)(ent + SJ_ENT_WIN_OFF_COMPS_END)   = &comps[2];
  ent[SJ_ENT_WIN_OFF_NV_DIRTY_REARM]            = SJ_ENT_NV_REARM_CLEAN_VAL;

  rep = nc + SJ_NETCOMP_WIN_OFF_REPLICA_SUBOBJ;
  bs  = nc + SJ_NETCOMP_WIN_OFF_BITSTREAM;
  *(void **)rep = (void *)(base + rm3->vtbl_netcomp_rm3);
  *(uint64_t *)(nc + 0x28) = 42ULL; /* valid NetworkID */
  *(void **)(nc + SJ_NETCOMP_WIN_OFF_OWNER_ENT) = ent;
  *(uint32_t *)(bs + 0x04) = (uint32_t)(sizeof(bs_data) * 8u);
  *(uint8_t **)(bs + 0x10) = bs_data;

  memset(lsr_inc, 0, sizeof(lsr_inc));
  *(void **)(lsr_inc + 0x00) = rep;
  *(void **)(lsr_inc + 0x10) = bs; /* non-NULL lastSentBS -> incremental */
  memset(lsr_init, 0, sizeof(lsr_init));
  *(void **)(lsr_init + 0x00) = rep;
  *(void **)(lsr_init + 0x10) = NULL; /* NULL lastSentBS -> initial */

  /* Tick 0: Player 1 joins */
  g_mock_w64_sc.pending_players = 1;
  comp_shd[0x40] = 1u;
  CHECK(sj_srv_ut_rm3_sendser(&env, NULL, lsr_init, sp_init, 100, 0, NULL, 1) == 1,
        "Win64 ShardClient Tick 0 join serializes Player 1");
  CHECK(g_mock_w64_sc.merged_players == 1 && comp_shd[0x41] == 1u,
        "Win64 ShardClient Tick 0 merged Player 1");
  sj_srv_ut_rm3_netcomp_postser(&env, rep);
  CHECK(comp_shd[0x40] == 0u && comp_shd[0x41] == 0u,
        "Win64 ShardClient Tick 0 PostSerialize resets +0x40/+0x41");

  /* Tick 1: Quiet tick (+0x40 == 0) -> ShardClient::Serialize sets +0x41 = 1 and writes 0 bits */
  CHECK(sj_srv_ut_rm3_sendser(&env, NULL, lsr_inc, sp_inc, 200, 0, NULL, 2) == 5,
        "Win64 ShardClient Tick 1 quiet 0-bit serialize");
  CHECK(comp_shd[0x41] == 1u && *(uint32_t *)(bs + 0x00) == 0u &&
        *(uint32_t *)(bs + 0x08) == 0u,
        "Win64 ShardClient Tick 1 +0x41==1 with 0 bits and NO skip cookie");
  sj_srv_ut_rm3_netcomp_postser(&env, rep);
  CHECK(g_mock_w64_sc.postser_calls == 2 && comp_shd[0x41] == 0u,
        "Win64 ShardClient Tick 1 PostSerialize MUST run and reset +0x41 = 0");

  /* Tick 2: Player 2 joins (+0x40 == 1) -> Merge() runs cleanly! */
  g_mock_w64_sc.pending_players = 1;
  comp_shd[0x40] = 1u;
  CHECK(sj_srv_ut_rm3_sendser(&env, NULL, lsr_inc, sp_inc, 300, 0, NULL, 3) == 1 &&
        g_mock_w64_sc.merged_players == 2,
        "Win64 ShardClient Tick 2 Player 2 merges cleanly");
  sj_srv_ut_rm3_netcomp_postser(&env, rep);
  CHECK(comp_shd[0x40] == 0u && comp_shd[0x41] == 0u,
        "Win64 ShardClient Tick 2 PostSerialize resets +0x40/+0x41");

  /* -----------------------------------------------------------------------
   * Regression 2: Same-tick dec == 2 clean-skip + BitStream::Reset() mode-switch
   * ----------------------------------------------------------------------- */
  memset(comp_as, 0, sizeof(comp_as));
  *(void **)comp_as = (void *)(base + rm3->vtbl_comp_animstate);
  *(uint32_t *)(comp_as + SJ_ANIM_WIN_OFF_PLAY_MODE) = 1u;
  comps[0] = comp_tr;
  comps[1] = comp_as;

  /* 2A: Pure all-clean tick -> stamps COOKIE & O(1)-skips PostSerialize */
  *(uint32_t *)(comp_as + SJ_ANIM_WIN_OFF_PRIOR_REP_FLAGS) = 0u;
  CHECK(sj_srv_ut_rm3_sendser(&env, NULL, lsr_inc, sp_inc, 400, 0, NULL, 4) == 1 &&
        *(uint32_t *)(bs + 0x08) == SJ_RM3_BS_CLEAN_SKIP_COOKIE,
        "Win64 RM3 dec==2 stamps SJ_RM3_BS_CLEAN_SKIP_COOKIE");
  CHECK(sj_srv_ut_rm3_sendser(&env, NULL, lsr_inc, sp_inc, 400, 0, NULL, 4) == 1 &&
        *(uint32_t *)(bs + 0x08) == SJ_RM3_BS_CLEAN_SKIP_COOKIE,
        "Win64 RM3 2nd client dec==1 preserves cookie");
  sj_srv_ut_rm3_netcomp_postser(&env, rep);
  CHECK(*(uint32_t *)(comp_as + SJ_ANIM_WIN_OFF_PRIOR_REP_FLAGS) == 0u &&
        *(uint32_t *)(bs + 0x08) == 0u &&
        ent[SJ_ENT_WIN_OFF_NV_DIRTY_REARM] == SJ_ENT_NV_REARM_CLEAN_VAL,
        "Win64 RM3 cookie clean-skips PostSerialize, clears cookie, and re-arms 0x1c1=0x02");

  /* 2B: Client 1 dec==2 (cookie) -> Client 2 initial (BitStream::Reset zeroes cookie)
         -> Client 3 incremental (mode-switch back to mode 2, 0 bits, readOffset=0) */
  CHECK(sj_srv_ut_rm3_sendser(&env, NULL, lsr_inc, sp_inc, 500, 0, NULL, 5) == 1 &&
        *(uint32_t *)(bs + 0x08) == SJ_RM3_BS_CLEAN_SKIP_COOKIE,
        "Win64 RM3 Client 1 stamps cookie");
  CHECK(sj_srv_ut_rm3_sendser(&env, NULL, lsr_init, sp_init, 500, 0, NULL, 5) == 5 &&
        *(uint32_t *)(bs + 0x08) == 0u,
        "Win64 RM3 Client 2 initial sync zeroes cookie via BitStream::Reset");
  CHECK(sj_srv_ut_rm3_sendser(&env, NULL, lsr_inc, sp_inc, 500, 0, NULL, 5) == 5 &&
        *(uint32_t *)(nc + SJ_NETCOMP_WIN_OFF_LAST_SER_MODE) == 2u &&
        *(uint32_t *)(bs + 0x08) == 0u,
        "Win64 RM3 Client 3 mode-switch back to mode 2 keeps readOffset==0");
  sj_srv_ut_rm3_netcomp_postser(&env, rep);
  CHECK((*(uint32_t *)(comp_as + SJ_ANIM_WIN_OFF_PRIOR_REP_FLAGS) & 4u) == 4u,
        "Win64 RM3 PostSerialize runs full component loop after mode-switch");

  /* -----------------------------------------------------------------------
   * Regression 3A: Muted SoundEmitter (mMuted=1, dirty=0x01, 0 bits written)
   * ----------------------------------------------------------------------- */
  memset(comp_snd, 0, sizeof(comp_snd));
  memset(&snd_pvec, 0, sizeof(snd_pvec));
  *(void **)comp_snd = (void *)(base + rm3->vtbl_comp_soundemit);
  *(SjMsvcProxyVec **)(comp_snd + SJ_SOUND_WIN_OFF_PARAM_SOUNDS) = &snd_pvec;
  comp_snd[SJ_SOUND_WIN_OFF_MUTED] = 1u;
  comp_snd[SJ_SOUND_WIN_OFF_DIRTY_REP_FLAGS] = 0x01u;
  comps[0] = comp_snd;
  *(void ***)(ent + SJ_ENT_WIN_OFF_COMPS_END) = &comps[1];
  g_mock_w64_snd_ser_calls = 0;

  CHECK(sj_srv_ut_rm3_sendser(&env, NULL, lsr_inc, sp_inc, 600, 0, NULL, 6) == 5 &&
        g_mock_w64_snd_ser_calls == 1 && *(uint32_t *)(bs + 0x08) == 0u,
        "Win64 muted dirty SoundEmitter runs 0-bit Serialize without cookie");
  sj_srv_ut_rm3_netcomp_postser(&env, rep);
  CHECK(comp_snd[SJ_SOUND_WIN_OFF_DIRTY_REP_FLAGS] == 0u,
        "Win64 muted SoundEmitter PostSerialize clears dirty_rep_flags (+0x7b)");
  CHECK(sj_srv_ut_rm3_sendser(&env, NULL, lsr_inc, sp_inc, 700, 0, NULL, 7) == 1 &&
        g_mock_w64_snd_ser_calls == 1 &&
        *(uint32_t *)(bs + 0x08) == SJ_RM3_BS_CLEAN_SKIP_COOKIE,
        "Win64 muted SoundEmitter clean-skips on subsequent tick");
  sj_srv_ut_rm3_netcomp_postser(&env, rep);

  /* -----------------------------------------------------------------------
   * Regression 3B & 3C: Transform + Follower 0-bit rollback & active target
   * ----------------------------------------------------------------------- */
  memset(comp_tr, 0, sizeof(comp_tr));
  memset(comp_foll, 0, sizeof(comp_foll));
  *(void **)comp_tr = (void *)(base + rm3->vtbl_comp_transform);
  *(void **)(comp_tr + SJ_TR_WIN_OFF_FOLLOWER_COMP) = comp_foll;
  *(void **)(comp_foll + SJ_FOLLOWER_WIN_OFF_TARGET_ENT) = ent;
  comps[0] = comp_tr;
  *(void ***)(ent + SJ_ENT_WIN_OFF_COMPS_END) = &comps[1];
  memset(&g_mock_w64_tf, 0, sizeof(g_mock_w64_tf));

  /* 3B: tr->dirty = 0x0001, follower clean -> 0-bit rollback -> PostSer clears +0x1ba! */
  *(uint16_t *)(comp_tr + SJ_TR_WIN_OFF_DIRTY_REP_FLAGS) = 0x0001u;
  g_mock_w64_tf.foll_dirty = 0;
  CHECK(sj_srv_ut_rm3_sendser(&env, NULL, lsr_inc, sp_inc, 800, 0, NULL, 8) == 5 &&
        g_mock_w64_tf.tr_ser_calls == 1 && *(uint32_t *)(bs + 0x08) == 0u,
        "Win64 Transform+Follower 0-bit rollback runs without skip cookie");
  sj_srv_ut_rm3_netcomp_postser(&env, rep);
  CHECK(g_mock_w64_tf.tr_postser_calls == 1 &&
        *(uint16_t *)(comp_tr + SJ_TR_WIN_OFF_DIRTY_REP_FLAGS) == 0u,
        "Win64 Transform+Follower PostSerialize clears tr->dirty_rep_flags (+0x1ba)");

  /* 3C: tr->dirty = 0, active Follower target with dirty offset/symbol -> replicates! */
  g_mock_w64_tf.foll_dirty = 1;
  g_mock_w64_tf.foll_ser_bits = 24;
  CHECK(sj_srv_ut_rm3_sendser(&env, NULL, lsr_inc, sp_inc, 900, 0, NULL, 9) == 1 &&
        g_mock_w64_tf.tr_ser_calls == 2,
        "Win64 Transform with tr->dirty==0 and active Follower target replicates");
  sj_srv_ut_rm3_netcomp_postser(&env, rep);
  CHECK(g_mock_w64_tf.tr_postser_calls == 2 && g_mock_w64_tf.foll_dirty == 0,
        "Win64 Transform+Follower PostSerialize clears Follower dirty state");

  g_win64_rm3_active_env = NULL;
  VirtualFree(fake_img, 0, MEM_RELEASE);
}

static void test_rm3_v4_full_pipeline_kernels(void)
{
  uint8_t buf[128], src[32], dst[32];
  uint32_t bp, d_used, d_roff, s_roff;
  const uint32_t cur_tags[3]  = { 0x11223344u, 0x55667788u, 0x99aabbccu };
  const uint32_t prev_tags[2] = { 0x11223344u, 0x99aabbccu };

  printf("[20] Testing Opt 14 v4 RM3 Full Pipeline (PostSer skip, SerializeTags, BS copy)...\n");

  /* 14D: PostSerialize clean-skip requires SJ_RM3_BS_CLEAN_SKIP_COOKIE in
     bs->readOffset; legacy cookie-less wrapper MUST return 0! */
  CHECK(sj_srv_rm3_postser_can_skip_clean(2u, 0u, 0u, 0u) == 0,
        "RM3 v4 cookie-less PostSer wrapper always returns 0");
  CHECK(sj_srv_rm3_postser_can_skip_clean(1u, 0u, 0u, 0u) == 0, "RM3 v4 initial mode no skip");
  CHECK(sj_common_rm3_postser_can_skip_clean_cookie(
            2u, 0u, SJ_RM3_BS_CLEAN_SKIP_COOKIE, 0u, 0u) == 1,
        "RM3 v4 clean PostSer skip with cookie");
  CHECK(sj_common_rm3_postser_can_skip_clean_cookie(2u, 0u, 0u, 0u, 0u) == 0,
        "RM3 v4 0-bit Serialize without cookie MUST NOT skip PostSer");
  CHECK(sj_common_rm3_postser_can_skip_clean_cookie(2u, 0u, 0xdeadbeefu, 0u, 0u) == 0,
        "RM3 v4 wrong cookie no skip");
  CHECK(sj_common_rm3_postser_can_skip_clean_cookie(
            1u, 0u, SJ_RM3_BS_CLEAN_SKIP_COOKIE, 0u, 0u) == 0,
        "RM3 v4 initial mode with cookie no skip");
  CHECK(sj_common_rm3_postser_can_skip_clean_cookie(
            2u, 16u, SJ_RM3_BS_CLEAN_SKIP_COOKIE, 0u, 0u) == 0,
        "RM3 v4 non-zero bits no skip");
  CHECK(sj_common_rm3_postser_can_skip_clean_cookie(
            2u, 0u, SJ_RM3_BS_CLEAN_SKIP_COOKIE, 1u, 0u) == 0,
        "RM3 v4 dirty tags no skip");
  CHECK(sj_common_rm3_postser_can_skip_clean_cookie(
            2u, 0u, SJ_RM3_BS_CLEAN_SKIP_COOKIE, 0u, 1u) == 0,
        "RM3 v4 dirty netvars no skip");

  /* Regression: Win64 stock cEntity keeps ent[0x1c1]=0x02 armed; entities with
     nv_count > 0 must NOT skip Serialize or PostSerialize while bit 0x02 is set,
     while entities with nv_count == 0 or bit 0x02 cleared (0x00) may fast-path
     (and PostSerialize must always re-arm ent[0x1c1]=0x02). */
  CHECK(sj_srv_rm3_ent_header_is_clean(0u, 0x02u, 0ULL) == 1, "RM3 hdr clean: armed 0x02 + 0 netvars");
  CHECK(sj_srv_rm3_ent_header_is_clean(0u, 0x02u, 42ULL) == 0, "RM3 hdr NOT clean: armed 0x02 + player_classified netvars");
  CHECK(sj_srv_rm3_ent_header_is_clean(0u, 0x00u, 42ULL) == 1, "RM3 hdr clean: 0x00 after clean netvar scan");
  CHECK(sj_srv_rm3_ent_header_is_clean(0u, 0x04u, 0ULL) == 0, "RM3 hdr NOT clean: non-netvar flag 0x04");
  CHECK(sj_srv_rm3_ent_header_is_clean(1u, 0x00u, 0ULL) == 0, "RM3 hdr NOT clean: dirty tags");
  CHECK(sj_srv_rm3_ent_postser_rearm_only(0u, 0x00u, 42ULL) == 1, "RM3 postser rearm-only: 0x00 with netvars");
  CHECK(sj_srv_rm3_ent_postser_rearm_only(0u, 0x02u, 0ULL) == 1, "RM3 postser rearm-only: 0x02 with 0 netvars");
  CHECK(sj_srv_rm3_ent_postser_rearm_only(0u, 0x02u, 42ULL) == 0, "RM3 postser MUST run stock: 0x02 with netvars");
  CHECK(sj_srv_rm3_ent_postser_rearm_only(0u, 0x01u, 0ULL) == 0, "RM3 postser MUST run stock: bit 0x01 set");
  CHECK(sj_srv_rm3_ent_postser_rearm_only(0u, 0x04u, 0ULL) == 0, "RM3 postser MUST run stock: bit 0x04 set");
  CHECK(sj_srv_rm3_ent_postser_rearm_only(1u, 0x00u, 0ULL) == 0, "RM3 postser MUST run stock: dirty tags");

  /* 14F: Zero-alloc bit-exact cEntity::SerializeTags encoder */
  memset(buf, 0xff, sizeof(buf));
  bp = 0u;
  CHECK(sj_srv_ent_serialize_tags_encode(cur_tags, 3, prev_tags, 2, 1,
                                         0u, 0u, 0u, 0, buf, sizeof(buf)*8u, &bp) == 0 &&
        bp == 3u && (buf[0] & 0xe0u) == 0u,
        "RM3 v4 SerializeTags clean -> 3 zero bits");

  /* Full dump (byte-aligned, host LE -> BE wire) */
  memset(buf, 0, sizeof(buf));
  bp = 0u;
  CHECK(sj_srv_ent_serialize_tags_encode(cur_tags, 3, NULL, 0, 0,
                                         1u, 1u, 1u, 0, buf, sizeof(buf)*8u, &bp) == 1 &&
        bp == 8u + 3u * 32u &&
        buf[0] == (uint8_t)(0xc0u | 3u) &&
        buf[1] == 0x11u && buf[2] == 0x22u && buf[3] == 0x33u && buf[4] == 0x44u &&
        buf[9] == 0x99u && buf[12] == 0xccu,
        "RM3 v4 SerializeTags full dump BE wire exact");

  /* Incremental diff: cur={1,2,3}, prev={1,3} -> emits added {2} first, then common {1,3}! */
  memset(buf, 0, sizeof(buf));
  bp = 3u; /* test unaligned bit offset! */
  CHECK(sj_srv_ent_serialize_tags_encode(cur_tags, 3, prev_tags, 2, 1,
                                         1u, 1u, 0u, 1, buf, sizeof(buf)*8u, &bp) == 1 &&
        bp == 3u + 8u + 3u * 32u,
        "RM3 v4 SerializeTags unaligned incremental diff ok");

  /* Empty cur with non-empty prev -> (0, 1) */
  memset(buf, 0, sizeof(buf));
  bp = 0u;
  CHECK(sj_srv_ent_serialize_tags_encode(NULL, 0, prev_tags, 2, 1,
                                         1u, 1u, 0u, 0, buf, sizeof(buf)*8u, &bp) == 1 &&
        bp == 2u && (buf[0] & 0xc0u) == 0x40u,
        "RM3 v4 SerializeTags cleared -> bits 01");

  /* >63 tags -> -1 fallback */
  bp = 0u;
  CHECK(sj_srv_ent_serialize_tags_encode(cur_tags, 64, NULL, 0, 0,
                                         1u, 1u, 1u, 0, buf, sizeof(buf)*8u, &bp) == -1,
        "RM3 v4 SerializeTags >63 bails out");

  /* 14G: Fast BitStream::Write(BitStream*) byte-aligned copy + tail mask */
  memset(src, 0, sizeof(src));
  memset(dst, 0xaa, sizeof(dst));
  src[0] = 0x12u; src[1] = 0x34u; src[2] = 0xffu; /* 19 bits -> last byte masked to 0xe0! */
  d_used = 0u; d_roff = 0u; s_roff = 0u;
  CHECK(sj_srv_bs_fast_copy_reset(dst, sizeof(dst)*8u, &d_used, &d_roff,
                                  src, 19u, &s_roff) == 1 &&
        d_used == 19u && s_roff == 19u &&
        dst[0] == 0x12u && dst[1] == 0x34u && dst[2] == 0xe0u,
        "RM3 v4 BitStream fast copy + unaligned tail mask exact");
  /* Non-empty dst -> reject (fallback to stock) */
  CHECK(sj_srv_bs_fast_copy_reset(dst, sizeof(dst)*8u, &d_used, &d_roff,
                                  src, 19u, &s_roff) == 0,
        "RM3 v4 BitStream fast copy rejects non-zero dst/src offsets");

  test_win64_rm3_cookie_and_follower_regressions();
}

extern void sj_srv_bt_dbvt_cleanup_midjmp_entry(uint8_t *bp, void *disp,
                                                int32_t num_clean);
extern void sj_srv_emit_bt_dbvt_cleanup_midjmp(uint8_t *stub,
                                               uintptr_t fn_addr,
                                               uintptr_t end_addr);

typedef struct MockWin64DbvtRemLog {
  int   calls;
  void *last_pc;
  void *last_p0;
  void *last_p1;
  void *last_disp;
  uint8_t *pc_arr;
} MockWin64DbvtRemLog;

static MockWin64DbvtRemLog g_mock_dbvt_rem_log;

static uint8_t *mock_win64_pc_get_pair_arr(void *pc)
{
  (void)pc;
  return g_mock_dbvt_rem_log.pc_arr;
}

static void mock_win64_pc_remove_pair(void *pc, void *p0, void *p1, void *disp)
{
  uint8_t *arr = g_mock_dbvt_rem_log.pc_arr;
  int32_t cnt = *(int32_t *)(arr + 0x04);
  uint8_t *pairs = *(uint8_t **)(arr + 0x10);
  int32_t i;
  g_mock_dbvt_rem_log.calls++;
  g_mock_dbvt_rem_log.last_pc = pc;
  g_mock_dbvt_rem_log.last_p0 = p0;
  g_mock_dbvt_rem_log.last_p1 = p1;
  g_mock_dbvt_rem_log.last_disp = disp;
  for (i = 0; i < cnt; i++) {
    uint8_t *pr = pairs + (size_t)i * 0x20u;
    if (*(void **)(pr + 0x00) == p0 && *(void **)(pr + 0x08) == p1) {
      if (i != cnt - 1)
        memcpy(pr, pairs + (size_t)(cnt - 1) * 0x20u, 0x20u);
      *(int32_t *)(arr + 0x04) = cnt - 1;
      break;
    }
  }
}

static void test_bt_dbvt_cleanup_midjmp_stencil_live(void)
{
  uint8_t bp[0x140];
  uint8_t pc_arr[0x20];
  uint8_t pairs[3 * 0x20];
  uint8_t prox0[0x50], prox1[0x50], prox2[0x50];
  uint8_t node0[0x30], node1[0x30], node2[0x30];
  void *pc_vtbl[8];
  void **mock_pc = pc_vtbl;
  void *mock_disp = (void *)(uintptr_t)0x13572468ace0ULL;
  const float n0_min[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
  const float n0_max[4] = { 2.0f, 2.0f, 2.0f, 0.0f };
  const float n1_min[4] = { 1.0f, 1.0f, 1.0f, 0.0f };
  const float n1_max[4] = { 3.0f, 3.0f, 3.0f, 0.0f };
  const float n2_min[4] = { 5.0f, 5.0f, 5.0f, 0.0f };
  const float n2_max[4] = { 6.0f, 6.0f, 6.0f, 0.0f };
  uint8_t *exec_page = (uint8_t *)VirtualAlloc(
      (LPVOID)0x18000000000ULL, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
  if (!exec_page) {
    exec_page = (uint8_t *)VirtualAlloc(
        NULL, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
  }
  CHECK(exec_page != NULL, "VirtualAlloc RWX page for btDbvt cleanup midjmp stencil");
  if (!exec_page)
    return;

  memset(bp, 0, sizeof(bp));
  memset(pc_arr, 0, sizeof(pc_arr));
  memset(pairs, 0, sizeof(pairs));
  memset(prox0, 0, sizeof(prox0));
  memset(prox1, 0, sizeof(prox1));
  memset(prox2, 0, sizeof(prox2));
  memset(node0, 0, sizeof(node0));
  memset(node1, 0, sizeof(node1));
  memset(node2, 0, sizeof(node2));
  memset(pc_vtbl, 0, sizeof(pc_vtbl));
  memset(&g_mock_dbvt_rem_log, 0, sizeof(g_mock_dbvt_rem_log));

  memcpy(node0 + 0x00, n0_min, 16); memcpy(node0 + 0x10, n0_max, 16);
  memcpy(node1 + 0x00, n1_min, 16); memcpy(node1 + 0x10, n1_max, 16);
  memcpy(node2 + 0x00, n2_min, 16); memcpy(node2 + 0x10, n2_max, 16);
  *(uint8_t **)(prox0 + 0x40) = node0;
  *(uint8_t **)(prox1 + 0x40) = node1;
  *(uint8_t **)(prox2 + 0x40) = node2;

  /* Pair 0: (prox0, prox1) overlaps; Pair 1: (prox0, prox2) separated -> removed! */
  *(uint8_t **)(pairs + 0x00) = prox0; *(uint8_t **)(pairs + 0x08) = prox1;
  *(uint8_t **)(pairs + 0x20) = prox0; *(uint8_t **)(pairs + 0x28) = prox2;
  *(int32_t *)(pc_arr + 0x04) = 2;
  *(uint8_t **)(pc_arr + 0x10) = pairs;

  pc_vtbl[2] = (void *)mock_win64_pc_remove_pair;
  pc_vtbl[6] = (void *)mock_win64_pc_get_pair_arr;
  void *pc_obj = &mock_pc;
  *(void **)(bp + 0xe0) = pc_obj;
  *(int32_t *)(bp + 0x114) = 0;
  g_mock_dbvt_rem_log.pc_arr = pc_arr;

  /* Emit checked-in 52B Clang stencil at exec_page+0, landing at exec_page+0x80 (`ret`). */
  uint8_t *stub = exec_page;
  uint8_t *end_ret = exec_page + 0x80;
  end_ret[0] = 0xc3; /* ret */
  sj_srv_emit_bt_dbvt_cleanup_midjmp(
      stub, (uintptr_t)sj_srv_bt_dbvt_cleanup_midjmp_entry, (uintptr_t)end_ret);
  FlushInstructionCache(GetCurrentProcess(), exec_page, 256);

  /* Invoke stub with exact Klei mid-function registers (rdi=bp, r13=disp, esi=2)
     and sentinel values in rbp, r12 & r14 via a single struct pointer in rcx
     (avoiding any inline-asm stack-offset hazard with compiler operands). */
  {
    struct MidInvokeCtx {
      uint64_t bp;
      uint64_t disp;
      uint64_t num_clean;
      uint64_t stub_addr;
      uint64_t out_rdi;
      uint64_t out_rbp;
      uint64_t out_r12;
      uint64_t out_r14;
    } ctx;
    ctx.bp = (uint64_t)(uintptr_t)bp;
    ctx.disp = (uint64_t)(uintptr_t)mock_disp;
    ctx.num_clean = 2u;
    ctx.stub_addr = (uint64_t)(uintptr_t)stub;
    ctx.out_rdi = 0;
    ctx.out_rbp = 0;
    ctx.out_r12 = 0;
    ctx.out_r14 = 0;

    register struct MidInvokeCtx *ctx_rcx __asm__("rcx") = &ctx;
    __asm__ volatile(
        "pushq %%rbp\n\t"
        "pushq %%rcx\n\t"
        "movq 0(%%rcx), %%rdi\n\t"
        "movq 8(%%rcx), %%r13\n\t"
        "movq 16(%%rcx), %%rsi\n\t"
        "movq 24(%%rcx), %%rax\n\t"
        "movabsq $0x123456789abcdef0, %%r12\n\t"
        "movabsq $0x55aa55aa55aa55aa, %%r14\n\t"
        "movabsq $0x1122334455667788, %%rbp\n\t"
        "callq *%%rax\n\t"
        "popq %%rcx\n\t"
        "movq %%rdi, 32(%%rcx)\n\t"
        "movq %%rbp, 40(%%rcx)\n\t"
        "movq %%r12, 48(%%rcx)\n\t"
        "movq %%r14, 56(%%rcx)\n\t"
        "popq %%rbp\n\t"
        : "+r"(ctx_rcx)
        :
        : "rax", "rdx", "rdi", "rsi", "r8", "r9", "r10", "r11",
          "r12", "r13", "r14", "cc", "memory");
    CHECK(ctx.out_rdi == (uint64_t)(uintptr_t)bp &&
          ctx.out_rbp == 0x1122334455667788ULL &&
          ctx.out_r12 == 0x123456789abcdef0ULL &&
          ctx.out_r14 == 0x55aa55aa55aa55aaULL,
          "btDbvt cleanup midjmp Clang stencil preserves rdi/rbp/r12/r14/rsp");
  }
  CHECK(g_mock_dbvt_rem_log.calls == 1 &&
        g_mock_dbvt_rem_log.last_pc == pc_obj &&
        g_mock_dbvt_rem_log.last_p0 == prox0 &&
        g_mock_dbvt_rem_log.last_p1 == prox2 &&
        g_mock_dbvt_rem_log.last_disp == mock_disp &&
        *(int32_t *)(pc_arr + 0x04) == 1,
        "btDbvt cleanup midjmp Clang stencil removes separated pair via vtbl[2]");

  VirtualFree(exec_page, 0, MEM_RELEASE);
}

/* =========================================================================
** [21] Opt 20: Bullet Physics Wave 5 (bt-phys-w5) Kernels
** ========================================================================= */
static void test_bt_phys_w5_kernels(void)
{
  SjSrvBtDampCache dc;
  uint8_t body[0x240];
  uint8_t ent[0x240];
  uint32_t tags_ok[2] = { 0x11111111u, 0x22222222u };
  uint32_t tags_pw[2] = { 0x11111111u, 0x383225a1u }; /* PLATFORM_WALK */
  const float a_min[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
  const float a_max[4] = { 2.0f, 2.0f, 2.0f, 0.0f };
  const float b_min[4] = { 1.5f, 1.5f, 1.5f, 0.0f };
  const float b_max[4] = { 3.0f, 3.0f, 3.0f, 0.0f };
  const float c_min[4] = { 2.1f, 0.0f, 0.0f, 0.0f };
  const float c_max[4] = { 4.0f, 2.0f, 2.0f, 0.0f };
  float nan_box[4];

  printf("[21] Testing Opt 20 bt-phys-w5 (predictUncon, UpdateEntityPos, btDbvt SSE2)...\n");

  /* 20A: predictUnconstrainedMotion */
  memset(&dc, 0, sizeof(dc));
  memset(body, 0, sizeof(body));
  *(float *)(body + 0x10) = 1.0f;
  *(float *)(body + 0x24) = 1.0f;
  *(float *)(body + 0x38) = 1.0f;
  *(float *)(body + 0x40) = 1.0f;
  *(float *)(body + 0x44) = 2.0f;
  *(float *)(body + 0x48) = 3.0f;
  *(float *)(body + 0x160) = 10.0f;
  *(float *)(body + 0x164) = 0.0f;
  *(float *)(body + 0x168) = -4.0f;
  *(float *)(body + 0x1f0) = 0.0f; /* lin_damp = 0 -> skip powf */
  *(float *)(body + 0x1f4) = 0.2f; /* ang_damp */
  CHECK(sj_srv_bt_predict_unconstrained_body(body, 0.5f, &dc) == 1,
        "bt-phys-w5 predictUncon zero-damp fast path");
  CHECK(fabsf(*(float *)(body + 0x80) - 6.0f) < 1e-6f &&
        fabsf(*(float *)(body + 0x84) - 2.0f) < 1e-6f &&
        fabsf(*(float *)(body + 0x88) - 1.0f) < 1e-6f,
        "bt-phys-w5 predictUncon MSVC +0x50/+0x80 exact");
  /* Non-zero lin_damp uses powf cache */
  *(float *)(body + 0x1f0) = 0.5f;
  *(float *)(body + 0x160) = 4.0f;
  CHECK(sj_srv_bt_predict_unconstrained_body(body, 1.0f, &dc) == 1 &&
        fabsf(*(float *)(body + 0x160) - 2.0f) < 1e-6f &&
        fabsf(*(float *)(body + 0x80) - 3.0f) < 1e-6f,
        "bt-phys-w5 predictUncon cached damping exact");
  /* additionalDamping (+0x1f8) -> bailout */
  body[0x1f8] = 1u;
  CHECK(sj_srv_bt_predict_unconstrained_body(body, 0.5f, &dc) == 0,
        "bt-phys-w5 additionalDamping bails out");

  /* 20B: UpdateEntityPosition guard */
  memset(ent, 0, sizeof(ent));
  *(const uint32_t **)(ent + 0x180) = tags_ok;
  *(uint32_t *)(ent + 0x190) = 2u;
  CHECK(sj_srv_em_update_pos_can_fast(ent, 1u, 0.5f, 0.0f, 0.5f) == 1,
        "UpdateEntPos clean root entity fast");
  CHECK(sj_srv_em_update_pos_can_fast(ent, 1u, 2.0f, 0.0f, 0.0f) == 0,
        "UpdateEntPos >1.0 dist with wake-blast bails out");
  CHECK(sj_srv_em_update_pos_can_fast(ent, 0u, 2.0f, 0.0f, 0.0f) == 1,
        "UpdateEntPos >1.0 dist without wake-blast allowed");
  *(const uint32_t **)(ent + 0x180) = tags_pw;
  CHECK(sj_srv_em_update_pos_can_fast(ent, 0u, 0.1f, 0.0f, 0.0f) == 0,
        "UpdateEntPos PLATFORM_WALK tag bails out");
  *(const uint32_t **)(ent + 0x180) = tags_ok;
  *(void **)(ent + 0x90) = (void *)(uintptr_t)0x1000; /* non-empty children */
  CHECK(sj_srv_em_update_pos_can_fast(ent, 0u, 0.1f, 0.0f, 0.0f) == 0,
        "UpdateEntPos with children bails out");

  /* 20C: btDbvt SSE2 AABB overlap + NaN + branchless next_idx */
  CHECK(sj_srv_bt_dbvt_aabb_overlap_sse2(a_min, a_max, b_min, b_max) == 1,
        "btDbvt SSE2 overlapping AABBs -> 1");
  CHECK(sj_srv_bt_dbvt_aabb_overlap_sse2(a_min, a_max, c_min, c_max) == 0,
        "btDbvt SSE2 separated AABBs -> 0");
  nan_box[0] = 0.0f / 0.0f; nan_box[1] = 0.0f; nan_box[2] = 0.0f; nan_box[3] = 0.0f;
  CHECK(sj_srv_bt_dbvt_aabb_overlap_sse2(a_min, a_max, nan_box, b_max) == 0,
        "btDbvt SSE2 NaN AABB -> 0 (matches comiss; jb)");
  CHECK(sj_srv_bt_dbvt_next_idx(0, 5) == 1 &&
        sj_srv_bt_dbvt_next_idx(4, 5) == 0 &&
        sj_srv_bt_dbvt_next_idx(0, 0) == 0,
        "btDbvt branchless next_idx exact");
  test_bt_dbvt_cleanup_midjmp_stencil_live();
}

/* =========================================================================
** [22] Opt 21: Physics In-Place Collision Mask/Group Update (phys-mask-inplace)
** ========================================================================= */
static void test_opt21_phys_mask_inplace(void)
{
  int clr = -1, add = -1;
  uint8_t proxies[5][0x60];
  uint8_t leaves[5][0x40];
  uint8_t inodes[3][0x40];
  void *out[8];
  int i, r;

  printf("[22] Opt 21: phys-mask-inplace (pair match, plan, SSE2 collideTV)\n");
  CHECK(sj_srv_phys_mask_pair_matches(0x0001, 0x0002, 0x0002, 0x0001) == 1,
        "pair_matches symmetric hit");
  CHECK(sj_srv_phys_mask_pair_matches(0x0001, 0x0002, 0x0002, 0x0004) == 0,
        "pair_matches one-way miss");
  CHECK(sj_srv_phys_mask_pair_matches((int16_t)0x8000u, (int16_t)0x8000u,
                                      (int16_t)0x8000u, (int16_t)0x8000u) == 1,
        "pair_matches high-bit unsigned mask");
  CHECK(sj_srv_phys_mask_pair_matches(0, (int16_t)0xffffu, (int16_t)0xffffu, (int16_t)0xffffu) == 0,
        "pair_matches zero group");

  CHECK(sj_srv_phys_mask_inplace_plan(0x0003, 0x00ff, 0x0003, 0x00ff, &clr, &add) == 0 &&
        clr == 0 && add == 0, "inplace_plan unchanged no-op");
  CHECK(sj_srv_phys_mask_inplace_plan(0x0003, 0x00ff, 0x0003, 0x000f, &clr, &add) == 1 &&
        clr == 1 && add == 0, "inplace_plan mask clear only");
  CHECK(sj_srv_phys_mask_inplace_plan(0x0003, 0x000f, 0x0003, 0x00ff, &clr, &add) == 1 &&
        clr == 0 && add == 1, "inplace_plan mask add only");
  CHECK(sj_srv_phys_mask_inplace_plan(0x0001, 0x0003, 0x0002, 0x0005, &clr, &add) == 1 &&
        clr == 1 && add == 1, "inplace_plan mixed clear+add");

  /* Synthetic btDbvt tree: 5 proxies, root = inodes[0] -> (inodes[1], inodes[2]) */
  memset(proxies, 0, sizeof(proxies));
  memset(leaves, 0, sizeof(leaves));
  memset(inodes, 0, sizeof(inodes));
  for (i = 0; i < 5; i++) {
    *(uint16_t *)(proxies[i] + 0x08) = (uint16_t)(1u << (i < 4 ? 0 : 1)); /* p0..p3 grp=1, p4 grp=2 */
    *(uint16_t *)(proxies[i] + 0x0a) = (uint16_t)(i == 3 ? 0x0004u : 0x0003u); /* p3 mask=4 (no match) */
    *(int32_t *)(proxies[i] + 0x18) = 100 + i;
    *(void **)(leaves[i] + 0x28) = proxies[i];
    *(void **)(leaves[i] + 0x30) = NULL;
  }
  /* p0: [0,0,0]..[2,2,2] (self), p1: [1,1,1]..[3,3,3] (overlap+match),
     p2: [2,2,2]..[4,4,4] (touching+match), p3: [0,0,0]..[2,2,2] (overlap+filter-miss),
     p4: [10,10,10]..[12,12,12] (disjoint). */
  {
    const float mins[5][4] = {
      {0,0,0,0}, {1,1,1,0}, {2,2,2,0}, {0,0,0,0}, {10,10,10,0}
    };
    const float maxs[5][4] = {
      {2,2,2,0}, {3,3,3,0}, {4,4,4,0}, {2,2,2,0}, {12,12,12,0}
    };
    for (i = 0; i < 5; i++) {
      memcpy(leaves[i] + 0x00, mins[i], 16);
      memcpy(leaves[i] + 0x10, maxs[i], 16);
    }
    /* inodes[1] wraps leaves[0], leaves[1]; inodes[2] wraps leaves[2], inodes[3] -> wait 2 children each */
    {
      const float rmin[4] = {0,0,0,0}, rmax[4] = {12,12,12,0};
      const float lmin[4] = {0,0,0,0}, lmax[4] = {4,4,4,0};
      const float mmin[4] = {0,0,0,0}, mmax[4] = {12,12,12,0};
      memcpy(inodes[0] + 0x00, rmin, 16); memcpy(inodes[0] + 0x10, rmax, 16);
      *(void **)(inodes[0] + 0x28) = inodes[1]; *(void **)(inodes[0] + 0x30) = inodes[2];
      memcpy(inodes[1] + 0x00, lmin, 16); memcpy(inodes[1] + 0x10, lmax, 16);
      *(void **)(inodes[1] + 0x28) = leaves[0]; *(void **)(inodes[1] + 0x30) = leaves[1];
      memcpy(inodes[2] + 0x00, mmin, 16); memcpy(inodes[2] + 0x10, mmax, 16);
      *(void **)(inodes[2] + 0x28) = leaves[2]; *(void **)(inodes[2] + 0x30) = leaves[3];
    }
  }
  r = sj_srv_bt_dbvt_collide_tv_sse2(inodes[0], proxies[0], leaves[0],
                                     (const float *)(leaves[0] + 0x00),
                                     (const float *)(leaves[0] + 0x10),
                                     INT32_MAX, 1, out, 8);
  CHECK(r == 2, "collide_tv_sse2 finds p1 + touching p2 (skips self p0 and filtered p3)");
  CHECK((out[0] == proxies[2] && out[1] == proxies[1]) ||
        (out[0] == proxies[1] && out[1] == proxies[2]),
        "collide_tv_sse2 returns exact matching proxies");

  /* Without filter check, p3 is also included */
  r = sj_srv_bt_dbvt_collide_tv_sse2(inodes[0], proxies[0], leaves[0],
                                     (const float *)(leaves[0] + 0x00),
                                     (const float *)(leaves[0] + 0x10),
                                     INT32_MAX, 0, out, 8);
  CHECK(r == 3, "collide_tv_sse2 check_filter=0 returns p1,p2,p3");

  /* prev_gid dedup: if prev_gid == 100 and self_uid == 100, skip uid > 100 (since self <= other) */
  r = sj_srv_bt_dbvt_collide_tv_sse2(inodes[0], proxies[0], leaves[0],
                                     (const float *)(leaves[0] + 0x00),
                                     (const float *)(leaves[0] + 0x10),
                                     100, 1, out, 8);
  CHECK(r == 0, "collide_tv_sse2 prev_gid dedup suppresses new-vs-new duplicates");

  /* max_out overflow returns -1 */
  r = sj_srv_bt_dbvt_collide_tv_sse2(inodes[0], proxies[0], leaves[0],
                                     (const float *)(leaves[0] + 0x00),
                                     (const float *)(leaves[0] + 0x10),
                                     INT32_MAX, 1, out, 1);
  CHECK(r == -1, "collide_tv_sse2 max_out overflow returns -1");
}

/* =========================================================================
** [23] Opt 22: Bullet SynchronizeMotionStates Fast (bt-sync-motion-fast)
** ========================================================================= */
static void test_opt22_bt_sync_motion_fast(void)
{
  const float p0[3] = { 1.5f, 0.0f, -3.25f };
  const float p_negz[3] = { 1.5f, -0.0f, -3.25f };
  uint8_t tr[0x200];
  float old_w[3] = { 0, 0, 0 };
  float new_pos[3] = { 10.0f, 2.0f, -5.0f };
  int dummy = 0;

  printf("[23] Opt 22: bt-sync-motion-fast (stationary skip + affine translate-only)\n");
  CHECK(sj_srv_bt_sync_motion_can_skip_pos(1.5f, 0.0f, -3.25f, p0, p0, 0u, NULL, NULL, NULL) == 1,
        "sync_motion_can_skip bit-exact match");
  CHECK(sj_srv_bt_sync_motion_can_skip_pos(1.5f, -0.0f, -3.25f, p0, p0, 0u, NULL, NULL, NULL) == 0,
        "sync_motion_can_skip distinguishes -0.0f from +0.0f");
  CHECK(sj_srv_bt_sync_motion_can_skip_pos(1.5f, 0.0f, -3.25f, p_negz, p0, 0u, NULL, NULL, NULL) == 0,
        "sync_motion_can_skip detects local!=world");
  CHECK(sj_srv_bt_sync_motion_can_skip_pos(1.5f, 0.0f, -3.25f, p0, p0, 1u, NULL, NULL, NULL) == 0,
        "sync_motion_can_skip rejects dirty_flags != 0");
  CHECK(sj_srv_bt_sync_motion_can_skip_pos(1.5f, 0.0f, -3.25f, p0, p0, 0u, &dummy, NULL, NULL) == 0,
        "sync_motion_can_skip rejects non-NULL parent");
  CHECK(sj_srv_bt_sync_motion_can_skip_pos(1.5f, 0.0f, -3.25f, p0, p0, 0u, NULL, &dummy, &dummy + 1) == 0,
        "sync_motion_can_skip rejects non-empty platform children");

  /* Initialize rotated+scaled affine M_local (+0x90) and M_inv_local (+0xd0):
     A = diag(2, 4, 0.5) * RotY(90deg) = [[0, 0, 2], [0, 4, 0], [-0.5, 0, 0]],
     A^-1 = [[0, 0, -2], [0, 0.25, 0], [0.5, 0, 0]]. */
  memset(tr, 0, sizeof(tr));
  *(float *)(tr + 0x38) = 1.0f; *(float *)(tr + 0x3c) = 2.0f; *(float *)(tr + 0x40) = 3.0f;
  *(float *)(tr + 0x50) = 1.0f; *(float *)(tr + 0x54) = 2.0f; *(float *)(tr + 0x58) = 3.0f;
  {
    float lmat[16] = {
      0.0f, 0.0f, 2.0f, 1.0f,
      0.0f, 4.0f, 0.0f, 2.0f,
     -0.5f, 0.0f, 0.0f, 3.0f,
      0.0f, 0.0f, 0.0f, 1.0f
    };
    float imat[16] = {
      0.0f, 0.0f, -2.0f,  6.0f,
      0.0f, 0.25f, 0.0f, -0.5f,
      0.5f, 0.0f,  0.0f, -0.5f,
      0.0f, 0.0f,  0.0f,  1.0f
    };
    memcpy(tr + 0x90, lmat, 64);
    memcpy(tr + 0xd0, imat, 64);
  }
  CHECK(sj_srv_bt_transform_translate_only(tr, new_pos, old_w) == 1,
        "transform_translate_only succeeds on valid affine matrix");
  CHECK(old_w[0] == 1.0f && old_w[1] == 2.0f && old_w[2] == 3.0f,
        "transform_translate_only returns exact old_wpos");
  /* x changed (1->10 -> bit 2), y unchanged (2->2 -> no bit 4), z changed (3->-5 -> bit 8), plus bit 1 */
  CHECK(*(uint16_t *)(tr + 0x1ba) == (0x02u | 0x08u | 0x01u),
        "transform_translate_only exact dirty flags");
  CHECK(memcmp(tr + 0x90, tr + 0x110, 64) == 0 && memcmp(tr + 0xd0, tr + 0x150, 64) == 0,
        "transform_translate_only copies local->world and inv_local->inv_world");
  /* Verify M_local * M_inv_local == Identity (to 1e-5) */
  {
    float prod[16];
    int r, c, ok_id = 1;
    sj_srv_mat4_mul(prod, (const float *)(tr + 0x90), (const float *)(tr + 0xd0));
    for (r = 0; r < 4; r++) {
      for (c = 0; c < 4; c++) {
        float want = (r == c) ? 1.0f : 0.0f;
        if (fabsf(prod[r * 4 + c] - want) > 1e-5f) ok_id = 0;
      }
    }
    CHECK(ok_id, "transform_translate_only M * M^-1 == Identity after translation");
  }
  /* Reject NaN & non-affine bottom row */
  {
    float nan_pos[3] = { 0.0f / 0.0f, 0.0f, 0.0f };
    CHECK(sj_srv_bt_transform_translate_only(tr, nan_pos, old_w) == 0,
          "transform_translate_only rejects NaN");
    ((float *)(tr + 0x90))[15] = 0.0f;
    CHECK(sj_srv_bt_transform_translate_only(tr, new_pos, old_w) == 0,
          "transform_translate_only rejects non-affine bottom row");
  }
}

/* =========================================================================
** [24] Opt 23: ReplicaManager3::SetVisibilityMask Fast (rm3-vismask-fast)
** ========================================================================= */
static void test_opt23_rm3_vismask_fast(void)
{
  uint32_t sizes[64];
  int rem = 0, ins = 0, sk = 0, tot;

  printf("[24] Opt 23: rm3-vismask-fast (ctzll plan + empty-list elision)\n");
  memset(sizes, 0, sizeof(sizes));

  /* Zero changed bits */
  tot = sj_srv_rm3_vismask_plan(0xffffffffffffffffULL, 0ULL, sizes, &rem, &ins, &sk);
  CHECK(tot == 0 && rem == 0 && ins == 0 && sk == 0, "vismask_plan zero changed bits");

  /* 1-client spawn: new_mask = ~0ULL, changed = ~1ULL, all 63 other slots empty -> 0 calls, 63 skipped! */
  sizes[0] = 5u;
  tot = sj_srv_rm3_vismask_plan(~0ULL, ~1ULL, sizes, &rem, &ins, &sk);
  CHECK(tot == 0 && rem == 0 && ins == 0 && sk == 63,
        "vismask_plan 1-client spawn skips all 63 empty slots");

  /* Mixed: bits 0, 5, 63 changed.
     bit 0: new=1, size=5 -> remove
     bit 5: new=1, size=0 -> skipped empty
     bit 63: new=0, size=0 -> insert */
  {
    uint64_t chg = (1ULL << 0) | (1ULL << 5) | (1ULL << 63);
    uint64_t nm  = (1ULL << 0) | (1ULL << 5);
    tot = sj_srv_rm3_vismask_plan(nm, chg, sizes, &rem, &ins, &sk);
    CHECK(tot == 2 && rem == 1 && ins == 1 && sk == 1,
          "vismask_plan mixed remove + skip + high-bit-63 insert");
  }
}

/* =========================================================================
** [25] Opt 7 v2 & Opt 8 v5: SpatialHash 64-slot Cell Cache & LSD Radix Sort
** ========================================================================= */
static int cmp_find_ent_qsort(const void *a, const void *b)
{
  const SjSrvFindEntItem *x = (const SjSrvFindEntItem *)a;
  const SjSrvFindEntItem *y = (const SjSrvFindEntItem *)b;
  if (x->dist2 < y->dist2) return -1;
  if (x->dist2 > y->dist2) return 1;
  return 0;
}

static void test_opt7_v2_and_opt8_v5_spatial_radix(void)
{
  SjSrvShCellHt64 ht;
  SjMsvcSpatialCell cells[16];
  int dummy_sh = 0;
  int i, t;
  uint32_t rng = 0x12345678u;

  printf("[25] Opt 7 v2 & Opt 8 v5: SpatialHash 64-slot cache + LSD radix sort\n");
  memset(&ht, 0, sizeof(ht));
  memset(cells, 0, sizeof(cells));
  for (i = 0; i < 16; i++) {
    cells[i].cx = (i / 4) - 2;
    cells[i].cz = (i % 4) - 2;
  }
  /* Cold miss -> populates cache, second lookup hits cache, missing cell returns NULL */
  for (i = 0; i < 16; i++) {
    const SjMsvcSpatialCell *c1 = sj_srv_sh_cell_ht64_find(&ht, &dummy_sh, cells, cells + 16,
                                                           cells[i].cx, cells[i].cz);
    const SjMsvcSpatialCell *c2 = sj_srv_sh_cell_ht64_find(&ht, &dummy_sh, cells, cells + 16,
                                                           cells[i].cx, cells[i].cz);
    CHECK(c1 == &cells[i] && c2 == &cells[i], "sh_cell_ht64 exact lookup (cold+warm)");
  }
  CHECK(sj_srv_sh_cell_ht64_find(&ht, &dummy_sh, cells, cells + 16, 99, 99) == NULL,
        "sh_cell_ht64 missing cell returns NULL");
  CHECK(sj_srv_sh_cell_ht64_find(&ht, &dummy_sh, cells, cells, 0, 0) == NULL,
        "sh_cell_ht64 empty range returns NULL");
  /* Reallocation / sh pointer change invalidates stale slot cleanly */
  {
    SjMsvcSpatialCell cells2[4];
    memset(cells2, 0, sizeof(cells2));
    cells2[0].cx = -2; cells2[0].cz = -2;
    cells2[1].cx = 0;  cells2[1].cz = 0;
    CHECK(sj_srv_sh_cell_ht64_find(&ht, &dummy_sh, cells2, cells2 + 2, -2, -2) == &cells2[0],
          "sh_cell_ht64 handles vector reallocation cleanly");
  }

  /* Full stock Win64 765779 result sequences for alternating and mixed
     ties, straddling the median-of-three and median-of-nine partitions. */
  {
    static const uint8_t two[] = {
      16,2,10,4,14,6,12,8,18,20,22,24,26,28,30,32,17,1,19,3,21,5,23,7,25,9,27,11,29,13,31,15,33
    };
    static const uint8_t mixed[] = {
      14,35,3,24,18,39,37,16,19,40,6,15,27,36,42,21,4,31,10,25,2,
      5,26,23,1,22,34,13,7,28,11,38,17,32,30,33,12,9,29,8,20,41
    };
    SjSrvFindEntItem items[42];
    for (int kind = 0; kind < 2; kind++) {
      const uint8_t *want = kind ? mixed : two;
      size_t n = kind ? sizeof(mixed) : sizeof(two);
      for (uint32_t base = 0; base <= 1000; base += 1000) {
        for (uint32_t k = 1; k <= n; k++) {
          uint32_t x = kind ? (123*k*k + 133*k + 8) % 21 : k % 2;
          items[k-1].dist2 = (float)(x*x);
          items[k-1].guid = k + base;
        }
        sj_srv_find_ent_radix_sort(items, n);
        for (size_t k = 0; k < n; k++)
          CHECK(items[k].guid == want[k] + base, "Win64 FindEntities tie order");
      }
    }
  }

  /* Random distances, duplicates, both zeros and heap scratch. */
  {
    const size_t sizes_tbl[] = { 0, 1, 2, 17, 24, 48, 128, 513, 1100, 2100 };
    int all_ok = 1;
    for (t = 0; t < 100 && all_ok; t++) {
      size_t n = sizes_tbl[t % (sizeof(sizes_tbl) / sizeof(sizes_tbl[0]))];
      SjSrvFindEntItem *a = n ? (SjSrvFindEntItem *)malloc(n * sizeof(*a)) : NULL;
      SjSrvFindEntItem *b = n ? (SjSrvFindEntItem *)malloc(n * sizeof(*b)) : NULL;
      size_t k;
      for (k = 0; k < n; k++) {
        rng = rng * 1664525u + 1013904223u;
        float d;
        if ((rng & 31u) == 0u) d = -0.0f;
        else if ((rng & 31u) == 1u) d = 0.0f;
        else if ((rng & 31u) == 2u) d = 16.0f; /* duplicates */
        else d = (float)(rng & 0xffffu) * 0.0625f;
        a[k].dist2 = d;
        a[k].guid = (uint32_t)(k + 1u);
        b[k] = a[k];
      }
      sj_srv_find_ent_radix_sort(a, n);
      if (n > 1u) qsort(b, n, sizeof(*b), cmp_find_ent_qsort);
      for (k = 0; k < n; k++) {
        if (a[k].dist2 != b[k].dist2) { all_ok = 0; break; }
      }
      free(a);
      free(b);
    }
    CHECK(all_ok, "find_ent_radix_sort matches qsort across 100 trials (0..2100, -0.0f, dups)");
  }
}

