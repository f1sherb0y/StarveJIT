/* =========================================================================
** Opt 22: cTransform::UpdateMatrices Closed-Form T*S*R_y & Inverse +
**         SSE2 Matrix4x4::Inverse
** ========================================================================= */

/* Linux C++ internal sub-struct offsets for Opts 22..32 (disassembly-verified
   @ 0x150420, 0x195e30, 0x1ab910, 0x09a970, 0x099700, 0x2e8aa0, 0x1b0030). */
#define SJ_L20A_COMP_VSLOT_ON_TRANSFORM   (0x28u / sizeof(void *)) /* cComponent listener vtable +0x28 */
#define SJ_L20A_GLOGGER_OFF_LOGGER        0x008u /* cGlobalLogger embedded cLogger subobject */
#define SJ_L20A_NETMGR_LIN_OFF_GAME       0x2d8u /* cNetworkManager::mGame (cGame*) */
#define SJ_L20A_GAME_LIN_OFF_SIM          0x040u /* cGame::mSimulation (cSimulation*) */
#define SJ_L20A_ENT_LIN_OFF_PRISTINE      0x1aau /* cEntity::mPristine (uint8_t @ 0x1ab910) */
#define SJ_L20A_NV_OFF_VTBL               0x000u /* cNetVar vptr */
#define SJ_L20A_NV_VTBL_OFF_DTOR0         0x000UL /* cNetVar vtable +0x00: complete dtor */
#define SJ_L20A_NV_VTBL_OFF_DESER         0x018UL /* cNetVar vtable +0x18: Deserialize */
#define SJ_L20A_NV_RBNODE_ALLOC_SIZE      0x030u /* sizeof(_Rb_tree_node<pair<const uint32_t, cNetVar*>>) */
#define SJ_L20A_NV_RBNODE_OFF_KEY         0x020u /* SjGccRbNode (32B) + pair.first (uint32_t) */
#define SJ_L20A_NV_RBNODE_OFF_VAL         0x028u /* SjGccRbNode (32B) + pair.second (cNetVar*) */
#define SJ_L20A_BT_ALGO_VTBL_OFF_PROCESS  0x010UL /* btCollisionAlgorithm vtable +0x10: processCollision */
#define SJ_L20A_CNODE_LIN_ALLOC_SIZE      0x0c8u /* sizeof(cNode) = 200B (@ 0x1b00ad) */
#define SJ_L20A_CNODE_LIN_OFF_HIDDEN      0x008u /* cNode::mHidden (uint8_t) */
#define SJ_L20A_CNODE_LIN_OFF_LAYER       0x04cu /* cNode::mLayer (uint32_t) */
#define SJ_L20A_CNODE_LIN_OFF_CHILDREN    0x058u /* cNode::mChildren (SjGccVec: 0x58/0x60/0x68) */
#define SJ_L20A_CNODE_LIN_OFF_PARENT      0x088u /* cNode::mParent (cNode*) */
#define SJ_L20A_CNODE_VSLOT_ADD_CHILD     (0x50u / sizeof(void *)) /* cNode vtable +0x50: AddChild */
#define SJ_L20A_CNODE_VSLOT_REM_CHILD     (0x58u / sizeof(void *)) /* cNode vtable +0x58: RemoveChild */
#define SJ_L20A_SCENE_LIN_OFF_ROOT_NODE   0x078u /* cScene::mRootNode (cNode*) */
#define SJ_L20A_NETIDOBJ_OFF_ID           0x008u /* RakNet::NetworkIDObject::networkID (uint64_t) */
#define SJ_L20A_NETIDOBJ_OFF_NEXT         0x020u /* RakNet::NetworkIDObject::nextInstanceForNetworkIDManager */
#define SJ_L20A_NETIDOBJ_VSLOT_GET_ID     (0x20u / sizeof(void *)) /* NetworkIDObject vtable +0x20: GetNetworkID */
#define SJ_L20A_NETIDMGR_OFF_BUCKETS      0x0008u /* RakNet::NetworkIDManager::networkIdHash[1024] */
#define SJ_L20A_NETIDMGR_OFF_SHARED_ID    0x2008u /* RakNet::NetworkIDManager::sharedNetworkID (uint64_t) */
#define SJ_L20A_NETIDMGR_OFF_MIN_ID       0x2010u /* RakNet::NetworkIDManager::startingNetworkID (uint64_t) */
#define SJ_L20A_NETIDMGR_OFF_MAX_ID       0x2018u /* RakNet::NetworkIDManager::endingNetworkID (uint64_t) */

static inline __m128 sj_m2_mul(__m128 a, __m128 b)
{
  return _mm_add_ps(
      _mm_mul_ps(a, _mm_shuffle_ps(b, b, _MM_SHUFFLE(3, 0, 3, 0))),
      _mm_mul_ps(_mm_shuffle_ps(a, a, _MM_SHUFFLE(2, 3, 0, 1)),
                 _mm_shuffle_ps(b, b, _MM_SHUFFLE(1, 2, 1, 2))));
}

static inline __m128 sj_m2_adj_mul(__m128 a, __m128 b)
{
  /* adj(a) * b = [a3*b0 - a1*b2, a3*b1 - a1*b3, a0*b2 - a2*b0, a0*b3 - a2*b1] */
  return _mm_sub_ps(
      _mm_mul_ps(_mm_shuffle_ps(a, a, _MM_SHUFFLE(0, 0, 3, 3)), b),
      _mm_mul_ps(_mm_shuffle_ps(a, a, _MM_SHUFFLE(2, 2, 1, 1)),
                 _mm_shuffle_ps(b, b, _MM_SHUFFLE(1, 0, 3, 2))));
}

static inline __m128 sj_m2_mul_adj(__m128 a, __m128 b)
{
  /* a * adj(b) = [a0*b3 - a1*b2, a1*b0 - a0*b1, a2*b3 - a3*b2, a3*b0 - a2*b1] */
  return _mm_sub_ps(
      _mm_mul_ps(a, _mm_shuffle_ps(b, b, _MM_SHUFFLE(0, 3, 0, 3))),
      _mm_mul_ps(_mm_shuffle_ps(a, a, _MM_SHUFFLE(2, 3, 0, 1)),
                 _mm_shuffle_ps(b, b, _MM_SHUFFLE(1, 2, 1, 2))));
}

/* Aliasing-safe SSE2 2x2-block Cramer's rule inverse for row-major 4x4 matrix.
   Falls back to Identity matrix when det == 0.0f or non-finite. */
SJ_OPT_API float *sj_mat4_inv(float *out, const float *in)
{
  __m128 r0 = _mm_loadu_ps(in + 0);
  __m128 r1 = _mm_loadu_ps(in + 4);
  __m128 r2 = _mm_loadu_ps(in + 8);
  __m128 r3 = _mm_loadu_ps(in + 12);

  __m128 A = _mm_shuffle_ps(r0, r1, _MM_SHUFFLE(1, 0, 1, 0));
  __m128 B = _mm_shuffle_ps(r0, r1, _MM_SHUFFLE(3, 2, 3, 2));
  __m128 C = _mm_shuffle_ps(r2, r3, _MM_SHUFFLE(1, 0, 1, 0));
  __m128 D = _mm_shuffle_ps(r2, r3, _MM_SHUFFLE(3, 2, 3, 2));

  /* detSub = [detA, detB, detC, detD] */
  __m128 detSub = _mm_sub_ps(
      _mm_mul_ps(_mm_shuffle_ps(r0, r2, _MM_SHUFFLE(2, 0, 2, 0)),
                 _mm_shuffle_ps(r1, r3, _MM_SHUFFLE(3, 1, 3, 1))),
      _mm_mul_ps(_mm_shuffle_ps(r0, r2, _MM_SHUFFLE(3, 1, 3, 1)),
                 _mm_shuffle_ps(r1, r3, _MM_SHUFFLE(2, 0, 2, 0))));
  __m128 detA = _mm_shuffle_ps(detSub, detSub, _MM_SHUFFLE(0, 0, 0, 0));
  __m128 detB = _mm_shuffle_ps(detSub, detSub, _MM_SHUFFLE(1, 1, 1, 1));
  __m128 detC = _mm_shuffle_ps(detSub, detSub, _MM_SHUFFLE(2, 2, 2, 2));
  __m128 detD = _mm_shuffle_ps(detSub, detSub, _MM_SHUFFLE(3, 3, 3, 3));

  __m128 D_C = sj_m2_adj_mul(D, C);
  __m128 A_B = sj_m2_adj_mul(A, B);

  __m128 X_ = _mm_sub_ps(_mm_mul_ps(detD, A), sj_m2_mul(B, D_C));
  __m128 W_ = _mm_sub_ps(_mm_mul_ps(detA, D), sj_m2_mul(C, A_B));

  /* trace(A_B * D_C) */
  __m128 tr_prod = _mm_mul_ps(A_B, _mm_shuffle_ps(D_C, D_C, _MM_SHUFFLE(3, 1, 2, 0)));
  __m128 tr_sum = _mm_add_ps(tr_prod, _mm_shuffle_ps(tr_prod, tr_prod, _MM_SHUFFLE(1, 0, 3, 2)));
  tr_sum = _mm_add_ss(tr_sum, _mm_shuffle_ps(tr_sum, tr_sum, _MM_SHUFFLE(1, 1, 1, 1)));
  __m128 detM_v = _mm_sub_ss(_mm_add_ss(_mm_mul_ss(detA, detD), _mm_mul_ss(detB, detC)), tr_sum);
  float det = _mm_cvtss_f32(detM_v);

  if (det == 0.0f || !(det == det)) {
    static const float k_ident[16] = {
      1.0f, 0.0f, 0.0f, 0.0f,
      0.0f, 1.0f, 0.0f, 0.0f,
      0.0f, 0.0f, 1.0f, 0.0f,
      0.0f, 0.0f, 0.0f, 1.0f
    };
    memcpy(out, k_ident, sizeof(k_ident));
    return out;
  }

  {
    __m128 Y_ = _mm_sub_ps(_mm_mul_ps(detB, C), sj_m2_mul_adj(D, A_B));
    __m128 Z_ = _mm_sub_ps(_mm_mul_ps(detC, B), sj_m2_mul_adj(A, D_C));
    float inv_det = 1.0f / det;
    __m128 inv_pm = _mm_set_ps(inv_det, -inv_det, -inv_det, inv_det);

    __m128 iA = _mm_mul_ps(_mm_shuffle_ps(X_, X_, _MM_SHUFFLE(0, 2, 1, 3)), inv_pm);
    __m128 iB = _mm_mul_ps(_mm_shuffle_ps(Y_, Y_, _MM_SHUFFLE(0, 2, 1, 3)), inv_pm);
    __m128 iC = _mm_mul_ps(_mm_shuffle_ps(Z_, Z_, _MM_SHUFFLE(0, 2, 1, 3)), inv_pm);
    __m128 iD = _mm_mul_ps(_mm_shuffle_ps(W_, W_, _MM_SHUFFLE(0, 2, 1, 3)), inv_pm);

    _mm_storeu_ps(out + 0,  _mm_shuffle_ps(iA, iB, _MM_SHUFFLE(1, 0, 1, 0)));
    _mm_storeu_ps(out + 4,  _mm_shuffle_ps(iA, iB, _MM_SHUFFLE(3, 2, 3, 2)));
    _mm_storeu_ps(out + 8,  _mm_shuffle_ps(iC, iD, _MM_SHUFFLE(1, 0, 1, 0)));
    _mm_storeu_ps(out + 12, _mm_shuffle_ps(iC, iD, _MM_SHUFFLE(3, 2, 3, 2)));
  }
  return out;
}

/* Preserve DST's float operations for the rotation and inverse. Platform
   save records round WorldToLocalSpace results to a thousandth of a unit. */
SJ_OPT_API void sj_transform_compute_trs_inv(const float pos[3],
                                             const float scale[3],
                                             float rot_rad,
                                             float out_local[16],
                                             float out_inv[16])
{
  float s, c;
  float tx = pos[0], ty = pos[1], tz = pos[2];
  float sx = scale[0], sy = scale[1], sz = scale[2];

  /* UpdateMatrices converts to degrees before constructing the rotation. */
  float degrees = rot_rad / 0.017453292519943295f;
  sincosf((degrees * 3.141592653589793f) / 180.0f, &s, &c);

  out_local[0]  = sx * c;   out_local[1]  = 0.0f; out_local[2]  = sx * s;  out_local[3]  = tx;
  out_local[4]  = 0.0f;     out_local[5]  = sy;   out_local[6]  = 0.0f;    out_local[7]  = ty;
  out_local[8]  = -sz * s;  out_local[9]  = 0.0f; out_local[10] = sz * c;  out_local[11] = tz;
  out_local[12] = 0.0f;     out_local[13] = 0.0f; out_local[14] = 0.0f;    out_local[15] = 1.0f;

  sj_mat4_inv(out_inv, out_local);
}

static void sj_transform_update_matrices_hook(void *tr)
{
  typedef const float *(*ent_get_mat_fn)(void *ent);
  typedef void (*ent_void_fn)(void *ent);
  typedef void (*em_mark_sleep_fn)(void *em, void *ent);
  typedef void (*scenenode_set_mat_fn)(void *sn, const float *mat);
  typedef void (*mat_mul_vec3_fn)(float *out, const float *mat, const float *vec);
  typedef void (*listener_cb_fn)(void *comp);

  uint8_t *t = (uint8_t *)tr;
  float *local_mat = SJ_ABI_PTR(float, t, SJ_TR_OFF_LOCAL_MAT);
  float *local_inv = SJ_ABI_PTR(float, t, SJ_TR_OFF_LOCAL_INV_MAT);
  float *world_mat = SJ_ABI_PTR(float, t, SJ_TR_OFF_WORLD_MAT);
  float *world_inv = SJ_ABI_PTR(float, t, SJ_TR_OFF_WORLD_INV_MAT);
  uint8_t *ent;
  uint8_t *parent;

  sj_transform_compute_trs_inv(SJ_ABI_CPTR(float, t, SJ_TR_OFF_LOCAL_POS_X),
                               SJ_ABI_CPTR(float, t, SJ_TR_OFF_SCALE_X),
                               SJ_ABI_RD(float, t, SJ_TR_OFF_ROTATION),
                               local_mat, local_inv);

  ent = (uint8_t *)sj_abi_rd_ptr(t, SJ_TR_OFF_OWNER_ENT);
  parent = (uint8_t *)sj_abi_rd_ptr(ent, SJ_ENT_OFF_PARENT);
  if (!parent) {
    memcpy(SJ_ABI_PTR(float, t, SJ_BT_BP_TR_LIN_OFF_WORLD_POS_X),
           SJ_ABI_CPTR(float, t, SJ_TR_OFF_LOCAL_POS_X), 12);
    memcpy(world_mat, local_mat, 64);
    memcpy(world_inv, local_inv, 64);
  } else {
    const float *pm = ((ent_get_mat_fn)(g_opt_pie + DST_OFF_ENT_GET_WORLD_MAT))(parent);
    const float *pinv;
    float wpos[3];
    sj_mat4_mul(world_mat, pm, local_mat);
    parent = (uint8_t *)sj_abi_rd_ptr(sj_abi_rd_ptr(t, SJ_TR_OFF_OWNER_ENT), SJ_ENT_OFF_PARENT);
    pinv = ((ent_get_mat_fn)(g_opt_pie + DST_OFF_ENT_GET_WORLD_INV_MAT))(parent);
    sj_mat4_mul(world_inv, pinv, local_inv);
    ((mat_mul_vec3_fn)(g_opt_pie + DST_OFF_MAT4_MUL_VEC3))(
        wpos, world_mat, (const float *)(g_opt_pie + DST_OFF_VEC3_ZERO));
    memcpy(SJ_ABI_PTR(float, t, SJ_BT_BP_TR_LIN_OFF_WORLD_POS_X), wpos, 12);
    ent = (uint8_t *)sj_abi_rd_ptr(t, SJ_TR_OFF_OWNER_ENT);
  }

  ((ent_void_fn)(g_opt_pie + DST_OFF_ENT_UPD_CACHED_POS))(ent);
  {
    uint8_t *e2 = (uint8_t *)sj_abi_rd_ptr(t, SJ_TR_OFF_OWNER_ENT);
    uint8_t *sim = (uint8_t *)sj_abi_rd_ptr(e2, SJ_ENT_OFF_SIM);
    void *em = sj_abi_rd_ptr(sim, SJ_SIM_OFF_ENTITY_MGR);
    ((em_mark_sleep_fn)(g_opt_pie + DST_OFF_EM_MARK_SLEEP_DIRTY))(em, e2);
  }
  {
    uint8_t *e2 = (uint8_t *)sj_abi_rd_ptr(t, SJ_TR_OFF_OWNER_ENT);
    void *sn = sj_abi_rd_ptr(e2, SJ_ENT_OFF_SCENE_NODE);
    if (sn) {
      ((scenenode_set_mat_fn)(g_opt_pie + DST_OFF_SCENENODE_SET_MAT))(sn, local_mat);
      e2 = (uint8_t *)sj_abi_rd_ptr(t, SJ_TR_OFF_OWNER_ENT);
    }
    /* Recursively update child entities (0x150921..0x15095b). */
    {
      uint8_t **it = (uint8_t **)sj_abi_rd_ptr(e2, SJ_ENT_OFF_CHILDREN_BEGIN);
      while (it != (uint8_t **)sj_abi_rd_ptr(e2, SJ_ENT_OFF_CHILDREN_END)) {
        uint8_t *child = *it;
        uint8_t *ct = (uint8_t *)sj_abi_rd_ptr(child, SJ_ENT_OFF_TRANSFORM_COMP);
        if (ct) {
          uint8_t *f = (uint8_t *)sj_abi_rd_ptr(ct, SJ_TR_OFF_FOLLOWER_COMP);
          if (!f || sj_abi_rd_ptr(f, SJ_FOLLOWER_OFF_TARGET_ENT) == NULL) {
            sj_transform_update_matrices_hook(ct);
            e2 = (uint8_t *)sj_abi_rd_ptr(t, SJ_TR_OFF_OWNER_ENT);
          }
        }
        it++;
      }
    }
    /* Notify sleeping follower components (0x15095d..0x1509ad). */
    {
      uint8_t **it = (uint8_t **)sj_abi_rd_ptr(e2, SJ_BT_BP_ENT_LIN_OFF_FOLLOWERS_BEGIN);
      while (it != (uint8_t **)sj_abi_rd_ptr(e2, SJ_BT_BP_ENT_LIN_OFF_FOLLOWERS_END)) {
        uint8_t *comp = *it;
        uint8_t *ce = (uint8_t *)sj_abi_rd_ptr(comp, SJ_FOLLOWER_OFF_OWNER_ENT);
        if (ce && SJ_ABI_RD(uint8_t, ce, SJ_ENT_OFF_SLEEPING) != 0 &&
            SJ_ABI_RD(uint8_t, ce, SJ_ENT_OFF_RETIRED) == 0) {
          void *const *vtbl = *(void *const *const *)comp;
          ((listener_cb_fn)vtbl[SJ_L20A_COMP_VSLOT_ON_TRANSFORM])(comp);
          e2 = (uint8_t *)sj_abi_rd_ptr(t, SJ_TR_OFF_OWNER_ENT);
        }
        it++;
      }
    }
  }
}

