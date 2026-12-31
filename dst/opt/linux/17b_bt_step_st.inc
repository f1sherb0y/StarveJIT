/* =========================================================================
** Opt 67B: Fast Bullet Step Pipeline (applyDamping, predictIntegratedTransform,
**          createPredictiveContacts, and O(N) btUnionFind::sortIslands)
** ========================================================================= */

/* Internal Bullet Physics & cComponent sub-struct/vtable offsets (Linux x86-64 ABI,
** verified at 0x366f60, 0x3662f0, 0x3c5830, 0x3c7d70, 0x3c4710, 0x3949d2, 0x388200) */
#define SJ_COMP_LIN_VSLOT_ON_PARENT_CHANGED     15u    /* vtbl[0x78 / 8]: OnEntityParentChanged */

#define SJ_BT_WORLD_LIN_OFF_CREATE_PRED_CONTACTS 0x17bu /* uint8_t m_createPredictiveContacts (0x3662f0) */
#define SJ_BT_WORLD_LIN_OFF_PRED_MANIFOLDS_SIZE 0x1acu /* int32_t m_predictiveManifolds.{m_size,m_capacity} */
#define SJ_BT_WORLD_LIN_OFF_PRED_MANIFOLDS_DATA 0x1b8u /* void** m_predictiveManifolds.m_data (0x366f60) */
#define SJ_BT_WORLD_LIN_OFF_PRED_MANIFOLDS_OWNS 0x1c0u /* uint8_t m_predictiveManifolds.m_ownsMemory */

#define SJ_BT_ARR_LIN_OFF_SIZE                  0x004u /* btAlignedObjectArray<T>::m_size (no-vtable base) */
#define SJ_BT_ARR_LIN_OFF_CAPACITY              0x008u /* btAlignedObjectArray<T>::m_capacity */
#define SJ_BT_ARR_LIN_OFF_DATA                  0x010u /* btAlignedObjectArray<T>::m_data */
#define SJ_BT_ARR_LIN_OFF_OWNS_MEM              0x018u /* btAlignedObjectArray<T>::m_ownsMemory */

#define SJ_BT_PROXYTYPE_SPHERE                  8      /* SPHERE_SHAPE_PROXYTYPE */
#define SJ_BT_PROXYTYPE_CAPSULE                 10     /* CAPSULE_SHAPE_PROXYTYPE */
#define SJ_BT_PROXYTYPE_STATIC_PLANE            28     /* STATIC_PLANE_PROXYTYPE */
#define SJ_BT_PROXYTYPE_COMPOUND                31     /* COMPOUND_SHAPE_PROXYTYPE */

#define SJ_BT_SHAPE_LIN_OFF_TYPE                0x008u /* int32_t btCollisionShape::m_shapeType */
#define SJ_BT_SHAPE_LIN_VOFF_GET_AABB           0x010UL /* vtable +0x10: getAabb */
#define SJ_BT_SHAPE_LIN_VOFF_CALC_INERTIA       0x040UL /* vtable +0x40: calculateLocalInertia */
#define SJ_BT_SHAPE_LIN_VOFF_GET_MARGIN         0x060UL /* vtable +0x60: getMargin */
#define SJ_BT_SHAPE_LIN_VSLOT_GET_AABB          2u     /* 0x10 / 8 */
#define SJ_BT_SHAPE_LIN_VSLOT_GET_MARGIN        12u    /* 0x60 / 8 */

#define SJ_BT_CONVEX_LIN_OFF_LOCAL_SCALING      0x018u /* float[3] btConvexInternalShape::m_localScaling */
#define SJ_BT_CONVEX_LIN_OFF_IMPLICIT_DIMS      0x028u /* float[3] btConvexInternalShape::m_implicitShapeDimensions */
#define SJ_BT_CONVEX_LIN_OFF_MARGIN             0x038u /* float btConvexInternalShape::m_collisionMargin */
#define SJ_BT_CAPSULE_LIN_OFF_UP_AXIS           0x040u /* int32_t btCapsuleShape::m_upAxis */

#define SJ_BT_CONCAVE_LIN_OFF_MARGIN            0x018u /* float btConcaveShape::m_collisionMargin */
#define SJ_BT_TRIMESH_LIN_OFF_LOCAL_AABB_MIN    0x01cu /* float[3] btTriangleMeshShape::m_localAabbMin */
#define SJ_BT_TRIMESH_LIN_OFF_LOCAL_AABB_MAX    0x02cu /* float[3] btTriangleMeshShape::m_localAabbMax */

#define SJ_BT_PLANE_LIN_OFF_NORMAL              0x03cu /* float[3] btStaticPlaneShape::m_planeNormal */
#define SJ_BT_PLANE_LIN_OFF_CONSTANT            0x04cu /* float btStaticPlaneShape::m_planeConstant */

#define SJ_BT_COMP_SHAPE_LIN_OFF_NUM_CHILDREN   0x01cu /* int32_t btCompoundShape::m_children.m_size */
#define SJ_BT_COMP_SHAPE_LIN_OFF_CHILDREN_DATA  0x028u /* btCompoundShapeChild* m_children.m_data */
#define SJ_BT_COMP_SHAPE_LIN_OFF_LOCAL_AABB_MIN 0x038u /* float[3] btCompoundShape::m_localAabbMin */
#define SJ_BT_COMP_SHAPE_LIN_OFF_LOCAL_AABB_MAX 0x048u /* float[3] btCompoundShape::m_localAabbMax */
#define SJ_BT_COMP_SHAPE_LIN_OFF_DBVT           0x058u /* btDbvt* btCompoundShape::m_dynamicAabbTree */
#define SJ_BT_COMP_SHAPE_LIN_OFF_UPD_REV        0x060u /* int32_t btCompoundShape::m_updateRevision */
#define SJ_BT_COMP_SHAPE_LIN_OFF_MARGIN         0x064u /* float btCompoundShape::m_collisionMargin */
#define SJ_BT_COMP_CHILD_LIN_OFF_TRANSFORM      0x000u /* float[16] btCompoundShapeChild::m_transform */
#define SJ_BT_COMP_CHILD_LIN_OFF_SHAPE          0x040u /* btCollisionShape* m_childShape */
#define SJ_BT_COMP_CHILD_LIN_OFF_NODE           0x050u /* btDbvtNode* m_node */
#define SJ_BT_COMP_CHILD_LIN_STRIDE             0x058u /* sizeof(btCompoundShapeChild) */
#define SJ_BT_DBVT_LIN_SIZE                     0x060u /* sizeof(btDbvt) */

#define SJ_BT_PROXY_LIN_OFF_UNIQUE_ID           0x018u /* int32_t btBroadphaseProxy::m_uniqueId */
#define SJ_BT_DBVT_PROXY_LIN_OFF_LEAF           0x040u /* SjDbvtNode* btDbvtProxy::leaf */
#define SJ_BT_DBVT_PROXY_LIN_OFF_LINK_PREV      0x048u /* btDbvtProxy* links[0] */
#define SJ_BT_DBVT_PROXY_LIN_OFF_LINK_NEXT      0x050u /* btDbvtProxy* links[1] */
#define SJ_BT_DBVT_PROXY_LIN_OFF_STAGE          0x058u /* int32_t btDbvtProxy::stage */

#define SJ_BT_DBVT_BP_LIN_OFF_SET0_ROOT         0x008u /* SjDbvtNode* m_sets[0].m_root (0x394b18) */
#define SJ_BT_DBVT_BP_LIN_OFF_SET1_ROOT         0x068u /* SjDbvtNode* m_sets[1].m_root (0x394b1c) */
#define SJ_BT_DBVT_BP_LIN_OFF_STAGE_ROOTS       0x0c8u /* btDbvtProxy* m_stageRoots[3] (0x388200) */
#define SJ_BT_DBVT_BP_LIN_OFF_PAIRCACHE         0x0e0u /* btOverlappingPairCache* m_paircache */
#define SJ_BT_DBVT_BP_LIN_OFF_STAGE_CURRENT     0x0ecu /* int32_t m_stageCurrent */
#define SJ_BT_DBVT_BP_LIN_OFF_NEWPAIRS          0x0fcu /* int32_t m_newpairs */
#define SJ_BT_DBVT_BP_LIN_OFF_UPDATES_CALL      0x104u /* uint32_t m_updates_call */
#define SJ_BT_DBVT_BP_LIN_OFF_CID               0x114u /* int32_t m_cid (0x3949d8) */

#define SJ_BT_PAIRCACHE_LIN_VSLOT_ADD_PAIR      2u     /* vtbl[0x10 / 8]: addOverlappingPair */
#define SJ_BT_PAIRCACHE_LIN_VSLOT_REMOVE_PAIR   3u     /* vtbl[0x18 / 8]: removeOverlappingPair */
#define SJ_BT_PAIRCACHE_LIN_OFF_PAIR_CAP        0x010u /* int32_t m_overlappingPairArray.m_capacity (+0x08 base) */
#define SJ_BT_PAIRCACHE_LIN_OFF_PAIR_DATA       0x018u /* SjBtBroadphasePair* m_overlappingPairArray.m_data */
#define SJ_BT_PAIRCACHE_LIN_OFF_FILTER_CB       0x028u /* btOverlapFilterCallback* m_overlapFilterCallback */
#define SJ_BT_PAIRCACHE_LIN_OFF_HT_SIZE         0x03cu /* int32_t m_hashTable.m_size */
#define SJ_BT_PAIRCACHE_LIN_OFF_HT_DATA         0x048u /* int32_t* m_hashTable.m_data */
#define SJ_BT_PAIRCACHE_LIN_OFF_NEXT_DATA       0x068u /* int32_t* m_next.m_data */

#define SJ_BT_ALGO_LIN_VOFF_PROCESS             0x010UL /* vtable +0x10: processCollision */
#define SJ_BT_ALGO_LIN_VOFF_GET_MANIFOLDS       0x020UL /* vtable +0x20: getAllContactManifolds */
#define SJ_BT_ALGO_LIN_OFF_DISPATCHER           0x008u /* btDispatcher* btCollisionAlgorithm::m_dispatcher */
#define SJ_BT_CC_ALGO_LIN_OFF_CHILD_PAIRS       0x010u /* btHashedSimplePairCache* m_childCollisionAlgorithms */
#define SJ_BT_SIMPLE_PAIR_CACHE_LIN_OFF_SIZE    0x00cu /* int32_t m_overlappingPairArray.m_size (after +0x00 vtbl) */
#define SJ_BT_COMP_ALGO_LIN_OFF_IS_SWAPPED      0x030u /* uint8_t btCompoundCollisionAlgorithm::m_isSwapped */
#define SJ_BT_ALGO_LIN_OFF_MANIFOLD             0x038u /* btPersistentManifold* m_sharedManifold (reused slot) */
#define SJ_BT_ALGO_LIN_OFF_OWNS_MANIFOLD        0x040u /* uint8_t m_ownsManifold */
#define SJ_BT_ALGO_LIN_OFF_COMP_REV0            0x044u /* int32_t m_compoundShapeRevision0 */
#define SJ_BT_ALGO_LIN_OFF_COMP_REV1            0x048u /* int32_t m_compoundShapeRevision1 */

#define SJ_BT_DISP_LIN_VSLOT_NEW_MANIFOLD       3u     /* vtbl[0x18 / 8]: getNewManifold */
#define SJ_BT_DISP_LIN_VSLOT_RELEASE_MANIFOLD   4u     /* vtbl[0x20 / 8]: releaseManifold */

#define SJ_BT_COWRAP_LIN_OFF_SHAPE              0x008u /* const btCollisionShape* m_shape */
#define SJ_BT_COWRAP_LIN_OFF_COL_OBJ            0x010u /* const btCollisionObject* m_collisionObject */
#define SJ_BT_COWRAP_LIN_OFF_WORLD_TR           0x018u /* const btTransform* m_worldTransform */

#define SJ_BT_MANRES_LIN_VSLOT_ADD_CONTACT      4u     /* vtbl[0x20 / 8]: addContactPoint */
#define SJ_BT_MANRES_LIN_OFF_MANIFOLD           0x008u /* btPersistentManifold* m_manifoldPtr */
#define SJ_BT_MANRES_LIN_OFF_BODY0_WRAP         0x010u /* const btCollisionObjectWrapper* m_body0Wrap */
#define SJ_BT_MANRES_LIN_OFF_BODY1_WRAP         0x018u /* const btCollisionObjectWrapper* m_body1Wrap */
#define SJ_BT_MANRES_LIN_OFF_PART_ID0           0x020u /* int32_t m_partId0 */
#define SJ_BT_MANRES_LIN_OFF_PART_ID1           0x024u /* int32_t m_partId1 */
#define SJ_BT_MANRES_LIN_OFF_INDEX0             0x028u /* int32_t m_index0 */
#define SJ_BT_MANRES_LIN_OFF_INDEX1             0x02cu /* int32_t m_index1 */

#define SJ_BT_MANIFOLD_LIN_OFF_BODY0            0x308u /* const btCollisionObject* btPersistentManifold::m_body0 */
#define SJ_BT_MANIFOLD_LIN_OFF_CACHED_POINTS    0x318u /* int32_t btPersistentManifold::m_cachedPoints */

typedef struct SjDbvtNode {
  float mins[4];             /* +0x00 */
  float maxs[4];             /* +0x10 */
  struct SjDbvtNode *parent; /* +0x20 */
  struct SjDbvtNode *child0; /* +0x28 (or btDbvtProxy* when child1 == NULL) */
  struct SjDbvtNode *child1; /* +0x30 */
} SjDbvtNode;

typedef struct SjBtBroadphasePair {
  void *proxy0;        /* +0x00 m_pProxy0 */
  void *proxy1;        /* +0x08 m_pProxy1 */
  void *algorithm;     /* +0x10 m_algorithm */
  void *internal_info; /* +0x18 m_internalInfo1 */
} SjBtBroadphasePair;

_Static_assert(offsetof(SjDbvtNode, mins) == 0x00, "SjDbvtNode.mins offset");
_Static_assert(offsetof(SjDbvtNode, maxs) == 0x10, "SjDbvtNode.maxs offset");
_Static_assert(sizeof(SjBtBroadphasePair) == 0x20, "SjBtBroadphasePair must be 0x20 bytes");
_Static_assert(SJ_ENT_OFF_CHILDREN_BEGIN + offsetof(SjGccVec, end) ==
               SJ_ENT_OFF_CHILDREN_END, "cEntity::mChildren SjGccVec layout");
_Static_assert(SJ_ENT_OFF_PLATFORM_CHILDREN_BEGIN + offsetof(SjGccVec, end) ==
               SJ_ENT_OFF_PLATFORM_CHILDREN_END, "cEntity::mPlatformChildren SjGccVec layout");
_Static_assert(SJ_ENT_OFF_COMPS_BEGIN + offsetof(SjGccVec, end) ==
               SJ_ENT_OFF_COMPS_END, "cEntity::mComponents SjGccVec layout");

typedef void (*bt_apply_damping_fn)(void *body, float dt);
typedef void (*bt_pred_integ_fn)(const void *body, float dt, void *out_tr);
typedef void (*bt_create_pred_fn)(void *world, float dt);
typedef void (*bt_uf_sort_fn)(void *uf);

static bt_apply_damping_fn g_orig_bt_apply_damping = NULL;
static bt_pred_integ_fn    g_orig_bt_pred_integ    = NULL;
static bt_create_pred_fn   g_orig_bt_create_pred   = NULL;
static bt_uf_sort_fn       g_orig_bt_uf_sort       = NULL;
static SjBtDampCache       g_bt_damp_cache;
static int32_t            *g_bt_uf_counts          = NULL;
static SjBtUfElem         *g_bt_uf_tmp             = NULL;
static int                 g_bt_uf_cap             = 0;

static void sj_bt_apply_damping_hook(void *body_ptr, float dt)
{
  uint8_t *body = (uint8_t *)body_ptr;
  float lin_d, ang_d;
  if (!g_opt_bt_step_fast || !body ||
      SJ_ABI_RD(uint8_t, body, SJ_BT_BODY_OFF_ADDITIONAL_DAMPING) != 0u) {
    g_orig_bt_apply_damping(body_ptr, dt);
    return;
  }
  lin_d = SJ_ABI_RD(float, body, SJ_BT_BODY_OFF_LINEAR_DAMPING);
  ang_d = SJ_ABI_RD(float, body, SJ_BT_BODY_OFF_ANGULAR_DAMPING);
  if (lin_d != 0.0f) {
    float f = sj_bt_damping_factor_cached(&g_bt_damp_cache, lin_d, dt);
    float *lv = SJ_ABI_PTR(float, body, SJ_BT_BODY_OFF_LINEAR_VELOCITY);
    lv[0] *= f;
    lv[1] *= f;
    lv[2] *= f;
  }
  if (ang_d != 0.0f) {
    float f = sj_bt_damping_factor_cached(&g_bt_damp_cache, ang_d, dt);
    float *av = SJ_ABI_PTR(float, body, SJ_BT_BODY_OFF_ANGULAR_VELOCITY);
    av[0] *= f;
    av[1] *= f;
    av[2] *= f;
  }
}

static void sj_bt_pred_integ_hook(const void *body_ptr, float dt, void *out_tr)
{
  if (g_opt_bt_step_fast &&
      sj_bt_predict_integrated_zero_angvel((const uint8_t *)body_ptr, dt, (uint8_t *)out_tr))
    return;
  g_orig_bt_pred_integ(body_ptr, dt, out_tr);
}

