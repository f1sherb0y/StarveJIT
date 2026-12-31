/* =========================================================================
** [44] Wave 2 Port of Flagship Linux Opts 33–75D on Unified Win64 Engine
**      (`dst/opt/win64_engine/12_opts_33_75_port.inc`):
**      1. Opt 66A: 5-class {64, 80, 128, 256, 672B} aligned Bullet slab +
**         64B cache-line-aligned {64..512B} arena preservation
**      2. Opts 46B/46C/68A/69C (EMPU v6): 4096-slot entity component mask cache,
**         cTransform::Update no-op skip, sorted attach & Phase D compaction
**      3. Opts 44/60A–B/61C–D/68B/73B (FindEntities v6 & SjDstTagSet):
**         cTagSet::HasTag SSE2, add_merged/try_remove, 16-slot tag-table cache +
**         mutation invalidation, top-K & two-circle cull
**      4. Opts 54A/59D-1/62A/65B/71B/74B:
**         256-slot UAF-safe __index cache, btCompoundShape inertia cache,
**         synchronizeSingleMotionState detour, collision-mask pack & ServerSleepPred
**      5. Opt 42: Pure-Win32 SRWLOCK + CONDITION_VARIABLE parallel Bullet pool,
**         LPT / counting-sort / 128-color kernels & 3-mode dual-profile gate
** ========================================================================= */

/* Track 3 Win64 Bullet Pipeline & Chop-Spike Unit Test Shims */
extern int     sj_srv_ut_bt_resolve_substeps(int max_substeps, float fixed_dt,
                                             int cap_cfg, int explicit_cfg,
                                             int is_client, int is_pure_client,
                                             float *io_local_time);
extern int32_t sj_srv_ut_bt_premasked_dbvt_collide(int requested_threads,
                                                   const uint8_t *root0,
                                                   const uint8_t *root1,
                                                   void *pair_cache,
                                                   void *(*add_fn)(void *, void *, void *));
extern int     sj_srv_ut_bt_bulk_tombstone_test(void);
extern int     sj_srv_ut_np_parallel_manifold_alloc_test(void);
extern int     sj_srv_ut_tag_caches_nonempty_mask(void);
extern void    sj_srv_ut_seed_tag_caches(const char *tag_str,
                                         const char *interned_str);
extern const void *sj_srv_ut_get_lua_cache_g(void);

typedef struct W2BpPairRec {
  int32_t uid0;
  int32_t uid1;
} W2BpPairRec;

typedef struct W2BpCapture {
  W2BpPairRec pairs[1200];
  int32_t     cnt;
} W2BpCapture;

static W2BpCapture *g_w2_bp_active_cap = NULL;

static void *w2_mock_bp_add_pair(void *pc_ctx, void *p0, void *p1)
{
  W2BpCapture *cap = g_w2_bp_active_cap ? g_w2_bp_active_cap : (W2BpCapture *)pc_ctx;
  if (cap && cap->cnt < 1200) {
    cap->pairs[cap->cnt].uid0 = SJ_ABI_RD(int32_t, (const uint8_t *)p0, 0x18u);
    cap->pairs[cap->cnt].uid1 = SJ_ABI_RD(int32_t, (const uint8_t *)p1, 0x18u);
    cap->cnt++;
  }
  return NULL;
}

static int g_w2_tr_upd_calls = 0;
static int g_w2_other_upd_calls = 0;
static int g_w2_em_flush_calls = 0;

static void w2_mock_comp_noop(void *comp, float dt)
{
  (void)comp;
  (void)dt;
}

static void w2_mock_tr_update(void *comp, float dt)
{
  (void)comp;
  (void)dt;
  g_w2_tr_upd_calls++;
}

static void w2_mock_other_update(void *comp, float dt)
{
  (void)comp;
  (void)dt;
  g_w2_other_upd_calls++;
}

static void w2_mock_em_flush(void *em)
{
  (void)em;
  g_w2_em_flush_calls++;
}

static int g_w2_ssm_setpos_calls = 0;
static int g_w2_ssm_em_upd_calls = 0;
static int g_w2_ssm_fallback_calls = 0;
static float g_w2_ssm_last_pos[3];

static void w2_mock_tr_setpos_inner(void *tr, const float pos[3])
{
  (void)tr;
  g_w2_ssm_setpos_calls++;
  g_w2_ssm_last_pos[0] = pos[0];
  g_w2_ssm_last_pos[1] = pos[1];
  g_w2_ssm_last_pos[2] = pos[2];
}

static void w2_mock_tr_set_listener(void *listener, const float *mat)
{
  (void)listener;
  (void)mat;
}

static void w2_mock_em_upd_pos(void *em, void *ent,
                               const float *old_pos, const float *new_pos)
{
  (void)em;
  (void)ent;
  (void)old_pos;
  g_w2_ssm_em_upd_calls++;
  g_w2_ssm_last_pos[0] = new_pos[0];
  g_w2_ssm_last_pos[1] = new_pos[1];
  g_w2_ssm_last_pos[2] = new_pos[2];
}

static void w2_mock_ssm_fallback(void *world, void *body)
{
  (void)world;
  (void)body;
  g_w2_ssm_fallback_calls++;
}

static const void *g_w2_desc_anc = NULL;
static int w2_mock_is_descendant(const void *ent, const void *anc)
{
  (void)ent;
  return (anc != NULL && anc == g_w2_desc_anc) ? 1 : 0;
}