static int install_opt_transform_mat(void)
{
  /* 0x150420: endbr64; push r14; push r13; push r12; lea r12, [rdi+0x90] */
  static const uint8_t p_upd[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x56,0x41,0x55,0x41,0x54, 0x4c,0x8d,0xa7,0x90,0x00,0x00
  };
  /* 0x0b5ba0: endbr64; movss xmm7, [rsi]; movss xmm5, [rsi+4]; mov rax, rdi */
  static const uint8_t p_inv[16] = {
    0xf3,0x0f,0x1e,0xfa, 0xf3,0x0f,0x10,0x3e, 0xf3,0x0f,0x10,0x6e,0x04, 0x48,0x89,0xf8
  };
  int ok = 0;

  if (opt_install_dropin(DST_OFF_MAT4_INV, p_inv, sizeof(p_inv),
                         (void *)sj_mat4_inv, "mat4_inv"))
    ok = 1;
  if (opt_install_dropin(DST_OFF_TRANSFORM_UPD_MAT, p_upd, sizeof(p_upd),
                         (void *)sj_transform_update_matrices_hook, "transform_upd_mat"))
    ok = 1;
  return ok;
}

/* =========================================================================
** Opt 24: cEntity mComponents Pre-Reserve (cap = 8 on first attach)
** ========================================================================= */

typedef void (*em_attach_comp_fn)(void *mgr, void *ent, void *comp);
static em_attach_comp_fn g_orig_em_attach_comp = NULL;

static void sj_em_attach_comp_hook(void *mgr, void *ent, void *comp)
{
  typedef void *(*op_new_fn)(size_t sz);
  if (ent != NULL) {
    SjGccVec *comps = SJ_ABI_PTR(SjGccVec, ent, SJ_ENT_OFF_COMPS_BEGIN);
    if (comps->begin == NULL) {
      void **buf = (void **)((op_new_fn)(g_opt_pie + DST_OFF_OP_NEW))(64u);
      if (buf) {
        comps->begin = buf;
        comps->end   = buf;
        comps->cap   = buf + (64u / sizeof(void *));
      }
    }
  }
  g_orig_em_attach_comp(mgr, ent, comp);
  sj_fe_global_inval_r34();
}

static int install_opt_comp_reserve(void)
{
  /* 0x1b40f0: endbr64; push r12; mov rdi, rdx (5B stolen) */
  static const uint8_t p_att[14] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x54, 0x48,0x89,0xd7, 0x55, 0x53, 0x48,0x89,0xf3
  };
  void *orig_att = NULL;
  if (!opt_install_callorig(DST_OFF_EM_ATTACH_COMP, p_att, 5,
                            (void *)sj_em_attach_comp_hook, &orig_att,
                            "em_attach_comp"))
    return 0;
  g_orig_em_attach_comp = (em_attach_comp_fn)orig_att;
  return 1;
}

/* =========================================================================
** Opt 25: Fast Inline ASCII StringHash + Single-Pass RegisterNetVar +
**         Fast cNetVar::cNetVar (SSO inline copy, zero strlen/tolower@plt)
** ========================================================================= */

#ifndef STARVEJIT_OPT_UNIT_TEST
typedef void (*netvar_ctor_fn)(void *nv, lua_State *L);
static netvar_ctor_fn g_orig_netvar_ctor = NULL;

static inline void *sj_nm_to_entity_mgr_lin(const uint8_t *nm)
{
  const uint8_t *game = nm ? (const uint8_t *)sj_abi_rd_ptr(nm, SJ_L20A_NETMGR_LIN_OFF_GAME) : NULL;
  const uint8_t *sim = game ? (const uint8_t *)sj_abi_rd_ptr(game, SJ_L20A_GAME_LIN_OFF_SIM) : NULL;
  return sim ? sj_abi_rd_ptr(sim, SJ_SIM_OFF_ENTITY_MGR) : NULL;
}

static inline void sj_nv_init_base_lin(uint8_t *nv)
{
  SjGccSsoStr *evs = SJ_ABI_PTR(SjGccSsoStr, nv, SJ_NETVAR_OFF_EVENT_STR);
  sj_abi_wr_ptr(nv, SJ_L20A_NV_OFF_VTBL, (void *)(g_opt_pie + DST_OFF_NETVAR_BASE_VTBL));
  SJ_ABI_WR(uint8_t, nv, SJ_NETVAR_OFF_DIRTY_FLAGS, 0u);
  evs->data = evs->u.local_buf;
  evs->len = 0u;
  evs->u.local_buf[0] = '\0';
  sj_abi_wr_ptr(nv, SJ_NETVAR_OFF_OWNER_ENT, NULL);
}

#if SJ_DST_CONTRACT_LINUX_REG_NV_RETURNS_BOOL
/* Match cNetVar::cNetVar duplicate network-variable diagnostic when
   cEntity::RegisterNetVar returns false (0): luaL_where(L, 1) + cLogger::Log. */
static void sj_nv_log_dup_768513(lua_State *L, const uint8_t *ent, const char *name)
{
  typedef void (*clogger_log_fn)(void *logger, int level, int newline,
                                 const char *fmt, ...);
  uint8_t *glog = *(uint8_t *const *)(g_opt_pie + DST_OFF_GLOGGER_PTR);
  const char *where;
  luaL_where(L, 1);
  where = lua_tolstring(L, -1, NULL);
  if (glog) {
    ((clogger_log_fn)(g_opt_pie + DST_OFF_CLOGGER_LOG))(
        SJ_ABI_PTR(uint8_t, glog, SJ_L20A_GLOGGER_OFF_LOGGER), 2, 1,
        (const char *)(g_opt_pie + DST_OFF_STR_DUP_NETVAR_FMT),
        name ? name : "",
        sj_dst_sso_cstr(SJ_ABI_CPTR(SjDstSsoStr, ent, SJ_ENT_OFF_PREFAB_STR)),
        SJ_ABI_RD(uint32_t, ent, SJ_ENT_OFF_GUID),
        where ? where : "");
  }
  lua_settop(L, -2);
}
#endif

/* Opt 25C + Opt 50C: Streamlined cNetVar::cNetVar supporting arbitrary arg_base
   (eliminates lua_remove(L, 1) from sj_nv_ctor_lua_fast, skips redundant type
   re-validation, and fast-paths 2-arg eventless constructors). */
static void sj_netvar_ctor_impl(void *nv_ptr, lua_State *L,
                                int arg_base, int top, int validated)
{
  typedef void (*str_m_replace_fn)(void *str_obj, size_t pos, size_t len1,
                                   const char *s, size_t len2);
  uint8_t *nv = (uint8_t *)nv_ptr;

  if (!validated) {
    if (!nv || !L || top < arg_base + 1 ||
        (lua_type(L, arg_base) != LUA_TNUMBER && !lua_isnumber(L, arg_base)) ||
        lua_type(L, arg_base + 1) != LUA_TSTRING) {
      g_orig_netvar_ctor(nv_ptr, L);
      return;
    }
  }

  /* Match cNetVar::cNetVar (0x195e37..0x195e59) base initialization. */
  sj_nv_init_base_lin(nv);

  {
    uint32_t guid = (uint32_t)lua_tointeger(L, arg_base);
    void *em = sj_nm_to_entity_mgr_lin(*(uint8_t **)(g_opt_pie + DST_OFF_NM_GLOBAL_PTR));
    uint8_t *ent = em ? (uint8_t *)sj_get_entity_by_guid(em, guid) : NULL;
    if (ent) {
      size_t nlen = 0;
      const char *name = lua_tolstring(L, arg_base + 1, &nlen);
      uint32_t h = g_opt_nv_direct_v2
          ? sj_nv_hash_cached(g_nv_hash_cache, name, nlen)
          : sj_string_hash_fast_len(name, nlen);
#if SJ_DST_CONTRACT_LINUX_REG_NV_RETURNS_BOOL
      {
        uint8_t reg_ok = (g_opt_netvar_fast_reg && g_orig_ent_register_nv)
            ? sj_ent_register_nv_fast(ent, h, nv)
            : ((ent_reg_nv_fn)(g_opt_pie + DST_OFF_ENT_REGISTER_NV))(ent, h, nv);
        if (!reg_ok)
          sj_nv_log_dup_768513(L, ent, name);
      }
#else
      if (g_opt_netvar_fast_reg && g_orig_ent_register_nv)
        sj_ent_register_nv_fast(ent, h, nv);
      else
        ((ent_reg_nv_fn)(g_opt_pie + DST_OFF_ENT_REGISTER_NV))(ent, h, nv);
#endif
      if (sj_abi_rd_ptr(ent, SJ_ENT_OFF_NET_COMP) != NULL)
        sj_abi_wr_ptr(nv, SJ_NETVAR_OFF_OWNER_ENT, ent);
    }
  }

  /* Opt 50C: Fast-path 2-arg (eventless) net_* ctors — skip lua_type(L, arg_base+2)
     completely when top < arg_base + 2! */
  if (top >= arg_base + 2 && lua_type(L, arg_base + 2) == LUA_TSTRING) {
    size_t evlen = 0;
    const char *ev = lua_tolstring(L, arg_base + 2, &evlen);
    if (ev && evlen > 0) {
      SjGccSsoStr *evs = SJ_ABI_PTR(SjGccSsoStr, nv, SJ_NETVAR_OFF_EVENT_STR);
      if (evlen <= 15u) {
        /* libstdc++ CXX11 SSO inline buffer: zero strlen@plt / _M_replace@plt. */
        memcpy(evs->u.local_buf, ev, evlen + 1u);
        evs->len = evlen;
      } else {
        ((str_m_replace_fn)(g_opt_pie + DST_OFF_STR_M_REPLACE))(
            evs, 0u, 0u, ev, evlen);
      }
    }
  }
}

static void sj_netvar_ctor_hook(void *nv_ptr, lua_State *L)
{
  int top = L ? lua_gettop(L) : 0;
  sj_netvar_ctor_impl(nv_ptr, L, 1, top, 0);
}
#endif

static int install_opt_netvar_pool(void)
{
  /* 0x34bbf0: StringHash prologue (16B) */
  static const uint8_t p_strhash[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x54,0x45,0x31,0xe4,0x53,0x48,0x8d,0x5f,0x01,0x48,0x83
  };
  static const uint8_t p_rb_plt[16] = { SJ_LIN_SIG_RBTREE_INS_REBAL_PLT };
  /* 0x1ae9b0: cEntity::RegisterNetVar (15B, 11B stolen after endbr64) */
  static const uint8_t p_reg_nv[15] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x41,0x56,0x4c,0x8d,0xb7,0x80,0x01,0x00,0x00
  };
  int any_ok = 0;

  /* 25A: Drop-in fast ASCII StringHash */
  if (opt_install_dropin(DST_OFF_STRING_HASH, p_strhash, sizeof(p_strhash),
                         (void *)sj_string_hash_fast, "string_hash_fast")) {
    any_ok = 1;
  }

  /* 25B: Single-pass RB-tree RegisterNetVar */
  if (opt_verify_bytes(DST_OFF_RBTREE_INS_REBAL, p_rb_plt, sizeof(p_rb_plt),
                       "rbtree_ins_rebal_plt")) {
    if (!g_ent_register_nv_hooked) {
      void *o_reg = NULL;
      if (opt_install_callorig(DST_OFF_ENT_REGISTER_NV, p_reg_nv, 11,
                               (void *)sj_ent_register_nv_hook, &o_reg,
                               "ent_register_nv_opt25")) {
        g_orig_ent_register_nv = (ent_reg_nv_fn)o_reg;
        g_ent_register_nv_hooked = 1;
      }
    }
    if (g_ent_register_nv_hooked) {
      g_opt_netvar_fast_reg = 1;
      any_ok = 1;
    }
  }

  /* 25C: Fast cNetVar::cNetVar (inline SSO + direct GetEntityByGUID + fast hash) */
#ifndef STARVEJIT_OPT_UNIT_TEST
  {
    static const uint8_t p_nv_ctor[16] = { SJ_LIN_SIG_NETVAR_CTOR };
    static const uint8_t p_mrep_plt[16] = { SJ_LIN_SIG_STR_M_REPLACE_PLT };
    void *o_ctor = NULL;
    if (opt_verify_bytes(DST_OFF_STR_M_REPLACE, p_mrep_plt, sizeof(p_mrep_plt),
                         "str_m_replace_plt") &&
        opt_install_callorig(DST_OFF_NETVAR_CTOR, p_nv_ctor, SJ_LIN_STOLEN_NETVAR_CTOR,
                             (void *)sj_netvar_ctor_hook, &o_ctor,
                             "netvar_ctor_fast")) {
      g_orig_netvar_ctor = (netvar_ctor_fn)o_ctor;
      any_ok = 1;
    }
  }
#endif

  return any_ok;
}

/* =========================================================================
** Opt 39A/C/D: Lock-Free cNetVar & mNetVars RB-Tree Slab Pools + Cached 15
**              net_* Metatable Refs + Fast SetPristine + IsVisibleToClient
** ========================================================================= */

typedef enum SjNvInitKind {
  SJ_NVI_ZERO_U8 = 0,
  SJ_NVI_ZERO_U16,
  SJ_NVI_ZERO_U32,
  SJ_NVI_HASH,
  SJ_NVI_STRING,
  SJ_NVI_ENTITY,
  SJ_NVI_ARRAY_U8,
  SJ_NVI_ARRAY_U16
} SjNvInitKind;

typedef struct SjNvCtorSpec {
  const char *name;
  size_t obj_size;
  uintptr_t vtbl_rva;
  uintptr_t cn_rva;
  uintptr_t cnt_rva;
  uintptr_t ctor_rva;
  uintptr_t dtor1_rva;
  SjNvInitKind init_kind;
  uintptr_t dtor1_vtbl_rva;
} SjNvCtorSpec;