static void sj_bt_create_pred_contacts_hook(void *world_ptr, float dt)
{
  uint8_t *world = (uint8_t *)world_ptr;
  int32_t n, i;
  uint8_t **bodies;
  uint8_t use_ccd;

  if (!g_opt_bt_step_fast || !world ||
      SJ_ABI_RD(int32_t, world, SJ_BT_WORLD_LIN_OFF_PRED_MANIFOLDS_SIZE) > 0 ||
      sj_abi_rd_ptr(world, SJ_BT_WORLD_LIN_OFF_PRED_MANIFOLDS_DATA) != NULL) {
    g_orig_bt_create_pred(world_ptr, dt);
    return;
  }

  SJ_ABI_WR(uint8_t, world, SJ_BT_WORLD_LIN_OFF_PRED_MANIFOLDS_OWNS, 1u);
  sj_abi_wr_ptr(world, SJ_BT_WORLD_LIN_OFF_PRED_MANIFOLDS_DATA, NULL);
  SJ_ABI_WR(uint64_t, world, SJ_BT_WORLD_LIN_OFF_PRED_MANIFOLDS_SIZE, 0ULL);

  n = SJ_ABI_RD(int32_t, world, SJ_BT_WORLD_OFF_NON_STATIC_BODIES_COUNT);
  if (n <= 0)
    return;
  bodies = (uint8_t **)sj_abi_rd_ptr(world, SJ_BT_WORLD_OFF_NON_STATIC_BODIES_DATA);
  use_ccd = SJ_ABI_RD(uint8_t, world, SJ_BT_WORLD_OFF_DISPATCH_INFO_CCD);
  for (i = 0; i < n; i++) {
    uint8_t *body = bodies[i];
    SJ_ABI_WR(float, body, SJ_BT_BODY_OFF_HIT_FRACTION, 1.0f);
    if (use_ccd) {
      int32_t act = SJ_ABI_RD(int32_t, body, SJ_BT_BODY_OFF_ACTIVATION_STATE);
      if (act != 5 && act != 2 &&
          (SJ_ABI_RD(uint8_t, body, SJ_BT_BODY_OFF_COLLISION_FLAGS) & 3u) == 0u) {
        float ccd = SJ_ABI_RD(float, body, SJ_BT_BODY_OFF_CCD_MOTION_THRESHOLD);
        if (!(ccd * ccd == 0.0f)) {
          g_orig_bt_create_pred(world_ptr, dt);
          return;
        }
      }
    }
  }
}

static void sj_bt_uf_sort_islands_hook(void *uf_ptr)
{
  uint8_t *uf = (uint8_t *)uf_ptr;
  int n;
  SjBtUfElem *elems;

  if (!g_opt_bt_step_fast || !uf) {
    g_orig_bt_uf_sort(uf_ptr);
    return;
  }
  n = SJ_ABI_RD(int32_t, uf, SJ_BT_ARR_LIN_OFF_SIZE);
  if (n <= 0)
    return;
  elems = (SjBtUfElem *)sj_abi_rd_ptr(uf, SJ_BT_ARR_LIN_OFF_DATA);
  if (!elems)
    return;
  if (n > g_bt_uf_cap) {
    int new_cap = (n < 2048) ? 2048 : (n + (n >> 1));
    int32_t *nc = (int32_t *)realloc(g_bt_uf_counts, (size_t)new_cap * sizeof(int32_t));
    SjBtUfElem *nt = (SjBtUfElem *)realloc(g_bt_uf_tmp, (size_t)new_cap * sizeof(SjBtUfElem));
    if (nc) g_bt_uf_counts = nc;
    if (nt) g_bt_uf_tmp = nt;
    if (nc && nt) {
      g_bt_uf_cap = new_cap;
    } else {
      g_orig_bt_uf_sort(uf_ptr);
      return;
    }
  }
  if (!sj_bt_uf_sort_islands_kernel(elems, n, g_bt_uf_counts, g_bt_uf_tmp))
    g_orig_bt_uf_sort(uf_ptr);
}

static int install_opt_bt_step_fast(void)
{
  /* 0x36e6e0: endbr64; push rbx (1B); movaps xmm1,xmm0 (3B); mov rbx,rdi (3B) -> 7B stolen */
  static const uint8_t p_damp[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x53,0x0f,0x28,0xc8,0x48,0x89,0xfb, 0x48,0x83,0xec,0x10,0xf3
  };
  /* 0x36d5d0: endbr64; push r15 (2B); movaps xmm5,xmm0 (3B) -> 5B stolen */
  static const uint8_t p_pred_i[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x0f,0x28,0xe8, 0x66,0x0f,0xef,0xdb,0x41,0x56,0x41
  };
  /* 0x366f60: endbr64; push r15 (2B); push r14 (2B); push r13 (2B) -> 6B stolen */
  static const uint8_t p_pred_c[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x41,0x56,0x41,0x55, 0x41,0x54,0x55,0x31,0xed,0x53
  };
  /* 0x3c5830: endbr64; push r15 (2B); push r14 (2B); push r13 (2B) -> 6B stolen */
  static const uint8_t p_uf[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x41,0x56,0x41,0x55, 0x41,0x54,0x55,0x53,0x48,0x83
  };
  void *orig = NULL;
  int ok = 0;

  memset(&g_bt_damp_cache, 0, sizeof(g_bt_damp_cache));
  if (opt_install_callorig(DST_OFF_BT_APPLY_DAMPING, p_damp, 7,
                           (void *)sj_bt_apply_damping_hook, &orig, "bt_apply_damping_67b")) {
    g_orig_bt_apply_damping = (bt_apply_damping_fn)orig;
    ok |= 1;
  }
  orig = NULL;
  if (opt_install_callorig(DST_OFF_BT_PREDICT_INTEGRATED, p_pred_i, 5,
                           (void *)sj_bt_pred_integ_hook, &orig, "bt_pred_integ_67b")) {
    g_orig_bt_pred_integ = (bt_pred_integ_fn)orig;
    ok |= 2;
  }
  orig = NULL;
  if (opt_install_callorig(DST_OFF_BT_PRED_CONTACTS, p_pred_c, 6,
                           (void *)sj_bt_create_pred_contacts_hook, &orig, "bt_create_pred_67b")) {
    g_orig_bt_create_pred = (bt_create_pred_fn)orig;
    g_bt_pred_contacts_hooked = 1;
    ok |= 4;
  }
  orig = NULL;
  if (opt_install_callorig(DST_OFF_BT_UF_SORT_ISLANDS, p_uf, 6,
                           (void *)sj_bt_uf_sort_islands_hook, &orig, "bt_uf_sort_67b")) {
    g_orig_bt_uf_sort = (bt_uf_sort_fn)orig;
    ok |= 8;
  }
  return ok;
}

/* =========================================================================
** Opt 68C: Physics::SetShape Duplicate Inertia/MassProps/Tensor Elimination
** (0x12a5fb..0x12a623) + Cached-AABB btCompoundShape::calculateLocalInertia
** ========================================================================= */
typedef void (*bt_comp_calc_inertia_fn)(const void *shape, float mass,
                                        float *out_inertia);
static bt_comp_calc_inertia_fn g_orig_bt_comp_calc_inertia = NULL;

static void sj_bt_compound_calc_inertia_hook(const void *shape, float mass,
                                             float *out_inertia)
{
  const uint8_t *s = (const uint8_t *)shape;
  int32_t num_children = SJ_ABI_RD(int32_t, s, SJ_BT_COMP_SHAPE_LIN_OFF_NUM_CHILDREN);
  void *const *vtbl = *(void *const *const *)s;
  if (num_children > 0 &&
      vtbl[SJ_BT_SHAPE_LIN_VSLOT_GET_AABB] == (void *)(g_opt_pie + DST_OFF_BT_COMP_GET_AABB) &&
      vtbl[SJ_BT_SHAPE_LIN_VSLOT_GET_MARGIN] == (void *)(g_opt_pie + DST_OFF_BT_COMP_GET_MARGIN)) {
    sj_bt_compound_calc_inertia_r25(SJ_ABI_CPTR(float, s, SJ_BT_COMP_SHAPE_LIN_OFF_LOCAL_AABB_MIN),
                                    SJ_ABI_CPTR(float, s, SJ_BT_COMP_SHAPE_LIN_OFF_LOCAL_AABB_MAX),
                                    SJ_ABI_RD(float, s, SJ_BT_COMP_SHAPE_LIN_OFF_MARGIN),
                                    mass, out_inertia);
    return;
  }
  g_orig_bt_comp_calc_inertia(shape, mass, out_inertia);
}

static int install_opt_phys_setshape_fast(void)
{
  /* 68C-1: Exact 40B duplicate block at cPhysicsComponent::SetShape 0x12a5fb..0x12a623:
       mov rdi, [rbp+0x88]; mov rax, [rdi]; call [rax+0x40];
       mov rdi, [rbp+0x78]; movss xmm0, [rsp+0x4]; mov rsi, r12; call 0x36ebe0;
       mov rdi, [rbp+0x78]; call 0x36ed70 */
  static const uint8_t p_dup_setshape[SJ_DST_LINUX_PHYS_SETSHAPE_DUP_LEN] = {
    SJ_LIN_SIG_PHYS_SETSHAPE_DUP
  };
#if SJ_DST_LINUX_PHYS_SETSHAPE_DUP_LEN == 46u
  static const uint8_t r_flags_setshape[46] = {
    0x48,0x8b,0xbd,(uint8_t)SJ_PHYS_LIN_OFF_BODY,0x00,0x00,0x00,
    0x8b,0x87,0xe0,0x00,0x00,0x00,
    0x83,0xe0,0xfe,
    0x66,0x0f,0xef,0xc9,
    0xf3,0x0f,0x10,0x44,0x24,0x04,
    0x0f,0x2e,0xc1,
    0x7a,0x05,
    0x75,0x03,
    0x83,0xc8,0x01,
    0x89,0x87,0xe0,0x00,0x00,0x00,
    0x90,0x90,0x90,0x90
  };
#else
  static const uint8_t r_flags_setshape[40] = {
    0x48,0x8b,0x7d,0x78,
    0x8b,0x87,0xe0,0x00,0x00,0x00,
    0x83,0xe0,0xfe,
    0x66,0x0f,0xef,0xc9,
    0xf3,0x0f,0x10,0x44,0x24,0x04,
    0x0f,0x2e,0xc1,
    0x7a,0x05,
    0x75,0x03,
    0x83,0xc8,0x01,
    0x89,0x87,0xe0,0x00,0x00,0x00,
    0x90
  };
#endif
  int ok = 0;
  void *old_fn = NULL;

  if (opt_patch_code_bytes(DST_OFF_PHYS_SETSHAPE_DUP_SITE, p_dup_setshape, sizeof(p_dup_setshape),
                           r_flags_setshape, sizeof(r_flags_setshape), "phys_setshape_dedup_68c"))
    ok |= 1;

  /* 68C-2: Patch btCompoundShape::calculateLocalInertia vtable slot (+0x40). */
  if (opt_verify_vtable_slot(DST_OFF_BT_COMP_SHAPE_VTBL + SJ_BT_SHAPE_LIN_VOFF_GET_AABB,
                             DST_OFF_BT_COMP_GET_AABB, "bt_comp_getaabb_68c") &&
      opt_verify_vtable_slot(DST_OFF_BT_COMP_SHAPE_VTBL + SJ_BT_SHAPE_LIN_VOFF_GET_MARGIN,
                             DST_OFF_BT_COMP_GET_MARGIN, "bt_comp_getmargin_68c") &&
      opt_patch_vtable_slot(DST_OFF_BT_COMP_SHAPE_VTBL + SJ_BT_SHAPE_LIN_VOFF_CALC_INERTIA,
                            DST_OFF_BT_COMP_CALC_INERTIA,
                            (void *)sj_bt_compound_calc_inertia_hook,
                            &old_fn, "bt_comp_calc_inertia_68c")) {
    g_orig_bt_comp_calc_inertia = (bt_comp_calc_inertia_fn)old_fn;
    ok |= 2;
  }
  return ok;
}

/* =========================================================================
** Opt 69B: Fused Bullet integrateTransforms (0x3662f0) + updateInertiaTensor
** (0x36ed70) + updateActivationState (0x364210)
** ========================================================================= */
typedef void (*bt_integ_tr_fn)(void *world, float dt);
typedef void (*bt_upd_inert_fn)(void *body);
typedef void (*bt_upd_act_fn)(void *world, float dt);
static bt_integ_tr_fn  g_orig_bt_integrate_transforms = NULL;
static bt_upd_inert_fn g_orig_bt_update_inertia       = NULL;
static bt_upd_act_fn   g_orig_bt_update_activation    = NULL;

static void sj_bt_integrate_transforms_hook(void *world_ptr, float dt)
{
  typedef void (*bt_proceed_fn)(void *body, const uint8_t *tr);
  uint8_t *w = (uint8_t *)world_ptr;
  int32_t n = SJ_ABI_RD(int32_t, w, SJ_BT_WORLD_OFF_NON_STATIC_BODIES_COUNT);
  uint8_t **bodies;
  int32_t i;
  int use_ccd;

  if (n <= 0)
    return;
  /* If continuous predictive manifolds are active, defer to stock so post-loop runs. */
  if (SJ_ABI_RD(uint8_t, w, SJ_BT_WORLD_LIN_OFF_CREATE_PRED_CONTACTS) != 0u &&
      SJ_ABI_RD(int32_t, w, SJ_BT_WORLD_LIN_OFF_PRED_MANIFOLDS_SIZE) > 0) {
    g_orig_bt_integrate_transforms(world_ptr, dt);
    return;
  }

  bodies = (uint8_t **)sj_abi_rd_ptr(w, SJ_BT_WORLD_OFF_NON_STATIC_BODIES_DATA);
  use_ccd = (SJ_ABI_RD(uint8_t, w, SJ_BT_WORLD_OFF_DISPATCH_INFO_CCD) != 0u) ? 1 : 0;

  for (i = 0; i < n; i++) {
    uint8_t *body = bodies[i];
    int32_t act;
    if (i + 2 < n)
      __builtin_prefetch(bodies[i + 2], 1, 1);
    SJ_ABI_WR(float, body, SJ_BT_BODY_OFF_HIT_FRACTION, 1.0f);
    act = SJ_ABI_RD(int32_t, body, SJ_BT_BODY_OFF_ACTIVATION_STATE);
    if (act == 5 || act == 2 ||
        (SJ_ABI_RD(uint32_t, body, SJ_BT_BODY_OFF_COLLISION_FLAGS) & 3u) != 0u)
      continue;
    if (sj_bt_integrate_body_zero_angvel_r26(body, dt, use_ccd))
      continue;
    /* Fallback for rare rotating / CCD-active body: stock predict + proceed. */
    {
      uint8_t pred_tr[64];
      if (g_orig_bt_pred_integ)
        g_orig_bt_pred_integ(body, dt, pred_tr);
      else
        ((bt_pred_integ_fn)(g_opt_pie + DST_OFF_BT_PREDICT_INTEGRATED))(body, dt, pred_tr);
      ((bt_proceed_fn)(g_opt_pie + DST_OFF_BT_PROCEED_TO_TR))(body, pred_tr);
    }
  }
}

static void sj_bt_update_inertia_hook(void *body_ptr)
{
  if (sj_bt_update_inertia_tensor_fast_r26((uint8_t *)body_ptr))
    return;
  g_orig_bt_update_inertia(body_ptr);
}

static void sj_bt_update_activation_hook(void *world_ptr, float dt)
{
  uint8_t *w = (uint8_t *)world_ptr;
  int32_t n = SJ_ABI_RD(int32_t, w, SJ_BT_WORLD_OFF_NON_STATIC_BODIES_COUNT);
  uint8_t **bodies;
  uint8_t disable_deact;
  float deact_time;
  int32_t i;

  if (n <= 0)
    return;
  bodies = (uint8_t **)sj_abi_rd_ptr(w, SJ_BT_WORLD_OFF_NON_STATIC_BODIES_DATA);
  disable_deact = *(const uint8_t *)(g_opt_pie + DST_OFF_BT_DISABLE_DEACT_B);
  deact_time = *(const float *)(g_opt_pie + DST_OFF_BT_DEACT_TIME_F32);

  for (i = 0; i < n; i++) {
    uint8_t *body = bodies[i];
    if (i + 2 < n)
      __builtin_prefetch(bodies[i + 2], 1, 1);
    if (!body)
      continue;
    sj_bt_update_activation_body_r26(body, dt, disable_deact, deact_time);
  }
}