/* Win64 MSVC btRigidBody layout (vtable @ +0x00, m_worldTransform @ +0x10) */
static void w2_init_synth_bt_body(uint8_t *b, int idx)
{
  float fi = (float)(idx + 1);
  memset(b, 0, 0x2c0u);
  /* Identity 3x3 m_worldTransform (+0x10) + origin (+0x40) */
  *(float *)(b + SJ_BT_BODY_WIN_OFF_WORLD_TRANSFORM + 0x00u) = 1.0f;
  *(float *)(b + SJ_BT_BODY_WIN_OFF_WORLD_TRANSFORM + 0x14u) = 1.0f;
  *(float *)(b + SJ_BT_BODY_WIN_OFF_WORLD_TRANSFORM + 0x28u) = 1.0f;
  *(float *)(b + SJ_BT_BODY_WIN_OFF_WORLD_TRANSFORM + 0x30u) = fi * 0.5f;
  *(float *)(b + SJ_BT_BODY_WIN_OFF_WORLD_TRANSFORM + 0x34u) = 1.0f;
  *(float *)(b + SJ_BT_BODY_WIN_OFF_WORLD_TRANSFORM + 0x38u) = -fi * 0.25f;
  /* Identity 3x3 m_interpolationWorldTransform (+0x50) + origin (+0x80) */
  *(float *)(b + SJ_BT_BODY_WIN_OFF_INTERP_WORLD_TRANSFORM + 0x00u) = 1.0f;
  *(float *)(b + SJ_BT_BODY_WIN_OFF_INTERP_WORLD_TRANSFORM + 0x14u) = 1.0f;
  *(float *)(b + SJ_BT_BODY_WIN_OFF_INTERP_WORLD_TRANSFORM + 0x28u) = 1.0f;
  *(float *)(b + SJ_BT_BODY_WIN_OFF_INTERP_WORLD_TRANSFORM + 0x30u) = fi * 0.5f;
  *(float *)(b + SJ_BT_BODY_WIN_OFF_INTERP_WORLD_TRANSFORM + 0x34u) = 1.0f;
  *(float *)(b + SJ_BT_BODY_WIN_OFF_INTERP_WORLD_TRANSFORM + 0x38u) = -fi * 0.25f;
  /* Dynamic active rigid body (collisionFlags = 0, activationState = 1) */
  *(uint32_t *)(b + SJ_BT_BODY_WIN_OFF_COLLISION_FLAGS) = 0u;
  *(int32_t *)(b + SJ_BT_BODY_WIN_OFF_ACTIVATION_STATE) = 1;
  *(float *)(b + SJ_BT_BODY_WIN_OFF_DEACTIVATION_TIME)  = (idx % 5 == 0) ? 0.0f : 0.25f;
  *(float *)(b + SJ_BT_BODY_WIN_OFF_HIT_FRACTION)       = 1.0f;
  /* Linear velocity (+0x160), zero angular velocity (+0x170), damping (+0x1f0), sleep (+0x20c) */
  *(float *)(b + SJ_BT_BODY_WIN_OFF_LINEAR_VELOCITY + 0u) = (idx % 7 == 0) ? 0.0f : (1.5f + 0.01f * fi);
  *(float *)(b + SJ_BT_BODY_WIN_OFF_LINEAR_VELOCITY + 4u) = 0.0f;
  *(float *)(b + SJ_BT_BODY_WIN_OFF_LINEAR_VELOCITY + 8u) = (idx % 7 == 0) ? 0.0f : (-0.75f);
  *(float *)(b + SJ_BT_BODY_WIN_OFF_LINEAR_DAMPING)       = 0.15f;
  *(float *)(b + SJ_BT_BODY_WIN_OFF_ANGULAR_DAMPING)      = 0.05f;
  *(uint8_t *)(b + SJ_BT_BODY_WIN_OFF_ADDITIONAL_DAMPING) = 0u;
  *(float *)(b + SJ_BT_BODY_WIN_OFF_LIN_SLEEP_THRESH)     = 0.8f;
  *(float *)(b + SJ_BT_BODY_WIN_OFF_ANG_SLEEP_THRESH)     = 1.0f;
}