static const SjNvCtorSpec k_nv_ctor_specs[SJ_NV_NUM_TYPES] = {
  { "net_float", 0x40u, DST_OFF_NV_VTBL_FLOAT, DST_OFF_DB_NV_FLOAT_CN,
    DST_OFF_NV_CNT_FLOAT, DST_OFF_NV_CTOR_FLOAT, DST_OFF_NV_DTOR1_FLOAT,
    SJ_NVI_ZERO_U32, DST_OFF_NETVAR_BASE_VTBL },
  { "net_byte", 0x40u, DST_OFF_NV_VTBL_BYTE, DST_OFF_DB_NV_BYTE_CN,
    DST_OFF_NV_CNT_BYTE, DST_OFF_NV_CTOR_BYTE, DST_OFF_NV_DTOR1_BYTE,
    SJ_NVI_ZERO_U8,  DST_OFF_NETVAR_BASE_VTBL },
  { "net_shortint", 0x40u, DST_OFF_NV_VTBL_SHORTINT, DST_OFF_DB_NV_SHORT_CN,
    DST_OFF_NV_CNT_SHORTINT, DST_OFF_NV_CTOR_SHORTINT, DST_OFF_NV_DTOR1_SHORTINT,
    SJ_NVI_ZERO_U16, DST_OFF_NETVAR_BASE_VTBL },
  { "net_ushortint", 0x40u, DST_OFF_NV_VTBL_USHORTINT, DST_OFF_DB_NV_USHORT_CN,
    DST_OFF_NV_CNT_USHORTINT, DST_OFF_NV_CTOR_USHORTINT, DST_OFF_NV_DTOR1_USHORTINT,
    SJ_NVI_ZERO_U16, DST_OFF_NETVAR_BASE_VTBL },
  { "net_int", 0x40u, DST_OFF_NV_VTBL_INT, DST_OFF_DB_NV_INT_CN,
    DST_OFF_NV_CNT_INT, DST_OFF_NV_CTOR_INT, DST_OFF_NV_DTOR1_INT,
    SJ_NVI_ZERO_U32, DST_OFF_NETVAR_BASE_VTBL },
  { "net_uint", 0x40u, DST_OFF_NV_VTBL_UINT, DST_OFF_DB_NV_UINT_CN,
    DST_OFF_NV_CNT_UINT, DST_OFF_NV_CTOR_UINT, DST_OFF_NV_DTOR1_UINT,
    SJ_NVI_ZERO_U32, DST_OFF_NETVAR_BASE_VTBL },
  { "net_bool", 0x40u, DST_OFF_NV_VTBL_BOOL, DST_OFF_DB_NV_BOOL_CN,
    DST_OFF_NV_CNT_BOOL, DST_OFF_NV_CTOR_BOOL, DST_OFF_NV_DTOR1_BOOL,
    SJ_NVI_ZERO_U8,  DST_OFF_NETVAR_BASE_VTBL },
  { "net_hash", 0x48u, DST_OFF_NV_VTBL_HASH, DST_OFF_DB_NV_HASH_CN,
    DST_OFF_NV_CNT_HASH, DST_OFF_NV_CTOR_HASH, DST_OFF_NV_DTOR1_HASH,
    SJ_NVI_HASH,     DST_OFF_NETVAR_BASE_VTBL },
  { "net_string", 0x40u, DST_OFF_NV_VTBL_STRING, DST_OFF_NV_CN_STRING,
    DST_OFF_NV_CNT_STRING, DST_OFF_NV_CTOR_STRING, DST_OFF_NV_DTOR1_STRING,
    SJ_NVI_STRING,   DST_OFF_NV_VTBL_STRING },
  { "net_entity", 0x40u, DST_OFF_NV_VTBL_ENTITY, DST_OFF_NV_CN_ENTITY,
    DST_OFF_NV_CNT_ENTITY, DST_OFF_NV_CTOR_ENTITY, DST_OFF_NV_DTOR1_ENTITY,
    SJ_NVI_ENTITY,   DST_OFF_NETVAR_BASE_VTBL },
  { "net_tinybyte", 0x40u, DST_OFF_NV_VTBL_TINYBYTE, DST_OFF_DB_NV_TINYBYTE_CN,
    DST_OFF_NV_CNT_TINYBYTE, DST_OFF_NV_CTOR_TINYBYTE, DST_OFF_NV_DTOR1_TINYBYTE,
    SJ_NVI_ZERO_U8,  DST_OFF_NETVAR_BASE_VTBL },
  { "net_smallbyte", 0x40u, DST_OFF_NV_VTBL_SMALLBYTE, DST_OFF_DB_NV_SMBYTE_CN,
    DST_OFF_NV_CNT_SMALLBYTE, DST_OFF_NV_CTOR_SMALLBYTE, DST_OFF_NV_DTOR1_SMALLBYTE,
    SJ_NVI_ZERO_U8,  DST_OFF_NETVAR_BASE_VTBL },
  { "net_bytearray", 0x58u, DST_OFF_NV_VTBL_BYTEARRAY, DST_OFF_NV_CN_BYTEARRAY,
    DST_OFF_NV_CNT_BYTEARRAY, DST_OFF_NV_CTOR_BYTEARRAY, DST_OFF_NV_DTOR1_BYTEARRAY,
    SJ_NVI_ARRAY_U8, DST_OFF_NV_VTBL_BYTEARRAY },
  { "net_ushortarray", 0x58u, DST_OFF_NV_VTBL_USHORTARRAY, DST_OFF_NV_CN_USHORTARRAY,
    DST_OFF_NV_CNT_USHORTARRAY, DST_OFF_NV_CTOR_USHORTARRAY, DST_OFF_NV_DTOR1_USHORTARRAY,
    SJ_NVI_ARRAY_U16, DST_OFF_NV_VTBL_USHORTARRAY },
  { "net_smallbytearray", 0x58u, DST_OFF_NV_VTBL_SMALLBYTEARRAY, DST_OFF_NV_CN_SMALLBYTEARRAY,
    DST_OFF_NV_CNT_SMALLBYTEARRAY, DST_OFF_NV_CTOR_SMALLBYTEARRAY, DST_OFF_NV_DTOR1_SMALLBYTEARRAY,
    SJ_NVI_ARRAY_U8, (DST_OFF_NV_VTBL_SMALLBYTEARRAY - 0x60UL) }
};

static inline void sj_nv_build_dtor1_sig(const SjNvCtorSpec *sp, uint8_t out_sig[11])
{
  int32_t disp32 = (int32_t)((intptr_t)sp->dtor1_vtbl_rva - (intptr_t)(sp->dtor1_rva + 11UL));
  out_sig[0] = 0xf3; out_sig[1] = 0x0f; out_sig[2] = 0x1e; out_sig[3] = 0xfa;
  out_sig[4] = 0x48; out_sig[5] = 0x8d; out_sig[6] = 0x05;
  memcpy(out_sig + 7, &disp32, sizeof(disp32));
}

static SjSlabPool g_slab_nv64;
static SjSlabPool g_slab_nv96;
static int g_slab_nv_active = 0;

/* Opt 71D: All 15 cNetVar dtor0 vtable hooks (slab + active declared near dtor0_13). */
static const uintptr_t k_nv_dtor0_rvas[SJ_NV_NUM_TYPES] = {
  DST_OFF_NV_DTOR0_FLOAT,
  DST_OFF_NV_DTOR0_BYTE,
  DST_OFF_NV_DTOR0_SHORTINT,
  DST_OFF_NV_DTOR0_USHORTINT,
  DST_OFF_NV_DTOR0_INT,
  DST_OFF_NV_DTOR0_UINT,
  DST_OFF_NV_DTOR0_BOOL,
  DST_OFF_NV_DTOR0_HASH,
  DST_OFF_NV_DTOR0_STRING,
  DST_OFF_NV_DTOR0_ENTITY,
  DST_OFF_NV_DTOR0_TINYBYTE,
  DST_OFF_NV_DTOR0_SMALLBYTE,
  DST_OFF_NV_DTOR0_BYTEARRAY,
  DST_OFF_NV_DTOR0_USHORTARRAY,
  DST_OFF_NV_DTOR0_SMALLBYTEARRAY
};

static nv_dtor0_fn g_orig_nv_dtor0_evstr[SJ_NV_NUM_TYPES];

static void sj_nv_dtor0_evstr_common(void *nv, int idx)
{
  if (g_slab_nv_evstr_active)
    (void)sj_nv_evstr_free_if_slab_r28((uint8_t *)nv, &g_slab_nv_evstr64);
  if (g_orig_nv_dtor0_evstr[idx])
    g_orig_nv_dtor0_evstr[idx](nv);
}

#define DEFINE_NV_DTOR0_EVSTR(idx) \
  static void sj_nv_dtor0_evstr_##idx(void *nv) { sj_nv_dtor0_evstr_common(nv, idx); }
DEFINE_NV_DTOR0_EVSTR(0)  DEFINE_NV_DTOR0_EVSTR(1)  DEFINE_NV_DTOR0_EVSTR(2)
DEFINE_NV_DTOR0_EVSTR(3)  DEFINE_NV_DTOR0_EVSTR(4)  DEFINE_NV_DTOR0_EVSTR(5)
DEFINE_NV_DTOR0_EVSTR(6)  DEFINE_NV_DTOR0_EVSTR(7)  DEFINE_NV_DTOR0_EVSTR(8)
DEFINE_NV_DTOR0_EVSTR(9)  DEFINE_NV_DTOR0_EVSTR(10) DEFINE_NV_DTOR0_EVSTR(11)
DEFINE_NV_DTOR0_EVSTR(12) DEFINE_NV_DTOR0_EVSTR(13) DEFINE_NV_DTOR0_EVSTR(14)
#undef DEFINE_NV_DTOR0_EVSTR

static nv_dtor0_fn const k_nv_dtor0_evstr_hooks[SJ_NV_NUM_TYPES] = {
  sj_nv_dtor0_evstr_0,  sj_nv_dtor0_evstr_1,  sj_nv_dtor0_evstr_2,
  sj_nv_dtor0_evstr_3,  sj_nv_dtor0_evstr_4,  sj_nv_dtor0_evstr_5,
  sj_nv_dtor0_evstr_6,  sj_nv_dtor0_evstr_7,  sj_nv_dtor0_evstr_8,
  sj_nv_dtor0_evstr_9,  sj_nv_dtor0_evstr_10, sj_nv_dtor0_evstr_11,
  sj_nv_dtor0_evstr_12, sj_nv_dtor0_evstr_13, sj_nv_dtor0_evstr_14
};

static void sj_nv_free_storage(uint8_t *nv)
{
  typedef void (*op_del_fn)(void *p);
  if (g_slab_nv_active) {
    if (sj_slab_free(&g_slab_nv64, nv))
      return;
    if (sj_slab_free(&g_slab_nv96, nv))
      return;
  }
  ((op_del_fn)(g_opt_pie + DST_OFF_OP_DELETE))(nv);
}

static inline void sj_nv_destroy_evstr_lin(uint8_t *nv)
{
  typedef void (*op_del_fn)(void *p);
  if (!g_slab_nv_evstr_active || !sj_nv_evstr_free_if_slab_r28(nv, &g_slab_nv_evstr64)) {
    SjGccSsoStr *evs = SJ_ABI_PTR(SjGccSsoStr, nv, SJ_NETVAR_OFF_EVENT_STR);
    if (evs->data != evs->u.local_buf)
      ((op_del_fn)(g_opt_pie + DST_OFF_OP_DELETE))(evs->data);
  }
}

static void sj_nv_dtor1_simple(void *nv_ptr)
{
  uint8_t *nv = (uint8_t *)nv_ptr;
  SJ_ABI_WR(uintptr_t, nv, SJ_L20A_NV_OFF_VTBL, g_opt_pie + DST_OFF_NETVAR_BASE_VTBL);
  sj_nv_destroy_evstr_lin(nv);
  sj_nv_free_storage(nv);
}

static void sj_nv_dtor1_string(void *nv_ptr)
{
  typedef void (*rakstr_dtor_fn)(void *rs);
  uint8_t *nv = (uint8_t *)nv_ptr;
  SJ_ABI_WR(uintptr_t, nv, SJ_L20A_NV_OFF_VTBL, g_opt_pie + DST_OFF_NV_VTBL_STRING);
  ((rakstr_dtor_fn)(g_opt_pie + DST_OFF_RAKSTR_DTOR))(SJ_ABI_PTR(uint8_t, nv, SJ_NETVAR_OFF_VAL));
  SJ_ABI_WR(uintptr_t, nv, SJ_L20A_NV_OFF_VTBL, g_opt_pie + DST_OFF_NETVAR_BASE_VTBL);
  sj_nv_destroy_evstr_lin(nv);
  sj_nv_free_storage(nv);
}

static void sj_nv_dtor1_array(void *nv_ptr)
{
  uint8_t *nv = (uint8_t *)nv_ptr;
  void *buf = sj_abi_rd_ptr(nv, SJ_NETVAR_OFF_USHORTARRAY_BEGIN);
  if (buf)
    sj_nv_u16vec_free_buf(buf);
  SJ_ABI_WR(uintptr_t, nv, SJ_L20A_NV_OFF_VTBL, g_opt_pie + DST_OFF_NETVAR_BASE_VTBL);
  sj_nv_destroy_evstr_lin(nv);
  sj_nv_free_storage(nv);
}

#ifndef STARVEJIT_OPT_UNIT_TEST
typedef int (*nv_lua_ctor_fn)(lua_State *L);
static nv_lua_ctor_fn g_orig_nv_lua_ctor[SJ_NV_NUM_TYPES];
static lua_State *g_nv_mt_L = NULL;
static global_State *g_nv_mt_g = NULL;
static int g_nv_mt_refs[SJ_NV_NUM_TYPES];

static int sj_nv_get_mt_ref(lua_State *L, int idx, uintptr_t cn_rva)
{
  int i;
  if (g_opt_nv_spawn_r27 ? (G(L) != g_nv_mt_g) : (L != g_nv_mt_L)) {
    g_nv_mt_L = L;
    g_nv_mt_g = G(L);
    for (i = 0; i < SJ_NV_NUM_TYPES; i++)
      g_nv_mt_refs[i] = LUA_NOREF;
  }
  if (g_nv_mt_refs[idx] == LUA_NOREF) {
    const char *cn = *(const char *const *)(g_opt_pie + cn_rva);
    if (!cn) return LUA_NOREF;
    lua_getfield(L, LUA_REGISTRYINDEX, cn);
    if (lua_isnil(L, -1)) {
      lua_pop(L, 1);
      return LUA_NOREF;
    }
    g_nv_mt_refs[idx] = luaL_ref(L, LUA_REGISTRYINDEX);
  }
  return g_nv_mt_refs[idx];
}

static inline void sj_nv_init_subtype_lin(uint8_t *nv, const SjNvCtorSpec *sp)
{
  typedef void (*rakstr_ctor_fn)(void *rs);
  SJ_ABI_WR(uintptr_t, nv, SJ_L20A_NV_OFF_VTBL, g_opt_pie + sp->vtbl_rva);
  switch (sp->init_kind) {
  case SJ_NVI_ZERO_U8:  SJ_ABI_WR(uint8_t,  nv, SJ_NETVAR_OFF_VAL, 0u); break;
  case SJ_NVI_ZERO_U16: SJ_ABI_WR(uint16_t, nv, SJ_NETVAR_OFF_VAL, 0u); break;
  case SJ_NVI_ZERO_U32: SJ_ABI_WR(uint32_t, nv, SJ_NETVAR_OFF_VAL, 0u); break;
  case SJ_NVI_HASH: {
    SjDstHashedString *hs = SJ_ABI_PTR(SjDstHashedString, nv, SJ_NETVAR_OFF_VAL);
    hs->hash = 0u;
    hs->pad04 = 0u;
    hs->str = (const char *)sj_abi_rd_ptr((const void *)(g_opt_pie + DST_OFF_DB_EMPTY_STR_PTR), 0u);
    break;
  }
  case SJ_NVI_STRING:
    ((rakstr_ctor_fn)(g_opt_pie + DST_OFF_RAKSTR_CTOR))(SJ_ABI_PTR(uint8_t, nv, SJ_NETVAR_OFF_VAL));
    break;
  case SJ_NVI_ENTITY:
    SJ_ABI_WR(uint64_t, nv, SJ_NETVAR_OFF_VAL, UINT64_MAX);
    break;
  case SJ_NVI_ARRAY_U8:
    SJ_ABI_WR(uint8_t, nv, SJ_NETVAR_OFF_VAL, 0u);
    memset(SJ_ABI_PTR(SjGccVec, nv, SJ_NETVAR_OFF_USHORTARRAY_BEGIN), 0, sizeof(SjGccVec));
    break;
  case SJ_NVI_ARRAY_U16:
    SJ_ABI_WR(uint16_t, nv, SJ_NETVAR_OFF_VAL, 0u);
    memset(SJ_ABI_PTR(SjGccVec, nv, SJ_NETVAR_OFF_USHORTARRAY_BEGIN), 0, sizeof(SjGccVec));
    break;
  }
}

static inline void sj_nv_fill_luna_ud_lin(uint8_t *ud, void *nv, const SjNvCtorSpec *sp)
{
  SjLunaUserdata *lud = (SjLunaUserdata *)ud;
  uint32_t cnt = *(uint32_t *)(g_opt_pie + sp->cnt_rva) + 1u;
  lud->obj = nv;
  lud->class_tag = (const char *const *)(g_opt_pie + sp->cn_rva);
  lud->gc_collect = 1u;
  lud->alloc_seq = cnt;
  *(uint32_t *)(g_opt_pie + sp->cnt_rva) = cnt;
}