static int install_opt_bt_integ_fast(void)
{
  /* 69B-1: 0x3662f0: endbr64; push r15 (2B); mov r15, rdi (3B) -> 5B stolen */
  static const uint8_t p_integ[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x49,0x89,0xff, 0x41,0x56,0x41,0x55,0x41,0x54,0x55
  };
  /* 69B-2: 0x36ed70: endbr64; movss xmm1, [rdi+0x18] (5B) -> 5B stolen */
  static const uint8_t p_inert[16] = {
    0xf3,0x0f,0x1e,0xfa, 0xf3,0x0f,0x10,0x4f,0x18, 0xf3,0x0f,0x10,0x77,0x1c,0xc7,0x87
  };
  /* 69B-3: 0x364210: endbr64; push r12 (2B); push rbp (1B); push rbx (1B); sub rsp, 0x10 (4B) -> 8B stolen */
  static const uint8_t p_act[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x54,0x55,0x53,0x48,0x83,0xec,0x10, 0x8b,0x87,0x44,0x01
  };
  static const uint8_t endbr64[4] = { 0xf3,0x0f,0x1e,0xfa };
  void *orig = NULL;
  int ok = 0;

  if (opt_verify_bytes(DST_OFF_BT_PROCEED_TO_TR, endbr64, 4, "bt_proceed_69b") &&
      opt_install_callorig(DST_OFF_BT_INTEG_TRANSFORMS, p_integ, 5,
                           (void *)sj_bt_integrate_transforms_hook, &orig,
                           "bt_integ_tr_69b")) {
    g_orig_bt_integrate_transforms = (bt_integ_tr_fn)orig;
    g_bt_integ_hooked = 1;
    ok |= 1;
  }
  orig = NULL;
  if (opt_install_callorig(DST_OFF_BT_UPDATE_INERTIA, p_inert, 5,
                           (void *)sj_bt_update_inertia_hook, &orig,
                           "bt_upd_inert_69b")) {
    g_orig_bt_update_inertia = (bt_upd_inert_fn)orig;
    ok |= 2;
  }
  orig = NULL;
  if (opt_install_callorig(DST_OFF_BT_UPDATE_ACT_STATE, p_act, 8,
                           (void *)sj_bt_update_activation_hook, &orig,
                           "bt_upd_act_69b")) {
    g_orig_bt_update_activation = (bt_upd_act_fn)orig;
    ok |= 4;
  }
  return ok;
}

/* =========================================================================
** Opt 70A: Bullet Physics Wave 5
**   70A-1: predictUnconstrainedMotion (0x364150, vtable 0x521df8+0x118)
**   70A-3: Fast cEntityManager::UpdateEntityPosition (0x1bb060)
**   70A-4: SSE2 btDbvtBroadphase::calculateOverlappingPairs cleanup loop (0x3949d2)
** ========================================================================= */
typedef void (*bt_pred_uncon_fn)(void *world, float dt);
static bt_pred_uncon_fn g_orig_bt_pred_uncon = NULL;
static SjBtDampCache g_bt_pred_damp_cache;

static void sj_bt_predict_unconstrained_motion_hook(void *world, float dt)
{
  typedef void (*bt_apply_damp_fn)(void *body, float dt);
  typedef void (*bt_pred_tr_fn)(void *body, float dt, void *out_tr);
  uint8_t *w = (uint8_t *)world;
  int n, i;
  uint8_t **bodies;
  bt_apply_damp_fn apply_damp;
  bt_pred_tr_fn pred_tr;

  if (!g_opt_bt_phys_r27 || !w) {
    g_orig_bt_pred_uncon(world, dt);
    return;
  }
  n = SJ_ABI_RD(int32_t, w, SJ_BT_WORLD_OFF_NON_STATIC_BODIES_COUNT);
  if (n <= 0)
    return;
  bodies = (uint8_t **)sj_abi_rd_ptr(w, SJ_BT_WORLD_OFF_NON_STATIC_BODIES_DATA);
  if (!bodies)
    return;
  apply_damp = (bt_apply_damp_fn)(g_opt_pie + DST_OFF_BT_APPLY_DAMPING_FN);
  pred_tr    = (bt_pred_tr_fn)(g_opt_pie + DST_OFF_BT_PRED_INTEG_TR_FN);

  for (i = 0; i < n; i++) {
    uint8_t *body = bodies[i];
    if (i + 2 < n)
      __builtin_prefetch(bodies[i + 2], 1, 1);
    if (!body || (SJ_ABI_RD(uint8_t, body, SJ_BT_BODY_OFF_COLLISION_FLAGS) & 0x03u) != 0u)
      continue;
    if (!sj_bt_predict_unconstrained_body_r27(body, dt, &g_bt_pred_damp_cache)) {
      apply_damp(body, dt);
      pred_tr(body, dt, SJ_ABI_PTR(uint8_t, body, SJ_BT_BODY_OFF_INTERP_WORLD_TRANSFORM));
    }
  }
}

typedef void (*em_update_ent_pos_fn)(void *em, void *ent,
                                     const float *old_pos, const float *new_pos);
static em_update_ent_pos_fn g_orig_em_update_ent_pos = NULL;

static void sj_em_update_entity_pos_hook(void *em, void *ent,
                                         const float *old_pos,
                                         const float *new_pos)
{
  uint8_t *e = (uint8_t *)ent;
  uint8_t *m = (uint8_t *)em;
  uint8_t sleep_on;
  float dx, dy, dz;
  static const float k_eps = 1.1920928955078125e-07f; /* 0x445e0c (FLT_EPSILON) */

  if (!g_opt_bt_phys_r27 || !m || !e || !old_pos || !new_pos) {
    g_orig_em_update_ent_pos(em, ent, old_pos, new_pos);
    return;
  }
  if (SJ_ABI_RD(uint8_t, e, SJ_ENT_OFF_IN_SPATIAL_HASH) == 0u)
    return;
  dx = new_pos[0] - old_pos[0];
  dy = new_pos[1] - old_pos[1];
  dz = new_pos[2] - old_pos[2];
  if (fabsf(dx) <= k_eps && fabsf(dy) <= k_eps && fabsf(dz) <= k_eps)
    return;
  sj_fe_inval_pos_cells_r34(e, (const uint8_t *)sj_abi_rd_ptr(m, SJ_EM_OFF_SPATIAL_HASH),
                            old_pos[0], old_pos[2], new_pos[0], new_pos[2]);

  sleep_on = SJ_ABI_RD(uint8_t, m, SJ_EM_OFF_SLEEP_ON);
  if (g_orig_sh_update_pos &&
      sj_em_update_pos_can_fast_r27(e, sleep_on, dx, dy, dz)) {
    void *sh = sj_abi_rd_ptr(m, SJ_EM_OFF_SPATIAL_HASH);
    if (sh) {
      float xz[2];
      xz[0] = SJ_ABI_RD(float, e, SJ_ENT_OFF_CACHED_POS_X);
      xz[1] = SJ_ABI_RD(float, e, SJ_ENT_OFF_CACHED_POS_Z);
      sj_sh_update_pos_hook(sh, e, xz);
      return;
    }
  }
  /* Opt 74B-1: Classified-child passthrough for UpdateEntityPosition when root
     has only transformless classified children (e.g. inventoryitem_classified). */
  if (g_opt_bt_sync_slab_r31 && g_orig_sh_update_pos &&
      sj_abi_vec_begin(e, SJ_ENT_OFF_CHILDREN_BEGIN) != sj_abi_vec_end(e, SJ_ENT_OFF_CHILDREN_END) &&
      sj_abi_vec_begin(e, SJ_ENT_OFF_PLATFORM_CHILDREN_BEGIN) == sj_abi_vec_end(e, SJ_ENT_OFF_PLATFORM_CHILDREN_END) &&
      !(sj_abi_rd_ptr(e, SJ_ENT_LIN_OFF_AWAKE_SH_NODE) != NULL &&
        SJ_ABI_RD(uint8_t, e, SJ_ENT_OFF_SLEEPING) == 0u) &&
#if SJ_DST_CONTRACT_EM_DEFERRED_POS_SLEEP
      (dx * dx + dy * dy + dz * dz <=
       (sleep_on != 0u ? 1.0f : 16000000000.0f)) &&
#else
      (sleep_on == 0u || (dx * dx + dy * dy + dz * dz <= 1.0f)) &&
#endif
      sj_ent_children_all_classified_r31(e)) {
    int root_has_pw = 0;
    const SjDstTagSet *rts = SJ_ABI_CPTR(SjDstTagSet, e, SJ_ENT_OFF_TAGSET);
    uint32_t rn = rts->count;
    if (rn > 0u) {
      const uint32_t *rtags = rts->data;
      if (!rtags) {
        root_has_pw = 1;
      } else {
        uint32_t lo = 0u, hi = rn;
        while (lo < hi) {
          uint32_t mid = lo + ((hi - lo) >> 1);
          if (rtags[mid] < DST_TAG_HASH_PLATFORM_WALK) lo = mid + 1u;
          else hi = mid;
        }
        if (lo < rn && rtags[lo] == DST_TAG_HASH_PLATFORM_WALK)
          root_has_pw = 1;
      }
    }
    if (!root_has_pw) {
      void *sh = sj_abi_rd_ptr(m, SJ_EM_OFF_SPATIAL_HASH);
      if (sh) {
        float xz[2];
        void **cbeg = sj_abi_vec_begin(e, SJ_ENT_OFF_CHILDREN_BEGIN);
        void **cend = sj_abi_vec_end(e, SJ_ENT_OFF_CHILDREN_END);
        xz[0] = SJ_ABI_RD(float, e, SJ_ENT_OFF_CACHED_POS_X);
        xz[1] = SJ_ABI_RD(float, e, SJ_ENT_OFF_CACHED_POS_Z);
        sj_sh_update_pos_hook(sh, e, xz);
        for (; cbeg < cend; cbeg++) {
          uint8_t *ch = (uint8_t *)(*cbeg);
          if (ch && SJ_ABI_RD(uint8_t, ch, SJ_ENT_OFF_IN_SPATIAL_HASH) != 0u) {
            float cxz[2];
            cxz[0] = SJ_ABI_RD(float, ch, SJ_ENT_OFF_CACHED_POS_X);
            cxz[1] = SJ_ABI_RD(float, ch, SJ_ENT_OFF_CACHED_POS_Z);
            sj_sh_update_pos_hook(sh, ch, cxz);
          }
        }
        return;
      }
    }
  }
  g_orig_em_update_ent_pos(em, ent, old_pos, new_pos);
}

static void sj_bt_dbvt_cleanup_pairs_r27(uint8_t *bp, uint8_t *pc_arr,
                                         void *disp, int32_t num_clean)
{
  typedef void (*rem_pair_fn)(void *pc, void *p0, void *p1, void *disp);
  int32_t cnt, cid, r13 = 0, idx;
  void *pc;

  if (__builtin_expect(g_bt_any_tombstones != 0, 0))
    sj_bt_flush_all_tombstones();

  cnt = SJ_ABI_RD(int32_t, pc_arr, SJ_BT_ARR_LIN_OFF_SIZE);
  cid = SJ_ABI_RD(int32_t, bp, SJ_BT_DBVT_BP_LIN_OFF_CID);

  if (cnt <= 0) {
    SJ_ABI_WR(int32_t, bp, SJ_BT_DBVT_BP_LIN_OFF_CID, 0);
    return;
  }
  if (num_clean <= 0) {
    SJ_ABI_WR(int32_t, bp, SJ_BT_DBVT_BP_LIN_OFF_CID, (cid + num_clean) % cnt);
    return;
  }

  idx = cid % cnt;
  if (idx < 0) idx += cnt;

  /* Fast non-mutating scan + single-pass bulk tombstone compaction when >= 64
     pairs separate on a stock btHashedOverlappingPairCache (e.g. 52,164 loot
     pairs separating on T_fell + 2..4: 9.8 ms -> < 0.4 ms). */
  pc = sj_abi_rd_ptr(bp, SJ_BT_DBVT_BP_LIN_OFF_PAIRCACHE);
  if (num_clean >= SJ_COMMON_BT_BULK_PAIR_THRESH && num_clean <= cnt &&
      sj_bt_can_bulk_tombstone(pc)) {
    SjBtBroadphasePair *pairs =
        (SjBtBroadphasePair *)sj_abi_rd_ptr(pc_arr, SJ_BT_ARR_LIN_OFF_DATA);
    int32_t sep_idx[SJ_COMMON_BT_BULK_PAIR_THRESH];
    void   *sep_p0[SJ_COMMON_BT_BULK_PAIR_THRESH];
    void   *sep_p1[SJ_COMMON_BT_BULK_PAIR_THRESH];
    int32_t sep_cnt = 0;
    int32_t step = 0;
    int32_t cur = idx;

    while (step < num_clean) {
      SjBtBroadphasePair *pair = &pairs[cur];
      uint8_t *p0 = (uint8_t *)pair->proxy0;
      uint8_t *p1 = (uint8_t *)pair->proxy1;
      const SjDbvtNode *n0 =
          (const SjDbvtNode *)sj_abi_rd_ptr(p0, SJ_BT_DBVT_PROXY_LIN_OFF_LEAF);
      const SjDbvtNode *n1 =
          (const SjDbvtNode *)sj_abi_rd_ptr(p1, SJ_BT_DBVT_PROXY_LIN_OFF_LEAF);
      int32_t next_idx = sj_bt_dbvt_next_idx_r27(cur, cnt);
      if (step + 1 < num_clean) {
        const SjBtBroadphasePair *npair = &pairs[next_idx];
        __builtin_prefetch(npair, 0, 1);
        __builtin_prefetch(npair->proxy0, 0, 1);
        __builtin_prefetch(npair->proxy1, 0, 1);
      }
      if (!sj_bt_dbvt_aabb_overlap_sse2_r27(n0->mins, n0->maxs, n1->mins, n1->maxs)) {
        sep_idx[sep_cnt] = cur;
        sep_p0[sep_cnt]  = p0;
        sep_p1[sep_cnt]  = p1;
        sep_cnt++;
        if (sep_cnt == SJ_COMMON_BT_BULK_PAIR_THRESH) {
          /* Switch to O(P) bulk tombstoning for all 64 buffered + remaining window! */
          bt_clean_pair_fn clean_fn = (bt_clean_pair_fn)(g_opt_pie + DST_OFF_BT_CLEAN_PAIR);
          int32_t k, total_sep = sep_cnt;
          int32_t new_cnt;
          SjBtAdjIndex *adj;
          for (k = 0; k < sep_cnt; k++) {
            SjBtBroadphasePair *pr = &pairs[sep_idx[k]];
            if (pr->algorithm != NULL)
              clean_fn(pc, (BtBroadphasePair *)pr, disp);
            pr->proxy0 = NULL;
            pr->proxy1 = NULL;
            pr->algorithm = NULL;
            pr->internal_info = NULL;
          }
          cur = next_idx;
          step++;
          for (; step < num_clean; step++) {
            SjBtBroadphasePair *pr = &pairs[cur];
            uint8_t *q0 = (uint8_t *)pr->proxy0;
            uint8_t *q1 = (uint8_t *)pr->proxy1;
            const SjDbvtNode *m0 =
                (const SjDbvtNode *)sj_abi_rd_ptr(q0, SJ_BT_DBVT_PROXY_LIN_OFF_LEAF);
            const SjDbvtNode *m1 =
                (const SjDbvtNode *)sj_abi_rd_ptr(q1, SJ_BT_DBVT_PROXY_LIN_OFF_LEAF);
            next_idx = sj_bt_dbvt_next_idx_r27(cur, cnt);
            if (step + 1 < num_clean) {
              const SjBtBroadphasePair *npair = &pairs[next_idx];
              __builtin_prefetch(npair, 0, 1);
              __builtin_prefetch(npair->proxy0, 0, 1);
              __builtin_prefetch(npair->proxy1, 0, 1);
            }
            if (!sj_bt_dbvt_aabb_overlap_sse2_r27(m0->mins, m0->maxs, m1->mins, m1->maxs)) {
              if (pr->algorithm != NULL)
                clean_fn(pc, (BtBroadphasePair *)pr, disp);
              pr->proxy0 = NULL;
              pr->proxy1 = NULL;
              pr->algorithm = NULL;
              pr->internal_info = NULL;
              total_sep++;
            }
            cur = next_idx;
          }
          /* Note: stock removeOverlappingPair does NOT touch gOverlappingPairs. */
          new_cnt = sj_common_bt_paircache_compact_and_rehash(pc);
          adj = sj_bt_get_adj(pc, 0);
          if (adj)
            sj_bt_adj_rebuild(adj, pc);
          if (new_cnt <= 0) {
            SJ_ABI_WR(int32_t, bp, SJ_BT_DBVT_BP_LIN_OFF_CID, 0);
          } else {
            int32_t rem_clean = num_clean - total_sep;
            if (rem_clean < 0) rem_clean = 0;
            cid = SJ_ABI_RD(int32_t, bp, SJ_BT_DBVT_BP_LIN_OFF_CID);
            SJ_ABI_WR(int32_t, bp, SJ_BT_DBVT_BP_LIN_OFF_CID, (cid + rem_clean) % new_cnt);
          }
          return;
        }
      }
      cur = next_idx;
      step++;
    }

    if (sep_cnt == 0) {
      SJ_ABI_WR(int32_t, bp, SJ_BT_DBVT_BP_LIN_OFF_CID, (cid + num_clean) % cnt);
      return;
    }
    /* 1 <= sep_cnt < 64: remove buffered separated pairs cleanly. */
    {
      void *const *pc_vtbl = *(void *const *const *)pc;
      rem_pair_fn rem_fn = (rem_pair_fn)pc_vtbl[SJ_BT_PAIRCACHE_LIN_VSLOT_REMOVE_PAIR];
      int32_t k;
      for (k = 0; k < sep_cnt; k++)
        rem_fn(pc, sep_p0[k], sep_p1[k], disp);
      cnt = SJ_ABI_RD(int32_t, pc_arr, SJ_BT_ARR_LIN_OFF_SIZE);
      if (cnt <= 0) {
        SJ_ABI_WR(int32_t, bp, SJ_BT_DBVT_BP_LIN_OFF_CID, 0);
      } else {
        int32_t rem_clean = num_clean - sep_cnt;
        cid = SJ_ABI_RD(int32_t, bp, SJ_BT_DBVT_BP_LIN_OFF_CID);
        SJ_ABI_WR(int32_t, bp, SJ_BT_DBVT_BP_LIN_OFF_CID, (cid + rem_clean) % cnt);
      }
      return;
    }
  }

  while (r13 < num_clean) {
    SjBtBroadphasePair *pairs =
        (SjBtBroadphasePair *)sj_abi_rd_ptr(pc_arr, SJ_BT_ARR_LIN_OFF_DATA);
    SjBtBroadphasePair *pair = &pairs[idx];
    uint8_t *p0 = (uint8_t *)pair->proxy0;
    uint8_t *p1 = (uint8_t *)pair->proxy1;
    const SjDbvtNode *n0 =
        (const SjDbvtNode *)sj_abi_rd_ptr(p0, SJ_BT_DBVT_PROXY_LIN_OFF_LEAF);
    const SjDbvtNode *n1 =
        (const SjDbvtNode *)sj_abi_rd_ptr(p1, SJ_BT_DBVT_PROXY_LIN_OFF_LEAF);
    int32_t next_idx = sj_bt_dbvt_next_idx_r27(idx, cnt);
    if (r13 + 1 < num_clean) {
      const SjBtBroadphasePair *npair = &pairs[next_idx];
      __builtin_prefetch(npair, 0, 1);
      __builtin_prefetch(npair->proxy0, 0, 1);
      __builtin_prefetch(npair->proxy1, 0, 1);
    }
    if (sj_bt_dbvt_aabb_overlap_sse2_r27(n0->mins, n0->maxs, n1->mins, n1->maxs)) {
      r13++;
      idx = next_idx;
    } else {
      void *pc = sj_abi_rd_ptr(bp, SJ_BT_DBVT_BP_LIN_OFF_PAIRCACHE);
      void *const *pc_vtbl = *(void *const *const *)pc;
      ((rem_pair_fn)pc_vtbl[SJ_BT_PAIRCACHE_LIN_VSLOT_REMOVE_PAIR])(pc, p0, p1, disp);
      num_clean--;
      cnt = SJ_ABI_RD(int32_t, pc_arr, SJ_BT_ARR_LIN_OFF_SIZE);
      if (r13 >= num_clean || cnt <= 0)
        break;
      cid = SJ_ABI_RD(int32_t, bp, SJ_BT_DBVT_BP_LIN_OFF_CID);
      idx = (cid + r13) % cnt;
      if (idx < 0) idx += cnt;
    }
  }
  if (cnt <= 0) {
    SJ_ABI_WR(int32_t, bp, SJ_BT_DBVT_BP_LIN_OFF_CID, 0);
  } else {
    cid = SJ_ABI_RD(int32_t, bp, SJ_BT_DBVT_BP_LIN_OFF_CID);
    SJ_ABI_WR(int32_t, bp, SJ_BT_DBVT_BP_LIN_OFF_CID, (cid + num_clean) % cnt);
  }
}