static void test_wave2_opts_33_75_win64(void)
{
  printf("\n--- [44] Testing Wave 2 Win64 Opts 33–75D Parity & Parallel Bullet Pool ---\n");

  /* 1. Opt 66A: 6-class {64, 80, 128, 256, 672, 896B} aligned Bullet slab */
  {
    void *p64, *p72, *p128, *p256, *p664, *p896, *p1024, *p664_reused, *p896_reused;
    sj_srv_bt_opt66a_reset_for_test();
    CHECK(sj_srv_bt_slab_class_opt66a(64, 16) == 0 &&
          sj_srv_bt_slab_class_opt66a(72, 16) == 1 &&
          sj_srv_bt_slab_class_opt66a(128, 16) == 2 &&
          sj_srv_bt_slab_class_opt66a(256, 16) == 3 &&
          sj_srv_bt_slab_class_opt66a(664, 16) == 4 &&
          sj_srv_bt_slab_class_opt66a(0x380, 16) == 5 &&
          sj_srv_bt_slab_class_opt66a(897, 16) == -1 &&
          sj_srv_bt_slab_class_opt66a(128, 32) == -1,
          "Opt 66A: 6-class size mapping covers btCapsuleShape (72B), btRigidBody (664B) & btPersistentManifold (896B)");

    p64   = sj_srv_bt_slab_alloc(48, 64);
    p72   = sj_srv_bt_slab_alloc(72, 16);
    p128  = sj_srv_bt_slab_alloc(120, 64);
    p256  = sj_srv_bt_slab_alloc(200, 64);
    p664  = sj_srv_bt_slab_alloc(664, 32);
    p896  = sj_srv_bt_slab_alloc(0x380, 32);
    p1024 = sj_srv_bt_slab_alloc(1024, 64);
    CHECK(p64 && ((uintptr_t)p64 & 63u) == 0u &&
          p72 && ((uintptr_t)p72 & 63u) == 0u &&
          p128 && ((uintptr_t)p128 & 63u) == 0u &&
          p256 && ((uintptr_t)p256 & 63u) == 0u &&
          p664 && ((uintptr_t)p664 & 31u) == 0u &&
          p896 && ((uintptr_t)p896 & 31u) == 0u &&
          p1024 && ((uintptr_t)p1024 & 63u) == 0u,
          "Opt 66A: 64..512B arena preserves 64B alignment & 664B/896B hit 32B-aligned class-4/5 slabs");

    sj_srv_bt_slab_free(p664);
    p664_reused = sj_srv_bt_slab_alloc(664, 16);
    sj_srv_bt_slab_free(p896);
    p896_reused = sj_srv_bt_slab_alloc(0x380, 16);
    CHECK(p664_reused == p664 && p896_reused == p896,
          "Opt 66A: class-4 (672B) & class-5 (896B btPersistentManifold) LIFO freelists reuse freed blocks in O(1)");
    sj_srv_bt_slab_free(p664_reused);
    sj_srv_bt_slab_free(p896_reused);
    sj_srv_bt_slab_free(p64);
    sj_srv_bt_slab_free(p72);
    sj_srv_bt_slab_free(p128);
    sj_srv_bt_slab_free(p256);
    sj_srv_bt_slab_free(p1024);
  }

  /* 2. EMPU v6 (Opts 46B/46C/68A/69C) + cTransform::Update no-op skip */
  {
    void *se_vtbl[8], *fol_vtbl[8], *tr_vtbl[8], *other_vtbl[8];
    uint8_t se_comp[0x40], fol_comp[0x40], tr_comp[0x200], other_comp[0x40];
    uint8_t ent[0x260], em[0x2c0];
    uint8_t *comps[3];
    uint8_t pool_tr[0x60], pool_other[0x60];
    uint8_t *pools[2];
    void *tr_arr[1], *other_arr[1];
    int hit = -1;
    uint32_t m1, m2, m3;

    memset(se_vtbl, 0, sizeof(se_vtbl));
    memset(fol_vtbl, 0, sizeof(fol_vtbl));
    memset(tr_vtbl, 0, sizeof(tr_vtbl));
    memset(other_vtbl, 0, sizeof(other_vtbl));
    memset(se_comp, 0, sizeof(se_comp));
    memset(fol_comp, 0, sizeof(fol_comp));
    memset(tr_comp, 0, sizeof(tr_comp));
    memset(other_comp, 0, sizeof(other_comp));
    memset(ent, 0, sizeof(ent));
    memset(em, 0, sizeof(em));
    memset(pool_tr, 0, sizeof(pool_tr));
    memset(pool_other, 0, sizeof(pool_other));

    tr_vtbl[1]    = (void *)w2_mock_tr_update;
    other_vtbl[1] = (void *)w2_mock_other_update;
    *(void **)se_comp    = se_vtbl;
    *(void **)fol_comp   = fol_vtbl;
    *(void **)tr_comp    = tr_vtbl;
    *(void **)other_comp = other_vtbl;

    comps[0] = tr_comp;
    comps[1] = se_comp;
    *(uint32_t *)(ent + SJ_ENT_WIN_OFF_GUID)        = 101u;
    *(uint8_t ***)(ent + SJ_ENT_WIN_OFF_COMPS_BEGIN) = &comps[0];
    *(uint8_t ***)(ent + SJ_ENT_WIN_OFF_COMPS_END)   = &comps[2];

    sj_srv_empu_reset();
    m1 = sj_srv_empu_get_entity_mask(ent, 0u, se_vtbl, fol_vtbl, &hit);
    CHECK(hit == 0 && (m1 & SJ_COMP_BIT_SOUND) != 0u && (m1 & SJ_COMP_BIT_FOLLOWER) == 0u,
          "EMPU v6: cold lookup populates SoundEmitter bitmask");
    m2 = sj_srv_empu_get_entity_mask(ent, 0u, se_vtbl, fol_vtbl, &hit);
    CHECK(hit == 1 && m2 == m1,
          "EMPU v6: warm lookup hits O(1) 4096-slot cache");

    comps[2] = fol_comp;
    *(uint8_t ***)(ent + SJ_ENT_WIN_OFF_COMPS_END) = &comps[3];
    m3 = sj_srv_empu_get_entity_mask(ent, 0u, se_vtbl, fol_vtbl, &hit);
    CHECK(hit == 0 && (m3 & (SJ_COMP_BIT_SOUND | SJ_COMP_BIT_FOLLOWER)) ==
                      (SJ_COMP_BIT_SOUND | SJ_COMP_BIT_FOLLOWER),
          "EMPU v6: mutating comps_end invalidates cache and adds Follower bit");

    /* cTransform::Update no-op skip when interp queues (+0x1a0, +0x1a8) are NULL */
    CHECK(sj_srv_transform_update_is_noop(tr_comp) == 1,
          "Opt 15/69C: cTransform::Update is noop when interp q0/q1 are NULL");
    *(void **)(tr_comp + SJ_TR_AUX_OFF_INTERP_Q0) = (void *)0x1;
    CHECK(sj_srv_transform_update_is_noop(tr_comp) == 0,
          "Opt 15/69C: cTransform::Update is active when interp q0 is non-NULL");
    *(void **)(tr_comp + SJ_TR_AUX_OFF_INTERP_Q0) = NULL;

    tr_arr[0] = tr_comp;
    other_arr[0] = other_comp;
    *(void ***)(pool_tr + 0x10u) = &tr_arr[0];
    *(void ***)(pool_tr + 0x18u) = &tr_arr[1];
    *(void ***)(pool_other + 0x10u) = &other_arr[0];
    *(void ***)(pool_other + 0x18u) = &other_arr[1];
    pools[0] = pool_tr;
    pools[1] = pool_other;
    *(uint8_t ***)(em + SJ_EM_WIN_OFF_UPDATE_LISTS_BEGIN) = &pools[0];
    *(uint8_t ***)(em + SJ_EM_WIN_OFF_UPDATE_LISTS_END)   = &pools[2];

    g_w2_tr_upd_calls = 0;
    g_w2_other_upd_calls = 0;
    g_w2_em_flush_calls = 0;
    sj_srv_ut_call_em_update_fast(em, 0.0333f, (void *)w2_mock_comp_noop,
                                  tr_vtbl, (void *)w2_mock_em_flush);
    CHECK(g_w2_tr_upd_calls == 0 && g_w2_other_upd_calls == 1 && g_w2_em_flush_calls == 1,
          "Opt 15/69C: sj_srv_em_update_fast skips noop cTransform::Update while running active pools");

    *(void **)(tr_comp + SJ_TR_AUX_OFF_INTERP_Q1) = (void *)0x1;
    sj_srv_ut_call_em_update_fast(em, 0.0333f, (void *)w2_mock_comp_noop,
                                  tr_vtbl, (void *)w2_mock_em_flush);
    CHECK(g_w2_tr_upd_calls == 1 && g_w2_other_upd_calls == 2,
          "Opt 15/69C: sj_srv_em_update_fast invokes cTransform::Update when interp q1 is non-NULL");

    /* Sorted attach + Phase D GUID-ordered entity & component compaction */
    {
      uint32_t tids[4] = { 10u, 20u, 40u, 50u };
      int exists = 0;
      uint8_t e_arr[5][0x20], c_arr[5][0x30];
      void *ents_vec[5], *comps_vec[5], *rem_ents[2], *out_rem[2] = { NULL, NULL };
      size_t rem_cnt = 0;
      int k;
      for (k = 0; k < 5; k++) {
        memset(e_arr[k], 0, sizeof(e_arr[k]));
        memset(c_arr[k], 0, sizeof(c_arr[k]));
        *(uint32_t *)(e_arr[k] + SJ_ENT_WIN_OFF_GUID) = (uint32_t)((k + 1) * 10);
        *(void **)(c_arr[k] + 0x18u) = e_arr[k]; /* SJ_WIN_COMP_OFF_OWNER_ENT */
        ents_vec[k]  = e_arr[k];
        comps_vec[k] = c_arr[k];
      }
      rem_ents[0] = e_arr[1]; /* GUID 20 */
      rem_ents[1] = e_arr[3]; /* GUID 40 */

      CHECK(sj_srv_ent_attach_sorted_pos(tids, 4, 30u, &exists) == 2u && exists == 0,
            "Opt 68A: sj_srv_ent_attach_sorted_pos locates insertion slot");
      CHECK(sj_srv_ent_attach_sorted_pos(tids, 4, 40u, &exists) == 2u && exists == 1,
            "Opt 68A: sj_srv_ent_attach_sorted_pos detects existing TypeID");
      CHECK(sj_srv_phase_d_compact_ents(ents_vec, 5, rem_ents, 2) == 3u &&
            ents_vec[0] == e_arr[0] && ents_vec[1] == e_arr[2] && ents_vec[2] == e_arr[4],
            "Opt 46C/59D-3: Phase D entity compaction removes retired GUIDs in O(k log n)");
      CHECK(sj_srv_phase_d_compact_comps(comps_vec, 5, rem_ents, 2, out_rem, &rem_cnt) == 3u &&
            rem_cnt == 2u && comps_vec[0] == c_arr[0] && comps_vec[1] == c_arr[2] &&
            comps_vec[2] == c_arr[4] && out_rem[0] == c_arr[1] && out_rem[1] == c_arr[3],
            "Opt 46C/59D-3: Phase D component compaction preserves relative order and records removed comps");
    }
  }

  /* 3. FindEntities v6 & SjDstTagSet (Opts 44/60A–B/61C–D/68B/73B) */
  {
    uint32_t tags[33];
    SjMsvcTagSetAbi ts;
    uint32_t i;
    for (i = 0u; i < 33u; i++)
      tags[i] = 100u + i * 10u;
    for (i = 0u; i <= 33u; i++) {
      uint32_t k;
      CHECK(sj_srv_tagset_has_tag_sse2(tags, i, 50u) == 0u &&
            sj_srv_tagset_has_tag_sse2(tags, i, 9999u) == 0u,
            "Opt 61D: SSE2 HasTag rejects out-of-range hashes across 0..33 lengths");
      for (k = 0u; k < i; k++) {
        CHECK(sj_srv_tagset_has_tag_sse2(tags, i, tags[k]) == 1u &&
              sj_srv_tagset_has_tag(tags, i, tags[k]) == 1 &&
              sj_srv_tagset_has_tag_sse2(tags, i, tags[k] + 3u) == 0u,
              "Opt 61D: SSE2 HasTag matches scalar NOFPRCLOBBER HasTag across all positions");
      }
    }

    memset(&ts, 0, sizeof(ts));
    ts.data = ts.inline_tags;
    ts.cap  = 8u;
    CHECK(sj_srv_tagset_add_merged(&ts, 300u) == 2 &&
          sj_srv_tagset_add_merged(&ts, 100u) == 2 &&
          sj_srv_tagset_add_merged(&ts, 200u) == 2 &&
          sj_srv_tagset_add_merged(&ts, 200u) == 1 &&
          ts.count == 3u && ts.dirty == 1u &&
          ts.data[0] == 100u && ts.data[1] == 200u && ts.data[2] == 300u,
          "Opt 68B: sj_srv_tagset_add_merged inserts sorted in-place and deduplicates");
    ts.dirty = 0u;
    CHECK(sj_srv_tagset_try_remove(&ts, 999u) == 0 && ts.dirty == 0u &&
          sj_srv_tagset_try_remove(&ts, 200u) == 1 && ts.dirty == 1u &&
          ts.count == 2u && ts.data[0] == 100u && ts.data[1] == 300u,
          "Opt 68B: sj_srv_tagset_try_remove shifts sorted tags and marks dirty");

    /* 16-slot FindEntities v6 tag-table query cache + in-place mutation detection */
    {
      lua_State *L = luaL_newstate();
      uint32_t h1[8], h2[8], h3[8];
      int n1, n2, n3;
      CHECK(L != NULL, "FindEntities v6: luaL_newstate");
      if (L) {
        sj_srv_tag_caches_reset();
        lua_newtable(L);
        lua_pushliteral(L, "monster");
        lua_rawseti(L, -2, 1);
        lua_pushliteral(L, "hostile");
        lua_rawseti(L, -2, 2);

        n1 = sj_srv_ut_fe_parse_tag_tv_v6(L, 1, h1, 8);
        n2 = sj_srv_ut_fe_parse_tag_tv_v6(L, 1, h2, 8);
        CHECK(n1 == 2 && n2 == 2 &&
              h1[0] == sj_srv_string_hash("monster") &&
              h1[1] == sj_srv_string_hash("hostile") &&
              h2[0] == h1[0] && h2[1] == h1[1],
              "Opt 60A: 16-slot tag-table query cache populates and serves warm hit");

        /* Mutate t[2] in-place -> raw_tv mismatch MUST invalidate cached hashes! */
        lua_pushliteral(L, "epic");
        lua_rawseti(L, 1, 2);
        n3 = sj_srv_ut_fe_parse_tag_tv_v6(L, 1, h3, 8);
        CHECK(n3 == 2 &&
              h3[0] == sj_srv_string_hash("monster") &&
              h3[1] == sj_srv_string_hash("epic"),
              "Opt 60A: in-place Lua tag-table mutation invalidates 16-slot cache immediately");
        lua_close(L);
      }
    }

    /* Top-K distance selection & two-circle CheckSleepers spatial cull */
    {
      SjSrvFindEntItem items[8] = {
        { 90.0f, 9u }, { 10.0f, 1u }, { 70.0f, 7u }, { 30.0f, 3u },
        { 50.0f, 5u }, { 20.0f, 2u }, { 80.0f, 8u }, { 40.0f, 4u }
      };
      size_t k = sj_srv_find_ent_topk_select(items, 8u, 3u);
      CHECK(k == 3u && items[0].guid == 1u && items[1].guid == 2u && items[2].guid == 3u,
            "Opt 73B: sj_srv_find_ent_topk_select extracts sorted top-K nearest entities");
      CHECK(sj_srv_spatial_cell_in_two_circles(0, 0, 4.0f, 0.0f, 0.0f, 100.0f, 100.0f,
                                               10.0f, 10.0f, 0.0f) == 1 &&
            sj_srv_spatial_cell_in_two_circles(10, 10, 4.0f, 0.0f, 0.0f, 100.0f, 100.0f,
                                               5.0f, 5.0f, 0.0f) == 0,
            "Opt 44: sj_srv_spatial_cell_in_two_circles matches union of 2 sleep circles");
    }
  }

  /* 4. Opts 54A / 59D-1 / 62A / 65B / 71B / 74B */
  {
    /* 62A: 256-slot UAF-safe metatable __index prover cache (1-level & 2-level) */
    lua_State *L = luaL_newstate();
    CHECK(L != NULL, "Opt 62A: luaL_newstate");
    if (L) {
      const GCtab *t1, *t2;
      int hit = -1;
      luaL_openlibs(L);
      CHECK(luaL_dostring(L,
          "Ents = {}\n"
          "MT1 = {}; MT1.__index = MT1\n"
          "T1 = setmetatable({ x = 1 }, MT1)\n"
          "Base2 = {}; Base2.__index = Base2\n"
          "MT2 = setmetatable({}, Base2); MT2.__index = MT2\n"
          "T2 = setmetatable({ y = 2 }, MT2)\n") == 0,
          "Opt 62A: setup 1-level and 2-level Lua component tables");
      lua_getglobal(L, "Ents");
      sj_srv_ut_pw_ro_setup_direct(L, tabV(L->top - 1), NULL, NULL);
      lua_pop(L, 1);

      lua_getglobal(L, "T1");
      t1 = tabV(L->top - 1);
      CHECK(sj_srv_ut_pw_mt_chain_lacks_onpw_cached(t1, &hit) == 1 && hit == 0,
            "Opt 62A: 1-level MT cold prover populates cache");
      CHECK(sj_srv_ut_pw_mt_chain_lacks_onpw_cached(t1, &hit) == 1 && hit == 1,
            "Opt 62A: 1-level MT warm prover hits O(1) Node* cache");
      CHECK(luaL_dostring(L, "MT1.OnPhysicsWake = function() end") == 0 &&
            sj_srv_ut_pw_mt_chain_lacks_onpw_cached(t1, &hit) == 0,
            "Opt 62A: defining OnPhysicsWake on cached MT1 immediately returns 0");
      lua_pop(L, 1);

      lua_getglobal(L, "T2");
      t2 = tabV(L->top - 1);
      CHECK(sj_srv_ut_pw_mt_chain_lacks_onpw_cached(t2, &hit) == 1 && hit == 0,
            "Opt 62A: 2-level MT cold prover populates cache");
      CHECK(sj_srv_ut_pw_mt_chain_lacks_onpw_cached(t2, &hit) == 1 && hit == 1,
            "Opt 62A: 2-level MT warm prover hits O(1) Node* cache");
      CHECK(luaL_dostring(L, "Base2.OnPhysicsWake = function() end") == 0 &&
            sj_srv_ut_pw_mt_chain_lacks_onpw_cached(t2, &hit) == 0,
            "Opt 62A: defining OnPhysicsWake on Base2 immediately returns 0");
      lua_pop(L, 1);

      sj_dst_opt_win64_server_on_lua_close(L);
      lua_close(L);
    }

    /* 74B: 64-slot btCompoundShape inertia memoization cache */
    {
      uint8_t fake_shape[0x80];
      const float amin[3] = { -1.0f, -2.0f, -1.5f };
      const float amax[3] = {  1.0f,  2.0f,  1.5f };
      float ref[3], c1[3], c2[3], c3[3];
      int hit = -1;
      memset(fake_shape, 0, sizeof(fake_shape));
      sj_srv_bt_comp_iner_cache_reset();
      sj_srv_bt_compound_calc_inertia(amin, amax, 0.04f, 10.0f, ref);
      sj_srv_bt_compound_calc_inertia_cached(fake_shape, 3, amin, amax, 0.04f, 10.0f, c1, &hit);
      CHECK(hit == 0 && c1[0] == ref[0] && c1[1] == ref[1] && c1[2] == ref[2],
            "Opt 74B: btCompoundShape inertia cold call matches exact reference");
      sj_srv_bt_compound_calc_inertia_cached(fake_shape, 3, amin, amax, 0.04f, 10.0f, c2, &hit);
      CHECK(hit == 1 && c2[0] == ref[0] && c2[1] == ref[1] && c2[2] == ref[2],
            "Opt 74B: btCompoundShape inertia warm call hits 64-slot cache");
      sj_srv_bt_compound_calc_inertia_cached(fake_shape, 4, amin, amax, 0.04f, 10.0f, c3, &hit);
      CHECK(hit == 0, "Opt 74B: child-count mutation invalidates inertia cache");
    }

    /* 59D-1: btDiscreteDynamicsWorld::synchronizeSingleMotionState detour */
    {
      void *motion_vtbl[4] = { NULL, NULL, NULL, NULL };
      uint8_t world[0x260], body[0x260], ms[0x30], tr[0x200], ent[0x260], sim[0x100], em[0x2c0];
      uint8_t threaded_flag = 0u;
      const float lmat[16] = {
        1.0f, 0.0f, 0.0f, 5.0f,
        0.0f, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, -3.0f,
        0.0f, 0.0f, 0.0f, 1.0f
      };
      const float imat[16] = {
        1.0f, 0.0f, 0.0f, -5.0f,
        0.0f, 1.0f, 0.0f,  0.0f,
        0.0f, 0.0f, 1.0f,  3.0f,
        0.0f, 0.0f, 0.0f,  1.0f
      };

      memset(world, 0, sizeof(world));
      memset(body, 0, sizeof(body));
      memset(ms, 0, sizeof(ms));
      memset(tr, 0, sizeof(tr));
      memset(ent, 0, sizeof(ent));
      memset(sim, 0, sizeof(sim));
      memset(em, 0, sizeof(em));

      *(float *)(world + SJ_BT_WORLD_WIN_OFF_LOCAL_TIME) = 0.016f;
      *(float *)(world + 0x174u) = 0.033f; /* SJ_WIN_BT_WORLD_OFF_FIXED_TIMESTEP */
      *(void **)ms = motion_vtbl;
      *(void **)(ms + 0x08u) = tr; /* SJ_WIN_PHYS_MSTATE_OFF_TRANSFORM */
      *(void **)(body + SJ_BT_BODY_WIN_OFF_MOTION_STATE) = ms;
      *(float *)(body + SJ_BT_BODY_WIN_OFF_HIT_FRACTION) = 1.0f;
      *(float *)(body + SJ_BT_BODY_WIN_OFF_INTERP_WORLD_TRANSFORM + 0x30u) = 5.0f;
      *(float *)(body + SJ_BT_BODY_WIN_OFF_INTERP_WORLD_TRANSFORM + 0x34u) = 0.0f;
      *(float *)(body + SJ_BT_BODY_WIN_OFF_INTERP_WORLD_TRANSFORM + 0x38u) = -3.0f;

      *(void **)(tr + SJ_TR_WIN_OFF_OWNER_ENT) = ent;
      *(float *)(tr + SJ_TR_WIN_OFF_LOCAL_POS_X) = 5.0f;
      *(float *)(tr + SJ_TR_WIN_OFF_LOCAL_POS_Y) = 0.0f;
      *(float *)(tr + SJ_TR_WIN_OFF_LOCAL_POS_Z) = -3.0f;
      *(float *)(tr + 0x50u) = 5.0f;  /* SJ_WIN_TR_OFF_WORLD_POS_X */
      *(float *)(tr + 0x54u) = 0.0f;
      *(float *)(tr + 0x58u) = -3.0f;
      *(float *)(tr + SJ_TR_WIN_OFF_SCALE_X) = 1.0f;
      *(float *)(tr + SJ_TR_WIN_OFF_SCALE_Y) = 1.0f;
      *(float *)(tr + SJ_TR_WIN_OFF_SCALE_Z) = 1.0f;
      memcpy(tr + SJ_TR_WIN_OFF_LOCAL_MAT,     lmat, 64);
      memcpy(tr + SJ_TR_WIN_OFF_LOCAL_INV_MAT, imat, 64);
      memcpy(tr + SJ_TR_WIN_OFF_WORLD_MAT,     lmat, 64);
      memcpy(tr + SJ_TR_WIN_OFF_WORLD_INV_MAT, imat, 64);

      *(void **)(ent + SJ_ENT_WIN_OFF_SIM)             = sim;
      *(void **)(ent + SJ_ENT_WIN_OFF_POS_SOURCE_COMP) = tr + 0x20u; /* SJ_WIN_TR_OFF_POS_PROVIDER_SUBOBJ */
      *(void **)(sim + SJ_SIM_WIN_OFF_ENTITY_MGR)      = em;

      /* Stationary body -> 0 setpos / 0 em_upd / 0 fallback */
      g_w2_ssm_setpos_calls = g_w2_ssm_em_upd_calls = g_w2_ssm_fallback_calls = 0;
      sj_srv_ut_call_bt_sync_single_motion(world, body, motion_vtbl, &threaded_flag,
                                           (void *)w2_mock_tr_setpos_inner,
                                           (void *)w2_mock_tr_set_listener,
                                           (void *)w2_mock_em_upd_pos,
                                           w2_mock_ssm_fallback);
      CHECK(g_w2_ssm_setpos_calls == 0 && g_w2_ssm_em_upd_calls == 0 && g_w2_ssm_fallback_calls == 0,
            "Opt 59D-1: stationary rigid body skips Transform & SpatialHash sync completely");

      /* Moving body -> fast translate-only updates world pos & SpatialHash without fallback */
      *(float *)(body + SJ_BT_BODY_WIN_OFF_INTERP_LIN_VEL) = 10.0f;
      sj_srv_ut_call_bt_sync_single_motion(world, body, motion_vtbl, &threaded_flag,
                                           (void *)w2_mock_tr_setpos_inner,
                                           (void *)w2_mock_tr_set_listener,
                                           (void *)w2_mock_em_upd_pos,
                                           w2_mock_ssm_fallback);
      CHECK(g_w2_ssm_em_upd_calls == 1 && g_w2_ssm_setpos_calls == 0 &&
            g_w2_ssm_fallback_calls == 0 && fabsf(g_w2_ssm_last_pos[0] - 5.16f) < 1e-4f,
            "Opt 59D-1: moving root rigid body runs inline translate-only Transform sync");

      /* Threaded physics flag != 0 -> clean fallback to stock syncSingleMotion */
      threaded_flag = 1u;
      sj_srv_ut_call_bt_sync_single_motion(world, body, motion_vtbl, &threaded_flag,
                                           (void *)w2_mock_tr_setpos_inner,
                                           (void *)w2_mock_tr_set_listener,
                                           (void *)w2_mock_em_upd_pos,
                                           w2_mock_ssm_fallback);
      CHECK(g_w2_ssm_fallback_calls == 1,
            "Opt 59D-1: phys_threaded_flag != 0 falls back cleanly to original method");
    }

    /* 65B & 71B: Collision mask packer & ServerSleepPred evaluator */
    {
      const uint32_t masks[3] = { 0x0001u, 0x0040u, 0x0100u };
      SjFlushClientSnap snap;
      uint64_t awake_mask = 0ULL;
      uint8_t should_sleep = 1u;
      int dummy_ent = 1, dummy_root = 2, dummy_player = 3;

      CHECK(sj_srv_phys_pack_coll_mask(masks, 3) == (int16_t)0x0141,
            "Opt 65B: sj_srv_phys_pack_coll_mask packs multi-arg collision masks");

      memset(&snap, 0, sizeof(snap));
      snap.valid = 1;
      snap.count = 1u;
      snap.entries[0].px = 10.0f;
      snap.entries[0].pz = 20.0f;
      snap.entries[0].client_bit = (1ULL << 3);
      snap.entries[0].player_ent = &dummy_player;

      CHECK(sj_srv_server_sleep_pred_eval(&snap, &dummy_ent, &dummy_root,
                                          12.0f, 22.0f, 1, 0ULL, 1u,
                                          w2_mock_is_descendant,
                                          &awake_mask, &should_sleep) == 1 &&
            awake_mask == (1ULL << 3) && should_sleep == 0u,
            "Opt 71B: ServerSleepPred wakes sleeping entity inside wake_sq and sets client vismask");

      g_w2_desc_anc = &dummy_player;
      CHECK(sj_srv_server_sleep_pred_eval(&snap, &dummy_ent, &dummy_root,
                                          500.0f, 500.0f, 1, 0ULL, 1u,
                                          w2_mock_is_descendant,
                                          &awake_mask, &should_sleep) == 1 &&
            awake_mask == (1ULL << 3) && should_sleep == 0u,
            "Opt 71B: ServerSleepPred keeps player inventory descendant awake regardless of distance");
      g_w2_desc_anc = NULL;
    }
  }

  /* 5. Opt 42: Pure-Win32 Parallel Bullet Worker Pool + Dual-Profile Gate */
  {
    uint64_t seq_vals[1024], par_vals[1024];
    int active_w1 = 0, active_w4 = 0, i;

    CHECK(sj_srv_bt_resolve_physics_threads_env("0", NULL, 8) == 0 &&
          sj_srv_bt_resolve_physics_threads_env("1", NULL, 8) == 0 &&
          sj_srv_bt_resolve_physics_threads_env("4", NULL, 8) == 4 &&
          sj_srv_bt_resolve_physics_threads_env("99", NULL, 8) == SJ_COMMON_BT_POOL_MAX_THREADS &&
          sj_srv_bt_resolve_physics_threads_env(NULL, "3", 8) == 3 &&
          sj_srv_bt_resolve_physics_threads_env(NULL, NULL, 8) == 4,
          "Opt 42: STARVEJIT_DST_PHYSICS_THREADS env parser resolves and clamps thread counts");

    for (i = 0; i < 1024; i++)
      seq_vals[i] = par_vals[i] = (uint64_t)(i + 1);
    CHECK(sj_srv_ut_bt_pool_exercise(1, 32, seq_vals, 1024, &active_w1) == 1 &&
          active_w1 == 1,
          "Opt 42: 1-thread pool runs inline without spawning extra threads");
    CHECK(sj_srv_ut_bt_pool_exercise(4, 32, par_vals, 1024, &active_w4) == 4 &&
          active_w4 == 4 && memcmp(seq_vals, par_vals, sizeof(seq_vals)) == 0,
          "Opt 42: 4-thread Win32 SRWLOCK/CONDITION_VARIABLE pool executes all 4 slices deterministically");

    /* Parallel pred_uncon + integrate + activation across 160 synthetic rigid bodies */
    {
      enum { NB = 160 };
      uint8_t *raw_seq = (uint8_t *)malloc((size_t)NB * 0x2c0u + 64u);
      uint8_t *raw_par = (uint8_t *)malloc((size_t)NB * 0x2c0u + 64u);
      uint8_t *b_seq[NB], *b_par[NB];
      SjSrvBtDampCache dc;
      CHECK(raw_seq != NULL && raw_par != NULL, "Opt 42: alloc 160 synthetic rigid bodies");
      if (raw_seq && raw_par) {
        uint8_t *aseq = (uint8_t *)(((uintptr_t)raw_seq + 63u) & ~(uintptr_t)63u);
        uint8_t *apar = (uint8_t *)(((uintptr_t)raw_par + 63u) & ~(uintptr_t)63u);
        memset(&dc, 0, sizeof(dc));
        for (i = 0; i < NB; i++) {
          b_seq[i] = aseq + (size_t)i * 0x2c0u;
          b_par[i] = apar + (size_t)i * 0x2c0u;
          w2_init_synth_bt_body(b_seq[i], i);
          memcpy(b_par[i], b_seq[i], 0x2c0u);

          CHECK(sj_srv_bt_predict_unconstrained_body(b_seq[i], 0.0333333f, &dc) == 1,
                "Opt 42: sequential predictUnconstrainedMotion reference");
          SJ_ABI_WR(float, b_seq[i], SJ_BT_BODY_WIN_OFF_HIT_FRACTION, 1.0f);
          CHECK(sj_srv_bt_integrate_body_zero_angvel(b_seq[i], 0.0333333f, 0) == 1,
                "Opt 42: sequential integrateTransforms reference");
          sj_srv_bt_update_activation_body(b_seq[i], 0.0333333f, 0u, 2.0f);
        }

        CHECK(sj_srv_ut_bt_pool_parallel_phases(4, b_par, NB, 0.0333333f, 0u, 2.0f) == 1,
              "Opt 42: 4-thread parallel pred_uncon + integrate + activation succeeded");
        for (i = 0; i < NB; i++) {
          if (memcmp(b_seq[i], b_par[i], 0x2c0u) != 0)
            break;
        }
        CHECK(i == NB,
              "Opt 42: 4-thread parallel Bullet phases are 100% bit-identical to sequential across all 160 bodies");
      }
      free(raw_seq);
      free(raw_par);
    }

    /* LPT island partitioning & 128-color constraint batch planner */
    {
      const int man_counts[4] = { 10, 40, 20, 30 };
      int w_of_isl[4] = { -1, -1, -1, -1 };
      const uint8_t is_dyn[4] = { 1u, 1u, 1u, 0u };
      const int32_t ca[3] = { 0, 1, 2 };
      const int32_t cb[3] = { 1, 2, 3 };
      const int32_t fc[3] = { 0, 1, 2 };
      int32_t order[3], f0[3], f1[3], fov[3];
      SjBtColorPlan128 plan;

      sj_srv_bt_partition_islands_lpt(man_counts, 4, 2, w_of_isl);
      CHECK(w_of_isl[1] != w_of_isl[3] &&
            (man_counts[0] * (w_of_isl[0] == 0) + man_counts[1] * (w_of_isl[1] == 0) +
             man_counts[2] * (w_of_isl[2] == 0) + man_counts[3] * (w_of_isl[3] == 0)) == 50,
            "Opt 42F: LPT island partition balances {10,40,20,30} into 50/50 across 2 workers");

      CHECK(sj_srv_bt_color_constraints_128(4, is_dyn, 3, ca, cb, 3, fc, 1,
                                            order, f0, f1, fov, &plan) == 1 &&
            plan.n_colors == 2 && plan.color_off[plan.n_colors] == 3,
            "Opt 42F: 128-color constraint planner colors chain (0-1, 1-2, 2-static) into 2 colors");
    }

    /* 3-mode Dual-Profile Gate: Dedicated Server ON, Self-Hosted Client ON, Pure Client OFF */
    {
      uint8_t fake_nm[0x320];
      void *nm_slot = fake_nm;
      memset(fake_nm, 0, sizeof(fake_nm));

      /* Dedicated server (is_client == 0) -> pool ON (4 threads) */
      sj_srv_ut_set_client_profile_mock(0, NULL, 4);
      CHECK(sj_srv_ut_bt_is_pool_active_for_profile() == 4,
            "Opt 42 Dual-Profile: Dedicated Server activates 4-thread Bullet pool");

      /* Self-hosted client (is_client == 1, nm[SJ_WCLI_WIN_OFF_NETMGR_IS_SERVER] == 1) -> pool ON (4 threads) */
      fake_nm[SJ_WCLI_WIN_OFF_NETMGR_IS_SERVER] = 1u;
      sj_srv_ut_set_client_profile_mock(1, &nm_slot, 4);
      CHECK(sj_srv_ut_bt_is_pool_active_for_profile() == 4,
            "Opt 42 Dual-Profile: Self-Hosted Win64 Client (is_server=1) activates 4-thread Bullet pool");

      /* Pure remote client (is_client == 1, nm[SJ_WCLI_WIN_OFF_NETMGR_IS_SERVER] == 0) -> pool OFF (0 threads) */
      fake_nm[SJ_WCLI_WIN_OFF_NETMGR_IS_SERVER] = 0u;
      sj_srv_ut_set_client_profile_mock(1, &nm_slot, 4);
      CHECK(sj_srv_ut_bt_is_pool_active_for_profile() == 0,
            "Opt 42 Dual-Profile: Pure Remote Win64 Client (is_server=0) keeps Bullet pool OFF");
    }

    /* 6. Track 3: Pre-Masked btDbvt Broadphase (Opt 55A Win64) ITEMS-vs-ITEMS Filter & 1T/4T Determinism */
    {
      uint8_t nodes[128][0x38];
      uint8_t proxies[64][0x40];
      W2BpCapture cap_items, cap_1t, cap_4t;
      int idx, sorted_asc = 1;

      memset(nodes, 0, sizeof(nodes));
      memset(proxies, 0, sizeof(proxies));
      /* Build balanced 64-leaf binary btDbvt tree (1..63 internal, 64..127 leaves), all overlapping [0..4]^3 */
      for (idx = 1; idx <= 127; idx++) {
        *(float *)(nodes[idx] + 0x10u) = 4.0f;
        *(float *)(nodes[idx] + 0x14u) = 4.0f;
        *(float *)(nodes[idx] + 0x18u) = 4.0f;
        if (idx < 64) {
          *(uint8_t **)(nodes[idx] + 0x28u) = nodes[idx * 2];
          *(uint8_t **)(nodes[idx] + 0x30u) = nodes[idx * 2 + 1];
        } else {
          int li = idx - 64;
          /* All 64 leaves are ITEMS (group=0x40, mask=0x03 -> ITEMS & ITEMS == 0) */
          SJ_ABI_WR(int16_t, proxies[li], SJ_BT_PROXY_WIN_OFF_COLLISION_FILTER_GROUP, 0x40);
          SJ_ABI_WR(int16_t, proxies[li], SJ_BT_PROXY_WIN_OFF_COLLISION_FILTER_MASK,  0x03);
          SJ_ABI_WR(int32_t, proxies[li], 0x18u, 100 + li);
          *(uint8_t **)(nodes[idx] + 0x28u) = proxies[li];
          *(uint8_t **)(nodes[idx] + 0x30u) = NULL;
        }
      }
      memset(&cap_items, 0, sizeof(cap_items));
      g_w2_bp_active_cap = &cap_items;
      CHECK(sj_srv_ut_bt_premasked_dbvt_collide(4, nodes[1], NULL, NULL, w2_mock_bp_add_pair) == 0 &&
            cap_items.cnt == 0,
            "Track3 Opt 55A: 64 overlapping ITEMS leaves produce ZERO addOverlappingPair calls");

      /* Make leaves 32..63 OBSTACLES (group=0x02, mask=0x40 -> 32x32 = 1024 ITEMS-vs-OBSTACLES pairs) */
      for (idx = 32; idx < 64; idx++) {
        SJ_ABI_WR(int16_t, proxies[idx], SJ_BT_PROXY_WIN_OFF_COLLISION_FILTER_GROUP, 0x02);
        SJ_ABI_WR(int16_t, proxies[idx], SJ_BT_PROXY_WIN_OFF_COLLISION_FILTER_MASK,  0x40);
      }
      memset(&cap_1t, 0, sizeof(cap_1t));
      memset(&cap_4t, 0, sizeof(cap_4t));
      g_w2_bp_active_cap = &cap_1t;
      CHECK(sj_srv_ut_bt_premasked_dbvt_collide(1, nodes[1], NULL, NULL, w2_mock_bp_add_pair) == 1024,
            "Track3 Opt 55A: 1-thread btDbvt collide commits 1,024 ITEMS-vs-OBSTACLES pairs");
      g_w2_bp_active_cap = &cap_4t;
      CHECK(sj_srv_ut_bt_premasked_dbvt_collide(4, nodes[1], NULL, NULL, w2_mock_bp_add_pair) == 1024 &&
            cap_1t.cnt == 1024 && cap_4t.cnt == 1024 &&
            memcmp(cap_1t.pairs, cap_4t.pairs, 1024u * sizeof(W2BpPairRec)) == 0,
            "Track3 Opt 55A: 4-thread parallel btDbvt collide is 100% bit-identical to 1-thread across 1,024 pairs");
      g_w2_bp_active_cap = NULL;
      for (idx = 1; idx < cap_4t.cnt; idx++) {
        uint64_t prev_k = ((uint64_t)(uint32_t)cap_4t.pairs[idx - 1].uid0 << 32) |
                          (uint32_t)cap_4t.pairs[idx - 1].uid1;
        uint64_t cur_k  = ((uint64_t)(uint32_t)cap_4t.pairs[idx].uid0 << 32) |
                          (uint32_t)cap_4t.pairs[idx].uid1;
        if (cur_k <= prev_k) { sorted_asc = 0; break; }
      }
      CHECK(sorted_asc == 1,
            "Track3 Opt 55A: new pairs committed in strictly ascending deterministic (uid0, uid1) order");
    }

    /* 7. Track 3: Single-Pass Bulk Pair Tombstone Compaction & Parallel 896B Manifold Allocation */
    CHECK(sj_srv_ut_bt_bulk_tombstone_test() == 1,
          "Track3 Bulk Tombstones: single-pass rm_contain (96/160) & dbvt_cleanup (80/120) compact/rehash/rebuild cleanly");
    CHECK(sj_srv_ut_np_parallel_manifold_alloc_test() == 1,
          "Track3 Narrowphase Phase 3B: 64x 896B btPersistentManifolds hit class-5 slab & init concurrently across 4 workers");

    /* 8. Track 3: Dedicated Server, Self-Hosted/DSA Client & Pure Client Substep Resolution (PM-01 & PM-02) */
    {
      float lt_srv = 0.25f, lt_dsa = 0.25f, lt_cli = 0.25f;
      int s_srv = sj_srv_ut_bt_resolve_substeps(10, 1.0f / 60.0f, 1, 0, 0, 0, &lt_srv);
      int s_dsa = sj_srv_ut_bt_resolve_substeps(10, 1.0f / 60.0f, 1, 0, 1, 0, &lt_dsa);
      int s_cli = sj_srv_ut_bt_resolve_substeps(4,  1.0f / 60.0f, 1, 0, 1, 1, &lt_cli);
      CHECK(s_srv == 2 && fabsf(lt_srv - (2.0f / 60.0f)) < 1e-6f,
            "Track3 PM-01: 60 Hz Dedicated Server clamps maxSubSteps=10 -> 2 (preserves 2x firesuppressor)");
      CHECK(s_dsa == 2 && fabsf(lt_dsa - (2.0f / 60.0f)) < 1e-6f,
            "Track3 PM-01/DSA: 60 Hz Self-Hosted / DSA Client clamps maxSubSteps=10 -> 2 (prevents 10-substep hitch)");
      CHECK(s_cli == 4 && fabsf(lt_cli - 0.25f) < 1e-6f,
            "Track3 PM-02: Pure Remote Client preserves stock maxSubSteps=4 & localTime for Lag Compensation");
    }

    /* 9. Track 4: Hash-Cache Collision Safety & Unconditional on_lua_close Tag-Cache Reset */
    {
      SjHsInternSlot hs_cache[SJ_HS_INTERN_CACHE_SIZE];
      SjFeStrHashSlot fe_cache[SJ_FE_STR_HASH_CACHE_SIZE];
      const char *sdbm_a = "sj_jkepwcytgn";
      const char *sdbm_b = "sj_zaafedpwfn";
      uint32_t h_a = sj_srv_string_hash(sdbm_a);
      uint32_t h_b = sj_srv_string_hash(sdbm_b);
      char slab_buf[32];
      uint32_t out_tag = 0u;
      lua_State *L_tmp;

      memset(hs_cache, 0, sizeof(hs_cache));
      CHECK(h_a != 0u && h_a == h_b,
            "Track4 SjHsInternSlot: verified 32-bit SDBM-65599 colliding pair");
      sj_common_hs_intern_cache_store(hs_cache, h_a, sdbm_a);
      CHECK(sj_common_hs_intern_cache_lookup(hs_cache, h_a, sdbm_a) == sdbm_a &&
            sj_common_hs_intern_cache_lookup(hs_cache, h_a, "SJ_JKEPWCYTGN") == sdbm_a &&
            sj_common_hs_intern_cache_lookup(hs_cache, h_b, sdbm_b) == NULL,
            "Track4 SjHsInternSlot: case-insensitive hit + 32-bit SDBM hash collision returns NULL miss");

      memset(fe_cache, 0, sizeof(fe_cache));
      memcpy(slab_buf, "hostile", 8u);
      sj_common_fe_str_hash_store(fe_cache, slab_buf, 0x1111u, 7u, slab_buf, 0xdeadbeefu);
      CHECK(sj_common_fe_str_hash_lookup(fe_cache, slab_buf, 0x1111u, 7u, slab_buf, &out_tag) == 1 &&
            out_tag == 0xdeadbeefu,
            "Track4 SjFeStrHashSlot: exact ptr + lua_hash + len + bytes hit");
      memcpy(slab_buf, "monster", 8u);
      out_tag = 0u;
      CHECK(sj_common_fe_str_hash_lookup(fe_cache, slab_buf, 0x1111u, 7u, slab_buf, &out_tag) == 0,
            "Track4 SjFeStrHashSlot: same str_ptr + same lua_hash + same len with different bytes misses");

      /* Unconditional tag-cache reset in sj_dst_opt_win64_server_on_lua_close(L)
         even when g_srv_lua_cache_g == NULL */
      sj_dst_opt_win64_server_on_lua_close(NULL);
      CHECK(sj_srv_ut_get_lua_cache_g() == NULL &&
            sj_srv_ut_tag_caches_nonempty_mask() == 0,
            "Track4 on_lua_close(NULL): g_srv_lua_cache_g == NULL and tag caches start clean");

      L_tmp = luaL_newstate();
      CHECK(L_tmp != NULL, "Track4 on_lua_close: luaL_newstate");
      if (L_tmp) {
        uint32_t qh[12];
        int qn;
        lua_newtable(L_tmp);
        lua_pushliteral(L_tmp, "monster");
        lua_rawseti(L_tmp, -2, 1);
        lua_pushliteral(L_tmp, "hostile");
        lua_rawseti(L_tmp, -2, 2);
        qn = sj_srv_ut_fe_parse_tag_tv_v6(L_tmp, 1, qh, 12);
        sj_srv_ut_seed_tag_caches("monster", "monster");
        CHECK(qn == 2 &&
              sj_srv_ut_get_lua_cache_g() == NULL &&
              sj_srv_ut_tag_caches_nonempty_mask() == 0xF,
              "Track4 on_lua_close: all 4 Win64 tag caches populated while g_srv_lua_cache_g == NULL");

        sj_dst_opt_win64_server_on_lua_close(L_tmp);
        CHECK(sj_srv_ut_tag_caches_nonempty_mask() == 0,
              "Track4 on_lua_close(L): unconditionally clears all 4 Win64 tag caches even when g_srv_lua_cache_g == NULL");
        lua_close(L_tmp);
      }
    }
  }
}