static int sj_nv_ctor_lua_fast(lua_State *L, int idx)
{
  typedef void *(*op_new_fn)(size_t sz);
  typedef void (*str_m_replace_fn)(void *str_obj, size_t pos, size_t len1,
                                   const char *s, size_t len2);
  const SjNvCtorSpec *sp = &k_nv_ctor_specs[idx];
  int mt_ref;
  int top;
  uint8_t *nv, *ud;

  /* Opt 61A-3: Zero-Lua-API TValue stack fast path on Cold Spawn / Tier-1 MJIT. */
  if (g_opt_spawn_r18 && g_orig_netvar_ctor && g_opt_spawn_c_direct) {
    TValue *base = L->base;
    top = (int)(L->top - base);
    if (top >= 3 && tvisnumber(&base[1]) && tvisstr(&base[2])) {
      double guid_d = numberVnum(&base[1]);
      if (guid_d >= 0.0 && guid_d <= 4294967295.0) {
        GCstr *ns = strV(&base[2]);
        const char *name = strdata(ns);
        size_t nlen = (size_t)ns->len;
        const char *ev = NULL;
        size_t evlen = 0;
        uint32_t guid = (uint32_t)(int64_t)guid_d;
        void *em;
        uint8_t *ent = NULL;

        if (top >= 4 && tvisstr(&base[3])) {
          GCstr *es = strV(&base[3]);
          ev = strdata(es);
          evlen = (size_t)es->len;
        }
        mt_ref = ((g_opt_nv_spawn_r27 ? (G(L) == g_nv_mt_g) : (L == g_nv_mt_L)) &&
                  g_nv_mt_refs[idx] != LUA_NOREF)
            ? g_nv_mt_refs[idx]
            : sj_nv_get_mt_ref(L, idx, sp->cn_rva);
        if (mt_ref == LUA_NOREF)
          return g_orig_nv_lua_ctor[idx](L);

        nv = NULL;
        if (g_slab_nv_active)
          nv = (uint8_t *)sj_slab_alloc(sp->obj_size <= 0x40u ? &g_slab_nv64 : &g_slab_nv96);
        if (!nv) {
          nv = (uint8_t *)((op_new_fn)(g_opt_pie + DST_OFF_OP_NEW))(sp->obj_size);
          if (!nv)
            return luaL_error(L, "out of memory");
        }

        sj_nv_init_base_lin(nv);

        em = sj_nm_to_entity_mgr_lin(*(uint8_t **)(g_opt_pie + DST_OFF_NM_GLOBAL_PTR));
        if (em)
          ent = (uint8_t *)sj_get_entity_by_guid(em, guid);
        if (ent) {
          uint32_t h = g_opt_nv_lua_set_fast
              ? sj_nv_hash_gcstr_fast(ns)
              : (g_opt_nv_direct_v2
                  ? sj_nv_hash_cached(g_nv_hash_cache, name, nlen)
                  : sj_string_hash_fast_len(name, nlen));
#if SJ_DST_CONTRACT_LINUX_REG_NV_RETURNS_BOOL
          {
            uint8_t reg_ok = (g_opt_netvar_fast_reg && g_orig_ent_register_nv)
                ? sj_ent_register_nv_fast(ent, h, nv)
                : ((ent_reg_nv_fn)(g_opt_pie + DST_OFF_ENT_REGISTER_NV))(ent, h, nv);
            if (!reg_ok)
              sj_nv_log_dup_768513(L, ent, name);
          }
#else
          if (g_opt_netvar_fast_reg && g_orig_ent_register_nv)
            sj_ent_register_nv_fast(ent, h, nv);
          else
            ((ent_reg_nv_fn)(g_opt_pie + DST_OFF_ENT_REGISTER_NV))(ent, h, nv);
#endif
          if (sj_abi_rd_ptr(ent, SJ_ENT_OFF_NET_COMP) != NULL)
            sj_abi_wr_ptr(nv, SJ_NETVAR_OFF_OWNER_ENT, ent);
        }
        if (ev && evlen > 0) {
          SjGccSsoStr *evs = SJ_ABI_PTR(SjGccSsoStr, nv, SJ_NETVAR_OFF_EVENT_STR);
          if (evlen <= 15u) {
            memcpy(evs->u.local_buf, ev, evlen + 1u);
            evs->len = evlen;
          } else if (!(g_opt_nv_evstr_slab_r28 && g_slab_nv_evstr_active && evlen <= 63u &&
                       sj_nv_evstr_write_long_r28(nv, &g_slab_nv_evstr64, ev, evlen))) {
            ((str_m_replace_fn)(g_opt_pie + DST_OFF_STR_M_REPLACE))(
                evs, 0u, 0u, ev, evlen);
          }
        }
        goto nv_init_subtype;
      }
    }
  }

  top = lua_gettop(L);

  /* Validate args BEFORE any mutation so error fallback is untouched. */
  if (top < 3 ||
      (lua_type(L, 2) != LUA_TNUMBER && !lua_isnumber(L, 2)) ||
      lua_type(L, 3) != LUA_TSTRING)
    return g_orig_nv_lua_ctor[idx](L);

  mt_ref = sj_nv_get_mt_ref(L, idx, sp->cn_rva);
  if (mt_ref == LUA_NOREF)
    return g_orig_nv_lua_ctor[idx](L);

  nv = NULL;
  if (g_slab_nv_active) {
    nv = (uint8_t *)sj_slab_alloc(sp->obj_size <= 0x40u ? &g_slab_nv64 : &g_slab_nv96);
  }
  if (!nv) {
    nv = (uint8_t *)((op_new_fn)(g_opt_pie + DST_OFF_OP_NEW))(sp->obj_size);
    if (!nv)
      return luaL_error(L, "out of memory");
  }

  /* Opt 50C: Read args at indices 2..4 directly with ZERO lua_remove(L, 1)!
     Only call lua_remove(L, 1) if falling back to stock DST_OFF_NETVAR_CTOR. */
  if (g_orig_netvar_ctor && g_opt_spawn_c_direct) {
    sj_netvar_ctor_impl(nv, L, 2, top, 1);
  } else {
    lua_remove(L, 1);
    if (g_orig_netvar_ctor)
      sj_netvar_ctor_hook(nv, L);
    else
      ((netvar_ctor_fn)(g_opt_pie + DST_OFF_NETVAR_CTOR))(nv, L);
  }

nv_init_subtype:
  /* Subtype vtable + payload initialization (exact match to 0x195f30..0x196ca0). */
  sj_nv_init_subtype_lin(nv, sp);

  /* Construct 24B Luna userdata with O(1) cached metatable ref. */
#ifdef STARVEJIT_HAS_UDATA_HELPERS
  ud = (uint8_t *)starvejit_newuserdata_mt_push(L, sizeof(SjLunaUserdata), mt_ref);
  if (ud) {
    sj_nv_fill_luna_ud_lin(ud, nv, sp);
    return 1;
  }
#endif
  ud = (uint8_t *)lua_newuserdata(L, sizeof(SjLunaUserdata));
  sj_nv_fill_luna_ud_lin(ud, nv, sp);
  lua_rawgeti(L, LUA_REGISTRYINDEX, mt_ref);
  lua_setmetatable(L, -2);
  return 1;
}

#if defined(STARVEJIT_HAS_DIRECT_CFUNC_R12) && defined(STARVEJIT_HAS_UDATA_HELPERS)
/* Opt 53C: Direct-Bridge SJ_DRET_UDATA leaf for ALL 15 net_* constructors!
   Zero Lua C-API calls, zero lj_gc_check, zero rollback on failure (allocates
   nv, rbnode, and GCudata* BEFORE mutating ent->mNetVars). */
static void *sj_dir_nv_ctor_common(lua_State *L, double guid_d,
                                   const char *name, const char *ev, int idx)
{
  typedef void *(*op_new_fn)(size_t sz);
  typedef void (*op_del_fn)(void *p);
  typedef void (*str_m_replace_fn)(void *str_obj, size_t pos, size_t len1,
                                   const char *s, size_t len2);

  const SjNvCtorSpec *sp = &k_nv_ctor_specs[idx];
  int mt_ref;
  uint32_t guid, h = 0u;
  void *em;
  uint8_t *ent = NULL, *nv = NULL, *rbnode = NULL, *ud_pay = NULL;
  void *rb_parent = NULL, *ud_gc = NULL;
  int ins_left = 1, dup = 0;

  if (!L || !name || !g_opt_nv_direct_v2 || !g_slab_nv_active)
    return NULL;
  if ((g_opt_nv_spawn_r27 ? (G(L) != g_nv_mt_g) : (L != g_nv_mt_L)) ||
      g_nv_mt_refs[idx] == LUA_NOREF)
    return NULL;
  mt_ref = g_nv_mt_refs[idx];

  /* Validate guid as non-negative uint32 range. */
  if (!(guid_d >= 0.0 && guid_d <= 4294967295.0))
    return NULL;
  guid = (uint32_t)(int64_t)guid_d;

  /* Look up entity and verify non-duplicate hash BEFORE allocating anything. */
  em = sj_nm_to_entity_mgr_lin(*(uint8_t **)(g_opt_pie + DST_OFF_NM_GLOBAL_PTR));
  if (em) {
    if (g_opt_nv_evstr_slab_r28 && g_opt_netvar_slab_db && g_opt_ent_dtor_hooked &&
        em == g_guid_mru_mgr && guid == g_guid_mru_guid && g_guid_mru_ent &&
        SJ_ABI_RD(uint32_t, g_guid_mru_ent, SJ_ENT_OFF_GUID) == guid) {
      ent = (uint8_t *)g_guid_mru_ent;
    } else {
      ent = (uint8_t *)sj_get_entity_by_guid(em, guid);
    }
  }
  if (ent) {
    if (g_opt_opt75a_r34) {
      h = sj_gcstr_strdata_hash_r34(name);
    } else if (g_opt_spawn_r18) {
      h = sj_cstr_hash_cached(g_cstr_hash_cache, name);
    } else {
      size_t nlen = strlen(name);
      h = sj_nv_hash_cached(g_nv_hash_cache, name, nlen);
    }
    rb_parent = sj_rbtree_find_insert_pos(
        SJ_ABI_PTR(uint8_t, ent, SJ_ENT_OFF_NETVARS_TREE), h, &ins_left, &dup);
    if (dup)
      return NULL; /* Fall back cleanly to duplicate warning path. */
  }

  /* Allocate nv, rbnode (if ent), and GCudata* BEFORE mutating ent->mNetVars. */
  nv = (uint8_t *)sj_slab_alloc(sp->obj_size <= 0x40u ? &g_slab_nv64 : &g_slab_nv96);
  if (!nv)
    return NULL;

  if (ent) {
    if (g_slab_rbnode_active)
      rbnode = (uint8_t *)sj_slab_alloc(&g_slab_rbnode);
    if (!rbnode)
      rbnode = (uint8_t *)((op_new_fn)(g_opt_pie + DST_OFF_OP_NEW))(SJ_L20A_NV_RBNODE_ALLOC_SIZE);
    if (!rbnode) {
      sj_nv_free_storage(nv);
      return NULL;
    }
  }

  ud_gc = starvejit_newuserdata_mt_nothrow(L, sizeof(SjLunaUserdata), mt_ref, (void **)&ud_pay);
  if (!ud_gc || !ud_pay) {
    if (rbnode) {
      if (!g_slab_rbnode_active || !sj_slab_free(&g_slab_rbnode, rbnode))
        ((op_del_fn)(g_opt_pie + DST_OFF_OP_DELETE))(rbnode);
    }
    sj_nv_free_storage(nv);
    return NULL;
  }

  /* From here onward, initialization is 100% infallible! */
  sj_nv_init_base_lin(nv);

  if (ent) {
    SjGccRbTreeHeader *tree = SJ_ABI_PTR(SjGccRbTreeHeader, ent, SJ_ENT_OFF_NETVARS_TREE);
    SJ_ABI_WR(uint32_t, rbnode, SJ_L20A_NV_RBNODE_OFF_KEY, h);
    sj_abi_wr_ptr(rbnode, SJ_L20A_NV_RBNODE_OFF_VAL, nv);
    sj_rbtree_insert_and_rebalance(ins_left ? 1 : 0, rbnode, rb_parent, tree);
    tree->node_count += 1u;
    if (!g_opt_nv_spawn_r27 || SJ_ABI_RD(uint8_t, ent, SJ_L20A_ENT_LIN_OFF_PRISTINE) != 0u) {
      SjEntNetCache *c = sj_ent_cache_get(ent, 0);
      if (c) sj_ent_cache_on_register_nv(c);
    }
    if (sj_abi_rd_ptr(ent, SJ_ENT_OFF_NET_COMP) != NULL)
      sj_abi_wr_ptr(nv, SJ_NETVAR_OFF_OWNER_ENT, ent);
  }

  if (ev && ev[0] != '\0') {
    SjGccSsoStr *evs = SJ_ABI_PTR(SjGccSsoStr, nv, SJ_NETVAR_OFF_EVENT_STR);
    size_t evlen = g_opt_opt75a_r34
        ? (size_t)(((const GCstr *)ev - 1)->len)
        : (g_opt_nv_evstr_slab_r28
           ? sj_cstr_len_cached_r28(g_cstr_hash_cache, ev)
           : strlen(ev));
    if (evlen <= 15u) {
      memcpy(evs->u.local_buf, ev, evlen + 1u);
      evs->len = evlen;
    } else if (!(g_opt_nv_evstr_slab_r28 && g_slab_nv_evstr_active && evlen <= 63u &&
                 sj_nv_evstr_write_long_r28(nv, &g_slab_nv_evstr64, ev, evlen))) {
      ((str_m_replace_fn)(g_opt_pie + DST_OFF_STR_M_REPLACE))(
          evs, 0u, 0u, ev, evlen);
    }
  }

  sj_nv_init_subtype_lin(nv, sp);
  sj_nv_fill_luna_ud_lin(ud_pay, nv, sp);
  return ud_gc;
}

#define DEFINE_NV_DIR_CTOR(idx) \
  static void *sj_dir_nv_ctor_##idx(lua_State *L, double guid_d, \
                                    const char *name, const char *ev) { \
    return sj_dir_nv_ctor_common(L, guid_d, name, ev, idx); \
  }

DEFINE_NV_DIR_CTOR(0)
DEFINE_NV_DIR_CTOR(1)
DEFINE_NV_DIR_CTOR(2)
DEFINE_NV_DIR_CTOR(3)
DEFINE_NV_DIR_CTOR(4)
DEFINE_NV_DIR_CTOR(5)
DEFINE_NV_DIR_CTOR(6)
DEFINE_NV_DIR_CTOR(7)
DEFINE_NV_DIR_CTOR(8)
DEFINE_NV_DIR_CTOR(9)
DEFINE_NV_DIR_CTOR(10)
DEFINE_NV_DIR_CTOR(11)
DEFINE_NV_DIR_CTOR(12)
DEFINE_NV_DIR_CTOR(13)
DEFINE_NV_DIR_CTOR(14)
#undef DEFINE_NV_DIR_CTOR

static void *const k_nv_dir_ctors[SJ_NV_NUM_TYPES] = {
  (void *)sj_dir_nv_ctor_0,  (void *)sj_dir_nv_ctor_1,  (void *)sj_dir_nv_ctor_2,
  (void *)sj_dir_nv_ctor_3,  (void *)sj_dir_nv_ctor_4,  (void *)sj_dir_nv_ctor_5,
  (void *)sj_dir_nv_ctor_6,  (void *)sj_dir_nv_ctor_7,  (void *)sj_dir_nv_ctor_8,
  (void *)sj_dir_nv_ctor_9,  (void *)sj_dir_nv_ctor_10, (void *)sj_dir_nv_ctor_11,
  (void *)sj_dir_nv_ctor_12, (void *)sj_dir_nv_ctor_13, (void *)sj_dir_nv_ctor_14
};

static int g_direct_bridge_r12_u16arr_ok = 0;

static int sj_verify_r12_nv_direct(void)
{
  static const uint8_t endbr64[4] = { 0xf3, 0x0f, 0x1e, 0xfa };
  int i, count = 0;
  g_direct_bridge_r12_u16arr_ok = 0;

  if (g_slab_nv_active) {
    for (i = 0; i < SJ_NV_NUM_TYPES; i++) {
      if (g_orig_nv_lua_ctor[i] != NULL)
        count++;
    }
  }

#ifdef STARVEJIT_HAS_R12_TABLE_HELPERS
  if (g_opt_netvar_on && g_opt_fast_addnet) {
    const char *cn = *(const char *const *)(g_opt_pie + DST_OFF_NV_CN_USHORTARRAY);
    const SjLunaRegSysV *set_reg =
        (const SjLunaRegSysV *)(g_opt_pie + DST_OFF_DB_NV_USHORTARR_SET_REG);
    const SjLunaRegSysV *sl_reg =
        (const SjLunaRegSysV *)(g_opt_pie + DST_OFF_DB_NV_USHORTARR_SL_REG);
    if (opt_verify_bytes(DST_OFF_DB_NV_USHORTARR_THUNK, endbr64, 4, "nv_u16arr_thunk") &&
        cn && strcmp(cn, "net_ushortarray") == 0 &&
        set_reg->name && strcmp(set_reg->name, "set") == 0 &&
        set_reg->mfunc_ptr_or_voff == 0x41UL && set_reg->mfunc_this_adj == 0 &&
        sl_reg->name && strcmp(sl_reg->name, "set_local") == 0 &&
        sl_reg->mfunc_ptr_or_voff == 0x39UL && sl_reg->mfunc_this_adj == 0) {
      g_direct_bridge_r12_u16arr_ok = 1;
      count += 2;
    }
  }
#endif

  return count;
}