static int install_opt_bt_phys_r27(void)
{
  static const uint8_t endbr64[4] = { 0xf3, 0x0f, 0x1e, 0xfa };
  static const uint8_t p_upd_epos[16] = { SJ_LIN_SIG_EM_UPD_ENT_POS };
  /* 70A-4: 0x3949d2: xor r13d, r13d (3B); nopl (%rax) (3B); mov 0x114(%rbp), %eax (6B); add %r13d, %eax (3B) */
  static const uint8_t p_dbvt_clean[15] = {
    0x45,0x31,0xed, 0x0f,0x1f,0x00,
    0x8b,0x85,0x14,0x01,0x00,0x00,
    0x44,0x01,0xe8
  };
  void *orig = NULL;
  int ok = 0;

  /* 70A-1: Hook btDiscreteDynamicsWorld::predictUnconstrainedMotion via vtable slot. */
  if (opt_verify_bytes(DST_OFF_BT_APPLY_DAMPING_FN, endbr64, 4, "bt_apply_damp_70a") &&
      opt_verify_bytes(DST_OFF_BT_PRED_INTEG_TR_FN, endbr64, 4, "bt_pred_tr_70a") &&
      opt_patch_vtable_slot(DST_OFF_BT_PRED_UNCON_SLOT, DST_OFF_BT_PRED_UNCON_FN,
                            (void *)sj_bt_predict_unconstrained_motion_hook,
                            &orig, "bt_pred_uncon_70a")) {
    g_orig_bt_pred_uncon = (bt_pred_uncon_fn)orig;
    ok |= 1;
  }

  /* 70A-3: Hook cEntityManager::UpdateEntityPosition. */
  orig = NULL;
  if (opt_install_callorig(DST_OFF_EM_UPDATE_ENT_POS_FN, p_upd_epos, SJ_LIN_STOLEN_EM_UPD_ENT_POS,
                           (void *)sj_em_update_entity_pos_hook, &orig,
                           "em_upd_ent_pos_70a")) {
    g_orig_em_update_ent_pos = (em_update_ent_pos_fn)orig;
    g_em_update_ent_pos_hooked_r31 = 1;
    ok |= 2;
  }

  /* 70A-4: Mid-jmp trampoline at 0x3949d2 replacing btDbvtBroadphase cleanup loop. */
  if (opt_verify_bytes(DST_OFF_BT_DBVT_CLEANUP_SITE, p_dbvt_clean,
                       sizeof(p_dbvt_clean), "bt_dbvt_clean_70a")) {
    uint8_t *stub = opt_tramp_alloc(48);
    if (stub) {
      uintptr_t fn_addr = (uintptr_t)sj_bt_dbvt_cleanup_pairs_r27;
      intptr_t rel_end = (intptr_t)((g_opt_pie + DST_OFF_BT_DBVT_CLEANUP_END) -
                                    (uintptr_t)(stub + 42));
      if (rel_end >= INT32_MIN && rel_end <= INT32_MAX) {
        int32_t r_end = (int32_t)rel_end;
        memset(stub, 0x90, 48);
        /* 0: push rbx (disp now at 8(%rsp)) */
        stub[0] = 0x53;
        /* 1..3: mov rdi, rbp (bp) */
        stub[1] = 0x48; stub[2] = 0x89; stub[3] = 0xef;
        /* 4..6: mov rsi, r12 (pc_arr) */
        stub[4] = 0x4c; stub[5] = 0x89; stub[6] = 0xe6;
        /* 7..11: mov rdx, [rsp+8] (disp) */
        stub[7] = 0x48; stub[8] = 0x8b; stub[9] = 0x54; stub[10] = 0x24; stub[11] = 0x08;
        /* 12..13: mov ecx, ebx (num_clean) */
        stub[12] = 0x89; stub[13] = 0xd9;
        /* 14..16: mov rbx, rsp */
        stub[14] = 0x48; stub[15] = 0x89; stub[16] = 0xe3;
        /* 17..20: and rsp, -16 (16-byte ABI stack alignment) */
        stub[17] = 0x48; stub[18] = 0x83; stub[19] = 0xe4; stub[20] = 0xf0;
        /* 21..30: movabs rax, sj_bt_dbvt_cleanup_pairs_r27 */
        stub[21] = 0x48; stub[22] = 0xb8;
        memcpy(stub + 23, &fn_addr, sizeof(fn_addr));
        /* 31..32: call rax */
        stub[31] = 0xff; stub[32] = 0xd0;
        /* 33..35: mov rsp, rbx */
        stub[33] = 0x48; stub[34] = 0x89; stub[35] = 0xdc;
        /* 36: pop rbx */
        stub[36] = 0x5b;
        /* 37..41: jmp 0x394a90 */
        stub[37] = 0xe9;
        memcpy(stub + 38, &r_end, sizeof(r_end));
        if (opt_patch_mid_jmp(DST_OFF_BT_DBVT_CLEANUP_SITE, p_dbvt_clean,
                              sizeof(p_dbvt_clean), stub, 6, "bt_dbvt_clean_70a"))
          ok |= 4;
      }
    }
  }
  return ok;
}

/* Opt 69D-2: Fast cEntity::SetParent component vtbl[0x78] loop skipping noop
   0x06ea10 (endbr64; ret) components. */
static void sj_ent_notify_parent_changed_r26(void *ent_ptr)
{
  typedef void (*comp_onparent_vfn)(void *comp, void *parent);
  uint8_t *ent = (uint8_t *)ent_ptr;
  void **cbeg = sj_abi_vec_begin(ent, SJ_ENT_OFF_COMPS_BEGIN);
  void **cend = sj_abi_vec_end(ent, SJ_ENT_OFF_COMPS_END);
  void *noop = (void *)(g_opt_pie + DST_OFF_COMP_ONPARENT_NOOP);
  for (; cbeg < cend; cbeg++) {
    void *c = *cbeg;
    void *fn78 = (*(void *const *const *)c)[SJ_COMP_LIN_VSLOT_ON_PARENT_CHANGED];
    if (fn78 != noop)
      ((comp_onparent_vfn)fn78)(c, sj_abi_rd_ptr(ent, SJ_ENT_OFF_PARENT));
  }
}

static int install_opt_setparent_noop_skip(void)
{
  static const uint8_t p_noop[5] = { 0xf3,0x0f,0x1e,0xfa, 0xc3 };
  static const uint8_t p_l1[16] = {
    0x4c,0x8b,0xa5,0xd0,0x00,0x00,0x00,
    0x4c,0x3b,0xa5,0xd8,0x00,0x00,0x00,
    0x74,0x26
  };
  static const uint8_t p_l2[16] = {
    0x48,0x8b,0x9d,0xd0,0x00,0x00,0x00,
    0x48,0x3b,0x9d,0xd8,0x00,0x00,0x00,
    0x74,0x1d
  };
  static const uintptr_t sites[2] = { DST_OFF_ENT_SETPARENT_LOOP1, DST_OFF_ENT_SETPARENT_LOOP2 };
  static const uintptr_t ends[2]  = { DST_OFF_ENT_SETPARENT_LOOP1_END, DST_OFF_ENT_SETPARENT_LOOP2_END };
  const uint8_t *pats[2] = { p_l1, p_l2 };
  int i, ok = 0;

  if (!opt_verify_bytes(DST_OFF_COMP_ONPARENT_NOOP, p_noop, sizeof(p_noop), "comp_onparent_noop_69d"))
    return 0;

  for (i = 0; i < 2; i++) {
    uint8_t *stub = opt_tramp_alloc(32);
    uintptr_t fn_p = (uintptr_t)sj_ent_notify_parent_changed_r26;
    intptr_t rel_end;
    int32_t r_end;
    if (!stub) continue;
    rel_end = (intptr_t)((g_opt_pie + ends[i]) - (uintptr_t)(stub + 20));
    if (rel_end < INT32_MIN || rel_end > INT32_MAX) continue;
    r_end = (int32_t)rel_end;
    memset(stub, 0x90, 32);
    /* 0..2: mov rdi, rbp (ent) */
    stub[0] = 0x48; stub[1] = 0x89; stub[2] = 0xef;
    /* 3..12: movabs rax, sj_ent_notify_parent_changed_r26 */
    stub[3] = 0x48; stub[4] = 0xb8;
    memcpy(stub + 5, &fn_p, sizeof(fn_p));
    /* 13..14: call rax */
    stub[13] = 0xff; stub[14] = 0xd0;
    /* 15..19: jmp ends[i] */
    stub[15] = 0xe9;
    memcpy(stub + 16, &r_end, sizeof(r_end));
    if (opt_patch_mid_jmp(sites[i], pats[i], 16, stub, 5, "ent_setparent_noop_69d"))
      ok |= (1 << i);
  }
  return ok;
}

/* Both SetSleeping branches start by loading the Lua callback name.
   A proven no-op returns via the stock epilogue. Otherwise resume at the
   shared lua_getfield tail with the original name and entity. */
static int install_sleep_transition(uintptr_t site, const uint8_t *pattern, size_t size,
                                    int stolen, uintptr_t probe, uintptr_t name,
                                    const char *label)
{
  uint8_t *stub = opt_tramp_alloc(48);
  intptr_t ret, tail;
  int32_t rret, rtail;
  if (!stub) return 0;
  ret = (intptr_t)((g_opt_pie + DST_OFF_ENT_SETSLEEP_RET) - (uintptr_t)(stub + 23));
  tail = (intptr_t)((g_opt_pie + DST_OFF_ENT_LUA_CALL_TAIL) - (uintptr_t)(stub + 38));
  if (ret < INT32_MIN || ret > INT32_MAX || tail < INT32_MIN || tail > INT32_MAX)
    return 0;
  rret = (int32_t)ret;
  rtail = (int32_t)tail;
  memcpy(stub, (const uint8_t[]){0x48,0x89,0xdf,0x48,0xb8}, 5); /* mov rdi,rbx; movabs rax,probe */
  memcpy(stub + 5, &probe, sizeof(probe));
  memcpy(stub + 13, (const uint8_t[]){0xff,0xd0,0x85,0xc0,0x0f,0x85}, 6); /* call rax; test eax,eax; jnz */
  memcpy(stub + 19, &rret, sizeof(rret));
  stub[23] = 0x48; stub[24] = 0xba; /* movabs rdx,name */
  memcpy(stub + 25, &name, sizeof(name));
  stub[33] = 0xe9;
  memcpy(stub + 34, &rtail, sizeof(rtail));
  return opt_patch_mid_jmp(site, pattern, size, stub, stolen, label);
}

static int install_opt_wake_hooks(int with_sleep)
{
  /* 0x1aa6e9: pop rbx; pop rbp; pop r12; ret (5B) */
  static const uint8_t p_ret[5] = {
    0x5b,0x5d,0x41,0x5c,0xc3
  };
  static const uint8_t p_sleep[9] = {
    0x48,0x8d,0x15, SJ_REL32_BYTES(DST_OFF_STR_ON_ENTITY_SLEEP, DST_OFF_ENT_SLEEP_BRANCH + 7UL), 0xeb,0x35
  };
  static const uint8_t p_wake[31] = { SJ_LIN_SIG_ENT_WAKE_BRANCH };
  if (!opt_verify_bytes(DST_OFF_ENT_SETSLEEP_RET, p_ret, sizeof(p_ret), "ent_setsleep_ret") ||
      !opt_verify_bytes(DST_OFF_ENT_WAKE_BRANCH, p_wake, sizeof(p_wake), "ent_wake_branch"))
    return 0;
  g_wake_branch_hooked = install_sleep_transition(
      DST_OFF_ENT_WAKE_BRANCH, p_wake, sizeof(p_wake), 7,
      (uintptr_t)sj_on_entity_wake_intercept, g_opt_pie + DST_OFF_STR_ON_ENTITY_WAKE,
      "ent_wake_skip");
  if (with_sleep && g_wake_branch_hooked &&
      opt_verify_bytes(DST_OFF_ENT_SLEEP_BRANCH, p_sleep, sizeof(p_sleep), "ent_sleep_branch"))
    g_sleep_branch_hooked = install_sleep_transition(
        DST_OFF_ENT_SLEEP_BRANCH, p_sleep, sizeof(p_sleep), 9,
        (uintptr_t)sj_on_entity_sleep_intercept, g_opt_pie + DST_OFF_STR_ON_ENTITY_SLEEP,
        "ent_sleep_skip");
  return g_wake_branch_hooked;
}

/* =========================================================================
** Opt 21: Bullet Physics Overhaul (21A, 21B, 21C, 21D)
** ========================================================================= */

typedef void (*bt_algo_dtor_fn)(void *algo);
typedef void (*bt_algo_process_fn)(void *algo, const void *body0Wrap,
                                   const void *body1Wrap,
                                   const void *dispatchInfo, void *resultOut);
typedef void (*bt_algo_get_manifolds_fn)(void *algo, void *manifoldArray);
typedef void (*bt_upd_single_aabb_fn)(void *world, void *colObj);

static bt_algo_dtor_fn          g_orig_bt_cc_dtor          = NULL;
static bt_algo_dtor_fn          g_orig_bt_cc_del_dtor      = NULL;
static bt_algo_process_fn       g_orig_bt_cc_process       = NULL;
static bt_algo_get_manifolds_fn g_orig_bt_cc_get_manifolds = NULL;

static bt_algo_dtor_fn          g_orig_bt_comp_dtor          = NULL;
static bt_algo_dtor_fn          g_orig_bt_comp_del_dtor      = NULL;
static bt_algo_process_fn       g_orig_bt_comp_process       = NULL;
static bt_algo_get_manifolds_fn g_orig_bt_comp_get_manifolds = NULL;

static bt_upd_single_aabb_fn    g_orig_bt_upd_single_aabb  = NULL;

/* Pure analytical closest-point contact between two 3D capsules/spheres.
   c0, u0 (unit axis), h0 (half-height; 0 for sphere), r0 (outer radius).
   normalOnB points from body1 (B) toward body0 (A); pointOnB lies on B. */
SJ_OPT_API void sj_bt_capsule_capsule_contact(const float c0[3], const float u0[3],
                                              float h0, float r0,
                                              const float c1[3], const float u1[3],
                                              float h1, float r1,
                                              float normalOnB[3], float pointOnB[3],
                                              float *out_depth)
{
  float p0[3], p1[3];

  if (h0 <= 0.0f && h1 <= 0.0f) {
    /* Sphere vs Sphere */
    p0[0] = c0[0]; p0[1] = c0[1]; p0[2] = c0[2];
    p1[0] = c1[0]; p1[1] = c1[1]; p1[2] = c1[2];
  } else if (u0[0] == 0.0f && u0[2] == 0.0f && u1[0] == 0.0f && u1[2] == 0.0f &&
             fabsf(u0[1]) > 0.99999f && fabsf(u1[1]) > 0.99999f) {
    /* Fast-path: vertical parallel Y-capsules (99.9% of DST server entities). */
    float a0 = c0[1] - h0, b0 = c0[1] + h0;
    float a1 = c1[1] - h1, b1 = c1[1] + h1;
    float y0, y1;
    if (b0 < a1) {
      y0 = b0; y1 = a1;
    } else if (b1 < a0) {
      y0 = a0; y1 = b1;
    } else {
      float lo = (a0 > a1) ? a0 : a1;
      float hi = (b0 < b1) ? b0 : b1;
      y0 = y1 = 0.5f * (lo + hi);
    }
    p0[0] = c0[0]; p0[1] = y0; p0[2] = c0[2];
    p1[0] = c1[0]; p1[1] = y1; p1[2] = c1[2];
  } else {
    /* General 3D segment-segment closest points (Ericson RTCD 5.1.9).
       Segment 0: [c0 - h0*u0, c0 + h0*u0], parameter s in [-h0, +h0].
       Segment 1: [c1 - h1*u1, c1 + h1*u1], parameter t in [-h1, +h1]. */
    float rx = c0[0] - c1[0];
    float ry = c0[1] - c1[1];
    float rz = c0[2] - c1[2];
    float b = u0[0]*u1[0] + u0[1]*u1[1] + u0[2]*u1[2];
    float c = u0[0]*rx + u0[1]*ry + u0[2]*rz;
    float f = u1[0]*rx + u1[1]*ry + u1[2]*rz;
    float s = 0.0f, t = 0.0f;

    if (h0 <= 0.0f) {
      s = 0.0f;
      t = f;
      if (t < -h1) t = -h1;
      else if (t > h1) t = h1;
    } else if (h1 <= 0.0f) {
      t = 0.0f;
      s = -c;
      if (s < -h0) s = -h0;
      else if (s > h0) s = h0;
    } else {
      float denom = 1.0f - b * b;
      if (denom > 1e-6f) {
        s = (b * f - c) / denom;
        if (s < -h0) s = -h0;
        else if (s > h0) s = h0;
      } else {
        /* Nearly parallel: pick midpoint of projected overlap on segment 0. */
        float q_lo = -c - fabsf(b) * h1;
        float q_hi = -c + fabsf(b) * h1;
        if (q_lo < -h0) q_lo = -h0;
        if (q_hi > h0)  q_hi = h0;
        s = (q_lo <= q_hi) ? (0.5f * (q_lo + q_hi)) : ((q_lo > h0) ? h0 : -h0);
      }
      t = b * s + f;
      if (t < -h1) {
        t = -h1;
        s = -b * h1 - c;
        if (s < -h0) s = -h0;
        else if (s > h0) s = h0;
      } else if (t > h1) {
        t = h1;
        s = b * h1 - c;
        if (s < -h0) s = -h0;
        else if (s > h0) s = h0;
      }
    }
    p0[0] = c0[0] + s * u0[0];
    p0[1] = c0[1] + s * u0[1];
    p0[2] = c0[2] + s * u0[2];
    p1[0] = c1[0] + t * u1[0];
    p1[1] = c1[1] + t * u1[1];
    p1[2] = c1[2] + t * u1[2];
  }

  {
    float dx = p0[0] - p1[0];
    float dy = p0[1] - p1[1];
    float dz = p0[2] - p1[2];
    float dist_sq = dx*dx + dy*dy + dz*dz;
    float dist = sqrtf(dist_sq);
    float nx, ny, nz;

    if (dist > 1e-6f) {
      float inv = 1.0f / dist;
      nx = dx * inv;
      ny = dy * inv;
      nz = dz * inv;
    } else {
      /* Matches Bullet btSphereSphereCollisionAlgorithm fallback (1, 0, 0). */
      nx = 1.0f; ny = 0.0f; nz = 0.0f;
    }
    normalOnB[0] = nx;
    normalOnB[1] = ny;
    normalOnB[2] = nz;
    pointOnB[0] = p1[0] + nx * r1;
    pointOnB[1] = p1[1] + ny * r1;
    pointOnB[2] = p1[2] + nz * r1;
    *out_depth = dist - (r0 + r1);
  }
}

/* Pure analytical contact between Capsule/Sphere and StaticPlane (dot(N, X) = planeD).
   If is_swapped == 0: body0 = Capsule/Sphere, body1 = Plane (normalOnB = +N).
   If is_swapped != 0: body0 = Plane, body1 = Capsule/Sphere (normalOnB = -N). */
SJ_OPT_API void sj_bt_capsule_plane_contact(const float c[3], const float u[3],
                                            float h, float r,
                                            const float planeN[3], float planeD,
                                            int is_swapped,
                                            float normalOnB[3], float pointOnB[3],
                                            float *out_depth)
{
  float pe[3];
  float signed_dist;

  if (h > 0.0f) {
    float un = u[0]*planeN[0] + u[1]*planeN[1] + u[2]*planeN[2];
    float sign = (un >= 0.0f) ? -h : h;
    pe[0] = c[0] + sign * u[0];
    pe[1] = c[1] + sign * u[1];
    pe[2] = c[2] + sign * u[2];
  } else {
    pe[0] = c[0]; pe[1] = c[1]; pe[2] = c[2];
  }

  signed_dist = (pe[0]*planeN[0] + pe[1]*planeN[1] + pe[2]*planeN[2]) - planeD;
  *out_depth = signed_dist - r;

  if (!is_swapped) {
    normalOnB[0] = planeN[0];
    normalOnB[1] = planeN[1];
    normalOnB[2] = planeN[2];
    pointOnB[0] = pe[0] - signed_dist * planeN[0];
    pointOnB[1] = pe[1] - signed_dist * planeN[1];
    pointOnB[2] = pe[2] - signed_dist * planeN[2];
  } else {
    normalOnB[0] = -planeN[0];
    normalOnB[1] = -planeN[1];
    normalOnB[2] = -planeN[2];
    pointOnB[0] = pe[0] - r * planeN[0];
    pointOnB[1] = pe[1] - r * planeN[1];
    pointOnB[2] = pe[2] - r * planeN[2];
  }
}

/* Compute world center and world Y-axis of (parentTr * childTr).
   Bullet btTransform layout: 3 rows of 4 floats (basis 0..11) + origin (12..15). */
static inline void sj_bt_compose_center_yaxis(const float *pTr, const float *cTr,
                                              float out_center[3], float out_yaxis[3])
{
  /* center = pR * cT + pT */
  float cx = cTr[12], cy = cTr[13], cz = cTr[14];
  out_center[0] = pTr[0]*cx + pTr[1]*cy + pTr[2]*cz + pTr[12];
  out_center[1] = pTr[4]*cx + pTr[5]*cy + pTr[6]*cz + pTr[13];
  out_center[2] = pTr[8]*cx + pTr[9]*cy + pTr[10]*cz + pTr[14];

  /* yaxis = pR * (cR * (0,1,0)) = pR * (cTr[1], cTr[5], cTr[9]) */
  float ux = cTr[1], uy = cTr[5], uz = cTr[9];
  out_yaxis[0] = pTr[0]*ux + pTr[1]*uy + pTr[2]*uz;
  out_yaxis[1] = pTr[4]*ux + pTr[5]*uy + pTr[6]*uz;
  out_yaxis[2] = pTr[8]*ux + pTr[9]*uy + pTr[10]*uz;
}

static inline int sj_bt_extract_single_cap_or_sphere(const uint8_t *comp_shape,
                                                     const float *parent_tr,
                                                     float out_c[3], float out_u[3],
                                                     float *out_h, float *out_r)
{
  const uint8_t *child;
  const uint8_t *cs;
  int stype;
  const float *scale, *dims;

  if (SJ_ABI_RD(int32_t, comp_shape, SJ_BT_SHAPE_LIN_OFF_TYPE) != SJ_BT_PROXYTYPE_COMPOUND)
    return 0;
  if (SJ_ABI_RD(int32_t, comp_shape, SJ_BT_COMP_SHAPE_LIN_OFF_NUM_CHILDREN) != 1)
    return 0;
  child = (const uint8_t *)sj_abi_rd_ptr(comp_shape, SJ_BT_COMP_SHAPE_LIN_OFF_CHILDREN_DATA);
  if (!child) return 0;
  cs = (const uint8_t *)sj_abi_rd_ptr(child, SJ_BT_COMP_CHILD_LIN_OFF_SHAPE);
  if (!cs) return 0;
  stype = SJ_ABI_RD(int32_t, cs, SJ_BT_SHAPE_LIN_OFF_TYPE);
  if (stype != SJ_BT_PROXYTYPE_SPHERE && stype != SJ_BT_PROXYTYPE_CAPSULE)
    return 0;
  if (stype == SJ_BT_PROXYTYPE_CAPSULE &&
      SJ_ABI_RD(int32_t, cs, SJ_BT_CAPSULE_LIN_OFF_UP_AXIS) != 1) /* Y-capsule only */
    return 0;
  scale = SJ_ABI_CPTR(float, cs, SJ_BT_CONVEX_LIN_OFF_LOCAL_SCALING);
  if (scale[0] != 1.0f || scale[1] != 1.0f || scale[2] != 1.0f)
    return 0;

  dims = SJ_ABI_CPTR(float, cs, SJ_BT_CONVEX_LIN_OFF_IMPLICIT_DIMS);
  sj_bt_compose_center_yaxis(parent_tr,
                             SJ_ABI_CPTR(float, child, SJ_BT_COMP_CHILD_LIN_OFF_TRANSFORM),
                             out_c, out_u);
  *out_r = dims[0];
  *out_h = (stype == SJ_BT_PROXYTYPE_CAPSULE) ? dims[1] : 0.0f;
  return 1;
}

static void sj_bt_release_owned_manifold(uint8_t *algo)
{
  typedef void (*disp_release_fn)(void *disp, void *manifold);
  if (SJ_ABI_RD(uint8_t, algo, SJ_BT_ALGO_LIN_OFF_OWNS_MANIFOLD) != 0u) {
    void *m = sj_abi_rd_ptr(algo, SJ_BT_ALGO_LIN_OFF_MANIFOLD);
    SJ_ABI_WR(uint8_t, algo, SJ_BT_ALGO_LIN_OFF_OWNS_MANIFOLD, 0u);
    sj_abi_wr_ptr(algo, SJ_BT_ALGO_LIN_OFF_MANIFOLD, NULL);
    if (m) {
      void *disp = sj_abi_rd_ptr(algo, SJ_BT_ALGO_LIN_OFF_DISPATCHER);
      if (disp) {
        void *const *vtbl = *(void *const *const *)disp;
        ((disp_release_fn)vtbl[SJ_BT_DISP_LIN_VSLOT_RELEASE_MANIFOLD])(disp, m);
      }
    }
  }
}

static void sj_bt_manifold_array_push(void *manifoldArray, void *m)
{
  typedef void *(*bt_alloc_fn)(size_t sz, int align);
  typedef void  (*bt_free_fn)(void *ptr);
  uint8_t *arr = (uint8_t *)manifoldArray;
  int sz = SJ_ABI_RD(int32_t, arr, SJ_BT_ARR_LIN_OFF_SIZE);
  int cap = SJ_ABI_RD(int32_t, arr, SJ_BT_ARR_LIN_OFF_CAPACITY);
  void **data = (void **)sj_abi_rd_ptr(arr, SJ_BT_ARR_LIN_OFF_DATA);

  if (sz >= cap) {
    int new_cap = (cap > 0) ? (cap * 2) : 4;
    void **ndata = (void **)((bt_alloc_fn)(g_opt_pie + DST_OFF_BT_ALIGNED_ALLOC))(
        (size_t)new_cap * sizeof(void *), 16);
    if (!ndata) return;
    if (sz > 0 && data)
      memcpy(ndata, data, (size_t)sz * sizeof(void *));
    if (data && SJ_ABI_RD(uint8_t, arr, SJ_BT_ARR_LIN_OFF_OWNS_MEM) != 0u)
      ((bt_free_fn)(g_opt_pie + DST_OFF_BT_ALIGNED_FREE))(data);
    sj_abi_wr_ptr(arr, SJ_BT_ARR_LIN_OFF_DATA, ndata);
    SJ_ABI_WR(int32_t, arr, SJ_BT_ARR_LIN_OFF_CAPACITY, new_cap);
    SJ_ABI_WR(uint8_t, arr, SJ_BT_ARR_LIN_OFF_OWNS_MEM, 1u);
    data = ndata;
  }
  data[sz] = m;
  SJ_ABI_WR(int32_t, arr, SJ_BT_ARR_LIN_OFF_SIZE, sz + 1);
}

static inline void sj_bt_refresh_owned(const uint8_t *algo, const uint8_t *w0,
                                       const uint8_t *w1)
{
  typedef void (*refresh_fn)(void *manifold, const void *trA, const void *trB);
  void *m = sj_abi_rd_ptr(algo, SJ_BT_ALGO_LIN_OFF_MANIFOLD);
  if (SJ_ABI_RD(uint8_t, algo, SJ_BT_ALGO_LIN_OFF_OWNS_MANIFOLD) != 0u &&
      SJ_ABI_RD(int32_t, m, SJ_BT_MANIFOLD_LIN_OFF_CACHED_POINTS) > 0) {
    const uint8_t *o0 = (const uint8_t *)sj_abi_rd_ptr(w0, SJ_BT_COWRAP_LIN_OFF_COL_OBJ);
    const uint8_t *o1 = (const uint8_t *)sj_abi_rd_ptr(w1, SJ_BT_COWRAP_LIN_OFF_COL_OBJ);
    const void *m_b0 = sj_abi_rd_ptr(m, SJ_BT_MANIFOLD_LIN_OFF_BODY0);
    const void *trA = (m_b0 == (const void *)o0)
                          ? (const void *)SJ_ABI_CPTR(uint8_t, o0, SJ_BT_BODY_OFF_WORLD_TRANSFORM)
                          : (const void *)SJ_ABI_CPTR(uint8_t, o1, SJ_BT_BODY_OFF_WORLD_TRANSFORM);
    const void *trB = (m_b0 == (const void *)o0)
                          ? (const void *)SJ_ABI_CPTR(uint8_t, o1, SJ_BT_BODY_OFF_WORLD_TRANSFORM)
                          : (const void *)SJ_ABI_CPTR(uint8_t, o0, SJ_BT_BODY_OFF_WORLD_TRANSFORM);
    ((refresh_fn)(g_opt_pie + DST_OFF_BT_MANIFOLD_REFRESH))(m, trA, trB);
  }
}

static void sj_bt_emit_contact_and_refresh(uint8_t *algo,
                                           const uint8_t *body0Wrap,
                                           const uint8_t *body1Wrap,
                                           uint8_t *resultOut,
                                           const float normalOnB[3],
                                           const float pointOnB[3],
                                           float depth, float skip_thresh)
{
  typedef void *(*disp_new_manifold_fn)(void *disp, const void *b0, const void *b1);
  typedef void  (*add_contact_fn)(void *res, const float *n, const float *p, float d);
  void *m = sj_abi_rd_ptr(algo, SJ_BT_ALGO_LIN_OFF_MANIFOLD);
  float n4[4], p4[4];

  if (!m) {
    if (depth > skip_thresh)
      return;
    {
      void *disp = sj_abi_rd_ptr(algo, SJ_BT_ALGO_LIN_OFF_DISPATCHER);
      void *const *dvtbl = *(void *const *const *)disp;
      const void *obj0 = sj_abi_rd_ptr(body0Wrap, SJ_BT_COWRAP_LIN_OFF_COL_OBJ);
      const void *obj1 = sj_abi_rd_ptr(body1Wrap, SJ_BT_COWRAP_LIN_OFF_COL_OBJ);
      m = ((disp_new_manifold_fn)dvtbl[SJ_BT_DISP_LIN_VSLOT_NEW_MANIFOLD])(disp, obj0, obj1);
      if (!m) return;
      sj_abi_wr_ptr(algo, SJ_BT_ALGO_LIN_OFF_MANIFOLD, m);
      SJ_ABI_WR(uint8_t, algo, SJ_BT_ALGO_LIN_OFF_OWNS_MANIFOLD, 1u);
    }
  }

  sj_abi_wr_ptr(resultOut, SJ_BT_MANRES_LIN_OFF_MANIFOLD, m);
  SJ_ABI_WR(int32_t, resultOut, SJ_BT_MANRES_LIN_OFF_PART_ID0, -1);
  SJ_ABI_WR(int32_t, resultOut, SJ_BT_MANRES_LIN_OFF_PART_ID1, -1);
  SJ_ABI_WR(int32_t, resultOut, SJ_BT_MANRES_LIN_OFF_INDEX0, 0);
  SJ_ABI_WR(int32_t, resultOut, SJ_BT_MANRES_LIN_OFF_INDEX1, 0);

  n4[0] = normalOnB[0]; n4[1] = normalOnB[1]; n4[2] = normalOnB[2]; n4[3] = 0.0f;
  p4[0] = pointOnB[0];  p4[1] = pointOnB[1];  p4[2] = pointOnB[2];  p4[3] = 0.0f;
  {
    void *const *rvtbl = *(void *const *const *)resultOut;
    ((add_contact_fn)rvtbl[SJ_BT_MANRES_LIN_VSLOT_ADD_CONTACT])(resultOut, n4, p4, depth);
  }

  sj_bt_refresh_owned(algo,
                     (const uint8_t *)sj_abi_rd_ptr(resultOut, SJ_BT_MANRES_LIN_OFF_BODY0_WRAP),
                     (const uint8_t *)sj_abi_rd_ptr(resultOut, SJ_BT_MANRES_LIN_OFF_BODY1_WRAP));
}