static int sj_register_r12_nv_direct(struct lua_State *L)
{
  int i, reg_ok = 0;
  if (!L || !g_opt_pie)
    return 0;

  if (g_slab_nv_active) {
    for (i = 0; i < SJ_NV_NUM_TYPES; i++) {
      SJDirectCFuncDesc d;
      if (g_orig_nv_lua_ctor[i] == NULL)
        continue;
      memset(&d, 0, sizeof(d));
      d.lua_cfunc = (lua_CFunction)(g_opt_pie + k_nv_ctor_specs[i].ctor_rva);
      d.match_uv0_lud = 0;
      d.native_fn = k_nv_dir_ctors[i];
      d.nlua_args = 4;
      d.min_lua_args = 3;
      d.nnative_args = 4;
      d.arg_kinds[0] = SJ_DARG_LUA_STATE;   d.arg_lua_pos[0] = 0;
      d.arg_kinds[1] = SJ_DARG_NUM;         d.arg_lua_pos[1] = 2;
      d.arg_kinds[2] = SJ_DARG_STR_PTR;     d.arg_lua_pos[2] = 3;
      d.arg_kinds[3] = SJ_DARG_OPT_STR_PTR; d.arg_lua_pos[3] = 4;
      d.ret_kind = SJ_DRET_UDATA;
      d.flags = 0;
      if (starvejit_register_direct_cfunc(L, &d) == 0)
        reg_ok++;
    }
  }

#ifdef STARVEJIT_HAS_R12_TABLE_HELPERS
  if (g_direct_bridge_r12_u16arr_ok) {
    SJDirectCFuncDesc d;
    memset(&d, 0, sizeof(d));
    d.lua_cfunc = (lua_CFunction)(g_opt_pie + DST_OFF_DB_NV_USHORTARR_THUNK);
    d.match_uv0_lud = 1;
    d.expected_uv0_lud = (void *)(g_opt_pie + DST_OFF_DB_NV_USHORTARR_SET_REG);
    d.native_fn = (void *)sj_dir_nv_ushortarray_set;
    d.nlua_args = 2;
    d.nnative_args = 2;
    d.arg_kinds[0] = SJ_DARG_SELF_THIS;
    d.arg_kinds[1] = SJ_DARG_TAB_PTR;
    d.ret_kind = SJ_DRET_VOID;
    d.flags = 0;
    d.ud_mt_name = "net_ushortarray";
    d.min_ud_len = 24u;
    d.tag_ofs = 8u;
    d.this_ofs = 0u;
    d.expected_tag = (void *)(g_opt_pie + DST_OFF_NV_CN_USHORTARRAY);
    if (starvejit_register_direct_cfunc(L, &d) == 0)
      reg_ok++;

    d.expected_uv0_lud = (void *)(g_opt_pie + DST_OFF_DB_NV_USHORTARR_SL_REG);
    d.native_fn = (void *)sj_dir_nv_ushortarray_set_local;
    if (starvejit_register_direct_cfunc(L, &d) == 0)
      reg_ok++;
  }
#endif

  return reg_ok;
}
#endif /* STARVEJIT_HAS_DIRECT_CFUNC_R12 && STARVEJIT_HAS_UDATA_HELPERS */

#define DEFINE_NV_LUA_CTOR(idx) \
  static int sj_nv_lua_ctor_##idx(lua_State *L) { return sj_nv_ctor_lua_fast(L, idx); }

DEFINE_NV_LUA_CTOR(0)
DEFINE_NV_LUA_CTOR(1)
DEFINE_NV_LUA_CTOR(2)
DEFINE_NV_LUA_CTOR(3)
DEFINE_NV_LUA_CTOR(4)
DEFINE_NV_LUA_CTOR(5)
DEFINE_NV_LUA_CTOR(6)
DEFINE_NV_LUA_CTOR(7)
DEFINE_NV_LUA_CTOR(8)
DEFINE_NV_LUA_CTOR(9)
DEFINE_NV_LUA_CTOR(10)
DEFINE_NV_LUA_CTOR(11)
DEFINE_NV_LUA_CTOR(12)
DEFINE_NV_LUA_CTOR(13)
DEFINE_NV_LUA_CTOR(14)
#undef DEFINE_NV_LUA_CTOR

static nv_lua_ctor_fn const k_nv_lua_ctor_hooks[SJ_NV_NUM_TYPES] = {
  sj_nv_lua_ctor_0,  sj_nv_lua_ctor_1,  sj_nv_lua_ctor_2,  sj_nv_lua_ctor_3,
  sj_nv_lua_ctor_4,  sj_nv_lua_ctor_5,  sj_nv_lua_ctor_6,  sj_nv_lua_ctor_7,
  sj_nv_lua_ctor_8,  sj_nv_lua_ctor_9,  sj_nv_lua_ctor_10, sj_nv_lua_ctor_11,
  sj_nv_lua_ctor_12, sj_nv_lua_ctor_13, sj_nv_lua_ctor_14
};
#endif /* !STARVEJIT_OPT_UNIT_TEST */

static int install_opt_netvar_slab_db(int ok_netvar)
{
  static const uint8_t p_rb_erase[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x48,0x85,0xf6,0x74,0x37,0x55,0x48,0x89,0xfd,0x53,0x48,0x89
  };
  static const uint8_t p_isvis[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x54,0x49,0x89,0xfc,0x55,0x48,0x89,0xf5,0x48,0x83,0xec
  };
  static const uint8_t p_isvis_in[16] = { SJ_LIN_SIG_NETCOMP_IS_VIS_INNER };
  static const uint8_t p_asnet_null[7] = {
    0xf3,0x0f,0x1e,0xfa, 0x31,0xc0,0xc3
  };
  static const uint8_t p_asnet_this[8] = {
    0xf3,0x0f,0x1e,0xfa, 0x48,0x89,0xf8,0xc3
  };
  static const uint8_t p_tagcopy[8] = {
    0xf3,0x0f,0x1e,0xfa, 0x48,0x89,0xf8,0x48
  };
  static const uint8_t p_rak_ctor[8] = { SJ_LIN_SIG_RAKSTR_CTOR };
  static const uint8_t p_rak_dtor[8] = {
    0xf3,0x0f,0x1e,0xfa, 0xe9,0x47,0xff,0xff
  };
  int any_ok = 0;

  /* 39A-1: Enable 1-entry GUID MRU (invalidated in ~cEntity, FlushPending, Clear, ~EM). */
  if (ensure_em_dtor_hooked() && ensure_em_clear_hooked() && ensure_em_flush_hooked()) {
    g_opt_netvar_slab_db = 1;
    any_ok = 1;
  }

  /* 39A-2: Lock-free slab for mNetVars RB-tree nodes (0x30B), hooked ONLY if
     0x1accc0 (_M_erase, sole caller ~cEntity 0x1ad2d1) installs cleanly. */
  if (g_opt_netvar_fast_reg &&
      opt_install_dropin(DST_OFF_RBTREE_MNETVARS_ERASE, p_rb_erase, sizeof(p_rb_erase),
                         (void *)sj_rbtree_mnetvars_erase_hook, "rbtree_mnetvars_erase")) {
    sj_slab_init(&g_slab_rbnode, 0x30u, g_opt_nv_slab_32k ? 32768u : 4096u);
    g_slab_rbnode_active = 1;
    any_ok = 1;
  }

  /* 39A-3: Lock-free slabs for cNetVar (0x40B & 0x60B) + cached 15 net_* MT refs.
     Verify ALL 15 deleting dtors before installing ANY of them! */
  if (opt_verify_bytes(DST_OFF_RAKSTR_CTOR, p_rak_ctor, sizeof(p_rak_ctor), "rakstr_ctor") &&
      opt_verify_bytes(DST_OFF_RAKSTR_DTOR, p_rak_dtor, sizeof(p_rak_dtor), "rakstr_dtor")) {
    int i, all_dtor_verified = 1;
    for (i = 0; i < SJ_NV_NUM_TYPES; i++) {
      uint8_t dtor1_sig[11];
      sj_nv_build_dtor1_sig(&k_nv_ctor_specs[i], dtor1_sig);
      if (!opt_verify_bytes(k_nv_ctor_specs[i].dtor1_rva,
                            dtor1_sig,
                            sizeof(dtor1_sig),
                            k_nv_ctor_specs[i].name)) {
        all_dtor_verified = 0;
        break;
      }
    }
    if (all_dtor_verified) {
      int all_dtor_ok = 1;
      for (i = 0; i < SJ_NV_NUM_TYPES; i++) {
        uint8_t dtor1_sig[11];
        void *hook = (void *)sj_nv_dtor1_simple;
        sj_nv_build_dtor1_sig(&k_nv_ctor_specs[i], dtor1_sig);
        if (k_nv_ctor_specs[i].init_kind == SJ_NVI_STRING)
          hook = (void *)sj_nv_dtor1_string;
        else if (k_nv_ctor_specs[i].init_kind == SJ_NVI_ARRAY_U8 ||
                 k_nv_ctor_specs[i].init_kind == SJ_NVI_ARRAY_U16)
          hook = (void *)sj_nv_dtor1_array;
        if (!opt_install_dropin(k_nv_ctor_specs[i].dtor1_rva,
                                dtor1_sig,
                                sizeof(dtor1_sig),
                                hook, k_nv_ctor_specs[i].name)) {
          all_dtor_ok = 0;
          break;
        }
      }
      if (all_dtor_ok) {
        sj_slab_init(&g_slab_nv64, 0x40u, g_opt_nv_slab_32k ? 32768u : 4096u);
        sj_slab_init(&g_slab_nv96, 0x60u, g_opt_nv_slab_32k ? 4096u : 1024u);
        g_slab_nv_active = 1;
        any_ok = 1;
        /* Opt 53D: Activate 32B/64B backing slabs for net_ushortarray ONLY if
           dtor0, Deserialize, set, and set_local are all hooked so operator
           delete can never receive a slab-allocated buffer. */
        if (g_opt_nv_direct_v2 && ok_netvar) {
          void *o_d0 = NULL, *o_ds = NULL;
          if (opt_verify_vtable_slot(DST_OFF_NV_VTBL_USHORTARRAY + SJ_L20A_NV_VTBL_OFF_DTOR0,
                                     DST_OFF_NV_DTOR0_USHORTARRAY, "nv_u16_dtor0") &&
              opt_verify_vtable_slot(DST_OFF_NV_VTBL_USHORTARRAY + SJ_L20A_NV_VTBL_OFF_DESER,
                                     DST_OFF_NV_DESER_USHORTARRAY, "nv_u16_deser") &&
              opt_patch_vtable_slot(DST_OFF_NV_VTBL_USHORTARRAY + SJ_L20A_NV_VTBL_OFF_DTOR0,
                                    DST_OFF_NV_DTOR0_USHORTARRAY,
                                    (void *)sj_nv_dtor0_13_hook, &o_d0, "nv_u16_dtor0") &&
              opt_patch_vtable_slot(DST_OFF_NV_VTBL_USHORTARRAY + SJ_L20A_NV_VTBL_OFF_DESER,
                                    DST_OFF_NV_DESER_USHORTARRAY,
                                    (void *)sj_nv_deser_13_hook, &o_ds, "nv_u16_deser")) {
            g_orig_nv_dtor0_13 = (nv_dtor0_fn)o_d0;
            g_orig_nv_deser_13 = (nv_deser_fn)o_ds;
            sj_slab_init(&g_slab_u16vec16, 32u, 4096u);
            sj_slab_init(&g_slab_u16vec32, 64u, 2048u);
            g_slab_u16vec_active = 1;
          }
        }
        /* Opt 71D: Activate 64B slab for 16..63B cNetVar::mEventName strings ONLY
           if ALL 15 cNetVar dtor0 vtable slots verify and patch cleanly! */
        if (g_opt_nv_evstr_slab_r28) {
          int all_d0_ver = 1;
          for (i = 0; i < SJ_NV_NUM_TYPES; i++) {
            if (i == 13 && g_orig_nv_dtor0_13 != NULL)
              continue; /* Already hooked by sj_nv_dtor0_13_hook (handles evstr too). */
            if (!opt_verify_vtable_slot(k_nv_ctor_specs[i].vtbl_rva + SJ_L20A_NV_VTBL_OFF_DTOR0,
                                        k_nv_dtor0_rvas[i], k_nv_ctor_specs[i].name)) {
              all_d0_ver = 0;
              break;
            }
          }
          if (all_d0_ver) {
            int all_d0_ok = 1;
            for (i = 0; i < SJ_NV_NUM_TYPES; i++) {
              void *o_d0 = NULL;
              if (i == 13 && g_orig_nv_dtor0_13 != NULL)
                continue;
              if (!opt_patch_vtable_slot(k_nv_ctor_specs[i].vtbl_rva + SJ_L20A_NV_VTBL_OFF_DTOR0,
                                         k_nv_dtor0_rvas[i],
                                         (void *)k_nv_dtor0_evstr_hooks[i],
                                         &o_d0, k_nv_ctor_specs[i].name)) {
                all_d0_ok = 0;
                break;
              }
              g_orig_nv_dtor0_evstr[i] = (nv_dtor0_fn)o_d0;
            }
            if (all_d0_ok) {
              sj_slab_init(&g_slab_nv_evstr64, 64u, 32768u);
              g_slab_nv_evstr_active = 1;
            }
          }
        }
      }
    }

#ifndef STARVEJIT_OPT_UNIT_TEST
    {
      /* All 15 net_* Lua ctors share the exact 12B prologue (7B stolen after endbr64). */
      static const uint8_t p_nv_lua_ctor[12] = {
        0xf3,0x0f,0x1e,0xfa, 0x41,0x54,0xbe,0x01,0x00,0x00,0x00, 0x55
      };
      int ctors_ok = 0;
      for (i = 0; i < SJ_NV_NUM_TYPES; i++) {
        void *o_fn = NULL;
        if (opt_install_callorig(k_nv_ctor_specs[i].ctor_rva, p_nv_lua_ctor, 7,
                                 (void *)k_nv_lua_ctor_hooks[i], &o_fn,
                                 k_nv_ctor_specs[i].name)) {
          g_orig_nv_lua_ctor[i] = (nv_lua_ctor_fn)o_fn;
          ctors_ok++;
        }
      }
      if (ctors_ok > 0)
        any_ok = 1;
    }
#endif
  }

  /* 39C: Fast Entity:SetPristine (0x1ab910) with inline RB-tree walk & AsNet skip. */
  if (ok_netvar &&
      opt_verify_bytes(DST_OFF_COMP_ASNET_NULL1, p_asnet_null, sizeof(p_asnet_null), "asnet_null1") &&
      opt_verify_bytes(DST_OFF_COMP_ASNET_NULL2, p_asnet_null, sizeof(p_asnet_null), "asnet_null2") &&
      opt_verify_bytes(DST_OFF_COMP_ASNET_THIS,  p_asnet_this, sizeof(p_asnet_this), "asnet_this") &&
      opt_verify_bytes(DST_OFF_SET_PRISTINE_TAGCOPY, p_tagcopy, sizeof(p_tagcopy), "setpristine_tagcopy")) {
    g_opt_set_pristine_fast = 1;
    any_ok = 1;
  }

  /* 39D: Fast cNetworkComponent::IsVisibleToClient (0xe51f0) bypassing FindClient. */
  if (opt_verify_bytes(DST_OFF_NETCOMP_IS_VIS_INNER, p_isvis_in, sizeof(p_isvis_in), "netcomp_isvis_inner") &&
      opt_install_dropin(DST_OFF_NETCOMP_IS_VIS_CLI, p_isvis, sizeof(p_isvis),
                         (void *)sj_netcomp_is_vis_cli_hook, "netcomp_isvis_cli")) {
    any_ok = 1;
  }

  return any_ok;
}

/* =========================================================================
** Opt 26: Per-Frame JIT Budget Reset (cSimulation::Update 0x1a3100) +
**         No-Op PushEvent Skip + No-Op OnEntityWake Skip
** ========================================================================= */

typedef uint8_t (*sim_update_fn)(void *sim, float dt, int force);
static sim_update_fn g_orig_sim_update = NULL;

static uint8_t sj_sim_update_hook(void *sim, float dt, int force)
{
  uint8_t ret;
  sj_cli_cmask_cache_reset_global();
#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_JIT_FRAME_BUDGET)
  if (sim != NULL) {
    lua_State *L = (lua_State *)sj_abi_rd_ptr(sim, SJ_SIM_OFF_LUA_STATE);
    if (L != NULL) {
      starvejit_jit_frame_reset(L);
    }
  }
#endif
  ret = g_orig_sim_update(sim, dt, force);
#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_JIT_FRAME_BUDGET) && defined(STARVEJIT_HAS_R32_BRIDGE_HELPERS)
  /* Opt 74E-3: Refill VM 64 KB slab pre-fault reserve during light/idle frames
     (< 8 ms, rate-limited every 30 frames + first idle warmup) so burst spawns
     never pay minor page-fault kernel cycles. Preserve cSimulation::Update's
     bool return value (caller at 0x59be4 tests %al; 0 shuts down the server). */
  if (ret && g_opt_prefault_idle_r33 && sim != NULL) {
    lua_State *L = (lua_State *)sj_abi_rd_ptr(sim, SJ_SIM_OFF_LUA_STATE);
    if (L != NULL) {
      g_prefault_frame_ctr_r33++;
      if (sj_idle_prefault_should_run_r33(
              g_opt_prefault_idle_r33,
              starvejit_frame_elapsed_ns(L),
              g_prefault_frame_ctr_r33,
              g_prefault_init_done_r33,
              8000000ULL,
              30u)) {
        (void)starvejit_prefault_reserve(L, 16u * 1024u * 1024u);
        g_prefault_frame_ctr_r33 = 0u;
        g_prefault_init_done_r33 = 1;
      }
    }
  }
#endif
  return ret;
}