/* Opt 21A hooks on btCompoundCompoundCollisionAlgorithm */
static void sj_bt_cc_dtor_hook(void *algo)
{
  sj_bt_release_owned_manifold((uint8_t *)algo);
  g_orig_bt_cc_dtor(algo);
}

static void sj_bt_cc_del_dtor_hook(void *algo)
{
  sj_bt_release_owned_manifold((uint8_t *)algo);
  g_orig_bt_cc_del_dtor(algo);
}

static void sj_bt_cc_get_manifolds_hook(void *algo, void *manifoldArray)
{
  uint8_t *a = (uint8_t *)algo;
  void *m = sj_abi_rd_ptr(a, SJ_BT_ALGO_LIN_OFF_MANIFOLD);
  if (SJ_ABI_RD(uint8_t, a, SJ_BT_ALGO_LIN_OFF_OWNS_MANIFOLD) != 0u && m != NULL)
    sj_bt_manifold_array_push(manifoldArray, m);
  g_orig_bt_cc_get_manifolds(algo, manifoldArray);
}

static int g_opt_spawn_bullet_dbvt = 0;

SJ_OPT_API int sj_bt_compound_needs_dbvt(const void *compound_shape)
{
  const uint8_t *s = (const uint8_t *)compound_shape;
  if (!s) return 0;
  return (sj_abi_rd_ptr(s, SJ_BT_COMP_SHAPE_LIN_OFF_DBVT) == NULL) ? 1 : 0;
}

/* Lazy on-demand btDbvt construction when Opt 28A skips btDbvt in SetShape
   and a Compound-vs-Compound pair later falls through to stock 0x3c7d70. */
static void sj_bt_compound_ensure_dbvt(uint8_t *shape)
{
  typedef void *(*bt_alloc_fn)(size_t sz, int align);
  typedef void (*bt_dbvt_ctor_fn)(void *dbvt);
  typedef void *(*bt_dbvt_ins_fn)(void *dbvt, const float vol[8], void *data);
  typedef void (*bt_get_aabb_fn)(const void *sh, const float *tr,
                                 float *aabbMin, float *aabbMax);
  void *dbvt;
  int32_t i, n;
  uint8_t *children;

  if (!shape || sj_abi_rd_ptr(shape, SJ_BT_COMP_SHAPE_LIN_OFF_DBVT) != NULL)
    return;

  dbvt = ((bt_alloc_fn)(g_opt_pie + DST_OFF_BT_ALIGNED_ALLOC))(SJ_BT_DBVT_LIN_SIZE, 16);
  if (!dbvt) return;
  ((bt_dbvt_ctor_fn)(g_opt_pie + DST_OFF_BT_DBVT_CTOR))(dbvt);
  sj_abi_wr_ptr(shape, SJ_BT_COMP_SHAPE_LIN_OFF_DBVT, dbvt);

  n = SJ_ABI_RD(int32_t, shape, SJ_BT_COMP_SHAPE_LIN_OFF_NUM_CHILDREN);
  children = (uint8_t *)sj_abi_rd_ptr(shape, SJ_BT_COMP_SHAPE_LIN_OFF_CHILDREN_DATA);
  if (n <= 0 || !children)
    return;

  for (i = 0; i < n; i++) {
    uint8_t *child = children + (size_t)i * SJ_BT_COMP_CHILD_LIN_STRIDE;
    const void *child_shape = sj_abi_rd_ptr(child, SJ_BT_COMP_CHILD_LIN_OFF_SHAPE);
    float vol[8];
    if (!child_shape) continue;
    {
      bt_get_aabb_fn get_aabb =
          (bt_get_aabb_fn)(*(void *const *const *)child_shape)[SJ_BT_SHAPE_LIN_VSLOT_GET_AABB];
      get_aabb(child_shape,
               SJ_ABI_CPTR(float, child, SJ_BT_COMP_CHILD_LIN_OFF_TRANSFORM),
               &vol[0], &vol[4]);
    }
    sj_abi_wr_ptr(child, SJ_BT_COMP_CHILD_LIN_OFF_NODE,
                  ((bt_dbvt_ins_fn)(g_opt_pie + DST_OFF_BT_DBVT_INSERT))(
                      dbvt, vol, (void *)(intptr_t)i));
  }
}

static int g_bt_cc_rem_children_ok = 0;

SJ_OPT_API int sj_bt_cc_cache_can_recover(int cache_size, int rem_children_ok,
                                          int sh0_single, int sh1_single)
{
  if (!sh0_single || !sh1_single)
    return 0;
  if (cache_size == 0)
    return 1;
  if (cache_size > 0 && rem_children_ok)
    return 2;
  return 0;
}

/* Check live collision flags, even when the pair already has an algorithm.
   Callback-bearing pairs require Bullet's full child manifolds. */
static inline int sj_bt_custom_contact(const uint8_t *w0, const uint8_t *w1)
{
  const uint8_t *a = (const uint8_t *)sj_abi_rd_ptr(w0, SJ_BT_COWRAP_LIN_OFF_COL_OBJ);
  const uint8_t *b = (const uint8_t *)sj_abi_rd_ptr(w1, SJ_BT_COWRAP_LIN_OFF_COL_OBJ);
  return ((SJ_ABI_RD(uint8_t, a, SJ_BT_BODY_OFF_COLLISION_FLAGS) |
           SJ_ABI_RD(uint8_t, b, SJ_BT_BODY_OFF_COLLISION_FLAGS)) & 8u) != 0u;
}

static void sj_bt_cc_process_hook(void *algo, const void *body0Wrap,
                                  const void *body1Wrap,
                                  const void *dispatchInfo, void *resultOut)
{
  typedef void (*bt_cc_rem_children_fn)(void *algo);
  uint8_t *a = (uint8_t *)algo;
  const uint8_t *w0 = (const uint8_t *)body0Wrap;
  const uint8_t *w1 = (const uint8_t *)body1Wrap;
  const uint8_t *s0 = (const uint8_t *)sj_abi_rd_ptr(w0, SJ_BT_COWRAP_LIN_OFF_SHAPE);
  const uint8_t *s1 = (const uint8_t *)sj_abi_rd_ptr(w1, SJ_BT_COWRAP_LIN_OFF_SHAPE);
  const uint8_t *cache = (const uint8_t *)sj_abi_rd_ptr(a, SJ_BT_CC_ALGO_LIN_OFF_CHILD_PAIRS);
  float c0[3], u0[3], h0, r0, c1[3], u1[3], h1, r1;

  if (s0 && s1 && cache && !sj_bt_custom_contact(w0, w1) &&
      sj_bt_extract_single_cap_or_sphere(
          s0, (const float *)sj_abi_rd_ptr(w0, SJ_BT_COWRAP_LIN_OFF_WORLD_TR), c0, u0, &h0, &r0) &&
      sj_bt_extract_single_cap_or_sphere(
          s1, (const float *)sj_abi_rd_ptr(w1, SJ_BT_COWRAP_LIN_OFF_WORLD_TR), c1, u1, &h1, &r1)) {
    int csz = SJ_ABI_RD(int32_t, cache, SJ_BT_SIMPLE_PAIR_CACHE_LIN_OFF_SIZE);
    int rec = sj_bt_cc_cache_can_recover(csz, g_bt_cc_rem_children_ok, 1, 1);
    if (rec == 2) {
      /* Opt 48A: Clear stale child algorithm(s) & their manifolds via
         btCompoundCompoundCollisionAlgorithm::removeChildAlgorithms (0x3c7c70)
         so 1-child Capsule/Sphere pairs never stay permanently disqualified! */
      ((bt_cc_rem_children_fn)(g_opt_pie + DST_OFF_BT_CC_REMOVE_CHILDREN))(a);
      csz = SJ_ABI_RD(int32_t, cache, SJ_BT_SIMPLE_PAIR_CACHE_LIN_OFF_SIZE);
    }
    if (csz == 0) {
      float normalOnB[3], pointOnB[3], depth;
      SJ_ABI_WR(int32_t, a, SJ_BT_ALGO_LIN_OFF_COMP_REV0,
                SJ_ABI_RD(int32_t, s0, SJ_BT_COMP_SHAPE_LIN_OFF_UPD_REV));
      SJ_ABI_WR(int32_t, a, SJ_BT_ALGO_LIN_OFF_COMP_REV1,
                SJ_ABI_RD(int32_t, s1, SJ_BT_COMP_SHAPE_LIN_OFF_UPD_REV));
      sj_bt_capsule_capsule_contact(c0, u0, h0, r0, c1, u1, h1, r1,
                                    normalOnB, pointOnB, &depth);
      sj_bt_emit_contact_and_refresh(a, w0, w1, (uint8_t *)resultOut,
                                     normalOnB, pointOnB, depth,
                                     (r0 + r1) * 0.05f + 0.05f);
      return;
    }
  }

  /* Stock refreshes the previous contact before processing the next
     substep (0x3c7ec7). Transfer that work on a live callback change.
     A changed shape revision invalidates the previous manifold. */
  if (SJ_ABI_RD(uint8_t, a, SJ_BT_ALGO_LIN_OFF_OWNS_MANIFOLD) != 0u &&
      s0 && s1 && sj_bt_custom_contact(w0, w1) &&
      SJ_ABI_RD(int32_t, s0, SJ_BT_COMP_SHAPE_LIN_OFF_UPD_REV) ==
          SJ_ABI_RD(int32_t, a, SJ_BT_ALGO_LIN_OFF_COMP_REV0) &&
      SJ_ABI_RD(int32_t, s1, SJ_BT_COMP_SHAPE_LIN_OFF_UPD_REV) ==
          SJ_ABI_RD(int32_t, a, SJ_BT_ALGO_LIN_OFF_COMP_REV1))
    sj_bt_refresh_owned(a, w0, w1);
  sj_bt_release_owned_manifold(a);
  if (g_opt_spawn_bullet_dbvt) {
    if (sj_bt_compound_needs_dbvt(s0))
      sj_bt_compound_ensure_dbvt((uint8_t *)(uintptr_t)s0);
    if (sj_bt_compound_needs_dbvt(s1))
      sj_bt_compound_ensure_dbvt((uint8_t *)(uintptr_t)s1);
  }
  g_orig_bt_cc_process(algo, body0Wrap, body1Wrap, dispatchInfo, resultOut);
}

/* Opt 21B hooks on btCompoundCollisionAlgorithm (Capsule/Sphere vs StaticPlane) */
static void sj_bt_comp_dtor_hook(void *algo)
{
  sj_bt_release_owned_manifold((uint8_t *)algo);
  g_orig_bt_comp_dtor(algo);
}

static void sj_bt_comp_del_dtor_hook(void *algo)
{
  sj_bt_release_owned_manifold((uint8_t *)algo);
  g_orig_bt_comp_del_dtor(algo);
}

static void sj_bt_comp_get_manifolds_hook(void *algo, void *manifoldArray)
{
  uint8_t *a = (uint8_t *)algo;
  void *m = sj_abi_rd_ptr(a, SJ_BT_ALGO_LIN_OFF_MANIFOLD);
  if (SJ_ABI_RD(uint8_t, a, SJ_BT_ALGO_LIN_OFF_OWNS_MANIFOLD) != 0u && m != NULL)
    sj_bt_manifold_array_push(manifoldArray, m);
  g_orig_bt_comp_get_manifolds(algo, manifoldArray);
}

static void sj_bt_comp_process_hook(void *algo, const void *body0Wrap,
                                    const void *body1Wrap,
                                    const void *dispatchInfo, void *resultOut)
{
  uint8_t *a = (uint8_t *)algo;
  const uint8_t *w0 = (const uint8_t *)body0Wrap;
  const uint8_t *w1 = (const uint8_t *)body1Wrap;
  int swapped = (SJ_ABI_RD(uint8_t, a, SJ_BT_COMP_ALGO_LIN_OFF_IS_SWAPPED) != 0u);
  const uint8_t *compWrap  = swapped ? w1 : w0;
  const uint8_t *otherWrap = swapped ? w0 : w1;
  const uint8_t *compShape =
      (const uint8_t *)sj_abi_rd_ptr(compWrap, SJ_BT_COWRAP_LIN_OFF_SHAPE);
  const uint8_t *otherShape =
      (const uint8_t *)sj_abi_rd_ptr(otherWrap, SJ_BT_COWRAP_LIN_OFF_SHAPE);
  float c[3], u[3], h, r;

  if (compShape && otherShape && !sj_bt_custom_contact(w0, w1) &&
      SJ_ABI_RD(int32_t, otherShape, SJ_BT_SHAPE_LIN_OFF_TYPE) == SJ_BT_PROXYTYPE_STATIC_PLANE &&
      SJ_ABI_RD(int32_t, compShape, SJ_BT_COMP_SHAPE_LIN_OFF_UPD_REV) ==
          SJ_ABI_RD(int32_t, a, SJ_BT_ALGO_LIN_OFF_COMP_REV0) &&
      sj_bt_extract_single_cap_or_sphere(
          compShape, (const float *)sj_abi_rd_ptr(compWrap, SJ_BT_COWRAP_LIN_OFF_WORLD_TR),
          c, u, &h, &r)) {
    const float *pTr = (const float *)sj_abi_rd_ptr(otherWrap, SJ_BT_COWRAP_LIN_OFF_WORLD_TR);
    const float *ln = SJ_ABI_CPTR(float, otherShape, SJ_BT_PLANE_LIN_OFF_NORMAL);
    float lnx = ln[0], lny = ln[1], lnz = ln[2];
    float lconst = SJ_ABI_RD(float, otherShape, SJ_BT_PLANE_LIN_OFF_CONSTANT);
    float wn[3], wd;
    float normalOnB[3], pointOnB[3], depth;

    wn[0] = pTr[0]*lnx + pTr[1]*lny + pTr[2]*lnz;
    wn[1] = pTr[4]*lnx + pTr[5]*lny + pTr[6]*lnz;
    wn[2] = pTr[8]*lnx + pTr[9]*lny + pTr[10]*lnz;
    wd = (wn[0]*pTr[12] + wn[1]*pTr[13] + wn[2]*pTr[14]) + lconst;

    sj_bt_capsule_plane_contact(c, u, h, r, wn, wd, swapped,
                                normalOnB, pointOnB, &depth);
    sj_bt_emit_contact_and_refresh(a, w0, w1, (uint8_t *)resultOut,
                                   normalOnB, pointOnB, depth,
                                   r * 0.05f + 0.05f);
    return;
  }

  /* Same hand-off for the compound-plane path (0x3c4806). */
  if (SJ_ABI_RD(uint8_t, a, SJ_BT_ALGO_LIN_OFF_OWNS_MANIFOLD) != 0u &&
      compShape && sj_bt_custom_contact(w0, w1) &&
      SJ_ABI_RD(int32_t, compShape, SJ_BT_COMP_SHAPE_LIN_OFF_UPD_REV) ==
          SJ_ABI_RD(int32_t, a, SJ_BT_ALGO_LIN_OFF_COMP_REV0))
    sj_bt_refresh_owned(a, w0, w1);
  sj_bt_release_owned_manifold(a);
  g_orig_bt_comp_process(algo, body0Wrap, body1Wrap, dispatchInfo, resultOut);
}

/* Opt 21C: SSE2 btDbvtBroadphase::collideTT + inline collision filter check */
SJ_OPT_API int sj_bt_aabb_overlap_sse2(const float min0[4], const float max0[4],
                                       const float min1[4], const float max1[4])
{
  __m128 mn0 = _mm_loadu_ps(min0);
  __m128 mx0 = _mm_loadu_ps(max0);
  __m128 mn1 = _mm_loadu_ps(min1);
  __m128 mx1 = _mm_loadu_ps(max1);
  __m128 sep = _mm_or_ps(_mm_cmpnle_ps(mn0, mx1), _mm_cmpnle_ps(mn1, mx0));
  return (_mm_movemask_ps(sep) & 0x7) == 0;
}

SJ_OPT_API int sj_bt_aabb_contains_sse2(const float outerMin[4], const float outerMax[4],
                                        const float innerMin[4], const float innerMax[4])
{
  __m128 omn = _mm_loadu_ps(outerMin);
  __m128 omx = _mm_loadu_ps(outerMax);
  __m128 imn = _mm_loadu_ps(innerMin);
  __m128 imx = _mm_loadu_ps(innerMax);
  __m128 out = _mm_or_ps(_mm_cmpnle_ps(omn, imn), _mm_cmpnle_ps(imx, omx));
  return (_mm_movemask_ps(out) & 0x7) == 0;
}

typedef struct SjDbvtStackPair {
  const SjDbvtNode *a;
  const SjDbvtNode *b;
} SjDbvtStackPair;

static void sj_dbvt_collide_pair(const SjDbvtNode *rootA, const SjDbvtNode *rootB,
                                 uint8_t *bp, uint8_t *pairCache,
                                 void *(*add_pair_fn)(void *, void *, void *),
                                 int has_filter_cb)
{
  SjDbvtStackPair inline_stk[2048];
  SjDbvtStackPair *stk = inline_stk;
  size_t cap = 2048;
  size_t sp = 0;

  stk[sp].a = rootA;
  stk[sp].b = rootB;
  sp++;

  while (sp > 0) {
    const SjDbvtNode *a = stk[--sp].a;
    const SjDbvtNode *b = stk[sp].b;

    if (sp + 4u > cap) {
      size_t ncap = cap * 2u;
      SjDbvtStackPair *nstk;
      if (stk == inline_stk) {
        nstk = (SjDbvtStackPair *)malloc(ncap * sizeof(SjDbvtStackPair));
        if (nstk) memcpy(nstk, inline_stk, sp * sizeof(SjDbvtStackPair));
      } else {
        nstk = (SjDbvtStackPair *)realloc(stk, ncap * sizeof(SjDbvtStackPair));
      }
      if (!nstk) break;
      stk = nstk;
      cap = ncap;
    }

    if (a == b) {
      if (a->child1 != NULL) {
        stk[sp].a = a->child0; stk[sp].b = a->child0; sp++;
        stk[sp].a = a->child1; stk[sp].b = a->child1; sp++;
        stk[sp].a = a->child0; stk[sp].b = a->child1; sp++;
      }
      continue;
    }

    if (!sj_bt_aabb_overlap_sse2(a->mins, a->maxs, b->mins, b->maxs))
      continue;

    if (a->child1 != NULL) {
      if (b->child1 != NULL) {
        stk[sp].a = a->child0; stk[sp].b = b->child0; sp++;
        stk[sp].a = a->child1; stk[sp].b = b->child0; sp++;
        stk[sp].a = a->child0; stk[sp].b = b->child1; sp++;
        stk[sp].a = a->child1; stk[sp].b = b->child1; sp++;
      } else {
        stk[sp].a = a->child0; stk[sp].b = b; sp++;
        stk[sp].a = a->child1; stk[sp].b = b; sp++;
      }
    } else if (b->child1 != NULL) {
      stk[sp].a = a; stk[sp].b = b->child0; sp++;
      stk[sp].a = a; stk[sp].b = b->child1; sp++;
    } else {
      uint8_t *p0 = (uint8_t *)a->child0;
      uint8_t *p1 = (uint8_t *)b->child0;
      if (!has_filter_cb) {
        int16_t g0 = SJ_ABI_RD(int16_t, p0, SJ_BT_PROXY_OFF_COLLISION_FILTER_GROUP);
        int16_t m0 = SJ_ABI_RD(int16_t, p0, SJ_BT_PROXY_OFF_COLLISION_FILTER_MASK);
        int16_t g1 = SJ_ABI_RD(int16_t, p1, SJ_BT_PROXY_OFF_COLLISION_FILTER_GROUP);
        int16_t m1 = SJ_ABI_RD(int16_t, p1, SJ_BT_PROXY_OFF_COLLISION_FILTER_MASK);
        if ((g0 & m1) == 0 || (g1 & m0) == 0)
          continue;
      }
      add_pair_fn(pairCache, p0, p1);
      SJ_ABI_WR(int32_t, bp, SJ_BT_DBVT_BP_LIN_OFF_NEWPAIRS,
                SJ_ABI_RD(int32_t, bp, SJ_BT_DBVT_BP_LIN_OFF_NEWPAIRS) + 1);
    }
  }

  if (stk != inline_stk)
    free(stk);
}

/* Opt 55A: Lock-free read-only btHashedOverlappingPairCache probe (0x3969c0). */
static inline int32_t sj_asr32(int32_t v, int shift)
{
  return (v < 0) ? ~(~v >> shift) : (v >> shift);
}

SJ_OPT_API uint32_t sj_bt_pair_hash_raw(int32_t id0, int32_t id1)
{
  int32_t lo = (id0 <= id1) ? id0 : id1;
  int32_t hi = (id0 <= id1) ? id1 : id0;
  uint32_t k = ((uint32_t)hi << 16) | (uint32_t)lo;
  int32_t key;
  k = k + ~(k << 15);
  key = (int32_t)k;
  k = (uint32_t)(key ^ sj_asr32(key, 10));
  k = k + (k << 3);
  key = (int32_t)k;
  k = (uint32_t)(key ^ sj_asr32(key, 6));
  k = k + ~(k << 11);
  key = (int32_t)k;
  return (uint32_t)(key ^ sj_asr32(key, 16));
}

SJ_OPT_API int sj_bt_paircache_contains_raw(const void *pairCache,
                                            const void *p0, const void *p1)
{
  const uint8_t *pc = (const uint8_t *)pairCache;
  int32_t id0, id1, lo, hi, cap, ht_size, bucket, idx;
  const int32_t *ht_data, *next_data;
  const SjBtBroadphasePair *pairs;

  if (!pc || !p0 || !p1)
    return 0;
  cap = SJ_ABI_RD(int32_t, pc, SJ_BT_PAIRCACHE_LIN_OFF_PAIR_CAP);
  ht_size = SJ_ABI_RD(int32_t, pc, SJ_BT_PAIRCACHE_LIN_OFF_HT_SIZE);
  if (cap <= 0 || ht_size <= 0)
    return 0;
  id0 = SJ_ABI_RD(int32_t, p0, SJ_BT_PROXY_LIN_OFF_UNIQUE_ID);
  id1 = SJ_ABI_RD(int32_t, p1, SJ_BT_PROXY_LIN_OFF_UNIQUE_ID);
  lo = (id0 <= id1) ? id0 : id1;
  hi = (id0 <= id1) ? id1 : id0;
  bucket = (int32_t)(sj_bt_pair_hash_raw(lo, hi) & (uint32_t)(cap - 1));
  if (bucket < 0 || bucket >= ht_size)
    return 0;
  ht_data = (const int32_t *)sj_abi_rd_ptr(pc, SJ_BT_PAIRCACHE_LIN_OFF_HT_DATA);
  if (!ht_data)
    return 0;
  idx = ht_data[bucket];
  if (idx == -1)
    return 0;
  pairs = (const SjBtBroadphasePair *)sj_abi_rd_ptr(pc, SJ_BT_PAIRCACHE_LIN_OFF_PAIR_DATA);
  next_data = (const int32_t *)sj_abi_rd_ptr(pc, SJ_BT_PAIRCACHE_LIN_OFF_NEXT_DATA);
  while (idx != -1) {
    const SjBtBroadphasePair *pair = &pairs[idx];
    if (SJ_ABI_RD(int32_t, pair->proxy0, SJ_BT_PROXY_LIN_OFF_UNIQUE_ID) == lo &&
        SJ_ABI_RD(int32_t, pair->proxy1, SJ_BT_PROXY_LIN_OFF_UNIQUE_ID) == hi)
      return 1;
    idx = next_data[idx];
  }
  return 0;
}

static int sj_dbvt_collide_trees_mt(const SjDbvtNode *root0,
                                    const SjDbvtNode *root1,
                                    uint8_t *bp, uint8_t *pairCache,
                                    void *(*add_pair_fn)(void *, void *, void *));

static void sj_dbvt_collide_trees(void *broadphase)
{
  typedef void *(*add_pair_fn_t)(void *, void *, void *);
  uint8_t *bp = (uint8_t *)broadphase;
  const SjDbvtNode *root0 =
      (const SjDbvtNode *)sj_abi_rd_ptr(bp, SJ_BT_DBVT_BP_LIN_OFF_SET0_ROOT);
  const SjDbvtNode *root1 =
      (const SjDbvtNode *)sj_abi_rd_ptr(bp, SJ_BT_DBVT_BP_LIN_OFF_SET1_ROOT);
  uint8_t *pairCache;
  void *const *pc_vtbl;
  add_pair_fn_t add_pair_fn;
  int has_filter_cb;

  if (!root0) return;
  pairCache = (uint8_t *)sj_abi_rd_ptr(bp, SJ_BT_DBVT_BP_LIN_OFF_PAIRCACHE);
  if (!pairCache) return;
  pc_vtbl = *(void *const *const *)pairCache;
  add_pair_fn = (add_pair_fn_t)pc_vtbl[SJ_BT_PAIRCACHE_LIN_VSLOT_ADD_PAIR];
  has_filter_cb = (sj_abi_rd_ptr(pairCache, SJ_BT_PAIRCACHE_LIN_OFF_FILTER_CB) != NULL);

  if (g_opt_bullet_mt_v3 && !has_filter_cb &&
      *(void **)pairCache == (void *)(g_opt_pie + DST_OFF_BT_PAIRCACHE_VTBL)) {
    uint64_t bt0 = __builtin_expect(g_opt_profile_cpp && g_prof_phys.active, 0) ? sj_prof_now_ns() : 0;
    if (__builtin_expect(bt0 != 0, 0)) g_prof_phys.bp_collide_calls++;
    if (sj_dbvt_collide_trees_mt(root0, root1, bp, pairCache, add_pair_fn)) {
      if (__builtin_expect(bt0 != 0, 0)) {
        g_prof_phys.bp_mt_fired++;
        g_prof_phys.ns_bp_collide += sj_prof_now_ns() - bt0;
      }
      return;
    }
    if (__builtin_expect(bt0 != 0, 0)) {
      if (root1)
        sj_dbvt_collide_pair(root0, root1, bp, pairCache, add_pair_fn, has_filter_cb);
      sj_dbvt_collide_pair(root0, root0, bp, pairCache, add_pair_fn, has_filter_cb);
      g_prof_phys.ns_bp_collide += sj_prof_now_ns() - bt0;
      return;
    }
  }

  {
    uint64_t bt0 = __builtin_expect(g_opt_profile_cpp && g_prof_phys.active, 0) ? sj_prof_now_ns() : 0;
    if (__builtin_expect(bt0 != 0, 0)) g_prof_phys.bp_collide_calls++;
    if (root1)
      sj_dbvt_collide_pair(root0, root1, bp, pairCache, add_pair_fn, has_filter_cb);
    sj_dbvt_collide_pair(root0, root0, bp, pairCache, add_pair_fn, has_filter_cb);
    if (__builtin_expect(bt0 != 0, 0))
      g_prof_phys.ns_bp_collide += sj_prof_now_ns() - bt0;
  }
}

/* Opt 21D: SSE2 btCapsuleShape::getAabb + btTriangleMeshShape::getAabb + Fat-AABB skip */
SJ_OPT_API void sj_bt_capsule_get_aabb_raw(const float dims[3], int up_axis,
                                           float margin, const float trans[16],
                                           float aabbMin[4], float aabbMax[4])
{
  int rad_axis = (up_axis + 2) % 3;
  float r = dims[rad_axis];
  float hx = r, hy = r, hz = r;
  if (up_axis == 0) hx += dims[0];
  else if (up_axis == 1) hy += dims[1];
  else hz += dims[2];
  hx += margin;
  hy += margin;
  hz += margin;

  {
    __m128 abs_mask = _mm_castsi128_ps(_mm_set1_epi32(0x7fffffff));
    __m128 r0 = _mm_and_ps(_mm_loadu_ps(trans + 0), abs_mask);
    __m128 r1 = _mm_and_ps(_mm_loadu_ps(trans + 4), abs_mask);
    __m128 r2 = _mm_and_ps(_mm_loadu_ps(trans + 8), abs_mask);
    __m128 he = _mm_set_ps(0.0f, hz, hy, hx);
    __m128 p0 = _mm_mul_ps(r0, he);
    __m128 p1 = _mm_mul_ps(r1, he);
    __m128 p2 = _mm_mul_ps(r2, he);
    /* Transpose 3x3 sums to compute [dot(r0,he), dot(r1,he), dot(r2,he), 0] */
    __m128 t0 = _mm_unpacklo_ps(p0, p1);
    __m128 t1 = _mm_unpackhi_ps(p0, p1);
    __m128 t2 = _mm_unpacklo_ps(p2, _mm_setzero_ps());
    __m128 t3 = _mm_unpackhi_ps(p2, _mm_setzero_ps());
    __m128 c0 = _mm_movelh_ps(t0, t2);
    __m128 c1 = _mm_movehl_ps(t2, t0);
    __m128 c2 = _mm_movelh_ps(t1, t3);
    __m128 ext = _mm_add_ps(_mm_add_ps(c0, c1), c2);
    __m128 org = _mm_loadu_ps(trans + 12);
    __m128 mn = _mm_sub_ps(org, ext);
    __m128 mx = _mm_add_ps(org, ext);
    _mm_storeu_ps(aabbMin, mn);
    _mm_storeu_ps(aabbMax, mx);
    aabbMin[3] = 0.0f;
    aabbMax[3] = 0.0f;
  }
}

static void sj_bt_capsule_get_aabb_hook(const void *shape, const float *trans,
                                        float *aabbMin, float *aabbMax)
{
  typedef float (*get_margin_fn)(const void *);
  const uint8_t *s = (const uint8_t *)shape;
  void *const *vtbl = *(void *const *const *)s;
  void *gm = vtbl[SJ_BT_SHAPE_LIN_VSLOT_GET_MARGIN];
  float margin = (gm == (void *)(g_opt_pie + DST_OFF_BT_CONVEX_GET_MARGIN))
                     ? SJ_ABI_RD(float, s, SJ_BT_CONVEX_LIN_OFF_MARGIN)
                     : ((get_margin_fn)gm)(shape);
  sj_bt_capsule_get_aabb_raw(SJ_ABI_CPTR(float, s, SJ_BT_CONVEX_LIN_OFF_IMPLICIT_DIMS),
                             SJ_ABI_RD(int32_t, s, SJ_BT_CAPSULE_LIN_OFF_UP_AXIS),
                             margin, trans, aabbMin, aabbMax);
}

SJ_OPT_API void sj_bt_trimesh_get_aabb_raw(const float localMin[3],
                                           const float localMax[3],
                                           float margin, const float trans[16],
                                           float aabbMin[4], float aabbMax[4])
{
  float hx = 0.5f * (localMax[0] - localMin[0]) + margin;
  float hy = 0.5f * (localMax[1] - localMin[1]) + margin;
  float hz = 0.5f * (localMax[2] - localMin[2]) + margin;
  float cx = 0.5f * (localMax[0] + localMin[0]);
  float cy = 0.5f * (localMax[1] + localMin[1]);
  float cz = 0.5f * (localMax[2] + localMin[2]);

  __m128 abs_mask = _mm_castsi128_ps(_mm_set1_epi32(0x7fffffff));
  __m128 m0 = _mm_loadu_ps(trans + 0);
  __m128 m1 = _mm_loadu_ps(trans + 4);
  __m128 m2 = _mm_loadu_ps(trans + 8);
  __m128 org = _mm_loadu_ps(trans + 12);

  /* World center = R * localCenter + T */
  __m128 lc = _mm_set_ps(0.0f, cz, cy, cx);
  __m128 d0 = _mm_mul_ps(m0, lc);
  __m128 d1 = _mm_mul_ps(m1, lc);
  __m128 d2 = _mm_mul_ps(m2, lc);
  __m128 z = _mm_setzero_ps();
  __m128 u0 = _mm_unpacklo_ps(d0, d1);
  __m128 u1 = _mm_unpackhi_ps(d0, d1);
  __m128 u2 = _mm_unpacklo_ps(d2, z);
  __m128 u3 = _mm_unpackhi_ps(d2, z);
  __m128 ctr = _mm_add_ps(org, _mm_add_ps(_mm_add_ps(_mm_movelh_ps(u0, u2),
                                                     _mm_movehl_ps(u2, u0)),
                                          _mm_movelh_ps(u1, u3)));

  /* World half-extents = |R| * localHalfExtents */
  __m128 he = _mm_set_ps(0.0f, hz, hy, hx);
  __m128 p0 = _mm_mul_ps(_mm_and_ps(m0, abs_mask), he);
  __m128 p1 = _mm_mul_ps(_mm_and_ps(m1, abs_mask), he);
  __m128 p2 = _mm_mul_ps(_mm_and_ps(m2, abs_mask), he);
  __m128 t0 = _mm_unpacklo_ps(p0, p1);
  __m128 t1 = _mm_unpackhi_ps(p0, p1);
  __m128 t2 = _mm_unpacklo_ps(p2, z);
  __m128 t3 = _mm_unpackhi_ps(p2, z);
  __m128 ext = _mm_add_ps(_mm_add_ps(_mm_movelh_ps(t0, t2),
                                     _mm_movehl_ps(t2, t0)),
                          _mm_movelh_ps(t1, t3));

  _mm_storeu_ps(aabbMin, _mm_sub_ps(ctr, ext));
  _mm_storeu_ps(aabbMax, _mm_add_ps(ctr, ext));
  aabbMin[3] = 0.0f;
  aabbMax[3] = 0.0f;
}