static int ensure_sim_update_clock_hooked(void)
{
  /* 0x1a3100: endbr64; push rbp (1B); mov rbp, rsp (3B); push r15 (2B) -> 6B stolen */
  static const uint8_t p_sim_upd[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x55,0x48,0x89,0xe5,0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54
  };
  void *o_upd = NULL;

  if (g_sim_update_clock_hooked)
    return 1;
  if (opt_install_callorig(DST_OFF_SIM_UPDATE, p_sim_upd, 6,
                           (void *)sj_sim_update_hook, &o_upd,
                           "sim_update_jit_reset")) {
    g_orig_sim_update = (sim_update_fn)o_upd;
    g_sim_update_clock_hooked = 1;
    return 1;
  }
  return 0;
}

/* =========================================================================
** Opt 28: SetShape Skip btDbvt (with Lazy Fallback Guard) +
**         Bullet Solver m_numIterations=6 and native spawn handling
** ========================================================================= */

SJ_OPT_API int sj_bt_sanitize_solver_iters(int requested)
{
  if (requested <= 0) return 0; /* 0 = disabled (keep stock 10) */
  if (requested > 100) return 100;
  return requested;
}

/* Fallback guard if Opt 21A (bullet_narrow) is disabled while Opt 28A is enabled. */
static void sj_bt_cc_dbvt_guard_hook(void *algo, const void *body0Wrap,
                                     const void *body1Wrap,
                                     const void *dispatchInfo, void *resultOut)
{
  const uint8_t *s0 = (const uint8_t *)((const SjBtObjWrap *)body0Wrap)->shape;
  const uint8_t *s1 = (const uint8_t *)((const SjBtObjWrap *)body1Wrap)->shape;
  if (sj_bt_compound_needs_dbvt(s0))
    sj_bt_compound_ensure_dbvt((uint8_t *)(uintptr_t)s0);
  if (sj_bt_compound_needs_dbvt(s1))
    sj_bt_compound_ensure_dbvt((uint8_t *)(uintptr_t)s1);
  g_orig_bt_cc_process(algo, body0Wrap, body1Wrap, dispatchInfo, resultOut);
}

#ifndef STARVEJIT_OPT_UNIT_TEST
static void *sj_sim_spawn_prefab_hook(void *sim_ptr, const char *name)
{
  typedef uint8_t (*sim_call_lua_ret_fn)(void *sim, int nargs, int nres);
  typedef ptrdiff_t (*luaL_checkint_fn)(lua_State *L, int narg);
  uint8_t *sim = (uint8_t *)sim_ptr;
  lua_State *L;
  uint8_t ok;
  uint32_t guid;
  void *ent;

  if (!sim) return NULL;
  L = (lua_State *)sj_abi_rd_ptr(sim, SJ_SIM_OFF_LUA_STATE);
  if (!L) return NULL;

  lua_getfield(L, LUA_GLOBALSINDEX, "SpawnPrefabFromSim");
  lua_pushstring(L, name);
  ok = ((sim_call_lua_ret_fn)(g_opt_pie + DST_OFF_SIM_CALL_LUA))(sim, 1, 1);
  if (!ok)
    return NULL;

  if (lua_isnumber(L, -1))
    guid = (uint32_t)lua_tointeger(L, -1);
  else
    guid = (uint32_t)((luaL_checkint_fn)(g_opt_pie + DST_OFF_LUAL_CHECKINTEGER))(L, -1);
  lua_pop(L, 1);

  ent = sj_get_entity_by_guid(sj_abi_rd_ptr(sim, SJ_SIM_OFF_ENTITY_MGR), guid);
  if (ent) {
#ifdef STARVEJIT_HAS_DIRECT_CFUNC
    if (g_opt_addcomp_v2)
      sj_ent_post_spawn_fast((uint8_t *)ent);
    else
#endif
      ((ent_void_fn)(g_opt_pie + DST_OFF_ENT_POST_SPAWN_FN))(ent);
  }
  return ent;
}
#endif

static int install_opt_spawn_bullet(int ok_bullet_narrow, int bt_iters)
{
  /* 28A: 0x12a420: call 362de0; mov esi, 1; mov rdi, rax; mov r12, rax; call 3a0f50 */
  static const uint8_t p_dbvt_site[20] = { SJ_LIN_SIG_SETSHAPE_DBVT_SITE };
  static const uint8_t endbr64[4] = { 0xf3,0x0f,0x1e,0xfa };
  /* 28B: 0x366cc3: movabs rax, 0xa00000000; mov [rbx+0xa0], rax */
  static const uint8_t p_bt_iters[16] = {
    0x48,0xb8,0x00,0x00,0x00,0x00,0x0a,0x00,0x00,0x00,
    0x48,0x89,0x83,0xa0,0x00,0x00
  };
  int any_ok = 0;

  /* 28A: Skip btDbvt allocation on SetShape (protected by lazy ensure in bt_cc_process!) */
  if (opt_verify_bytes(DST_OFF_SETSHAPE_DBVT_SITE, p_dbvt_site, sizeof(p_dbvt_site), "setshape_dbvt") &&
      opt_verify_bytes(DST_OFF_BT_DBVT_CTOR, endbr64, 4, "bt_dbvt_ctor") &&
      opt_verify_bytes(DST_OFF_BT_DBVT_INSERT, endbr64, 4, "bt_dbvt_insert")) {
    int guard_ok = ok_bullet_narrow;
    if (!guard_ok) {
      void *o_proc = NULL;
      if (opt_patch_vtable_slot(DST_OFF_BT_CC_VTBL + SJ_L20A_BT_ALGO_VTBL_OFF_PROCESS,
                                DST_OFF_BT_CC_PROCESS,
                                (void *)sj_bt_cc_dbvt_guard_hook, &o_proc,
                                "bt_cc_dbvt_guard")) {
        g_orig_bt_cc_process = (bt_algo_process_fn)o_proc;
        guard_ok = 1;
      }
    }
    if (guard_ok &&
        opt_patch_code_byte(DST_OFF_SETSHAPE_DBVT_SITE + 6, 0x01, 0x00)) {
      g_opt_spawn_bullet_dbvt = 1;
      any_ok = 1;
    }
  }

  /* 28B: Bullet solver m_numIterations (default leaves the engine setting unchanged) */
  {
    int iters = sj_bt_sanitize_solver_iters(bt_iters);
    if (iters > 0 && iters != 10 &&
        opt_verify_bytes(DST_OFF_BT_SOLVER_ITERS_SITE, p_bt_iters, sizeof(p_bt_iters),
                         "bt_solver_iters")) {
      if (opt_patch_code_byte(DST_OFF_BT_SOLVER_ITERS_SITE + 6, 0x0a, (uint8_t)iters)) {
        g_opt_bt_iters = iters;
        any_ok = 1;
      }
    }
  }

  /* 28C: cSimulation::SpawnPrefabFromSim, preserving the live callback */
#ifndef STARVEJIT_OPT_UNIT_TEST
  {
    static const uint8_t p_spawn[16] = { SJ_LIN_SIG_SIM_SPAWN_PREFAB };
    if (opt_verify_bytes(DST_OFF_ENT_POST_SPAWN_FN, endbr64, 4, "ent_post_spawn") &&
        opt_install_dropin(DST_OFF_SIM_SPAWN_PREFAB, p_spawn, sizeof(p_spawn),
                           (void *)sj_sim_spawn_prefab_hook, "sim_spawn_prefab")) {
      any_ok = 1;
    }
  }
#endif

  return any_ok;
}

/* =========================================================================
** Opt 29: O(1) cNode::AddChild / RemoveChild Hash Index + ~cNode Cleanup
**
** In Build 765779, cNode::AddChild (0x9a970) and cNode::RemoveChild (0x9aaa0)
** linearly scan mChildren ([this+0x58..+0x60]) via 0x9a8b0 (4x-unrolled
** std::find) on every AddTransform and Remove(). With 1,000-5,000 entities
** attached to the root cSceneNode, SpawnPrefab hits O(N^2) in 0x9a8b0 (5.97%
** of pure SpawnPrefab CPU).
**
** For any cNode with >= SJ_CNODE_INDEX_THRESHOLD (32) children, maintain a
** self-healing open-addressing hash index (child -> index_in_mChildren) with
** O(1) duplicate check on AddChild and O(1) swap-with-back removal on
** RemoveChild (preserving exact memmove order for small nodes <32 and any
** node where prepend!=0 was ever used). ~cNode (0x99700) drops the index.
** ========================================================================= */

#ifndef STARVEJIT_OPT_UNIT_TEST
#define SJ_CNODE_INDEX_THRESHOLD 32u

typedef struct SjNodeChildSlot {
  uintptr_t key; /* 0 = empty, 1 = tombstone, else cNode* child */
  uint32_t idx;
  uint32_t pad;
} SjNodeChildSlot;

typedef struct SjNodeChildIndex {
  void *parent;
  SjNodeChildSlot *slots;
  uint32_t cap;
  uint32_t size;
  uint32_t used;
  size_t tracked_len;
  uint8_t ordered_only;
} SjNodeChildIndex;
#endif

#define SJ_CNODE_MAX_TRACKED 16u

typedef uint8_t (*cnode_add_child_fn)(void *node, void *child, uint8_t prepend);
typedef uint8_t (*cnode_rem_child_fn)(void *node, void *child);
typedef void (*cnode_mark_dirty_fn)(void *node);
typedef void (*cnode_vec_realloc_fn)(void *vec, void **pos, void **val_ptr);

static SjNodeChildIndex g_cnode_indices[SJ_CNODE_MAX_TRACKED];
static cnode_add_child_fn g_orig_cnode_add_child = NULL;
static cnode_rem_child_fn g_orig_cnode_remove_child = NULL;

static void sj_cnode_idx_rehash(SjNodeChildIndex *ci, uint32_t min_cap)
{
  uint32_t cap = 64u;
  while (cap < min_cap) cap <<= 1;
  SjNodeChildSlot *ns = (SjNodeChildSlot *)calloc(cap, sizeof(SjNodeChildSlot));
  if (!ns) return;
  size_t mask = (size_t)cap - 1u;
  if (ci->slots) {
    uint32_t i;
    for (i = 0; i < ci->cap; i++) {
      uintptr_t k = ci->slots[i].key;
      if (k > 1u) {
        size_t pos = sj_ptr_hash_idx(k, mask);
        while (ns[pos].key != 0) pos = (pos + 1u) & mask;
        ns[pos].key = k;
        ns[pos].idx = ci->slots[i].idx;
      }
    }
    free(ci->slots);
  }
  ci->slots = ns;
  ci->cap = cap;
  ci->used = ci->size;
}

static void sj_cnode_idx_put(SjNodeChildIndex *ci, void *child, uint32_t vec_idx)
{
  uintptr_t k = (uintptr_t)child;
  size_t mask, pos;
  SjNodeChildSlot *first_tomb = NULL;
  if (k <= 1u) return;
  if (!ci->slots) {
    sj_cnode_idx_rehash(ci, 64u);
    if (!ci->slots) return;
  } else if ((uint64_t)(ci->used + 1u) * 10u >= (uint64_t)ci->cap * 7u) {
    sj_cnode_idx_rehash(ci, ci->size * 2u + 64u);
    if (!ci->slots) return;
  }
  mask = (size_t)ci->cap - 1u;
  pos = sj_ptr_hash_idx(k, mask);
  for (;;) {
    SjNodeChildSlot *slot = &ci->slots[pos];
    if (slot->key == k) {
      slot->idx = vec_idx;
      return;
    }
    if (slot->key == 1u) {
      if (!first_tomb) first_tomb = slot;
    } else if (slot->key == 0) {
      if (first_tomb) {
        first_tomb->key = k;
        first_tomb->idx = vec_idx;
        ci->size++;
      } else {
        slot->key = k;
        slot->idx = vec_idx;
        ci->size++;
        ci->used++;
      }
      return;
    }
    pos = (pos + 1u) & mask;
  }
}

static int sj_cnode_idx_lookup_raw(const SjNodeChildIndex *ci, void *child,
                                   uint32_t *out_idx)
{
  uintptr_t k = (uintptr_t)child;
  size_t mask, pos;
  if (!ci->slots || ci->size == 0 || k <= 1u) return 0;
  mask = (size_t)ci->cap - 1u;
  pos = sj_ptr_hash_idx(k, mask);
  for (;;) {
    const SjNodeChildSlot *slot = &ci->slots[pos];
    if (slot->key == k) {
      if (out_idx) *out_idx = slot->idx;
      return 1;
    }
    if (slot->key == 0) return 0;
    pos = (pos + 1u) & mask;
  }
}

static void sj_cnode_idx_erase_raw(SjNodeChildIndex *ci, void *child)
{
  uintptr_t k = (uintptr_t)child;
  size_t mask, pos;
  if (!ci->slots || ci->size == 0 || k <= 1u) return;
  mask = (size_t)ci->cap - 1u;
  pos = sj_ptr_hash_idx(k, mask);
  for (;;) {
    SjNodeChildSlot *slot = &ci->slots[pos];
    if (slot->key == k) {
      slot->key = 1u;
      slot->idx = 0;
      ci->size--;
      return;
    }
    if (slot->key == 0) return;
    pos = (pos + 1u) & mask;
  }
}

SJ_OPT_API void sj_cnode_idx_init(SjNodeChildIndex *ci, void *parent)
{
  memset(ci, 0, sizeof(*ci));
  ci->parent = parent;
  ci->tracked_len = (size_t)-1;
}

SJ_OPT_API void sj_cnode_idx_free(SjNodeChildIndex *ci)
{
  free(ci->slots);
  memset(ci, 0, sizeof(*ci));
}

SJ_OPT_API void sj_cnode_idx_clear(SjNodeChildIndex *ci)
{
  if (ci->slots && ci->cap > 0)
    memset(ci->slots, 0, (size_t)ci->cap * sizeof(SjNodeChildSlot));
  ci->size = 0;
  ci->used = 0;
  ci->tracked_len = 0;
}

SJ_OPT_API void sj_cnode_idx_rebuild(SjNodeChildIndex *ci, void *const *begin,
                                     size_t len)
{
  uint32_t need = (len < 32u) ? 64u : (uint32_t)(len * 2u + 32u);
  if (!ci->slots || ci->cap < need) {
    free(ci->slots);
    ci->slots = NULL;
    ci->cap = 0;
    ci->size = 0;
    ci->used = 0;
    sj_cnode_idx_rehash(ci, need);
  } else {
    memset(ci->slots, 0, (size_t)ci->cap * sizeof(SjNodeChildSlot));
    ci->size = 0;
    ci->used = 0;
  }
  if (!ci->slots) {
    ci->tracked_len = (size_t)-1;
    return;
  }
  {
    size_t i;
    for (i = 0; i < len; i++)
      sj_cnode_idx_put(ci, begin[i], (uint32_t)i);
  }
  ci->tracked_len = len;
}

SJ_OPT_API int32_t sj_cnode_idx_find(SjNodeChildIndex *ci, void *const *begin,
                                     size_t len, void *child)
{
  uint32_t idx = 0;
  if (len == 0 || !begin) {
    if (ci->tracked_len != 0)
      sj_cnode_idx_clear(ci);
    return -1;
  }
  if (ci->tracked_len != len || !ci->slots)
    sj_cnode_idx_rebuild(ci, begin, len);
  if (!ci->slots) {
    /* OOM fallback: linear scan */
    size_t i;
    for (i = 0; i < len; i++) {
      if (begin[i] == child) return (int32_t)i;
    }
    return -1;
  }
  if (sj_cnode_idx_lookup_raw(ci, child, &idx)) {
    if ((size_t)idx < len && begin[idx] == child)
      return (int32_t)idx;
    /* External mutation detected: self-heal by rebuilding from vector. */
    sj_cnode_idx_rebuild(ci, begin, len);
    if (sj_cnode_idx_lookup_raw(ci, child, &idx) &&
        (size_t)idx < len && begin[idx] == child)
      return (int32_t)idx;
    return -1;
  }
  return -1;
}

SJ_OPT_API void sj_cnode_idx_record_add(SjNodeChildIndex *ci, void *child,
                                        uint32_t new_idx, size_t new_len)
{
  sj_cnode_idx_put(ci, child, new_idx);
  ci->tracked_len = new_len;
}

SJ_OPT_API int sj_cnode_idx_remove(SjNodeChildIndex *ci, void **vec_begin,
                                   void ***vec_end_ptr, void *child)
{
  void **end = *vec_end_ptr;
  size_t len = (size_t)(end - vec_begin);
  int32_t idx = sj_cnode_idx_find(ci, (void *const *)vec_begin, len, child);
  if (idx < 0)
    return 0;

  if (!ci->ordered_only) {
    uint32_t last = (uint32_t)(len - 1u);
    if ((uint32_t)idx != last) {
      void *moved = vec_begin[last];
      vec_begin[idx] = moved;
      sj_cnode_idx_put(ci, moved, (uint32_t)idx);
    }
    *vec_end_ptr = end - 1;
    sj_cnode_idx_erase_raw(ci, child);
    ci->tracked_len = len - 1u;
  } else {
    size_t tail = len - 1u - (size_t)idx;
    if (tail > 0)
      memmove(vec_begin + idx, vec_begin + idx + 1, tail * sizeof(void *));
    *vec_end_ptr = end - 1;
    ci->tracked_len = (size_t)-1; /* lazy rebuild on next large lookup */
  }
  return 1;
}

static SjNodeChildIndex *sj_cnode_idx_get(void *parent, int create)
{
  uint32_t i;
  SjNodeChildIndex *free_slot = NULL;
  for (i = 0; i < SJ_CNODE_MAX_TRACKED; i++) {
    if (g_cnode_indices[i].parent == parent)
      return &g_cnode_indices[i];
    if (!g_cnode_indices[i].parent && !free_slot)
      free_slot = &g_cnode_indices[i];
  }
  if (create && free_slot) {
    sj_cnode_idx_init(free_slot, parent);
    return free_slot;
  }
  return NULL;
}

static void sj_cnode_idx_drop(void *parent)
{
  uint32_t i;
  for (i = 0; i < SJ_CNODE_MAX_TRACKED; i++) {
    if (g_cnode_indices[i].parent == parent) {
      sj_cnode_idx_free(&g_cnode_indices[i]);
      return;
    }
  }
}

static uint8_t sj_cnode_add_child_hook(void *node, void *child, uint8_t prepend)
{
  uint8_t *p = (uint8_t *)node;
  uint8_t *c = (uint8_t *)child;
  SjGccVec *ch_vec = SJ_ABI_PTR(SjGccVec, p, SJ_L20A_CNODE_LIN_OFF_CHILDREN);
  void **begin = ch_vec->begin;
  void **end = ch_vec->end;
  size_t len = (size_t)(end - begin);
  SjNodeChildIndex *ci = sj_cnode_idx_get(node, (len >= SJ_CNODE_INDEX_THRESHOLD) ? 1 : 0);

  if (!ci)
    return g_orig_cnode_add_child(node, child, prepend);

  /* Detach child from any old parent (exact match to 0x9a983..0x9a997). */
  {
    void *old_parent = sj_abi_rd_ptr(c, SJ_L20A_CNODE_LIN_OFF_PARENT);
    if (old_parent) {
      void *const *vtbl = *(void *const *const *)old_parent;
      ((cnode_rem_child_fn)vtbl[SJ_L20A_CNODE_VSLOT_REM_CHILD])(old_parent, child);
    }
  }

  /* Re-read mChildren in case old_parent == node modified it. */
  begin = ch_vec->begin;
  end = ch_vec->end;
  len = (size_t)(end - begin);

  if (prepend) {
    ci->ordered_only = 1;
    if (sj_cnode_idx_find(ci, (void *const *)begin, len, child) >= 0)
      return 0;
    ci->tracked_len = (size_t)-1;
    return g_orig_cnode_add_child(node, child, prepend);
  }

  if (sj_cnode_idx_find(ci, (void *const *)begin, len, child) >= 0)
    return 0;

  /* Append child to mChildren (exact match to 0x9a9ca..0x9aa98). */
  if (end != ch_vec->cap) {
    *end = child;
    ch_vec->end = end + 1;
  } else {
    void *tmp_child = child;
    ((cnode_vec_realloc_fn)(g_opt_pie + DST_OFF_CNODE_VEC_REALLOC))(
        ch_vec, end, &tmp_child);
  }

  sj_cnode_idx_record_add(ci, child, (uint32_t)len, len + 1u);

  {
    cnode_mark_dirty_fn mark_dirty =
        (cnode_mark_dirty_fn)(g_opt_pie + DST_OFF_CNODE_MARK_DIRTY);
    mark_dirty(node);
    sj_abi_wr_ptr(c, SJ_L20A_CNODE_LIN_OFF_PARENT, node);
    mark_dirty(node);
  }
  return 1;
}

static uint8_t sj_cnode_remove_child_hook(void *node, void *child)
{
  SjGccVec *ch_vec = SJ_ABI_PTR(SjGccVec, node, SJ_L20A_CNODE_LIN_OFF_CHILDREN);
  SjNodeChildIndex *ci = sj_cnode_idx_get(node, 0);

  if (!ci)
    return g_orig_cnode_remove_child(node, child);

  if (!sj_cnode_idx_remove(ci, ch_vec->begin, &ch_vec->end, child))
    return 0;

  ((cnode_mark_dirty_fn)(g_opt_pie + DST_OFF_CNODE_MARK_DIRTY))(node);
  sj_abi_wr_ptr(child, SJ_L20A_CNODE_LIN_OFF_PARENT, NULL);
  return 1;
}

static void sj_cnode_dtor_hook(void *node)
{
  typedef void (*op_del_fn)(void *);
  uint8_t *n = (uint8_t *)node;
  SjGccVec *ch_vec = SJ_ABI_PTR(SjGccVec, n, SJ_L20A_CNODE_LIN_OFF_CHILDREN);
  void **beg, **end;
  void *parent, *buf;

  sj_cnode_idx_drop(node);

  /* Exact replica of cNode::~cNode (0x99700). */
  *(uintptr_t *)n = g_opt_pie + DST_OFF_CNODE_VTBL;
  beg = ch_vec->begin;
  end = ch_vec->end;
  if (beg != end) {
    void **p = beg;
    do {
      sj_abi_wr_ptr(*p, SJ_L20A_CNODE_LIN_OFF_PARENT, NULL);
      p++;
    } while (p != ch_vec->end);
    beg = ch_vec->begin;
    if (beg != p)
      ch_vec->end = beg;
  }
  parent = sj_abi_rd_ptr(n, SJ_L20A_CNODE_LIN_OFF_PARENT);
  if (parent) {
    void *const *vtbl = *(void *const *const *)parent;
    ((cnode_rem_child_fn)vtbl[SJ_L20A_CNODE_VSLOT_REM_CHILD])(parent, n);
  }
  buf = ch_vec->begin;
  if (buf)
    ((op_del_fn)(g_opt_pie + DST_OFF_OP_DELETE))(buf);
}

static int install_opt_cnode_index(void)
{
  /* 0x9a970: endbr64; push r13; push r12; push rbp; mov rbp, rdi (4+8=12B) */
  static const uint8_t p_add[12] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x55,0x41,0x54,0x55,0x48,0x89,0xfd
  };
  /* 0x9aaa0: endbr64; push rbp; push rbx; mov rbx, rdi (4+5=9B) */
  static const uint8_t p_rem[9] = {
    0xf3,0x0f,0x1e,0xfa, 0x55,0x53,0x48,0x89,0xfb
  };
  static const uint8_t p_dtor[15] = { SJ_LIN_SIG_CNODE_DTOR };
  static const uint8_t endbr64[4] = { 0xf3,0x0f,0x1e,0xfa };
  void *o_add = NULL, *o_rem = NULL;

  if (!opt_verify_bytes(DST_OFF_CNODE_ADD_CHILD, p_add, sizeof(p_add), "cnode_add_child") ||
      !opt_verify_bytes(DST_OFF_CNODE_REMOVE_CHILD, p_rem, sizeof(p_rem), "cnode_remove_child") ||
      !opt_verify_bytes(DST_OFF_CNODE_DTOR, p_dtor, sizeof(p_dtor), "cnode_dtor") ||
      !opt_verify_bytes(DST_OFF_CNODE_MARK_DIRTY, endbr64, 4, "cnode_mark_dirty") ||
      !opt_verify_bytes(DST_OFF_CNODE_VEC_REALLOC, endbr64, 4, "cnode_vec_realloc"))
    return 0;

  if (!opt_install_callorig(DST_OFF_CNODE_ADD_CHILD, p_add, 8,
                            (void *)sj_cnode_add_child_hook, &o_add,
                            "cnode_add_child") ||
      !opt_install_callorig(DST_OFF_CNODE_REMOVE_CHILD, p_rem, 5,
                            (void *)sj_cnode_remove_child_hook, &o_rem,
                            "cnode_remove_child") ||
      !opt_install_dropin(DST_OFF_CNODE_DTOR, p_dtor, sizeof(p_dtor),
                          (void *)sj_cnode_dtor_hook, "cnode_dtor"))
    return 0;

  g_orig_cnode_add_child = (cnode_add_child_fn)o_add;
  g_orig_cnode_remove_child = (cnode_rem_child_fn)o_rem;
  return 1;
}

/* =========================================================================
** Opt 30: O(1) RakNet::NetworkIDManager Hash Map & ID Allocator
**
** RakNet::NetworkIDManager uses a 1024-bucket singly-linked hash table
** ([mgr+0x8..+0x2007]) and walks chains calling virtual GetNetworkID()
** (0x2e6780) on every node in GetNewNetworkID (0x2e8b60, 3.12% of SpawnPrefab),
** GET_BASE_OBJECT_FROM_ID (0x2e8b00), and tail-appending TrackNetworkIDObject
** (0x2e8c70).
**
** Maintain an open-addressing hash map (id -> obj, initial 16K slots, zero
** virtual calls) alongside RakNet's own 1024-bucket table (updated via O(1)
** head-insert on Track and unlink on StopTrack). Seeds from existing buckets
** on first touch of any pre-existing manager.
** ========================================================================= */

#ifndef STARVEJIT_OPT_UNIT_TEST
typedef struct SjNetIdSlot {
  uint64_t id;
  void *obj; /* NULL = empty, (void*)1 = tombstone, else NetworkIDObject* */
} SjNetIdSlot;

typedef struct SjNetIdMap {
  void *mgr;
  SjNetIdSlot *slots;
  uint32_t cap;
  uint32_t size;
  uint32_t used;
  uint32_t dup_count;
} SjNetIdMap;
#endif

#define SJ_NETID_MAX_MGRS 4u
static SjNetIdMap g_netid_maps[SJ_NETID_MAX_MGRS];

static inline size_t sj_netid_hash_idx(uint64_t id, size_t mask)
{
  uint64_t h = id * 0x9e3779b97f4a7c15ULL;
  h ^= h >> 30;
  h *= 0xbf58476d1ce4e5b9ULL;
  h ^= h >> 27;
  return (size_t)h & mask;
}

static void sj_netid_map_rehash(SjNetIdMap *m, uint32_t min_cap)
{
  uint32_t cap = 16384u;
  while (cap < min_cap) cap <<= 1;
  SjNetIdSlot *ns = (SjNetIdSlot *)calloc(cap, sizeof(SjNetIdSlot));
  if (!ns) return;
  size_t mask = (size_t)cap - 1u;
  if (m->slots) {
    uint32_t i;
    for (i = 0; i < m->cap; i++) {
      void *o = m->slots[i].obj;
      if ((uintptr_t)o > 1u) {
        size_t pos = sj_netid_hash_idx(m->slots[i].id, mask);
        while (ns[pos].obj != NULL) pos = (pos + 1u) & mask;
        ns[pos].id = m->slots[i].id;
        ns[pos].obj = o;
      }
    }
    free(m->slots);
  }
  m->slots = ns;
  m->cap = cap;
  m->used = m->size;
}

SJ_OPT_API void sj_netid_map_init(SjNetIdMap *m, void *mgr)
{
  memset(m, 0, sizeof(*m));
  m->mgr = mgr;
}

SJ_OPT_API void sj_netid_map_free(SjNetIdMap *m)
{
  free(m->slots);
  memset(m, 0, sizeof(*m));
}

SJ_OPT_API void sj_netid_map_clear(SjNetIdMap *m)
{
  if (m->slots && m->cap > 0)
    memset(m->slots, 0, (size_t)m->cap * sizeof(SjNetIdSlot));
  m->size = 0;
  m->used = 0;
  m->dup_count = 0;
}

SJ_OPT_API void *sj_netid_map_find(const SjNetIdMap *m, uint64_t id)
{
  size_t mask, pos;
  if (!m || !m->slots || m->size == 0)
    return NULL;
  mask = (size_t)m->cap - 1u;
  pos = sj_netid_hash_idx(id, mask);
  for (;;) {
    const SjNetIdSlot *slot = &m->slots[pos];
    void *o = slot->obj;
    if (o == NULL)
      return NULL;
    if ((uintptr_t)o > 1u && slot->id == id)
      return o;
    pos = (pos + 1u) & mask;
  }
}

SJ_OPT_API void sj_netid_map_insert(SjNetIdMap *m, uint64_t id, void *obj)
{
  size_t mask, pos;
  SjNetIdSlot *first_tomb = NULL;
  if (!m || (uintptr_t)obj <= 1u) return;
  if (!m->slots) {
    sj_netid_map_rehash(m, 16384u);
    if (!m->slots) return;
  } else if ((uint64_t)(m->used + 1u) * 10u >= (uint64_t)m->cap * 6u) {
    sj_netid_map_rehash(m, m->size * 2u + 16384u);
    if (!m->slots) return;
  }
  mask = (size_t)m->cap - 1u;
  pos = sj_netid_hash_idx(id, mask);
  for (;;) {
    SjNetIdSlot *slot = &m->slots[pos];
    void *o = slot->obj;
    if (o == NULL) {
      if (first_tomb) {
        first_tomb->id = id;
        first_tomb->obj = obj;
        m->size++;
      } else {
        slot->id = id;
        slot->obj = obj;
        m->size++;
        m->used++;
      }
      return;
    }
    if ((uintptr_t)o == 1u) {
      if (!first_tomb) first_tomb = slot;
    } else if (slot->id == id) {
      if (o != obj)
        m->dup_count++;
      return;
    }
    pos = (pos + 1u) & mask;
  }
}

SJ_OPT_API int sj_netid_map_remove(SjNetIdMap *m, uint64_t id, void *obj)
{
  size_t mask, pos;
  if (!m || !m->slots || m->size == 0)
    return 0;
  mask = (size_t)m->cap - 1u;
  pos = sj_netid_hash_idx(id, mask);
  for (;;) {
    SjNetIdSlot *slot = &m->slots[pos];
    void *o = slot->obj;
    if (o == NULL)
      return 0;
    if ((uintptr_t)o > 1u && slot->id == id) {
      if (o == obj) {
        slot->obj = (void *)(uintptr_t)1u;
        slot->id = 0;
        m->size--;
        return 1;
      }
      if (m->dup_count > 0)
        m->dup_count--;
      return 0;
    }
    pos = (pos + 1u) & mask;
  }
}

SJ_OPT_API uint64_t sj_netid_mgr_get_new_id_kernel(const SjNetIdMap *m,
                                                   uint64_t *shared_id_ptr,
                                                   uint64_t min_id,
                                                   uint64_t max_id)
{
  uint64_t cur = *shared_id_ptr;
  uint64_t next_id = cur + 1u;
  *shared_id_ptr = next_id;

  /* First pass: [next_id .. max_id] if no uint64 overflow and <= max_id. */
  if (cur != UINT64_MAX && next_id <= max_id) {
    for (;;) {
      if (sj_netid_map_find(m, next_id) == NULL)
        return *shared_id_ptr;
      if (next_id == UINT64_MAX)
        break;
      next_id = *shared_id_ptr + 1u;
      *shared_id_ptr = next_id;
      if (next_id > max_id)
        break;
    }
  }

  /* Wrap around to min_id (exact match to 0x2e8bec..0x2e8c5c). */
  next_id = min_id;
  *shared_id_ptr = next_id;
  if (next_id > max_id)
    return max_id;

  for (;;) {
    if (sj_netid_map_find(m, next_id) == NULL)
      return *shared_id_ptr;
    if (next_id == UINT64_MAX)
      return max_id;
    next_id = *shared_id_ptr + 1u;
    *shared_id_ptr = next_id;
    if (next_id > max_id)
      return max_id;
  }
}

static inline uint64_t sj_netid_obj_get_id(void *obj)
{
  typedef uint64_t (*get_id_fn)(void *);
  void *const *vtbl = *(void *const *const *)obj;
  void *fn = vtbl[SJ_L20A_NETIDOBJ_VSLOT_GET_ID];
  if ((uintptr_t)fn == g_opt_pie + DST_OFF_NETIDOBJ_GET_ID)
    return SJ_ABI_RD(uint64_t, obj, SJ_L20A_NETIDOBJ_OFF_ID);
  return ((get_id_fn)fn)(obj);
}

static SjNetIdMap *sj_netid_get_map(void *mgr, int seed_if_new)
{
  uint32_t i;
  SjNetIdMap *free_slot = NULL;
  for (i = 0; i < SJ_NETID_MAX_MGRS; i++) {
    if (g_netid_maps[i].mgr == mgr)
      return &g_netid_maps[i];
    if (!g_netid_maps[i].mgr && !free_slot)
      free_slot = &g_netid_maps[i];
  }
  if (!free_slot)
    return NULL;
  sj_netid_map_init(free_slot, mgr);
  if (seed_if_new) {
    uint8_t **buckets = SJ_ABI_PTR(uint8_t *, mgr, SJ_L20A_NETIDMGR_OFF_BUCKETS);
    uint32_t b;
    for (b = 0; b < 1024u; b++) {
      uint8_t *cur = buckets[b];
      while (cur) {
        sj_netid_map_insert(free_slot, sj_netid_obj_get_id(cur), cur);
        cur = (uint8_t *)sj_abi_rd_ptr(cur, SJ_L20A_NETIDOBJ_OFF_NEXT);
      }
    }
  }
  return free_slot;
}