static void sj_bt_trimesh_get_aabb_hook(const void *shape, const float *trans,
                                        float *aabbMin, float *aabbMax)
{
  typedef float (*get_margin_fn)(const void *);
  const uint8_t *s = (const uint8_t *)shape;
  void *const *vtbl = *(void *const *const *)s;
  void *gm = vtbl[SJ_BT_SHAPE_LIN_VSLOT_GET_MARGIN];
  float margin = (gm == (void *)(g_opt_pie + DST_OFF_BT_CONCAVE_GET_MARGIN))
                     ? SJ_ABI_RD(float, s, SJ_BT_CONCAVE_LIN_OFF_MARGIN)
                     : ((get_margin_fn)gm)(shape);
  sj_bt_trimesh_get_aabb_raw(SJ_ABI_CPTR(float, s, SJ_BT_TRIMESH_LIN_OFF_LOCAL_AABB_MIN),
                             SJ_ABI_CPTR(float, s, SJ_BT_TRIMESH_LIN_OFF_LOCAL_AABB_MAX),
                             margin, trans, aabbMin, aabbMax);
}

/* Opt 59C-1: SSE2 continuous AABB merge (m_worldTransform + m_interpolationWorldTransform). */
SJ_OPT_API void sj_bt_merge_aabb_sse2(float mn[4], float mx[4],
                                      const float mn2[4], const float mx2[4])
{
  __m128 a_mn = _mm_loadu_ps(mn);
  __m128 a_mx = _mm_loadu_ps(mx);
  __m128 b_mn = _mm_loadu_ps(mn2);
  __m128 b_mx = _mm_loadu_ps(mx2);
  _mm_storeu_ps(mn, _mm_min_ps(a_mn, b_mn));
  _mm_storeu_ps(mx, _mm_max_ps(a_mx, b_mx));
  mn[3] = 0.0f;
  mx[3] = 0.0f;
}

static inline void sj_bt_compute_body_aabb_ex(const uint8_t *co,
                                              const uint8_t *shape,
                                              uint8_t w_flag40,
                                              float thresh,
                                              float mn[4], float mx[4])
{
  typedef void (*get_aabb_fn)(const void *shape, const void *tr, float *mn, float *mx);
  void *const *svtbl = *(void *const *const *)shape;
  get_aabb_fn ga = (get_aabb_fn)svtbl[SJ_BT_SHAPE_LIN_VSLOT_GET_AABB];
  const uint8_t *world_tr = SJ_ABI_CPTR(uint8_t, co, SJ_BT_BODY_OFF_WORLD_TRANSFORM);
  const uint8_t *interp_tr = SJ_ABI_CPTR(uint8_t, co, SJ_BT_BODY_OFF_INTERP_WORLD_TRANSFORM);
  ga(shape, world_tr, mn, mx);
  /* Exact match to stock 0x388350..0x3883f0: when m_useContinuous (w+0x40) != 0
     and co->m_internalType (co+0x100) == CO_RIGID_BODY (2) and dynamic
     ((co->m_collisionFlags & 3) == 0), merge interpolation transform AABB. */
  if (w_flag40 != 0 &&
      SJ_ABI_RD(int32_t, co, SJ_BT_BODY_OFF_INTERNAL_TYPE) == 2 &&
      (SJ_ABI_RD(int32_t, co, SJ_BT_BODY_OFF_COLLISION_FLAGS) & 3) == 0 &&
      memcmp(world_tr, interp_tr, 64) != 0) {
    float mn2[4], mx2[4];
    ga(shape, interp_tr, mn2, mx2);
    sj_bt_merge_aabb_sse2(mn, mx, mn2, mx2);
  }
  mn[0] -= thresh; mn[1] -= thresh; mn[2] -= thresh; mn[3] = 0.0f;
  mx[0] += thresh; mx[1] += thresh; mx[2] += thresh; mx[3] = 0.0f;
}

static void sj_bt_upd_single_aabb_hook(void *world, void *colObj)
{
  uint8_t *w = (uint8_t *)world;
  uint8_t *co = (uint8_t *)colObj;
  uint8_t *bp = (uint8_t *)sj_abi_rd_ptr(w, SJ_BT_WORLD_OFF_BROADPHASE);
  uint8_t *proxy = (uint8_t *)sj_abi_rd_ptr(co, SJ_BT_BODY_OFF_BROADPHASE_HANDLE);
  uint8_t *shape = (uint8_t *)sj_abi_rd_ptr(co, SJ_BT_BODY_OFF_COLLISION_SHAPE);
  uint8_t use_ccd = SJ_ABI_RD(uint8_t, w, SJ_BT_WORLD_OFF_DISPATCH_INFO_CCD);

  if (bp && proxy && shape &&
      *(void **)bp == (void *)(g_opt_pie + DST_OFF_BT_DBVT_VTBL) &&
      (g_opt_bullet_v4 || use_ccd == 0u ||
       SJ_ABI_RD(int32_t, co, SJ_BT_BODY_OFF_INTERNAL_TYPE) != 2)) {
    const SjDbvtNode *leaf =
        (const SjDbvtNode *)sj_abi_rd_ptr(proxy, SJ_BT_DBVT_PROXY_LIN_OFF_LEAF);
    int stage = SJ_ABI_RD(int32_t, proxy, SJ_BT_DBVT_PROXY_LIN_OFF_STAGE);
    if (leaf && stage != 2) {
      float mn[4], mx[4];
      float thresh = *(const float *)(g_opt_pie + DST_OFF_BT_CONTACT_THRESH_F32);
      sj_bt_compute_body_aabb_ex(co, shape, use_ccd, thresh, mn, mx);

      if ((SJ_ABI_RD(int32_t, co, SJ_BT_BODY_OFF_COLLISION_FLAGS) & 1) == 0) {
        float dx = mx[0] - mn[0], dy = mx[1] - mn[1], dz = mx[2] - mn[2];
        float diag_sq = dx*dx + dy*dy + dz*dz;
        if (!(diag_sq < *(const float *)(g_opt_pie + DST_OFF_BT_MAX_DIAG_SQ_F32))) {
          g_orig_bt_upd_single_aabb(world, colObj);
          return;
        }
      }

      if (sj_bt_aabb_contains_sse2(leaf->mins, leaf->maxs, mn, mx)) {
        int cur_stage = SJ_ABI_RD(int32_t, bp, SJ_BT_DBVT_BP_LIN_OFF_STAGE_CURRENT);
        SJ_ABI_WR(uint32_t, bp, SJ_BT_DBVT_BP_LIN_OFF_UPDATES_CALL,
                  SJ_ABI_RD(uint32_t, bp, SJ_BT_DBVT_BP_LIN_OFF_UPDATES_CALL) + 1u);
        memcpy(SJ_ABI_PTR(float, proxy, SJ_BT_PROXY_LIN_OFF_AABB_MIN), mn, 16);
        memcpy(SJ_ABI_PTR(float, proxy, SJ_BT_PROXY_LIN_OFF_AABB_MAX), mx, 16);
        if (stage != cur_stage) {
          void **stage_roots = SJ_ABI_PTR(void *, bp, SJ_BT_DBVT_BP_LIN_OFF_STAGE_ROOTS);
          void *prev = sj_abi_rd_ptr(proxy, SJ_BT_DBVT_PROXY_LIN_OFF_LINK_PREV);
          void *next = sj_abi_rd_ptr(proxy, SJ_BT_DBVT_PROXY_LIN_OFF_LINK_NEXT);
          void *head;
          if (prev) sj_abi_wr_ptr(prev, SJ_BT_DBVT_PROXY_LIN_OFF_LINK_NEXT, next);
          else      stage_roots[stage] = next;
          if (next) sj_abi_wr_ptr(next, SJ_BT_DBVT_PROXY_LIN_OFF_LINK_PREV, prev);
          head = stage_roots[cur_stage];
          sj_abi_wr_ptr(proxy, SJ_BT_DBVT_PROXY_LIN_OFF_LINK_PREV, NULL);
          sj_abi_wr_ptr(proxy, SJ_BT_DBVT_PROXY_LIN_OFF_LINK_NEXT, head);
          SJ_ABI_WR(int32_t, proxy, SJ_BT_DBVT_PROXY_LIN_OFF_STAGE, cur_stage);
          if (head) sj_abi_wr_ptr(head, SJ_BT_DBVT_PROXY_LIN_OFF_LINK_PREV, proxy);
          stage_roots[cur_stage] = proxy;
        }
        return;
      }
    }
  }
  g_orig_bt_upd_single_aabb(world, colObj);
}

static int install_opt_bullet_narrow(void)
{
  int ok = 0;

  /* 21A: btCompoundCompoundCollisionAlgorithm */
  if (opt_verify_vtable_slot(DST_OFF_BT_CC_VTBL + SJ_ITANIUM_VTBL_OFF_DTOR_D1, DST_OFF_BT_CC_DTOR, "bt_cc_dtor") &&
      opt_verify_vtable_slot(DST_OFF_BT_CC_VTBL + SJ_ITANIUM_VTBL_OFF_DTOR_D0, DST_OFF_BT_CC_DEL_DTOR, "bt_cc_del_dtor") &&
      opt_verify_vtable_slot(DST_OFF_BT_CC_VTBL + SJ_BT_ALGO_LIN_VOFF_PROCESS, DST_OFF_BT_CC_PROCESS, "bt_cc_process") &&
      opt_verify_vtable_slot(DST_OFF_BT_CC_VTBL + SJ_BT_ALGO_LIN_VOFF_GET_MANIFOLDS, DST_OFF_BT_CC_GET_MANIFOLDS, "bt_cc_get_man")) {
    void *o0 = NULL, *o1 = NULL, *o2 = NULL, *o3 = NULL;
    if (opt_patch_vtable_slot(DST_OFF_BT_CC_VTBL + SJ_ITANIUM_VTBL_OFF_DTOR_D1, DST_OFF_BT_CC_DTOR, (void *)sj_bt_cc_dtor_hook, &o0, "bt_cc_dtor") &&
        opt_patch_vtable_slot(DST_OFF_BT_CC_VTBL + SJ_ITANIUM_VTBL_OFF_DTOR_D0, DST_OFF_BT_CC_DEL_DTOR, (void *)sj_bt_cc_del_dtor_hook, &o1, "bt_cc_del_dtor") &&
        opt_patch_vtable_slot(DST_OFF_BT_CC_VTBL + SJ_BT_ALGO_LIN_VOFF_PROCESS, DST_OFF_BT_CC_PROCESS, (void *)sj_bt_cc_process_hook, &o2, "bt_cc_process") &&
        opt_patch_vtable_slot(DST_OFF_BT_CC_VTBL + SJ_BT_ALGO_LIN_VOFF_GET_MANIFOLDS, DST_OFF_BT_CC_GET_MANIFOLDS, (void *)sj_bt_cc_get_manifolds_hook, &o3, "bt_cc_get_man")) {
      g_orig_bt_cc_dtor          = (bt_algo_dtor_fn)o0;
      g_orig_bt_cc_del_dtor      = (bt_algo_dtor_fn)o1;
      g_orig_bt_cc_process       = (bt_algo_process_fn)o2;
      g_orig_bt_cc_get_manifolds = (bt_algo_get_manifolds_fn)o3;
      ok |= 1;
    }
  }

  /* 21B: btCompoundCollisionAlgorithm (Capsule/Sphere vs StaticPlane) */
  if (opt_verify_vtable_slot(DST_OFF_BT_COMP_VTBL + SJ_ITANIUM_VTBL_OFF_DTOR_D1, DST_OFF_BT_COMP_DTOR, "bt_comp_dtor") &&
      opt_verify_vtable_slot(DST_OFF_BT_COMP_VTBL + SJ_ITANIUM_VTBL_OFF_DTOR_D0, DST_OFF_BT_COMP_DEL_DTOR, "bt_comp_del_dtor") &&
      opt_verify_vtable_slot(DST_OFF_BT_COMP_VTBL + SJ_BT_ALGO_LIN_VOFF_PROCESS, DST_OFF_BT_COMP_PROCESS, "bt_comp_process") &&
      opt_verify_vtable_slot(DST_OFF_BT_COMP_VTBL + SJ_BT_ALGO_LIN_VOFF_GET_MANIFOLDS, DST_OFF_BT_COMP_GET_MANIFOLDS, "bt_comp_get_man")) {
    void *o0 = NULL, *o1 = NULL, *o2 = NULL, *o3 = NULL;
    if (opt_patch_vtable_slot(DST_OFF_BT_COMP_VTBL + SJ_ITANIUM_VTBL_OFF_DTOR_D1, DST_OFF_BT_COMP_DTOR, (void *)sj_bt_comp_dtor_hook, &o0, "bt_comp_dtor") &&
        opt_patch_vtable_slot(DST_OFF_BT_COMP_VTBL + SJ_ITANIUM_VTBL_OFF_DTOR_D0, DST_OFF_BT_COMP_DEL_DTOR, (void *)sj_bt_comp_del_dtor_hook, &o1, "bt_comp_del_dtor") &&
        opt_patch_vtable_slot(DST_OFF_BT_COMP_VTBL + SJ_BT_ALGO_LIN_VOFF_PROCESS, DST_OFF_BT_COMP_PROCESS, (void *)sj_bt_comp_process_hook, &o2, "bt_comp_process") &&
        opt_patch_vtable_slot(DST_OFF_BT_COMP_VTBL + SJ_BT_ALGO_LIN_VOFF_GET_MANIFOLDS, DST_OFF_BT_COMP_GET_MANIFOLDS, (void *)sj_bt_comp_get_manifolds_hook, &o3, "bt_comp_get_man")) {
      g_orig_bt_comp_dtor          = (bt_algo_dtor_fn)o0;
      g_orig_bt_comp_del_dtor      = (bt_algo_dtor_fn)o1;
      g_orig_bt_comp_process       = (bt_algo_process_fn)o2;
      g_orig_bt_comp_get_manifolds = (bt_algo_get_manifolds_fn)o3;
      ok |= 2;
    }
  }

  /* 21C: SSE2 btDbvtBroadphase::collideTT at 0x394b18 */
  {
    static const uint8_t p_dbvt[16] = {
      0x48,0x8b,0x5d,0x08, 0x4c,0x8b,0x65,0x68, 0x48,0x85,0xdb, 0x0f,0x84,0x44,0xfe,0xff
    };
    if (opt_verify_bytes(DST_OFF_BT_DBVT_COLLIDE_SITE, p_dbvt, sizeof(p_dbvt), "bt_dbvt_collide")) {
      uint8_t *stub = opt_tramp_alloc(32);
      if (stub) {
        uintptr_t fn_col = (uintptr_t)sj_dbvt_collide_trees;
        intptr_t rel = (intptr_t)((g_opt_pie + DST_OFF_BT_DBVT_COLLIDE_DONE) - (uintptr_t)(stub + 20));
        if (rel >= INT32_MIN && rel <= INT32_MAX) {
          int32_t r32 = (int32_t)rel;
          memset(stub, 0x90, 32);
          stub[0]  = 0x48; stub[1]  = 0x89; stub[2]  = 0xef;
          stub[3]  = 0x48; stub[4]  = 0xb8;
          memcpy(stub + 5, &fn_col, sizeof(fn_col));
          stub[13] = 0xff; stub[14] = 0xd0;
          stub[15] = 0xe9;
          memcpy(stub + 16, &r32, sizeof(r32));
          if (opt_patch_mid_jmp(DST_OFF_BT_DBVT_COLLIDE_SITE, p_dbvt,
                                sizeof(p_dbvt), stub, 8, "bt_dbvt_collide"))
            ok |= 4;
        }
      }
    }
  }

  /* 21D: SSE2 Capsule/TriMesh getAabb + updateSingleAabb fat-AABB containment skip */
  if (opt_patch_vtable_slot(DST_OFF_BT_CAPSULE_GET_AABB_SL, DST_OFF_BT_CAPSULE_GET_AABB_FN,
                            (void *)sj_bt_capsule_get_aabb_hook, NULL, "bt_capsule_aabb"))
    ok |= 8;
  if (opt_patch_vtable_slot(DST_OFF_BT_TRIMESH_GET_AABB_S1, DST_OFF_BT_TRIMESH_GET_AABB_FN,
                            (void *)sj_bt_trimesh_get_aabb_hook, NULL, "bt_trimesh_aabb1"))
    ok |= 8;
  if (opt_patch_vtable_slot(DST_OFF_BT_TRIMESH_GET_AABB_S2, DST_OFF_BT_TRIMESH_GET_AABB_FN,
                            (void *)sj_bt_trimesh_get_aabb_hook, NULL, "bt_trimesh_aabb2"))
    ok |= 8;
  {
    /* 0x388200: endbr64; push r13; push r12; push rbp (5B stolen) */
    static const uint8_t p_usa[12] = {
      0xf3,0x0f,0x1e,0xfa, 0x41,0x55,0x41,0x54,0x55, 0x48,0x89,0xf5
    };
    void *orig_usa = NULL;
    if (opt_install_callorig(DST_OFF_BT_UPD_SINGLE_AABB, p_usa, 5,
                             (void *)sj_bt_upd_single_aabb_hook, &orig_usa,
                             "bt_upd_single_aabb")) {
      g_orig_bt_upd_single_aabb = (bt_upd_single_aabb_fn)orig_usa;
      ok |= 8;
    }
  }

  return ok;
}