static void sj_netid_drop_map(void *mgr)
{
  uint32_t i;
  for (i = 0; i < SJ_NETID_MAX_MGRS; i++) {
    if (g_netid_maps[i].mgr == mgr) {
      sj_netid_map_free(&g_netid_maps[i]);
      return;
    }
  }
}

static void sj_netidmgr_ctor_hook(void *mgr)
{
  uint8_t *m = (uint8_t *)mgr;
  SjNetIdMap *map = sj_netid_get_map(mgr, 0);
  if (map) sj_netid_map_clear(map);
  /* Exact replica of 0x2e8aa0. */
  *(uintptr_t *)m = g_opt_pie + DST_OFF_NETIDMGR_VTBL;
  memset(SJ_ABI_PTR(uint8_t, m, SJ_L20A_NETIDMGR_OFF_BUCKETS), 0, 1024u * sizeof(void *));
  SJ_ABI_WR(uint64_t, m, SJ_L20A_NETIDMGR_OFF_SHARED_ID, UINT64_MAX - 1u);
  SJ_ABI_WR(uint64_t, m, SJ_L20A_NETIDMGR_OFF_MIN_ID, 0u);
  SJ_ABI_WR(uint64_t, m, SJ_L20A_NETIDMGR_OFF_MAX_ID, UINT64_MAX - 1u);
}

static void sj_netidmgr_dtor_hook(void *mgr)
{
  sj_netid_drop_map(mgr);
}

static void sj_netidmgr_del_dtor_hook(void *mgr)
{
  typedef void (*op_del_fn)(void *);
  sj_netid_drop_map(mgr);
  ((op_del_fn)(g_opt_pie + DST_OFF_OP_DELETE))(mgr);
}

static void *sj_netidmgr_get_obj_hook(void *mgr, uint64_t id)
{
  SjNetIdMap *map = sj_netid_get_map(mgr, 1);
  if (map && map->slots)
    return sj_netid_map_find(map, id);
  /* Fallback if pool exhausted */
  {
    uint8_t **buckets = SJ_ABI_PTR(uint8_t *, mgr, SJ_L20A_NETIDMGR_OFF_BUCKETS);
    uint8_t *cur = buckets[id & 0x3ffu];
    while (cur) {
      if (sj_netid_obj_get_id(cur) == id)
        return cur;
      cur = (uint8_t *)sj_abi_rd_ptr(cur, SJ_L20A_NETIDOBJ_OFF_NEXT);
    }
    return NULL;
  }
}

static uint64_t sj_netidmgr_get_new_id_hook(void *mgr)
{
  uint8_t *m = (uint8_t *)mgr;
  SjNetIdMap *map = sj_netid_get_map(mgr, 1);
  uint64_t *shared_ptr = SJ_ABI_PTR(uint64_t, m, SJ_L20A_NETIDMGR_OFF_SHARED_ID);
  uint64_t min_id = SJ_ABI_RD(uint64_t, m, SJ_L20A_NETIDMGR_OFF_MIN_ID);
  uint64_t max_id = SJ_ABI_RD(uint64_t, m, SJ_L20A_NETIDMGR_OFF_MAX_ID);

  if (map)
    return sj_netid_mgr_get_new_id_kernel(map, shared_ptr, min_id, max_id);

  /* Fallback if pool exhausted */
  {
    uint64_t next_id = *shared_ptr + 1u;
    *shared_ptr = next_id;
    if (next_id <= max_id) {
      while (sj_netidmgr_get_obj_hook(mgr, next_id) != NULL) {
        next_id = *shared_ptr + 1u;
        *shared_ptr = next_id;
        if (next_id > max_id) break;
      }
      if (next_id <= max_id) return *shared_ptr;
    }
    next_id = min_id;
    *shared_ptr = next_id;
    if (next_id > max_id) return max_id;
    while (sj_netidmgr_get_obj_hook(mgr, next_id) != NULL) {
      next_id = *shared_ptr + 1u;
      *shared_ptr = next_id;
      if (next_id > max_id) return max_id;
    }
    return *shared_ptr;
  }
}

static void sj_netidmgr_track_hook(void *mgr, void *obj)
{
  uint8_t *o = (uint8_t *)obj;
  SjNetIdMap *map = sj_netid_get_map(mgr, 1);
  uint64_t id = sj_netid_obj_get_id(obj);
  uint8_t **buckets = SJ_ABI_PTR(uint8_t *, mgr, SJ_L20A_NETIDMGR_OFF_BUCKETS);
  uint8_t **bucket = &buckets[id & 0x3ffu];

  /* O(1) head insert keeps RakNet's own 1024-bucket table 100% consistent. */
  sj_abi_wr_ptr(o, SJ_L20A_NETIDOBJ_OFF_NEXT, *bucket);
  *bucket = o;

  if (map)
    sj_netid_map_insert(map, id, obj);
}

static void sj_netidmgr_stop_track_hook(void *mgr, void *obj)
{
  uint8_t *o = (uint8_t *)obj;
  SjNetIdMap *map = sj_netid_get_map(mgr, 1);
  uint64_t id = sj_netid_obj_get_id(obj);
  uint8_t **buckets = SJ_ABI_PTR(uint8_t *, mgr, SJ_L20A_NETIDMGR_OFF_BUCKETS);
  uint8_t **bucket = &buckets[id & 0x3ffu];
  uint8_t *cur = *bucket;
  uint8_t *prev = NULL;
  int found = 0;

  while (cur) {
    if (cur == o) {
      uint8_t *nxt = (uint8_t *)sj_abi_rd_ptr(o, SJ_L20A_NETIDOBJ_OFF_NEXT);
      if (prev)
        sj_abi_wr_ptr(prev, SJ_L20A_NETIDOBJ_OFF_NEXT, nxt);
      else
        *bucket = nxt;
      found = 1;
      break;
    }
    prev = cur;
    cur = (uint8_t *)sj_abi_rd_ptr(cur, SJ_L20A_NETIDOBJ_OFF_NEXT);
  }

  if (found && map) {
    int removed = sj_netid_map_remove(map, id, obj);
    if (removed && map->dup_count > 0) {
      /* Promote any surviving duplicate with the same ID from this bucket. */
      uint8_t *scan = *bucket;
      while (scan) {
        if (sj_netid_obj_get_id(scan) == id) {
          sj_netid_map_insert(map, id, scan);
          map->dup_count--;
          break;
        }
        scan = (uint8_t *)sj_abi_rd_ptr(scan, SJ_L20A_NETIDOBJ_OFF_NEXT);
      }
    }
  }
}

static int install_opt_netid_mgr(void)
{
  /* 0x2e8a80: endbr64; ret; nop... (16B) */
  static const uint8_t p_dtor[16] = {
    0xf3,0x0f,0x1e,0xfa, 0xc3,0x66,0x2e,0x0f,0x1f,0x84,0x00,0x00,0x00,0x00,0x00,0x90
  };
  static const uint8_t p_del_dtor[16] = {
    0xf3,0x0f,0x1e,0xfa, 0xe9, SJ_REL32_BYTES(DST_OFF_OP_DELETE, DST_OFF_NETIDMGR_DEL_DTOR + 9UL),
    0x0f,0x1f,0x80,0x00,0x00,0x00,0x00
  };
  static const uint8_t p_ctor[16] = { SJ_LIN_SIG_NETIDMGR_CTOR };
  /* 0x2e8b00: endbr64; push r12; mov rax,rsi; push rbx; and eax,0x3ff (15B) */
  static const uint8_t p_get_obj[15] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x54, 0x48,0x89,0xf0, 0x53, 0x25,0xff,0x03,0x00,0x00
  };
  /* 0x2e8b60: endbr64; push r12; mov r12,rdi; push rbp; push rbx; mov rax,[rdi+0x2008] (18B) */
  static const uint8_t p_get_new[18] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x54, 0x49,0x89,0xfc, 0x55,0x53,
    0x48,0x8b,0x87,0x08,0x20,0x00,0x00
  };
  /* 0x2e8c70: endbr64; push rbp; mov rbp,rdi; mov rdi,rsi; push rbx; mov rbx,rsi (15B) */
  static const uint8_t p_track[15] = {
    0xf3,0x0f,0x1e,0xfa, 0x55, 0x48,0x89,0xfd, 0x48,0x89,0xf7, 0x53, 0x48,0x89,0xf3
  };
  /* 0x2e8cd0: endbr64; push rbp; mov rbp,rdi; mov rdi,rsi; push rbx; mov rbx,rsi (15B) */
  static const uint8_t p_stop[15] = {
    0xf3,0x0f,0x1e,0xfa, 0x55, 0x48,0x89,0xfd, 0x48,0x89,0xf7, 0x53, 0x48,0x89,0xf3
  };
  /* 0x2e6780: endbr64; mov rax,[rdi+0x8]; ret (9B) */
  static const uint8_t p_obj_getid[9] = {
    0xf3,0x0f,0x1e,0xfa, 0x48,0x8b,0x47,0x08, 0xc3
  };

  if (!opt_verify_bytes(DST_OFF_NETIDMGR_DTOR, p_dtor, sizeof(p_dtor), "netidmgr_dtor") ||
      !opt_verify_bytes(DST_OFF_NETIDMGR_DEL_DTOR, p_del_dtor, sizeof(p_del_dtor), "netidmgr_del_dtor") ||
      !opt_verify_bytes(DST_OFF_NETIDMGR_CTOR, p_ctor, sizeof(p_ctor), "netidmgr_ctor") ||
      !opt_verify_bytes(DST_OFF_NETIDMGR_GET_OBJ, p_get_obj, sizeof(p_get_obj), "netidmgr_get_obj") ||
      !opt_verify_bytes(DST_OFF_NETIDMGR_GET_NEW_ID, p_get_new, sizeof(p_get_new), "netidmgr_get_new_id") ||
      !opt_verify_bytes(DST_OFF_NETIDMGR_TRACK, p_track, sizeof(p_track), "netidmgr_track") ||
      !opt_verify_bytes(DST_OFF_NETIDMGR_STOP_TRACK, p_stop, sizeof(p_stop), "netidmgr_stop_track") ||
      !opt_verify_bytes(DST_OFF_NETIDOBJ_GET_ID, p_obj_getid, sizeof(p_obj_getid), "netidobj_get_id"))
    return 0;

  if (!opt_install_dropin(DST_OFF_NETIDMGR_DTOR, p_dtor, sizeof(p_dtor),
                          (void *)sj_netidmgr_dtor_hook, "netidmgr_dtor") ||
      !opt_install_dropin(DST_OFF_NETIDMGR_DEL_DTOR, p_del_dtor, sizeof(p_del_dtor),
                          (void *)sj_netidmgr_del_dtor_hook, "netidmgr_del_dtor") ||
      !opt_install_dropin(DST_OFF_NETIDMGR_CTOR, p_ctor, sizeof(p_ctor),
                          (void *)sj_netidmgr_ctor_hook, "netidmgr_ctor") ||
      !opt_install_dropin(DST_OFF_NETIDMGR_GET_OBJ, p_get_obj, sizeof(p_get_obj),
                          (void *)sj_netidmgr_get_obj_hook, "netidmgr_get_obj") ||
      !opt_install_dropin(DST_OFF_NETIDMGR_GET_NEW_ID, p_get_new, sizeof(p_get_new),
                          (void *)sj_netidmgr_get_new_id_hook, "netidmgr_get_new_id") ||
      !opt_install_dropin(DST_OFF_NETIDMGR_TRACK, p_track, sizeof(p_track),
                          (void *)sj_netidmgr_track_hook, "netidmgr_track") ||
      !opt_install_dropin(DST_OFF_NETIDMGR_STOP_TRACK, p_stop, sizeof(p_stop),
                          (void *)sj_netidmgr_stop_track_hook, "netidmgr_stop_track"))
    return 0;

  return 1;
}

/* =========================================================================
** Opt 32: Fast cEntity::CreateSceneNode (0x1aa110)
**
** Eliminates glibc __snprintf_chk(buf, 15, 1, 15, "ENT_%u", guid) + StringHash
** on every Entity:AddTransform() by computing the exact SDBM hash of "ent_%u"
** inline from a precomputed "ent_" seed + decimal digits.
** ========================================================================= */

SJ_OPT_API uint32_t sj_ent_guid_hash(uint32_t guid)
{
  /* Precomputed lowercase SDBM hash of "ent_":
     (((('e') * 65599 + 'n') * 65599 + 't') * 65599 + '_') */
  uint32_t h = (uint32_t)'e';
  char digits[12];
  int n = 0;
  h = (uint32_t)'n' + h * 65599u;
  h = (uint32_t)'t' + h * 65599u;
  h = (uint32_t)'_' + h * 65599u;

  do {
    digits[n++] = (char)('0' + (guid % 10u));
    guid /= 10u;
  } while (guid != 0u);

  while (n > 0)
    h = (uint32_t)(unsigned char)digits[--n] + h * 65599u;

  return h;
}

static void sj_ent_create_scenenode_hook(void *ent)
{
  typedef void *(*op_new_fn)(size_t sz);
  typedef void (*cnode_ctor_fn)(void *node);
  typedef void (*cnode_init_fn)(void *node, void *scene, const void *strhash);
  uint8_t *e = (uint8_t *)ent;
  uint8_t *node, *sim, *scene, *parent_ent, *parent_node;
  SjDstHashedString sh;

  if (sj_abi_rd_ptr(e, SJ_ENT_OFF_UI_NODE) != NULL)
    return;

  node = (uint8_t *)((op_new_fn)(g_opt_pie + DST_OFF_OP_NEW))(SJ_L20A_CNODE_LIN_ALLOC_SIZE);
  ((cnode_ctor_fn)(g_opt_pie + DST_OFF_CNODE_CTOR))(node);
  sj_abi_wr_ptr(e, SJ_ENT_OFF_UI_NODE, node);

  sh.hash = sj_ent_guid_hash(SJ_ABI_RD(uint32_t, e, SJ_ENT_OFF_GUID));
  sh.pad04 = 0;
  sh.str = NULL;

  sim = (uint8_t *)sj_abi_rd_ptr(e, SJ_ENT_OFF_SIM);
  scene = (uint8_t *)sj_abi_rd_ptr(sim, SJ_SIM_OFF_GAME_PTR);
  ((cnode_init_fn)(g_opt_pie + DST_OFF_CNODE_INIT))(node, scene, &sh);

  node = (uint8_t *)sj_abi_rd_ptr(e, SJ_ENT_OFF_UI_NODE);
  SJ_ABI_WR(uint32_t, node, SJ_L20A_CNODE_LIN_OFF_LAYER, 8u);
  SJ_ABI_WR(uint8_t, node, SJ_L20A_CNODE_LIN_OFF_HIDDEN,
            (uint8_t)(SJ_ABI_RD(uint8_t, e, SJ_ENT_OFF_VISIBLE) ^ 1u));

  parent_ent = (uint8_t *)sj_abi_rd_ptr(e, SJ_ENT_OFF_PARENT);
  parent_node = (parent_ent != NULL) ? (uint8_t *)sj_abi_rd_ptr(parent_ent, SJ_ENT_OFF_UI_NODE) : NULL;
  if (!parent_node) {
    sim = (uint8_t *)sj_abi_rd_ptr(e, SJ_ENT_OFF_SIM);
    scene = (uint8_t *)sj_abi_rd_ptr(sim, SJ_SIM_OFF_GAME_PTR);
    parent_node = (uint8_t *)sj_abi_rd_ptr(scene, SJ_L20A_SCENE_LIN_OFF_ROOT_NODE);
  }
  {
    void *const *vtbl = *(void *const *const *)parent_node;
    ((cnode_add_child_fn)vtbl[SJ_L20A_CNODE_VSLOT_ADD_CHILD])(parent_node, node, 0);
  }
}

static int install_opt_fast_scenenode(void)
{
  /* 0x1aa110: endbr64; push r13; push r12; push rbp; push rbx; sub rsp,0x38 (14B) */
  static const uint8_t p_create[14] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x55,0x41,0x54,0x55,0x53, 0x48,0x83,0xec,0x38
  };
  static const uint8_t p_ctor[16] = { SJ_LIN_SIG_CNODE_CTOR };
  /* 0x998b0: endbr64; movdqu xmm0,[rdx]; mov byte [rdi+8],0 (12B) */
  static const uint8_t p_init[12] = {
    0xf3,0x0f,0x1e,0xfa, 0xf3,0x0f,0x6f,0x02, 0xc6,0x47,0x08,0x00
  };

  if (!opt_verify_bytes(DST_OFF_CNODE_CTOR, p_ctor, sizeof(p_ctor), "cnode_ctor") ||
      !opt_verify_bytes(DST_OFF_CNODE_INIT, p_init, sizeof(p_init), "cnode_init"))
    return 0;

  return opt_install_dropin(DST_OFF_ENT_CREATE_SCENENODE, p_create, sizeof(p_create),
                            (void *)sj_ent_create_scenenode_hook,
                            "ent_create_scenenode");
}
