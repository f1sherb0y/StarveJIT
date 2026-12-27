/* =========================================================================
** Opt 42: Multi-Threaded Bullet Physics (Persistent Worker Pool +
**         Deterministic Parallel Narrowphase + Parallel Island Solver)
** ========================================================================= */

#include "../sj_dst_abi.h"

/* Bullet 2.8x narrowphase sub-struct offsets (disassembly-verified @ 0x38d49a, 0x38d830, 0x3d4e30). */
#define SJ_BT_NP_CO_OFF_CHECK_COLLIDE_WITH 0x11cu /* btCollisionObject::m_checkCollideWith (int) */
#define SJ_BT_NP_SHAPE_OFF_TYPE            0x08u  /* btCollisionShape::m_shapeType (int) */
#define SJ_BT_NP_CONVEX_OFF_LOCAL_SCALE    0x18u  /* btConvexInternalShape::m_localScaling (float[3]) */
#define SJ_BT_NP_CONCAVE_OFF_MARGIN        0x18u  /* btConcaveShape::m_collisionMargin (float) */
#define SJ_BT_NP_COMP_OFF_CHILDREN_SIZE    0x1cu  /* btCompoundShape::m_children.m_size (int) */
#define SJ_BT_NP_COMP_OFF_CHILDREN_DATA    0x28u  /* btCompoundShape::m_children.m_data (btCompoundShapeChild*) */
#define SJ_BT_NP_COMP_OFF_UPD_REV          0x60u  /* btCompoundShape::m_updateRevision (int) */
#define SJ_BT_NP_CHILD_OFF_SHAPE           0x40u  /* btCompoundShapeChild::m_childShape (btCollisionShape*) */
#define SJ_BT_NP_CAPSULE_OFF_UP_AXIS       0x40u  /* btCapsuleShape::m_upAxis (int; 1 = Y) */
#define SJ_BT_NP_TRIMESH_OFF_BVH           0x48u  /* btBvhTriangleMeshShape::m_bvh (btOptimizedBvh*) */
#define SJ_BT_NP_PLANE_OFF_NORMAL_X        0x3cu  /* btStaticPlaneShape::m_planeNormal.x (float) */
#define SJ_BT_NP_PLANE_OFF_NORMAL_Y        0x40u  /* btStaticPlaneShape::m_planeNormal.y (float) */
#define SJ_BT_NP_PLANE_OFF_NORMAL_Z        0x44u  /* btStaticPlaneShape::m_planeNormal.z (float) */
#define SJ_BT_NP_PLANE_OFF_CONSTANT        0x4cu  /* btStaticPlaneShape::m_planeConstant (float) */
#define SJ_BT_NP_MRES_OFF_MANIFOLD         0x08u  /* btManifoldResult::m_manifoldPtr (btPersistentManifold*) */
#define SJ_BT_NP_MRES_OFF_PART_ID0         0x20u  /* btManifoldResult::m_partId0 (int) */
#define SJ_BT_NP_MRES_OFF_PART_ID1         0x24u  /* btManifoldResult::m_partId1 (int) */
#define SJ_BT_NP_MRES_OFF_INDEX0           0x28u  /* btManifoldResult::m_index0 (int) */
#define SJ_BT_NP_MRES_OFF_INDEX1           0x2cu  /* btManifoldResult::m_index1 (int) */
#define SJ_BT_NP_MAN_OFF_BODY0             0x308u /* btPersistentManifold::m_body0 (const btCollisionObject*) */
#define SJ_BT_NP_MAN_OFF_CACHED_PTS        0x318u /* btPersistentManifold::m_cachedPoints (int) */
#define SJ_BT_NP_PAIR_STRIDE               0x20u  /* sizeof(btBroadphasePair) = 32B */
#define SJ_BT_NP_PAIR_OFF_PROXY0           0x00u  /* btBroadphasePair::m_pProxy0 (btBroadphaseProxy*) */
#define SJ_BT_NP_PAIR_OFF_PROXY1           0x08u  /* btBroadphasePair::m_pProxy1 (btBroadphaseProxy*) */
#define SJ_BT_NP_PAIR_OFF_ALGO             0x10u  /* btBroadphasePair::m_algorithm (btCollisionAlgorithm*) */
#define SJ_BT_NP_PCACHE_OFF_PAIRS_SIZE     0x0cu  /* btHashedOverlappingPairCache::m_overlappingPairArray.m_size */
#define SJ_BT_NP_PCACHE_OFF_PAIRS_DATA     0x18u  /* btHashedOverlappingPairCache::m_overlappingPairArray.m_data */
#define SJ_BT_NP_SCACHE_OFF_SIZE           0x0cu  /* btHashedSimplePairCache::m_overlappingPairArray.m_size */
#define SJ_BT_NP_ALGO_OFF_DISPATCHER       0x08u  /* btCollisionAlgorithm::m_dispatcher (btDispatcher*) */
#define SJ_BT_NP_CC_ALGO_OFF_CHILD_CACHE   0x10u  /* btCompoundCompoundCollisionAlgorithm::m_childCollisionAlgorithmCache */
#define SJ_BT_NP_COMP_ALGO_OFF_CHILD_SIZE  0x14u  /* btCompoundCollisionAlgorithm::m_childCollisionAlgorithms.m_size */
#define SJ_BT_NP_COMP_ALGO_OFF_CHILD_DATA  0x20u  /* btCompoundCollisionAlgorithm::m_childCollisionAlgorithms.m_data */
#define SJ_BT_NP_COMP_ALGO_OFF_IS_SWAPPED  0x30u  /* btCompoundCollisionAlgorithm::m_isSwapped (uint8_t) */
#define SJ_BT_NP_ALGO_OFF_SHARED_MANIFOLD  0x38u  /* btCompound*CollisionAlgorithm::m_sharedManifold */
#define SJ_BT_NP_ALGO_OFF_OWNS_MANIFOLD    0x40u  /* btCompound*CollisionAlgorithm::m_ownsManifold (uint8_t) */
#define SJ_BT_NP_ALGO_OFF_COMP_REV0        0x44u  /* btCompound*CollisionAlgorithm::m_compoundShapeRevision[0] */
#define SJ_BT_NP_ALGO_OFF_COMP_REV1        0x48u  /* btCompoundCompoundCollisionAlgorithm::m_compoundShapeRevision1 */
#define SJ_BT_NP_CONCAVE_ALGO_OFF_MANIFOLD 0x70u  /* btConvexConcaveCollisionAlgorithm::m_btConvexTriangleCallback.m_manifoldPtr */
#define SJ_BT_NP_DISP_OFF_MAN_SIZE         0x14u  /* btCollisionDispatcher::m_manifoldsPtr.m_size (int32_t) */
#define SJ_BT_NP_DISP_OFF_MAN_CAP          0x18u  /* btCollisionDispatcher::m_manifoldsPtr.m_capacity (int32_t) */
#define SJ_BT_NP_DISP_OFF_MAN_DATA         0x20u  /* btCollisionDispatcher::m_manifoldsPtr.m_data (void**) */
#define SJ_BT_NP_DISP_OFF_MAN_OWNS         0x28u  /* btCollisionDispatcher::m_manifoldsPtr.m_ownsMemory (uint8_t) */
#define SJ_BT_NP_DISP_OFF_NEAR_CB          0x60u  /* btCollisionDispatcher::m_nearCallback */
#define SJ_BT_NP_DISP_VSLOT_FIND_ALGO      (0x10u / sizeof(void *)) /* btDispatcher vtable: findAlgorithm */
#define SJ_BT_NP_DISP_VSLOT_NEW_MANIFOLD   (0x18u / sizeof(void *)) /* btDispatcher vtable: getNewManifold */
#define SJ_BT_NP_DISP_VSLOT_NEEDS_COLL     (0x30u / sizeof(void *)) /* btDispatcher vtable: needsCollision */
#define SJ_BT_NP_DINFO_OFF_DISPATCH_FUNC   0x08u  /* btDispatcherInfo::m_dispatchFunc (int; 1 = DISPATCH_DISCRETE) */
#define SJ_BT_NP_QBVH_OFF_AABB_MIN         0x08u  /* btQuantizedBvh::m_bvhAabbMin (float[3]) */
#define SJ_BT_NP_QBVH_OFF_AABB_MAX         0x18u  /* btQuantizedBvh::m_bvhAabbMax (float[3]) */
#define SJ_BT_NP_QBVH_OFF_QUANTIZATION     0x28u  /* btQuantizedBvh::m_bvhQuantization (float[3]) */
#define SJ_BT_NP_QBVH_OFF_CUR_NODE_IDX     0x3cu  /* btQuantizedBvh::m_curNodeIndex (int32_t) */
#define SJ_BT_NP_QBVH_OFF_USE_QUANT        0x40u  /* btQuantizedBvh::m_useQuantization (uint8_t) */
#define SJ_BT_NP_QBVH_OFF_NODES_DATA       0xb8u  /* btQuantizedBvh::m_quantizedContiguousNodes.m_data */
#define SJ_BT_NP_QBVH_OFF_TRAVERSAL_MODE   0xc8u  /* btQuantizedBvh::m_traversalMode (int32_t; 0 = stackless) */
#define SJ_BT_NP_QBVH_NODE_STRIDE          16u    /* sizeof(btQuantizedBvhNode) = 16B */
#define SJ_BT_NP_QNODE_OFF_MIN             0x00u  /* btQuantizedBvhNode::m_quantizedAabbMin (uint16_t[3]) */
#define SJ_BT_NP_QNODE_OFF_MAX             0x06u  /* btQuantizedBvhNode::m_quantizedAabbMax (uint16_t[3]) */
#define SJ_BT_NP_QNODE_OFF_ESCAPE          0x0cu  /* btQuantizedBvhNode::m_escapeIndexOrTriangleIndex (int32_t) */

#ifndef STARVEJIT_OPT_UNIT_TEST
#define SJ_BT_POOL_MAX_THREADS 8
typedef void (*sj_bt_job_fn)(int tid, int nthreads, void *ctx);
typedef struct SjBtPool SjBtPool;
#endif

typedef struct SjBtWorkerArg {
  struct SjBtPool *pool;
  int tid;
} SjBtWorkerArg;

struct SjBtPool {
  __attribute__((aligned(64))) atomic_uint gen;
  __attribute__((aligned(64))) atomic_int  shutdown;
  __attribute__((aligned(64))) atomic_int  sleeping;
  __attribute__((aligned(64))) atomic_int  done;
  sj_bt_job_fn job_fn;
  void *job_ctx;
  int num_threads;
  int num_helpers;
  pthread_t threads[SJ_BT_POOL_MAX_THREADS];
  SjBtWorkerArg wargs[SJ_BT_POOL_MAX_THREADS];
};

static void *sj_bt_pool_worker_main(void *arg)
{
  SjBtWorkerArg *wa = (SjBtWorkerArg *)arg;
  struct SjBtPool *pool = wa->pool;
  int tid = wa->tid;
  uint32_t seen_gen = 0;

  for (;;) {
    uint32_t cur_gen = atomic_load_explicit(&pool->gen, memory_order_acquire);
    if (cur_gen == seen_gen) {
      /* Spin with _mm_pause for ~40us before sleeping on futex. */
      uint64_t t0 = sj_mono_ns();
      int iters = 0;
      while ((cur_gen = atomic_load_explicit(&pool->gen, memory_order_acquire)) == seen_gen) {
        _mm_pause();
        if ((++iters & 63) == 0) {
          if (sj_mono_ns() - t0 >= 40000ULL)
            break;
        }
      }
      if (cur_gen == seen_gen) {
        atomic_fetch_add_explicit(&pool->sleeping, 1, memory_order_acq_rel);
        atomic_thread_fence(memory_order_seq_cst);
        cur_gen = atomic_load_explicit(&pool->gen, memory_order_acquire);
        if (cur_gen == seen_gen) {
          (void)syscall(SYS_futex, (uint32_t *)&pool->gen, FUTEX_WAIT_PRIVATE,
                        seen_gen, NULL, NULL, 0);
        }
        atomic_fetch_sub_explicit(&pool->sleeping, 1, memory_order_acq_rel);
        continue;
      }
    }

    seen_gen = cur_gen;
    if (atomic_load_explicit(&pool->shutdown, memory_order_acquire))
      break;

    pool->job_fn(tid, pool->num_threads, pool->job_ctx);
    atomic_fetch_add_explicit(&pool->done, 1, memory_order_release);
  }
  return NULL;
}

SJ_OPT_API SjBtPool *sj_bt_pool_create(int num_threads)
{
  struct SjBtPool *pool;
  int i;

  if (num_threads < 1) num_threads = 1;
  if (num_threads > SJ_BT_POOL_MAX_THREADS) num_threads = SJ_BT_POOL_MAX_THREADS;

  pool = NULL;
  if (posix_memalign((void **)&pool, 64, sizeof(*pool)) != 0 || !pool)
    return NULL;
  memset(pool, 0, sizeof(*pool));
  atomic_init(&pool->gen, 0u);
  atomic_init(&pool->shutdown, 0);
  atomic_init(&pool->sleeping, 0);
  atomic_init(&pool->done, 0);
  pool->num_threads = num_threads;
  pool->num_helpers = num_threads - 1;

  for (i = 1; i < num_threads; i++) {
    pool->wargs[i].pool = pool;
    pool->wargs[i].tid = i;
    if (pthread_create(&pool->threads[i], NULL, sj_bt_pool_worker_main,
                       &pool->wargs[i]) != 0) {
      /* Roll back already-created helpers cleanly. */
      pool->num_threads = i;
      pool->num_helpers = i - 1;
      break;
    }
  }
  return pool;
}

SJ_OPT_API int sj_bt_pool_num_threads(const SjBtPool *pool)
{
  return pool ? pool->num_threads : 0;
}

SJ_OPT_API void sj_bt_pool_run(SjBtPool *pool, sj_bt_job_fn fn, void *ctx)
{
  int helpers;
  if (!fn) return;
  if (!pool || pool->num_threads <= 1) {
    fn(0, 1, ctx);
    return;
  }

  helpers = pool->num_helpers;
  pool->job_fn = fn;
  pool->job_ctx = ctx;
  sj_bt_slab_set_workers_active_r31(1);
  atomic_store_explicit(&pool->done, 0, memory_order_relaxed);
  atomic_fetch_add_explicit(&pool->gen, 1u, memory_order_release);
  atomic_thread_fence(memory_order_seq_cst);
  if (atomic_load_explicit(&pool->sleeping, memory_order_acquire) > 0) {
    (void)syscall(SYS_futex, (uint32_t *)&pool->gen, FUTEX_WAKE_PRIVATE,
                  INT_MAX, NULL, NULL, 0);
  }

  /* Main thread executes worker 0 slice directly. */
  fn(0, pool->num_threads, ctx);

  /* Wait for helper threads to finish. */
  if (atomic_load_explicit(&pool->done, memory_order_acquire) < helpers) {
    uint32_t spins = 0u;
    uint32_t yield_mask = g_opt_bt_barrier_r30 ? 511u : 4095u;
    while (atomic_load_explicit(&pool->done, memory_order_acquire) < helpers) {
      _mm_pause();
      if ((++spins & yield_mask) == 0u)
        sched_yield();
    }
  }
  atomic_thread_fence(memory_order_acquire);
  sj_bt_slab_set_workers_active_r31(0);
}

SJ_OPT_API void sj_bt_pool_destroy(SjBtPool *pool)
{
  int i;
  if (!pool) return;
  if (pool->num_helpers > 0) {
    atomic_store_explicit(&pool->shutdown, 1, memory_order_release);
    atomic_fetch_add_explicit(&pool->gen, 1u, memory_order_release);
    atomic_thread_fence(memory_order_seq_cst);
    (void)syscall(SYS_futex, (uint32_t *)&pool->gen, FUTEX_WAKE_PRIVATE,
                  INT_MAX, NULL, NULL, 0);
    for (i = 1; i < pool->num_threads; i++)
      (void)pthread_join(pool->threads[i], NULL);
  }
  free(pool);
}

/* Deterministic LPT (largest manifold count first) island-to-worker assignment. */
typedef struct SjIslandRank {
  int man_cnt;
  int orig_idx;
} SjIslandRank;

static int sj_island_rank_cmp(const void *pa, const void *pb)
{
  const SjIslandRank *a = (const SjIslandRank *)pa;
  const SjIslandRank *b = (const SjIslandRank *)pb;
  if (a->man_cnt != b->man_cnt)
    return (b->man_cnt > a->man_cnt) ? 1 : -1;
  return (a->orig_idx < b->orig_idx) ? -1 : ((a->orig_idx > b->orig_idx) ? 1 : 0);
}

SJ_OPT_API void sj_bt_partition_islands_lpt(const int *man_counts, int n_islands,
                                            int n_workers,
                                            int *out_worker_of_island)
{
  SjIslandRank stk[256];
  SjIslandRank *ranks = stk;
  int loads[SJ_BT_POOL_MAX_THREADS];
  int i, w;

  if (n_islands <= 0) return;
  if (n_workers < 1) n_workers = 1;
  if (n_workers > SJ_BT_POOL_MAX_THREADS) n_workers = SJ_BT_POOL_MAX_THREADS;

  if (n_islands > 256) {
    ranks = (SjIslandRank *)malloc((size_t)n_islands * sizeof(SjIslandRank));
    if (!ranks) {
      for (i = 0; i < n_islands; i++)
        out_worker_of_island[i] = i % n_workers;
      return;
    }
  }
  for (i = 0; i < n_islands; i++) {
    ranks[i].man_cnt = man_counts[i];
    ranks[i].orig_idx = i;
  }
  if (n_islands > 1)
    qsort(ranks, (size_t)n_islands, sizeof(SjIslandRank), sj_island_rank_cmp);

  for (w = 0; w < n_workers; w++)
    loads[w] = 0;

  for (i = 0; i < n_islands; i++) {
    int best_w = 0;
    for (w = 1; w < n_workers; w++) {
      if (loads[w] < loads[best_w])
        best_w = w;
    }
    out_worker_of_island[ranks[i].orig_idx] = best_w;
    loads[best_w] += (ranks[i].man_cnt > 0 ? ranks[i].man_cnt : 1);
  }

  if (ranks != stk)
    free(ranks);
}

#ifdef STARVEJIT_OPT_UNIT_TEST
/* Deterministic 2-way merge of ascending staged_idxs and ascending serial_idxs. */
SJ_OPT_API size_t sj_bt_merge_staged_and_serial_order(const uint32_t *staged_idxs,
                                                      size_t n_staged,
                                                      const uint32_t *serial_idxs,
                                                      size_t n_serial,
                                                      uint32_t *out_idxs,
                                                      uint8_t *out_is_serial)
{
  size_t is = 0, ir = 0, o = 0;
  while (is < n_staged && ir < n_serial) {
    if (staged_idxs[is] < serial_idxs[ir]) {
      out_idxs[o] = staged_idxs[is++];
      out_is_serial[o++] = 0;
    } else {
      out_idxs[o] = serial_idxs[ir++];
      out_is_serial[o++] = 1;
    }
  }
  while (is < n_staged) {
    out_idxs[o] = staged_idxs[is++];
    out_is_serial[o++] = 0;
  }
  while (ir < n_serial) {
    out_idxs[o] = serial_idxs[ir++];
    out_is_serial[o++] = 1;
  }
  return o;
}
#endif

typedef void (*bt_dispatch_all_pairs_fn)(void *disp, void *pairCache,
                                         const void *dispatchInfo, void *dispArg);
typedef void (*bt_build_process_islands_fn)(void *mgr, void *disp,
                                            void *colWorld, void *callback);

static SjBtPool                   *g_bt_mt_pool = NULL;
static atomic_int                  g_bt_mt_shutdown_done = 0;
static int                         g_bt_mt_narrow_on = 0;
static int                         g_bt_mt_island_on = 0;
static int                         g_bt_mt_min_pairs = 64;
static bt_dispatch_all_pairs_fn    g_orig_bt_dispatch_all_pairs = NULL;
static bt_build_process_islands_fn g_orig_bt_build_process_islands = NULL;

/* Persistent per-worker Bullet solvers for Opt 42D (0x138B each, 16B aligned). */
static void *g_bt_worker_solvers[SJ_BT_POOL_MAX_THREADS];

/* Opt 55A: Per-worker new-pair staging buffers for parallel btDbvtBroadphase. */
typedef struct SjBtNewPair {
  void *p0;
  void *p1;
} SjBtNewPair;

typedef struct SjBtBpWorkerOut {
  SjBtNewPair *items;
  size_t cnt;
  size_t cap;
  int updates;
  int pad;
} SjBtBpWorkerOut;

static SjBtBpWorkerOut g_bt_bp_new[SJ_BT_POOL_MAX_THREADS];

/* Opt 55C: Scratch buffers for parallel btCollisionWorld::updateAabbs. */
typedef void (*bt_update_aabbs_fn)(void *world);
static bt_update_aabbs_fn g_orig_bt_update_aabbs = NULL;
static void **g_bt_aabb_objs = NULL;
static uint8_t *g_bt_aabb_status = NULL;
static size_t g_bt_aabb_cap = 0;

/* Opt 55D: Giant-island graph-colored parallel Bullet constraint solver scratch. */
static int      g_bt_solver_mt_ok   = 0;
static uint8_t *g_bt_col_dyn        = NULL;
static size_t   g_bt_col_dyn_cap    = 0;
static int32_t *g_bt_col_a          = NULL;
static int32_t *g_bt_col_b          = NULL;
static int32_t *g_bt_col_c_ord      = NULL;
static int32_t *g_bt_col_c_f0       = NULL;
static int32_t *g_bt_col_c_f1       = NULL;
static size_t   g_bt_col_c_cap      = 0;
static int32_t *g_bt_col_f_ci       = NULL;
static int32_t *g_bt_col_f_ovf      = NULL;
static size_t   g_bt_col_f_cap      = 0;

#include "../sj_dst_abi.h"

/* Bullet 2.8x narrowphase sub-struct offsets (disassembly-verified @ 0x38d49a, 0x38d830, 0x3d4e30). */
#define SJ_BT_NP_CO_OFF_CHECK_COLLIDE_WITH 0x11cu /* btCollisionObject::m_checkCollideWith (int) */
#define SJ_BT_NP_SHAPE_OFF_TYPE            0x08u  /* btCollisionShape::m_shapeType (int) */
#define SJ_BT_NP_CONVEX_OFF_LOCAL_SCALE    0x18u  /* btConvexInternalShape::m_localScaling (float[3]) */
#define SJ_BT_NP_CONCAVE_OFF_MARGIN        0x18u  /* btConcaveShape::m_collisionMargin (float) */
#define SJ_BT_NP_COMP_OFF_CHILDREN_SIZE    0x1cu  /* btCompoundShape::m_children.m_size (int) */
#define SJ_BT_NP_COMP_OFF_CHILDREN_DATA    0x28u  /* btCompoundShape::m_children.m_data (btCompoundShapeChild*) */
#define SJ_BT_NP_COMP_OFF_UPD_REV          0x60u  /* btCompoundShape::m_updateRevision (int) */
#define SJ_BT_NP_CHILD_OFF_SHAPE           0x40u  /* btCompoundShapeChild::m_childShape (btCollisionShape*) */
#define SJ_BT_NP_CAPSULE_OFF_UP_AXIS       0x40u  /* btCapsuleShape::m_upAxis (int; 1 = Y) */
#define SJ_BT_NP_TRIMESH_OFF_BVH           0x48u  /* btBvhTriangleMeshShape::m_bvh (btOptimizedBvh*) */
#define SJ_BT_NP_PLANE_OFF_NORMAL_X        0x3cu  /* btStaticPlaneShape::m_planeNormal.x (float) */
#define SJ_BT_NP_PLANE_OFF_NORMAL_Y        0x40u  /* btStaticPlaneShape::m_planeNormal.y (float) */
#define SJ_BT_NP_PLANE_OFF_NORMAL_Z        0x44u  /* btStaticPlaneShape::m_planeNormal.z (float) */
#define SJ_BT_NP_PLANE_OFF_CONSTANT        0x4cu  /* btStaticPlaneShape::m_planeConstant (float) */
#define SJ_BT_NP_MRES_OFF_MANIFOLD         0x08u  /* btManifoldResult::m_manifoldPtr (btPersistentManifold*) */
#define SJ_BT_NP_MRES_OFF_PART_ID0         0x20u  /* btManifoldResult::m_partId0 (int) */
#define SJ_BT_NP_MRES_OFF_PART_ID1         0x24u  /* btManifoldResult::m_partId1 (int) */
#define SJ_BT_NP_MRES_OFF_INDEX0           0x28u  /* btManifoldResult::m_index0 (int) */
#define SJ_BT_NP_MRES_OFF_INDEX1           0x2cu  /* btManifoldResult::m_index1 (int) */
#define SJ_BT_NP_MAN_OFF_BODY0             0x308u /* btPersistentManifold::m_body0 (const btCollisionObject*) */
#define SJ_BT_NP_MAN_OFF_CACHED_PTS        0x318u /* btPersistentManifold::m_cachedPoints (int) */
#define SJ_BT_NP_PAIR_STRIDE               0x20u  /* sizeof(btBroadphasePair) = 32B */
#define SJ_BT_NP_PAIR_OFF_PROXY0           0x00u  /* btBroadphasePair::m_pProxy0 (btBroadphaseProxy*) */
#define SJ_BT_NP_PAIR_OFF_PROXY1           0x08u  /* btBroadphasePair::m_pProxy1 (btBroadphaseProxy*) */
#define SJ_BT_NP_PAIR_OFF_ALGO             0x10u  /* btBroadphasePair::m_algorithm (btCollisionAlgorithm*) */
#define SJ_BT_NP_PCACHE_OFF_PAIRS_SIZE     0x0cu  /* btHashedOverlappingPairCache::m_overlappingPairArray.m_size */
#define SJ_BT_NP_PCACHE_OFF_PAIRS_DATA     0x18u  /* btHashedOverlappingPairCache::m_overlappingPairArray.m_data */
#define SJ_BT_NP_SCACHE_OFF_SIZE           0x0cu  /* btHashedSimplePairCache::m_overlappingPairArray.m_size */
#define SJ_BT_NP_ALGO_OFF_DISPATCHER       0x08u  /* btCollisionAlgorithm::m_dispatcher (btDispatcher*) */
#define SJ_BT_NP_CC_ALGO_OFF_CHILD_CACHE   0x10u  /* btCompoundCompoundCollisionAlgorithm::m_childCollisionAlgorithmCache */
#define SJ_BT_NP_COMP_ALGO_OFF_CHILD_SIZE  0x14u  /* btCompoundCollisionAlgorithm::m_childCollisionAlgorithms.m_size */
#define SJ_BT_NP_COMP_ALGO_OFF_CHILD_DATA  0x20u  /* btCompoundCollisionAlgorithm::m_childCollisionAlgorithms.m_data */
#define SJ_BT_NP_COMP_ALGO_OFF_IS_SWAPPED  0x30u  /* btCompoundCollisionAlgorithm::m_isSwapped (uint8_t) */
#define SJ_BT_NP_ALGO_OFF_SHARED_MANIFOLD  0x38u  /* btCompound*CollisionAlgorithm::m_sharedManifold */
#define SJ_BT_NP_ALGO_OFF_OWNS_MANIFOLD    0x40u  /* btCompound*CollisionAlgorithm::m_ownsManifold (uint8_t) */
#define SJ_BT_NP_ALGO_OFF_COMP_REV0        0x44u  /* btCompound*CollisionAlgorithm::m_compoundShapeRevision[0] */
#define SJ_BT_NP_ALGO_OFF_COMP_REV1        0x48u  /* btCompoundCompoundCollisionAlgorithm::m_compoundShapeRevision1 */
#define SJ_BT_NP_CONCAVE_ALGO_OFF_MANIFOLD 0x70u  /* btConvexConcaveCollisionAlgorithm::m_btConvexTriangleCallback.m_manifoldPtr */
#define SJ_BT_NP_DISP_OFF_MAN_SIZE         0x14u  /* btCollisionDispatcher::m_manifoldsPtr.m_size (int32_t) */
#define SJ_BT_NP_DISP_OFF_MAN_CAP          0x18u  /* btCollisionDispatcher::m_manifoldsPtr.m_capacity (int32_t) */
#define SJ_BT_NP_DISP_OFF_MAN_DATA         0x20u  /* btCollisionDispatcher::m_manifoldsPtr.m_data (void**) */
#define SJ_BT_NP_DISP_OFF_MAN_OWNS         0x28u  /* btCollisionDispatcher::m_manifoldsPtr.m_ownsMemory (uint8_t) */
#define SJ_BT_NP_DISP_OFF_NEAR_CB          0x60u  /* btCollisionDispatcher::m_nearCallback */
#define SJ_BT_NP_DISP_VSLOT_FIND_ALGO      (0x10u / sizeof(void *)) /* btDispatcher vtable: findAlgorithm */
#define SJ_BT_NP_DISP_VSLOT_NEW_MANIFOLD   (0x18u / sizeof(void *)) /* btDispatcher vtable: getNewManifold */
#define SJ_BT_NP_DISP_VSLOT_NEEDS_COLL     (0x30u / sizeof(void *)) /* btDispatcher vtable: needsCollision */
#define SJ_BT_NP_DINFO_OFF_DISPATCH_FUNC   0x08u  /* btDispatcherInfo::m_dispatchFunc (int; 1 = DISPATCH_DISCRETE) */
#define SJ_BT_NP_QBVH_OFF_AABB_MIN         0x08u  /* btQuantizedBvh::m_bvhAabbMin (float[3]) */
#define SJ_BT_NP_QBVH_OFF_AABB_MAX         0x18u  /* btQuantizedBvh::m_bvhAabbMax (float[3]) */
#define SJ_BT_NP_QBVH_OFF_QUANTIZATION     0x28u  /* btQuantizedBvh::m_bvhQuantization (float[3]) */
#define SJ_BT_NP_QBVH_OFF_CUR_NODE_IDX     0x3cu  /* btQuantizedBvh::m_curNodeIndex (int32_t) */
#define SJ_BT_NP_QBVH_OFF_USE_QUANT        0x40u  /* btQuantizedBvh::m_useQuantization (uint8_t) */
#define SJ_BT_NP_QBVH_OFF_NODES_DATA       0xb8u  /* btQuantizedBvh::m_quantizedContiguousNodes.m_data */
#define SJ_BT_NP_QBVH_OFF_TRAVERSAL_MODE   0xc8u  /* btQuantizedBvh::m_traversalMode (int32_t; 0 = stackless) */
#define SJ_BT_NP_QBVH_NODE_STRIDE          16u    /* sizeof(btQuantizedBvhNode) = 16B */
#define SJ_BT_NP_QNODE_OFF_MIN             0x00u  /* btQuantizedBvhNode::m_quantizedAabbMin (uint16_t[3]) */
#define SJ_BT_NP_QNODE_OFF_MAX             0x06u  /* btQuantizedBvhNode::m_quantizedAabbMax (uint16_t[3]) */
#define SJ_BT_NP_QNODE_OFF_ESCAPE          0x0cu  /* btQuantizedBvhNode::m_escapeIndexOrTriangleIndex (int32_t) */

#ifndef STARVEJIT_OPT_UNIT_TEST
#define SJ_BT_SOLVER_MAX_COLORS 64u

typedef struct SjBtColorPlan {
  int32_t  color_off[SJ_BT_SOLVER_MAX_COLORS + 1u];
  int32_t  n_colors;
  int32_t  overflow_off;
  int32_t  overflow_cnt;
  int32_t  fric_overflow_cnt;
} SjBtColorPlan;
#endif
static void sj_bt_update_aabbs_hook(void *world);

/* Scratch buffers for Opt 42C (narrowphase) — reused across frames, main thread owned. */
typedef struct SjBtParPair {
  uint32_t pair_idx;
  uint8_t  kind;     /* 1 = CC cap/sph vs cap/sph, 2 = Comp cap/sph vs plane */
  uint8_t  swapped;
  uint16_t pad;
  uint8_t *algo;
  uint8_t *co0;
  uint8_t *co1;
} SjBtParPair;

typedef struct SjBtStagedContact {
  uint32_t pair_idx;
  uint8_t  kind;
  uint8_t  swapped;
  uint16_t pad;
  uint8_t *algo;
  uint8_t *co0;
  uint8_t *co1;
  float normalOnB[3];
  float pointOnB[3];
  float depth;
  float skip_thresh;
} SjBtStagedContact;

typedef struct SjBtWorkerStage {
  SjBtStagedContact *items;
  size_t cnt;
  size_t cap;
} SjBtWorkerStage;

static SjBtParPair     *g_bt_par_pairs = NULL;
static size_t           g_bt_par_pairs_cap = 0;
static uint32_t        *g_bt_ser_pairs = NULL;
static size_t           g_bt_ser_pairs_cap = 0;
static SjBtWorkerStage  g_bt_stages[SJ_BT_POOL_MAX_THREADS];

/* Scratch buffers for Opt 42D (island solver) — reused across frames. */
typedef struct SjBtIslandDesc {
  int body_off;
  int body_cnt;
  int man_off;
  int man_cnt;
  int island_id;
  int has_kinematic;
} SjBtIslandDesc;

static void           **g_bt_isl_bodies = NULL;
static size_t           g_bt_isl_bodies_cap = 0;
static SjBtIslandDesc  *g_bt_isl_descs = NULL;
static size_t           g_bt_isl_descs_cap = 0;
static int             *g_bt_isl_man_cnts = NULL;
static int             *g_bt_isl_workers = NULL;
static int             *g_bt_isl_par_idx = NULL;
static size_t           g_bt_isl_par_cap = 0;

/* Opt 59C-2: Counting-sort scratch buffers for island manifolds. */
static int32_t         *g_bt_man_ids = NULL;
static void           **g_bt_man_tmp = NULL;
static size_t           g_bt_man_sort_cap = 0;
static uint32_t        *g_bt_man_counts = NULL;
static size_t           g_bt_man_counts_cap = 0;

/* Opt 72A-5: Parallel giant-island convertContacts merged constraint buffers. */
static uint8_t         *g_bt_r29_contacts = NULL;
static size_t           g_bt_r29_contacts_cap = 0;
static uint8_t         *g_bt_r29_frics = NULL;
static size_t           g_bt_r29_frics_cap = 0;
static uint8_t         *g_bt_r29_rolls = NULL;
static size_t           g_bt_r29_rolls_cap = 0;
static uint8_t         *g_bt_r29_wbodies[SJ_BT_POOL_MAX_THREADS];
static size_t           g_bt_r29_wbodies_cap[SJ_BT_POOL_MAX_THREADS];
static void            *g_bt_r29_setup_solvers[SJ_BT_POOL_MAX_THREADS];

static void sj_bt_mt_cleanup(void)
{
  typedef void (*bt_solver_dtor_fn)(void *solver);
  int expected = 0;
  int i;
  if (!atomic_compare_exchange_strong(&g_bt_mt_shutdown_done, &expected, 1))
    return;

  if (g_bt_mt_pool) {
    sj_bt_pool_destroy(g_bt_mt_pool);
    g_bt_mt_pool = NULL;
  }

  for (i = 0; i < SJ_BT_POOL_MAX_THREADS; i++) {
    if (g_bt_worker_solvers[i]) {
      if (g_opt_pie)
        ((bt_solver_dtor_fn)(g_opt_pie + DST_OFF_BT_SOLVER_DTOR))(g_bt_worker_solvers[i]);
      free(g_bt_worker_solvers[i]);
      g_bt_worker_solvers[i] = NULL;
    }
    free(g_bt_stages[i].items);
    g_bt_stages[i].items = NULL;
    g_bt_stages[i].cnt = 0;
    g_bt_stages[i].cap = 0;
  }

  free(g_bt_par_pairs);   g_bt_par_pairs = NULL;   g_bt_par_pairs_cap = 0;
  free(g_bt_ser_pairs);   g_bt_ser_pairs = NULL;   g_bt_ser_pairs_cap = 0;
  free(g_bt_isl_bodies);  g_bt_isl_bodies = NULL;  g_bt_isl_bodies_cap = 0;
  free(g_bt_isl_descs);   g_bt_isl_descs = NULL;   g_bt_isl_descs_cap = 0;
  free(g_bt_isl_man_cnts); g_bt_isl_man_cnts = NULL;
  free(g_bt_isl_workers);  g_bt_isl_workers = NULL;
  free(g_bt_isl_par_idx);  g_bt_isl_par_idx = NULL;
  g_bt_isl_par_cap = 0;
  /* Opt 55A/C worker buffers */
  {
    int wi;
    for (wi = 0; wi < SJ_BT_POOL_MAX_THREADS; wi++) {
      free(g_bt_bp_new[wi].items);
      g_bt_bp_new[wi].items = NULL;
      g_bt_bp_new[wi].cnt = 0;
      g_bt_bp_new[wi].cap = 0;
    }
  }
  free(g_bt_aabb_objs);    g_bt_aabb_objs = NULL;
  free(g_bt_aabb_status);  g_bt_aabb_status = NULL;
  g_bt_aabb_cap = 0;
  free(g_bt_col_dyn);      g_bt_col_dyn = NULL;    g_bt_col_dyn_cap = 0;
  free(g_bt_col_a);        g_bt_col_a = NULL;
  free(g_bt_col_b);        g_bt_col_b = NULL;
  free(g_bt_col_c_ord);    g_bt_col_c_ord = NULL;
  free(g_bt_col_c_f0);     g_bt_col_c_f0 = NULL;
  free(g_bt_col_c_f1);     g_bt_col_c_f1 = NULL;   g_bt_col_c_cap = 0;
  free(g_bt_col_f_ci);     g_bt_col_f_ci = NULL;
  free(g_bt_col_f_ovf);    g_bt_col_f_ovf = NULL;  g_bt_col_f_cap = 0;
  free(g_bt_man_ids);      g_bt_man_ids = NULL;
  free(g_bt_man_tmp);      g_bt_man_tmp = NULL;    g_bt_man_sort_cap = 0;
  free(g_bt_man_counts);   g_bt_man_counts = NULL; g_bt_man_counts_cap = 0;
  free(g_bt_r29_contacts); g_bt_r29_contacts = NULL; g_bt_r29_contacts_cap = 0;
  free(g_bt_r29_frics);    g_bt_r29_frics = NULL;    g_bt_r29_frics_cap = 0;
  free(g_bt_r29_rolls);    g_bt_r29_rolls = NULL;    g_bt_r29_rolls_cap = 0;
  for (i = 0; i < SJ_BT_POOL_MAX_THREADS; i++) {
    if (g_bt_r29_setup_solvers[i]) {
      if (g_opt_pie)
        ((bt_solver_dtor_fn)(g_opt_pie + DST_OFF_BT_SOLVER_DTOR))(g_bt_r29_setup_solvers[i]);
      free(g_bt_r29_setup_solvers[i]);
      g_bt_r29_setup_solvers[i] = NULL;
    }
    free(g_bt_r29_wbodies[i]);
    g_bt_r29_wbodies[i] = NULL;
    g_bt_r29_wbodies_cap[i] = 0;
  }
}

__attribute__((destructor))
static void sj_bt_mt_dso_destructor(void)
{
  sj_bt_mt_cleanup();
}

static inline int sj_bt_shape_is_single_cap_or_sphere(const uint8_t *comp_shape)
{
  const uint8_t *child, *cs;
  int stype;
  const float *scale;
  if (!comp_shape) return 0;
  if (SJ_ABI_RD(int, comp_shape, SJ_BT_NP_SHAPE_OFF_TYPE) != 31) return 0;
  if (SJ_ABI_RD(int, comp_shape, SJ_BT_NP_COMP_OFF_CHILDREN_SIZE) != 1) return 0;
  child = (const uint8_t *)sj_abi_rd_ptr(comp_shape, SJ_BT_NP_COMP_OFF_CHILDREN_DATA);
  if (!child) return 0;
  cs = (const uint8_t *)sj_abi_rd_ptr(child, SJ_BT_NP_CHILD_OFF_SHAPE);
  if (!cs) return 0;
  stype = SJ_ABI_RD(int, cs, SJ_BT_NP_SHAPE_OFF_TYPE);
  if (stype != 8 && stype != 10) return 0;
  if (stype == 10 && SJ_ABI_RD(int, cs, SJ_BT_NP_CAPSULE_OFF_UP_AXIS) != 1) return 0;
  scale = SJ_ABI_CPTR(float, cs, SJ_BT_NP_CONVEX_OFF_LOCAL_SCALE);
  if (scale[0] != 1.0f || scale[1] != 1.0f || scale[2] != 1.0f) return 0;
  return 1;
}

/* Stack-local btCollisionObjectWrapper matching Bullet 2.8x (40B, 0x38d49a). */
typedef struct SjBtObjWrap {
  const void *parent;
  const void *shape;
  const void *colObj;
  const void *worldTrans;
  int32_t partId;
  int32_t index;
} SjBtObjWrap;

static inline void sj_bt_emit_existing_manifold_worker(uint8_t *algo,
                                                       uint8_t *co0,
                                                       uint8_t *co1,
                                                       void *m,
                                                       const float normalOnB[3],
                                                       const float pointOnB[3],
                                                       float depth)
{
  typedef void (*res_ctor_fn)(void *res, const void *w0, const void *w1);
  typedef void (*add_cp_fn)(void *res, const float *n, const float *p, float d);
  typedef void (*refresh_fn)(void *manifold, const void *trA, const void *trB);
  SjBtObjWrap w0, w1;
  __attribute__((aligned(16))) uint8_t res[64];
  float n4[4], p4[4];

  w0.parent = NULL; w0.shape = sj_abi_rd_ptr(co0, SJ_BT_BODY_OFF_COLLISION_SHAPE);
  w0.colObj = co0;  w0.worldTrans = SJ_ABI_CPTR(uint8_t, co0, SJ_BT_BODY_OFF_WORLD_TRANSFORM);
  w0.partId = -1;   w0.index = -1;
  w1.parent = NULL; w1.shape = sj_abi_rd_ptr(co1, SJ_BT_BODY_OFF_COLLISION_SHAPE);
  w1.colObj = co1;  w1.worldTrans = SJ_ABI_CPTR(uint8_t, co1, SJ_BT_BODY_OFF_WORLD_TRANSFORM);
  w1.partId = -1;   w1.index = -1;

  ((res_ctor_fn)(g_opt_pie + DST_OFF_BT_MANIFOLD_RES_CTOR))(res, &w0, &w1);
  SJ_ABI_WR(void *, res, SJ_BT_NP_MRES_OFF_MANIFOLD, m);
  SJ_ABI_WR(int, res, SJ_BT_NP_MRES_OFF_PART_ID0, -1);
  SJ_ABI_WR(int, res, SJ_BT_NP_MRES_OFF_PART_ID1, -1);
  SJ_ABI_WR(int, res, SJ_BT_NP_MRES_OFF_INDEX0, 0);
  SJ_ABI_WR(int, res, SJ_BT_NP_MRES_OFF_INDEX1, 0);

  n4[0] = normalOnB[0]; n4[1] = normalOnB[1]; n4[2] = normalOnB[2]; n4[3] = 0.0f;
  p4[0] = pointOnB[0];  p4[1] = pointOnB[1];  p4[2] = pointOnB[2];  p4[3] = 0.0f;
  ((add_cp_fn)(g_opt_pie + DST_OFF_BT_MANIFOLD_ADD_CP))(res, n4, p4, depth);

  if (SJ_ABI_RD(uint8_t, algo, SJ_BT_NP_ALGO_OFF_OWNS_MANIFOLD) != 0 &&
      SJ_ABI_RD(int, m, SJ_BT_NP_MAN_OFF_CACHED_PTS) > 0) {
    const void *m_body0 = sj_abi_rd_ptr(m, SJ_BT_NP_MAN_OFF_BODY0);
    const void *tr0 = SJ_ABI_CPTR(uint8_t, co0, SJ_BT_BODY_OFF_WORLD_TRANSFORM);
    const void *tr1 = SJ_ABI_CPTR(uint8_t, co1, SJ_BT_BODY_OFF_WORLD_TRANSFORM);
    const void *trA = (m_body0 == (const void *)co0) ? tr0 : tr1;
    const void *trB = (m_body0 == (const void *)co0) ? tr1 : tr0;
    ((refresh_fn)(g_opt_pie + DST_OFF_BT_MANIFOLD_REFRESH))(m, trA, trB);
  }
}

/* Opt 59D-1: Bit-exact stationary motion-state SetPosition skip decision.
   Returns 1 ONLY when cTransformComponent::SetPosition(tr, {nx,ny,nz}) is
   guaranteed to leave local pos, world pos, dirty flags, scene node, children,
   and follower listeners bit-for-bit unchanged. */
SJ_OPT_API int sj_bt_sync_motion_can_skip_pos(float nx, float ny, float nz,
                                              const float tr_lpos[3],
                                              const float tr_wpos[3],
                                              uint16_t dirty_flags,
                                              const void *parent,
                                              const void *foll_beg,
                                              const void *foll_end)
{
  if (!tr_lpos || !tr_wpos)
    return 0;
  if (parent != NULL)
    return 0;
  if (foll_beg != foll_end)
    return 0;
  if ((dirty_flags & 0x0eu) != 0)
    return 0;
  if (!(nx == tr_lpos[0] && ny == tr_lpos[1] && nz == tr_lpos[2]))
    return 0;
  if (!(nx == tr_wpos[0] && ny == tr_wpos[1] && nz == tr_wpos[2]))
    return 0;
  return 1;
}

/* Opt 59D-2: Read-only stackless btQuantizedBvh leaf-overlap query matching
   0x3d4e30 + 0x3d4c10 exact quantization & node layout.
   Returns 0 iff mathematically ZERO leaves overlap [aabb_min, aabb_max];
   returns 1 if any leaf overlaps OR if the BVH is unquantized/non-stackless. */
SJ_OPT_API int sj_bt_quantized_bvh_has_overlap(const uint8_t *bvh,
                                               const float aabb_min[3],
                                               const float aabb_max[3])
{
  const float *bmin, *bmax, *bquant;
  const uint8_t *nodes;
  int32_t cur_node_idx, idx;
  uint16_t qmin[3], qmax[3];
  int axis;

  if (!bvh || !aabb_min || !aabb_max)
    return 1;
  if (SJ_ABI_RD(uint8_t, bvh, SJ_BT_NP_QBVH_OFF_USE_QUANT) == 0)
    return 1;
  if (SJ_ABI_RD(int32_t, bvh, SJ_BT_NP_QBVH_OFF_TRAVERSAL_MODE) != 0)
    return 1;
  cur_node_idx = SJ_ABI_RD(int32_t, bvh, SJ_BT_NP_QBVH_OFF_CUR_NODE_IDX);
  nodes = (const uint8_t *)sj_abi_rd_ptr(bvh, SJ_BT_NP_QBVH_OFF_NODES_DATA);
  if (cur_node_idx <= 0 || !nodes)
    return 0;

  bmin   = SJ_ABI_CPTR(float, bvh, SJ_BT_NP_QBVH_OFF_AABB_MIN);
  bmax   = SJ_ABI_CPTR(float, bvh, SJ_BT_NP_QBVH_OFF_AABB_MAX);
  bquant = SJ_ABI_CPTR(float, bvh, SJ_BT_NP_QBVH_OFF_QUANTIZATION);

  if (aabb_max[0] < bmin[0] || aabb_min[0] > bmax[0] ||
      aabb_max[1] < bmin[1] || aabb_min[1] > bmax[1] ||
      aabb_max[2] < bmin[2] || aabb_min[2] > bmax[2]) {
    return 0;
  }

  for (axis = 0; axis < 3; axis++) {
    float v0 = aabb_min[axis];
    float v1 = aabb_max[axis];
    int32_t i0, i1;
    if (v0 < bmin[axis]) v0 = bmin[axis];
    if (v0 > bmax[axis]) v0 = bmax[axis];
    if (v1 < bmin[axis]) v1 = bmin[axis];
    if (v1 > bmax[axis]) v1 = bmax[axis];
    i0 = (int32_t)((v0 - bmin[axis]) * bquant[axis]);
    i1 = (int32_t)((v1 - bmin[axis]) * bquant[axis] + 1.0f);
    if (i0 < 0) i0 = 0;
    if (i0 > 65534) i0 = 65534;
    if (i1 < 1) i1 = 1;
    if (i1 > 65535) i1 = 65535;
    qmin[axis] = (uint16_t)(i0 & ~1);
    qmax[axis] = (uint16_t)(i1 | 1);
  }

  idx = 0;
  while (idx < cur_node_idx) {
    const uint8_t *nd = nodes + (size_t)idx * SJ_BT_NP_QBVH_NODE_STRIDE;
    const uint16_t *nmin = SJ_ABI_CPTR(uint16_t, nd, SJ_BT_NP_QNODE_OFF_MIN);
    const uint16_t *nmax = SJ_ABI_CPTR(uint16_t, nd, SJ_BT_NP_QNODE_OFF_MAX);
    int32_t esc = SJ_ABI_RD(int32_t, nd, SJ_BT_NP_QNODE_OFF_ESCAPE);
    int overlap = (qmin[0] <= nmax[0] && qmax[0] >= nmin[0] &&
                   qmin[1] <= nmax[1] && qmax[1] >= nmin[1] &&
                   qmin[2] <= nmax[2] && qmax[2] >= nmin[2]);
    if (overlap) {
      if (esc >= 0)
        return 1;
      idx++;
    } else {
      idx += (esc >= 0) ? 1 : (-esc);
    }
  }
  return 0;
}

typedef struct SjBtNarrowJob {
  const SjBtParPair *pairs;
  size_t n_pairs;
} SjBtNarrowJob;

static void sj_bt_narrow_worker_fn(int tid, int nthreads, void *ctx)
{
  const SjBtNarrowJob *job = (const SjBtNarrowJob *)ctx;
  size_t n = job->n_pairs;
  size_t start = (n * (size_t)tid) / (size_t)nthreads;
  size_t end   = (n * (size_t)(tid + 1)) / (size_t)nthreads;
  SjBtWorkerStage *st = &g_bt_stages[tid];
  size_t k;

  st->cnt = 0;

  for (k = start; k < end; k++) {
    const SjBtParPair *pp = &job->pairs[k];
    uint8_t *algo = pp->algo;
    uint8_t *co0 = pp->co0;
    uint8_t *co1 = pp->co1;
    float normalOnB[3], pointOnB[3], depth = 0.0f, skip_thresh = 0.0f;

    if (k + 4u < end) {
      const SjBtParPair *pp4 = &job->pairs[k + 4u];
      __builtin_prefetch(pp4->co0, 0, 1);
      __builtin_prefetch(pp4->co1, 0, 1);
      if (pp4->algo) __builtin_prefetch(pp4->algo, 0, 1);
    }

    if (pp->kind == 5) {
      int swapped = pp->swapped;
      const uint8_t *compCo  = swapped ? co1 : co0;
      const uint8_t *triCo   = swapped ? co0 : co1;
      const uint8_t *compShape = (const uint8_t *)sj_abi_rd_ptr(compCo, SJ_BT_BODY_OFF_COLLISION_SHAPE);
      const uint8_t *triShape  = (const uint8_t *)sj_abi_rd_ptr(triCo, SJ_BT_BODY_OFF_COLLISION_SHAPE);
      const uint8_t *bvh = (const uint8_t *)sj_abi_rd_ptr(triShape, SJ_BT_NP_TRIMESH_OFF_BVH);
      float c[3], u[3], h, r;
      int has_overlap = 1;
      if (sj_bt_extract_single_cap_or_sphere(
              compShape, SJ_ABI_CPTR(float, compCo, SJ_BT_BODY_OFF_WORLD_TRANSFORM),
              c, u, &h, &r)) {
        const float *triTr = SJ_ABI_CPTR(float, triCo, SJ_BT_BODY_OFF_WORLD_TRANSFORM);
        float dx = c[0] - triTr[12];
        float dy = c[1] - triTr[13];
        float dz = c[2] - triTr[14];
        float lc0 = triTr[0]*dx + triTr[4]*dy + triTr[8]*dz;
        float lc1 = triTr[1]*dx + triTr[5]*dy + triTr[9]*dz;
        float lc2 = triTr[2]*dx + triTr[6]*dy + triTr[10]*dz;
        float lu0 = triTr[0]*u[0] + triTr[4]*u[1] + triTr[8]*u[2];
        float lu1 = triTr[1]*u[0] + triTr[5]*u[1] + triTr[9]*u[2];
        float lu2 = triTr[2]*u[0] + triTr[6]*u[1] + triTr[10]*u[2];
        float pad = r + SJ_ABI_RD(float, triShape, SJ_BT_NP_CONCAVE_OFF_MARGIN) + 0.12f;
        float ex0 = fabsf(lu0) * h + pad;
        float ex1 = fabsf(lu1) * h + pad;
        float ex2 = fabsf(lu2) * h + pad;
        float lmin[3], lmax[3];
        lmin[0] = lc0 - ex0; lmax[0] = lc0 + ex0;
        lmin[1] = lc1 - ex1; lmax[1] = lc1 + ex1;
        lmin[2] = lc2 - ex2; lmax[2] = lc2 + ex2;
        has_overlap = sj_bt_quantized_bvh_has_overlap(bvh, lmin, lmax);
      }
      if (!has_overlap)
        continue;
      if (st->cnt == st->cap) {
        size_t ncap = (st->cap > 0) ? (st->cap * 2u) : 64u;
        SjBtStagedContact *nitems = (SjBtStagedContact *)realloc(
            st->items, ncap * sizeof(SjBtStagedContact));
        if (!nitems) continue;
        st->items = nitems;
        st->cap = ncap;
      }
      {
        SjBtStagedContact *sc = &st->items[st->cnt++];
        sc->pair_idx = pp->pair_idx;
        sc->kind = pp->kind;
        sc->swapped = pp->swapped;
        sc->pad = 0;
        sc->algo = NULL;
        sc->co0 = co0;
        sc->co1 = co1;
        sc->normalOnB[0] = 0.0f; sc->normalOnB[1] = 0.0f; sc->normalOnB[2] = 0.0f;
        sc->pointOnB[0] = 0.0f;  sc->pointOnB[1] = 0.0f;  sc->pointOnB[2] = 0.0f;
        sc->depth = 0.0f;
        sc->skip_thresh = 0.0f;
      }
      continue;
    }

    if (pp->kind == 1 || pp->kind == 3) {
      const uint8_t *s0 = (const uint8_t *)sj_abi_rd_ptr(co0, SJ_BT_BODY_OFF_COLLISION_SHAPE);
      const uint8_t *s1 = (const uint8_t *)sj_abi_rd_ptr(co1, SJ_BT_BODY_OFF_COLLISION_SHAPE);
      float c0[3], u0[3], h0, r0, c1[3], u1[3], h1, r1;
      if (!sj_bt_extract_single_cap_or_sphere(
              s0, SJ_ABI_CPTR(float, co0, SJ_BT_BODY_OFF_WORLD_TRANSFORM), c0, u0, &h0, &r0) ||
          !sj_bt_extract_single_cap_or_sphere(
              s1, SJ_ABI_CPTR(float, co1, SJ_BT_BODY_OFF_WORLD_TRANSFORM), c1, u1, &h1, &r1))
        continue;
      if (algo) {
        SJ_ABI_WR(int, algo, SJ_BT_NP_ALGO_OFF_COMP_REV0, SJ_ABI_RD(int, s0, SJ_BT_NP_COMP_OFF_UPD_REV));
        SJ_ABI_WR(int, algo, SJ_BT_NP_ALGO_OFF_COMP_REV1, SJ_ABI_RD(int, s1, SJ_BT_NP_COMP_OFF_UPD_REV));
      }
      sj_bt_capsule_capsule_contact(c0, u0, h0, r0, c1, u1, h1, r1,
                                    normalOnB, pointOnB, &depth);
      skip_thresh = (r0 + r1) * 0.05f + 0.05f;
    } else {
      int swapped = pp->swapped;
      const uint8_t *compCo  = swapped ? co1 : co0;
      const uint8_t *otherCo = swapped ? co0 : co1;
      const uint8_t *compShape  = (const uint8_t *)sj_abi_rd_ptr(compCo, SJ_BT_BODY_OFF_COLLISION_SHAPE);
      const uint8_t *otherShape = (const uint8_t *)sj_abi_rd_ptr(otherCo, SJ_BT_BODY_OFF_COLLISION_SHAPE);
      const float *pTr = SJ_ABI_CPTR(float, otherCo, SJ_BT_BODY_OFF_WORLD_TRANSFORM);
      float c[3], u[3], h, r;
      float lnx = SJ_ABI_RD(float, otherShape, SJ_BT_NP_PLANE_OFF_NORMAL_X);
      float lny = SJ_ABI_RD(float, otherShape, SJ_BT_NP_PLANE_OFF_NORMAL_Y);
      float lnz = SJ_ABI_RD(float, otherShape, SJ_BT_NP_PLANE_OFF_NORMAL_Z);
      float lconst = SJ_ABI_RD(float, otherShape, SJ_BT_NP_PLANE_OFF_CONSTANT);
      float wn[3], wd;

      if (!sj_bt_extract_single_cap_or_sphere(
              compShape, SJ_ABI_CPTR(float, compCo, SJ_BT_BODY_OFF_WORLD_TRANSFORM),
              c, u, &h, &r))
        continue;
      wn[0] = pTr[0]*lnx + pTr[1]*lny + pTr[2]*lnz;
      wn[1] = pTr[4]*lnx + pTr[5]*lny + pTr[6]*lnz;
      wn[2] = pTr[8]*lnx + pTr[9]*lny + pTr[10]*lnz;
      wd = (wn[0]*pTr[12] + wn[1]*pTr[13] + wn[2]*pTr[14]) + lconst;

      sj_bt_capsule_plane_contact(c, u, h, r, wn, wd, swapped,
                                  normalOnB, pointOnB, &depth);
      skip_thresh = r * 0.05f + 0.05f;
    }

    {
      void *m = algo ? sj_abi_rd_ptr(algo, SJ_BT_NP_ALGO_OFF_SHARED_MANIFOLD) : NULL;
      if (m) {
        if (!g_opt_bullet_v4 || depth <= skip_thresh ||
            SJ_ABI_RD(int, m, SJ_BT_NP_MAN_OFF_CACHED_PTS) > 0) {
          sj_bt_emit_existing_manifold_worker(algo, co0, co1, m,
                                              normalOnB, pointOnB, depth);
        }
      } else if (depth <= skip_thresh) {
        if (st->cnt == st->cap) {
          size_t ncap = (st->cap > 0) ? (st->cap * 2u) : 64u;
          SjBtStagedContact *nitems = (SjBtStagedContact *)realloc(
              st->items, ncap * sizeof(SjBtStagedContact));
          if (!nitems) continue;
          st->items = nitems;
          st->cap = ncap;
        }
        {
          SjBtStagedContact *sc = &st->items[st->cnt++];
          sc->pair_idx = pp->pair_idx;
          sc->kind = pp->kind;
          sc->swapped = pp->swapped;
          sc->pad = 0;
          sc->algo = algo;
          sc->co0 = co0;
          sc->co1 = co1;
          sc->normalOnB[0] = normalOnB[0];
          sc->normalOnB[1] = normalOnB[1];
          sc->normalOnB[2] = normalOnB[2];
          sc->pointOnB[0] = pointOnB[0];
          sc->pointOnB[1] = pointOnB[1];
          sc->pointOnB[2] = pointOnB[2];
          sc->depth = depth;
          sc->skip_thresh = skip_thresh;
        }
      }
    }
  }
}

/* Opt 70A-2: Parallel fused Phase 1 (filter/classify) + Phase 2 (analytical narrowphase)
   worker for dispatchAllCollisionPairs (0x38d830). Eliminates main-thread Phase 1 scan
   and keeps co0/co1/sh0/sh1/algo L1-hot across classification and narrowphase! */
typedef struct SjBtWorkerSer {
  uint32_t *idxs;
  size_t    cnt;
  size_t    cap;
  size_t    n_par_local;
  uint32_t  null_par_local;
  uint32_t  bvh_par_local;
} SjBtWorkerSer;

static SjBtWorkerSer g_bt_worker_ser[SJ_BT_POOL_MAX_THREADS];

typedef struct SjBtFusedDispatchJob {
  uint8_t *pairs_base;
  int      pair_count;
  void    *cc_vtbl;
  void    *comp_vtbl;
  void    *trimesh_vtbl;
  void    *cc_concave_vtbl;
} SjBtFusedDispatchJob;

static inline void sj_bt_worker_ser_push(SjBtWorkerSer *ws, uint32_t pidx)
{
  if (ws->cnt == ws->cap) {
    size_t ncap = (ws->cap > 0) ? (ws->cap * 2u) : 64u;
    uint32_t *ni = (uint32_t *)realloc(ws->idxs, ncap * sizeof(uint32_t));
    if (!ni) return;
    ws->idxs = ni;
    ws->cap = ncap;
  }
  ws->idxs[ws->cnt++] = pidx;
}

static inline void sj_bt_stage_push_r27(SjBtWorkerStage *st, uint32_t pair_idx,
                                        uint8_t kind, uint8_t swapped,
                                        uint8_t *algo, uint8_t *co0, uint8_t *co1,
                                        const float nB[3], const float pB[3],
                                        float depth, float skip_thresh)
{
  if (st->cnt == st->cap) {
    size_t ncap = (st->cap > 0) ? (st->cap * 2u) : 64u;
    SjBtStagedContact *ni = (SjBtStagedContact *)realloc(
        st->items, ncap * sizeof(SjBtStagedContact));
    if (!ni) return;
    st->items = ni;
    st->cap = ncap;
  }
  {
    SjBtStagedContact *sc = &st->items[st->cnt++];
    sc->pair_idx = pair_idx;
    sc->kind = kind;
    sc->swapped = swapped;
    sc->pad = 0;
    sc->algo = algo;
    sc->co0 = co0;
    sc->co1 = co1;
    sc->normalOnB[0] = nB[0]; sc->normalOnB[1] = nB[1]; sc->normalOnB[2] = nB[2];
    sc->pointOnB[0]  = pB[0]; sc->pointOnB[1]  = pB[1]; sc->pointOnB[2]  = pB[2];
    sc->depth = depth;
    sc->skip_thresh = skip_thresh;
  }
}

static void sj_bt_dispatch_fused_worker_fn(int tid, int nthreads, void *ctx)
{
  const SjBtFusedDispatchJob *job = (const SjBtFusedDispatchJob *)ctx;
  uint8_t *pairs_base = job->pairs_base;
  int n = job->pair_count;
  int start = (int)(((size_t)n * (size_t)tid) / (size_t)nthreads);
  int end   = (int)(((size_t)n * (size_t)(tid + 1)) / (size_t)nthreads);
  SjBtWorkerStage *st = &g_bt_stages[tid];
  SjBtWorkerSer   *ws = &g_bt_worker_ser[tid];
  void *cc_vtbl         = job->cc_vtbl;
  void *comp_vtbl       = job->comp_vtbl;
  void *trimesh_vtbl    = job->trimesh_vtbl;
  void *cc_concave_vtbl = job->cc_concave_vtbl;
  int i;

  st->cnt = 0;
  ws->cnt = 0;
  ws->n_par_local = 0;
  ws->null_par_local = 0;
  ws->bvh_par_local = 0;

  for (i = start; i < end; i++) {
    uint8_t *pair = pairs_base + (size_t)i * SJ_BT_NP_PAIR_STRIDE;
    uint8_t *p0, *p1, *co0, *co1, *algo;
    int s0_act, s1_act;
    uint32_t cflags;
    uint8_t kind = 0, swapped = 0;
    uint8_t *par_algo = NULL;

    if (i + 8 < end) {
      uint8_t *pr8 = pairs_base + (size_t)(i + 8) * SJ_BT_NP_PAIR_STRIDE;
      __builtin_prefetch(pr8, 0, 1);
      __builtin_prefetch(sj_abi_rd_ptr(pr8, SJ_BT_NP_PAIR_OFF_PROXY0), 0, 1);
      __builtin_prefetch(sj_abi_rd_ptr(pr8, SJ_BT_NP_PAIR_OFF_PROXY1), 0, 1);
    }
    if (i + 4 < end) {
      uint8_t *pr4 = pairs_base + (size_t)(i + 4) * SJ_BT_NP_PAIR_STRIDE;
      uint8_t *q0 = (uint8_t *)sj_abi_rd_ptr(pr4, SJ_BT_NP_PAIR_OFF_PROXY0);
      uint8_t *q1 = (uint8_t *)sj_abi_rd_ptr(pr4, SJ_BT_NP_PAIR_OFF_PROXY1);
      if (q0) __builtin_prefetch(sj_abi_rd_ptr(q0, SJ_BT_PROXY_OFF_CLIENT_OBJECT), 0, 1);
      if (q1) __builtin_prefetch(sj_abi_rd_ptr(q1, SJ_BT_PROXY_OFF_CLIENT_OBJECT), 0, 1);
      if (sj_abi_rd_ptr(pr4, SJ_BT_NP_PAIR_OFF_ALGO))
        __builtin_prefetch(sj_abi_rd_ptr(pr4, SJ_BT_NP_PAIR_OFF_ALGO), 0, 1);
    }

    p0 = (uint8_t *)sj_abi_rd_ptr(pair, SJ_BT_NP_PAIR_OFF_PROXY0);
    p1 = (uint8_t *)sj_abi_rd_ptr(pair, SJ_BT_NP_PAIR_OFF_PROXY1);
    co0 = (uint8_t *)sj_abi_rd_ptr(p0, SJ_BT_PROXY_OFF_CLIENT_OBJECT);
    co1 = (uint8_t *)sj_abi_rd_ptr(p1, SJ_BT_PROXY_OFF_CLIENT_OBJECT);
    s0_act = SJ_ABI_RD(int, co0, SJ_BT_BODY_OFF_ACTIVATION_STATE);
    s1_act = SJ_ABI_RD(int, co1, SJ_BT_BODY_OFF_ACTIVATION_STATE);

    if ((s0_act == 2 || s0_act == 5) && (s1_act == 2 || s1_act == 5))
      continue;
    /* Rare custom needsCollision filter -> defer to main-thread near_cb safely. */
    if (SJ_ABI_RD(int, co0, SJ_BT_NP_CO_OFF_CHECK_COLLIDE_WITH) != 0 ||
        SJ_ABI_RD(int, co1, SJ_BT_NP_CO_OFF_CHECK_COLLIDE_WITH) != 0) {
      sj_bt_worker_ser_push(ws, (uint32_t)i);
      continue;
    }

    cflags = SJ_ABI_RD(uint32_t, co0, SJ_BT_BODY_OFF_COLLISION_FLAGS) |
             SJ_ABI_RD(uint32_t, co1, SJ_BT_BODY_OFF_COLLISION_FLAGS);
    algo = (uint8_t *)sj_abi_rd_ptr(pair, SJ_BT_NP_PAIR_OFF_ALGO);
    if ((cflags & 0x8u) == 0 && algo == NULL && g_opt_bullet_mt_v3) {
      const uint8_t *sh0 = (const uint8_t *)sj_abi_rd_ptr(co0, SJ_BT_BODY_OFF_COLLISION_SHAPE);
      const uint8_t *sh1 = (const uint8_t *)sj_abi_rd_ptr(co1, SJ_BT_BODY_OFF_COLLISION_SHAPE);
      if (sh0 && sh1) {
        int s0_cap = sj_bt_shape_is_single_cap_or_sphere(sh0);
        int s1_cap = sj_bt_shape_is_single_cap_or_sphere(sh1);
        if (s0_cap && s1_cap) {
          kind = 3; swapped = 0; par_algo = NULL; ws->null_par_local++;
        } else if (s0_cap && SJ_ABI_RD(int, sh1, SJ_BT_NP_SHAPE_OFF_TYPE) == 28) {
          kind = 4; swapped = 0; par_algo = NULL; ws->null_par_local++;
        } else if (s1_cap && SJ_ABI_RD(int, sh0, SJ_BT_NP_SHAPE_OFF_TYPE) == 28) {
          kind = 4; swapped = 1; par_algo = NULL; ws->null_par_local++;
        } else if (g_opt_bullet_v4 && s0_cap &&
                   SJ_ABI_RD(int, sh1, SJ_BT_NP_SHAPE_OFF_TYPE) == 21 &&
                   *(void *const *)sh1 == trimesh_vtbl &&
                   sj_abi_rd_ptr(sh1, SJ_BT_NP_TRIMESH_OFF_BVH) != NULL) {
          kind = 5; swapped = 0; par_algo = NULL; ws->bvh_par_local++;
        } else if (g_opt_bullet_v4 && s1_cap &&
                   SJ_ABI_RD(int, sh0, SJ_BT_NP_SHAPE_OFF_TYPE) == 21 &&
                   *(void *const *)sh0 == trimesh_vtbl &&
                   sj_abi_rd_ptr(sh0, SJ_BT_NP_TRIMESH_OFF_BVH) != NULL) {
          kind = 5; swapped = 1; par_algo = NULL; ws->bvh_par_local++;
        }
      }
    } else if ((cflags & 0x8u) == 0 && algo != NULL) {
      void *avtbl = *(void **)algo;
      if (avtbl == cc_vtbl) {
        const uint8_t *cache = (const uint8_t *)sj_abi_rd_ptr(algo, SJ_BT_NP_CC_ALGO_OFF_CHILD_CACHE);
        const uint8_t *sh0 = (const uint8_t *)sj_abi_rd_ptr(co0, SJ_BT_BODY_OFF_COLLISION_SHAPE);
        const uint8_t *sh1 = (const uint8_t *)sj_abi_rd_ptr(co1, SJ_BT_BODY_OFF_COLLISION_SHAPE);
        /* Only run inline if child cache is already empty (csz==0); non-empty
           child removal mutates allocator so route cleanly to main thread. */
        if (cache && SJ_ABI_RD(int, cache, SJ_BT_NP_SCACHE_OFF_SIZE) == 0 &&
            sj_bt_shape_is_single_cap_or_sphere(sh0) &&
            sj_bt_shape_is_single_cap_or_sphere(sh1)) {
          kind = 1; swapped = 0; par_algo = algo;
        }
      } else if (avtbl == comp_vtbl) {
        uint8_t sw = (SJ_ABI_RD(uint8_t, algo, SJ_BT_NP_COMP_ALGO_OFF_IS_SWAPPED) != 0) ? 1u : 0u;
        const uint8_t *compCo  = sw ? co1 : co0;
        const uint8_t *otherCo = sw ? co0 : co1;
        const uint8_t *compShape  = (const uint8_t *)sj_abi_rd_ptr(compCo, SJ_BT_BODY_OFF_COLLISION_SHAPE);
        const uint8_t *otherShape = (const uint8_t *)sj_abi_rd_ptr(otherCo, SJ_BT_BODY_OFF_COLLISION_SHAPE);
        if (compShape && otherShape &&
            SJ_ABI_RD(int, compShape, SJ_BT_NP_COMP_OFF_UPD_REV) ==
                SJ_ABI_RD(int, algo, SJ_BT_NP_ALGO_OFF_COMP_REV0) &&
            sj_bt_shape_is_single_cap_or_sphere(compShape)) {
          int otype = SJ_ABI_RD(int, otherShape, SJ_BT_NP_SHAPE_OFF_TYPE);
          if (otype == 28) {
            kind = 2; swapped = sw; par_algo = algo;
          } else if (g_opt_bullet_v4 && otype == 21 &&
                     *(void *const *)otherShape == trimesh_vtbl &&
                     sj_abi_rd_ptr(otherShape, SJ_BT_NP_TRIMESH_OFF_BVH) != NULL &&
                     SJ_ABI_RD(int, algo, SJ_BT_NP_COMP_ALGO_OFF_CHILD_SIZE) == 1) {
            uint8_t *const *carr = (uint8_t *const *)sj_abi_rd_ptr(algo, SJ_BT_NP_COMP_ALGO_OFF_CHILD_DATA);
            const uint8_t *calgo = carr ? carr[0] : NULL;
            if (calgo && *(void *const *)calgo == cc_concave_vtbl) {
              const uint8_t *cman = (const uint8_t *)sj_abi_rd_ptr(calgo, SJ_BT_NP_CONCAVE_ALGO_OFF_MANIFOLD);
              if (!cman || SJ_ABI_RD(int, cman, SJ_BT_NP_MAN_OFF_CACHED_PTS) == 0) {
                kind = 5; swapped = sw; par_algo = NULL; ws->bvh_par_local++;
              }
            }
          }
        }
      }
    }

    if (kind == 0) {
      sj_bt_worker_ser_push(ws, (uint32_t)i);
      continue;
    }

    ws->n_par_local++;
    if (kind == 5) {
      const uint8_t *compCo  = swapped ? co1 : co0;
      const uint8_t *triCo   = swapped ? co0 : co1;
      const uint8_t *compShape = (const uint8_t *)sj_abi_rd_ptr(compCo, SJ_BT_BODY_OFF_COLLISION_SHAPE);
      const uint8_t *triShape  = (const uint8_t *)sj_abi_rd_ptr(triCo, SJ_BT_BODY_OFF_COLLISION_SHAPE);
      const uint8_t *bvh = (const uint8_t *)sj_abi_rd_ptr(triShape, SJ_BT_NP_TRIMESH_OFF_BVH);
      float c[3], u[3], h, r;
      int has_overlap = 1;
      if (sj_bt_extract_single_cap_or_sphere(
              compShape, SJ_ABI_CPTR(float, compCo, SJ_BT_BODY_OFF_WORLD_TRANSFORM),
              c, u, &h, &r)) {
        const float *triTr = SJ_ABI_CPTR(float, triCo, SJ_BT_BODY_OFF_WORLD_TRANSFORM);
        float dx = c[0] - triTr[12], dy = c[1] - triTr[13], dz = c[2] - triTr[14];
        float lc0 = triTr[0]*dx + triTr[4]*dy + triTr[8]*dz;
        float lc1 = triTr[1]*dx + triTr[5]*dy + triTr[9]*dz;
        float lc2 = triTr[2]*dx + triTr[6]*dy + triTr[10]*dz;
        float lu0 = triTr[0]*u[0] + triTr[4]*u[1] + triTr[8]*u[2];
        float lu1 = triTr[1]*u[0] + triTr[5]*u[1] + triTr[9]*u[2];
        float lu2 = triTr[2]*u[0] + triTr[6]*u[1] + triTr[10]*u[2];
        float pad = r + SJ_ABI_RD(float, triShape, SJ_BT_NP_CONCAVE_OFF_MARGIN) + 0.12f;
        float ex0 = fabsf(lu0) * h + pad;
        float ex1 = fabsf(lu1) * h + pad;
        float ex2 = fabsf(lu2) * h + pad;
        float lmin[3], lmax[3];
        lmin[0] = lc0 - ex0; lmax[0] = lc0 + ex0;
        lmin[1] = lc1 - ex1; lmax[1] = lc1 + ex1;
        lmin[2] = lc2 - ex2; lmax[2] = lc2 + ex2;
        has_overlap = sj_bt_quantized_bvh_has_overlap(bvh, lmin, lmax);
      }
      if (has_overlap) {
        static const float z3[3] = { 0.0f, 0.0f, 0.0f };
        sj_bt_stage_push_r27(st, (uint32_t)i, kind, swapped, NULL, co0, co1,
                             z3, z3, 0.0f, 0.0f);
      }
      continue;
    }

    {
      float normalOnB[3], pointOnB[3], depth = 0.0f, skip_thresh = 0.0f;
      if (kind == 1 || kind == 3) {
        const uint8_t *s0 = (const uint8_t *)sj_abi_rd_ptr(co0, SJ_BT_BODY_OFF_COLLISION_SHAPE);
        const uint8_t *s1 = (const uint8_t *)sj_abi_rd_ptr(co1, SJ_BT_BODY_OFF_COLLISION_SHAPE);
        float c0[3], u0[3], h0, r0, c1[3], u1[3], h1, r1;
        if (!sj_bt_extract_single_cap_or_sphere(
                s0, SJ_ABI_CPTR(float, co0, SJ_BT_BODY_OFF_WORLD_TRANSFORM), c0, u0, &h0, &r0) ||
            !sj_bt_extract_single_cap_or_sphere(
                s1, SJ_ABI_CPTR(float, co1, SJ_BT_BODY_OFF_WORLD_TRANSFORM), c1, u1, &h1, &r1)) {
          sj_bt_worker_ser_push(ws, (uint32_t)i);
          continue;
        }
        if (par_algo) {
          SJ_ABI_WR(int, par_algo, SJ_BT_NP_ALGO_OFF_COMP_REV0, SJ_ABI_RD(int, s0, SJ_BT_NP_COMP_OFF_UPD_REV));
          SJ_ABI_WR(int, par_algo, SJ_BT_NP_ALGO_OFF_COMP_REV1, SJ_ABI_RD(int, s1, SJ_BT_NP_COMP_OFF_UPD_REV));
        }
        sj_bt_capsule_capsule_contact(c0, u0, h0, r0, c1, u1, h1, r1,
                                      normalOnB, pointOnB, &depth);
        skip_thresh = (r0 + r1) * 0.05f + 0.05f;
      } else {
        const uint8_t *compCo  = swapped ? co1 : co0;
        const uint8_t *otherCo = swapped ? co0 : co1;
        const uint8_t *compShape  = (const uint8_t *)sj_abi_rd_ptr(compCo, SJ_BT_BODY_OFF_COLLISION_SHAPE);
        const uint8_t *otherShape = (const uint8_t *)sj_abi_rd_ptr(otherCo, SJ_BT_BODY_OFF_COLLISION_SHAPE);
        const float *pTr = SJ_ABI_CPTR(float, otherCo, SJ_BT_BODY_OFF_WORLD_TRANSFORM);
        float c[3], u[3], h, r;
        float lnx = SJ_ABI_RD(float, otherShape, SJ_BT_NP_PLANE_OFF_NORMAL_X);
        float lny = SJ_ABI_RD(float, otherShape, SJ_BT_NP_PLANE_OFF_NORMAL_Y);
        float lnz = SJ_ABI_RD(float, otherShape, SJ_BT_NP_PLANE_OFF_NORMAL_Z);
        float lconst = SJ_ABI_RD(float, otherShape, SJ_BT_NP_PLANE_OFF_CONSTANT);
        float wn[3], wd;
        if (!sj_bt_extract_single_cap_or_sphere(
                compShape, SJ_ABI_CPTR(float, compCo, SJ_BT_BODY_OFF_WORLD_TRANSFORM),
                c, u, &h, &r)) {
          sj_bt_worker_ser_push(ws, (uint32_t)i);
          continue;
        }
        wn[0] = pTr[0]*lnx + pTr[1]*lny + pTr[2]*lnz;
        wn[1] = pTr[4]*lnx + pTr[5]*lny + pTr[6]*lnz;
        wn[2] = pTr[8]*lnx + pTr[9]*lny + pTr[10]*lnz;
        wd = (wn[0]*pTr[12] + wn[1]*pTr[13] + wn[2]*pTr[14]) + lconst;
        sj_bt_capsule_plane_contact(c, u, h, r, wn, wd, swapped,
                                    normalOnB, pointOnB, &depth);
        skip_thresh = r * 0.05f + 0.05f;
      }

      {
        void *m = par_algo ? sj_abi_rd_ptr(par_algo, SJ_BT_NP_ALGO_OFF_SHARED_MANIFOLD) : NULL;
        if (m) {
          if (!g_opt_bullet_v4 || depth <= skip_thresh ||
              SJ_ABI_RD(int, m, SJ_BT_NP_MAN_OFF_CACHED_PTS) > 0) {
            sj_bt_emit_existing_manifold_worker(par_algo, co0, co1, m,
                                                normalOnB, pointOnB, depth);
          }
        } else if (depth <= skip_thresh) {
          sj_bt_stage_push_r27(st, (uint32_t)i, kind, swapped, par_algo, co0, co1,
                               normalOnB, pointOnB, depth, skip_thresh);
        }
      }
    }
  }
}

/* Opt 42C: Deterministic parallel btCollisionDispatcher::dispatchAllCollisionPairs (0x38d830). */
static void sj_bt_dispatch_all_pairs_hook(void *dispatcher, void *pairCache,
                                          const void *dispatchInfo, void *dispArg)
{
  typedef uint8_t (*needs_coll_fn)(void *disp, const void *b0, const void *b1);
  typedef void (*near_cb_fn)(void *pair, void *disp, const void *dispatchInfo);
  typedef void *(*disp_new_manifold_fn)(void *disp, const void *b0, const void *b1);

  uint8_t *disp = (uint8_t *)dispatcher;
  uint8_t *pc = (uint8_t *)pairCache;
  int pair_count;
  uint8_t *pairs_base;
  void *proc_cb, *dest_cb, *add_cb;
  void *cc_vtbl, *comp_vtbl;
  size_t n_par = 0, n_ser = 0;
  int i;

  if (!g_bt_mt_narrow_on || !g_bt_mt_pool || g_bt_mt_pool->num_threads < 2 ||
      !pc || !disp || !dispatchInfo ||
      *(void **)pc != (void *)(g_opt_pie + DST_OFF_BT_PAIRCACHE_VTBL) ||
      sj_abi_rd_ptr(disp, SJ_BT_NP_DISP_OFF_NEAR_CB) !=
          (void *)(g_opt_pie + DST_OFF_BT_DEFAULT_NEAR_CB) ||
      SJ_ABI_RD(int, dispatchInfo, SJ_BT_NP_DINFO_OFF_DISPATCH_FUNC) != 1) {
    g_orig_bt_dispatch_all_pairs(dispatcher, pairCache, dispatchInfo, dispArg);
    return;
  }

  /* Verify global contact callbacks are read-only / NULL before parallelizing. */
  proc_cb = *(void **)(g_opt_pie + DST_OFF_BT_CONTACT_PROC_CB_PTR);
  dest_cb = *(void **)(g_opt_pie + DST_OFF_BT_CONTACT_DEST_CB_PTR);
  add_cb  = *(void **)(g_opt_pie + DST_OFF_BT_CONTACT_ADD_CB_PTR);
  if ((proc_cb != NULL && proc_cb != (void *)(g_opt_pie + DST_OFF_CONTACT_CB)) ||
      dest_cb != NULL || add_cb != NULL) {
    g_orig_bt_dispatch_all_pairs(dispatcher, pairCache, dispatchInfo, dispArg);
    return;
  }

  pair_count = SJ_ABI_RD(int, pc, SJ_BT_NP_PCACHE_OFF_PAIRS_SIZE);
  if (pair_count < g_bt_mt_min_pairs) {
    g_orig_bt_dispatch_all_pairs(dispatcher, pairCache, dispatchInfo, dispArg);
    return;
  }

  pairs_base = (uint8_t *)sj_abi_rd_ptr(pc, SJ_BT_NP_PCACHE_OFF_PAIRS_DATA);
  if (!pairs_base) {
    g_orig_bt_dispatch_all_pairs(dispatcher, pairCache, dispatchInfo, dispArg);
    return;
  }

  if ((size_t)pair_count > g_bt_par_pairs_cap) {
    size_t ncap = (size_t)pair_count + 256u;
    SjBtParPair *np = (SjBtParPair *)realloc(g_bt_par_pairs, ncap * sizeof(SjBtParPair));
    if (!np) {
      g_orig_bt_dispatch_all_pairs(dispatcher, pairCache, dispatchInfo, dispArg);
      return;
    }
    g_bt_par_pairs = np;
    g_bt_par_pairs_cap = ncap;
  }
  if ((size_t)pair_count > g_bt_ser_pairs_cap) {
    size_t ncap = (size_t)pair_count + 256u;
    uint32_t *ns = (uint32_t *)realloc(g_bt_ser_pairs, ncap * sizeof(uint32_t));
    if (!ns) {
      g_orig_bt_dispatch_all_pairs(dispatcher, pairCache, dispatchInfo, dispArg);
      return;
    }
    g_bt_ser_pairs = ns;
    g_bt_ser_pairs_cap = ncap;
  }

  cc_vtbl   = (void *)(g_opt_pie + DST_OFF_BT_CC_VTBL);
  comp_vtbl = (void *)(g_opt_pie + DST_OFF_BT_COMP_VTBL);
  void *trimesh_vtbl    = (void *)(g_opt_pie + DST_OFF_BT_TRIMESH_VTBL);
  void *cc_concave_vtbl = (void *)(g_opt_pie + DST_OFF_BT_CONVEX_CONCAVE_VTBL);

  /* Phase 1 (Main thread): Filter sleeping pairs and classify parallel vs serial. */
  uint64_t disp_t0 = __builtin_expect(g_opt_profile_cpp && g_prof_phys.active, 0) ? sj_prof_now_ns() : 0;
  uint64_t disp_t1 = 0, disp_t2 = 0;
  uint32_t null_par = 0, bvh_par = 0;

  /* Opt 70A-2 + Opt 72A-1: Parallel fused Phase 1 + Phase 2!
     Opt 72A-1 fixes the zero-work 4-thread futex wake spike (400-5270us when
     all pairs are sleeping or pair_count < 256) by running a fast early-out
     active-pair probe and executing small batches (<256) serially on main thread! */
  if (g_opt_bt_phys_r27) {
    SjBtFusedDispatchJob fjob;
    int nw = g_bt_mt_pool->num_threads;
    int wi;
    int mode = 2;
    disp_t1 = disp_t0;
    if (g_opt_bt_phys_r29) {
      int any_awake = 0;
      for (i = 0; i < pair_count; i++) {
        const uint8_t *pair = pairs_base + (size_t)i * SJ_BT_NP_PAIR_STRIDE;
        const uint8_t *p0 = (const uint8_t *)sj_abi_rd_ptr(pair, SJ_BT_NP_PAIR_OFF_PROXY0);
        const uint8_t *p1 = (const uint8_t *)sj_abi_rd_ptr(pair, SJ_BT_NP_PAIR_OFF_PROXY1);
        const uint8_t *co0 = (const uint8_t *)sj_abi_rd_ptr(p0, SJ_BT_PROXY_OFF_CLIENT_OBJECT);
        const uint8_t *co1 = (const uint8_t *)sj_abi_rd_ptr(p1, SJ_BT_PROXY_OFF_CLIENT_OBJECT);
        int s0_act = SJ_ABI_RD(int, co0, SJ_BT_BODY_OFF_ACTIVATION_STATE);
        int s1_act = SJ_ABI_RD(int, co1, SJ_BT_BODY_OFF_ACTIVATION_STATE);
        if (!((s0_act == 2 || s0_act == 5) && (s1_act == 2 || s1_act == 5))) {
          any_awake = 1;
          break;
        }
      }
      mode = sj_bt_dispatch_choose_mode_r29(pair_count, any_awake, g_bt_mt_min_pairs);
      if (mode == 0) {
        if (__builtin_expect(disp_t0 != 0, 0)) {
          uint64_t disp_t3 = sj_prof_now_ns();
          g_prof_phys.disp_calls++;
          g_prof_phys.disp_total += (uint32_t)pair_count;
          g_prof_phys.ns_disp_p1 += disp_t3 - disp_t0;
          g_prof_phys.ns_disp_total += disp_t3 - disp_t0;
        }
        return;
      }
    }
    fjob.pairs_base = pairs_base;
    fjob.pair_count = pair_count;
    fjob.cc_vtbl = cc_vtbl;
    fjob.comp_vtbl = comp_vtbl;
    fjob.trimesh_vtbl = trimesh_vtbl;
    fjob.cc_concave_vtbl = cc_concave_vtbl;
    if (mode == 1) {
      for (wi = 1; wi < nw; wi++) {
        g_bt_stages[wi].cnt = 0;
        g_bt_worker_ser[wi].cnt = 0;
        g_bt_worker_ser[wi].n_par_local = 0;
        g_bt_worker_ser[wi].null_par_local = 0;
        g_bt_worker_ser[wi].bvh_par_local = 0;
      }
      sj_bt_dispatch_fused_worker_fn(0, 1, &fjob);
    } else {
      sj_bt_pool_run(g_bt_mt_pool, sj_bt_dispatch_fused_worker_fn, &fjob);
    }
    for (wi = 0; wi < nw; wi++) {
      SjBtWorkerSer *ws = &g_bt_worker_ser[wi];
      n_par += ws->n_par_local;
      null_par += ws->null_par_local;
      bvh_par += ws->bvh_par_local;
      if (ws->cnt > 0) {
        memcpy(g_bt_ser_pairs + n_ser, ws->idxs, ws->cnt * sizeof(uint32_t));
        n_ser += ws->cnt;
      }
    }
    disp_t2 = __builtin_expect(disp_t0 != 0, 0) ? sj_prof_now_ns() : 0;
    goto dispatch_phase3;
  }

  for (i = 0; i < pair_count; i++) {
    uint8_t *pair = pairs_base + (size_t)i * SJ_BT_NP_PAIR_STRIDE;
    if (g_opt_bullet_v4 && i + 8 < pair_count) {
      uint8_t *pr8 = pairs_base + (size_t)(i + 8) * SJ_BT_NP_PAIR_STRIDE;
      __builtin_prefetch(pr8, 0, 1);
      __builtin_prefetch(sj_abi_rd_ptr(pr8, SJ_BT_NP_PAIR_OFF_PROXY0), 0, 1);
      __builtin_prefetch(sj_abi_rd_ptr(pr8, SJ_BT_NP_PAIR_OFF_PROXY1), 0, 1);
    }
    if (g_opt_bullet_v4 && i + 4 < pair_count) {
      uint8_t *pr4 = pairs_base + (size_t)(i + 4) * SJ_BT_NP_PAIR_STRIDE;
      uint8_t *q0 = (uint8_t *)sj_abi_rd_ptr(pr4, SJ_BT_NP_PAIR_OFF_PROXY0);
      uint8_t *q1 = (uint8_t *)sj_abi_rd_ptr(pr4, SJ_BT_NP_PAIR_OFF_PROXY1);
      if (q0) __builtin_prefetch(sj_abi_rd_ptr(q0, SJ_BT_PROXY_OFF_CLIENT_OBJECT), 0, 1);
      if (q1) __builtin_prefetch(sj_abi_rd_ptr(q1, SJ_BT_PROXY_OFF_CLIENT_OBJECT), 0, 1);
      if (sj_abi_rd_ptr(pr4, SJ_BT_NP_PAIR_OFF_ALGO))
        __builtin_prefetch(sj_abi_rd_ptr(pr4, SJ_BT_NP_PAIR_OFF_ALGO), 0, 1);
    }
    uint8_t *p0 = (uint8_t *)sj_abi_rd_ptr(pair, SJ_BT_NP_PAIR_OFF_PROXY0);
    uint8_t *p1 = (uint8_t *)sj_abi_rd_ptr(pair, SJ_BT_NP_PAIR_OFF_PROXY1);
    uint8_t *co0 = (uint8_t *)sj_abi_rd_ptr(p0, SJ_BT_PROXY_OFF_CLIENT_OBJECT);
    uint8_t *co1 = (uint8_t *)sj_abi_rd_ptr(p1, SJ_BT_PROXY_OFF_CLIENT_OBJECT);
    int s0_act = SJ_ABI_RD(int, co0, SJ_BT_BODY_OFF_ACTIVATION_STATE);
    int s1_act = SJ_ABI_RD(int, co1, SJ_BT_BODY_OFF_ACTIVATION_STATE);
    uint8_t *algo;
    uint32_t cflags;

    if ((s0_act == 2 || s0_act == 5) && (s1_act == 2 || s1_act == 5))
      continue;
    if (SJ_ABI_RD(int, co0, SJ_BT_NP_CO_OFF_CHECK_COLLIDE_WITH) != 0 ||
        SJ_ABI_RD(int, co1, SJ_BT_NP_CO_OFF_CHECK_COLLIDE_WITH) != 0) {
      void *const *dvtbl = *(void *const *const *)disp;
      if (!((needs_coll_fn)dvtbl[SJ_BT_NP_DISP_VSLOT_NEEDS_COLL])(disp, co0, co1))
        continue;
    }

    cflags = SJ_ABI_RD(uint32_t, co0, SJ_BT_BODY_OFF_COLLISION_FLAGS) |
             SJ_ABI_RD(uint32_t, co1, SJ_BT_BODY_OFF_COLLISION_FLAGS);
    algo = (uint8_t *)sj_abi_rd_ptr(pair, SJ_BT_NP_PAIR_OFF_ALGO);
    if ((cflags & 0x8u) == 0 && algo == NULL && g_opt_bullet_mt_v3) {
      /* Opt 55B: Parallel analytical narrowphase for brand-new (algo == NULL)
         pairs — ~85% of fat-AABB pairs separate cleanly with ZERO findAlgorithm
         or btCompoundCompoundCollisionAlgorithm allocation! */
      const uint8_t *sh0 = (const uint8_t *)sj_abi_rd_ptr(co0, SJ_BT_BODY_OFF_COLLISION_SHAPE);
      const uint8_t *sh1 = (const uint8_t *)sj_abi_rd_ptr(co1, SJ_BT_BODY_OFF_COLLISION_SHAPE);
      if (sh0 && sh1) {
        int s0_cap = sj_bt_shape_is_single_cap_or_sphere(sh0);
        int s1_cap = sj_bt_shape_is_single_cap_or_sphere(sh1);
        if (s0_cap && s1_cap) {
          SjBtParPair *pp = &g_bt_par_pairs[n_par++];
          pp->pair_idx = (uint32_t)i;
          pp->kind = 3;
          pp->swapped = 0;
          pp->pad = 0;
          pp->algo = NULL;
          pp->co0 = co0;
          pp->co1 = co1;
          null_par++;
          continue;
        } else if (s0_cap && SJ_ABI_RD(int, sh1, SJ_BT_NP_SHAPE_OFF_TYPE) == 28) {
          SjBtParPair *pp = &g_bt_par_pairs[n_par++];
          pp->pair_idx = (uint32_t)i;
          pp->kind = 4;
          pp->swapped = 0;
          pp->pad = 0;
          pp->algo = NULL;
          pp->co0 = co0;
          pp->co1 = co1;
          null_par++;
          continue;
        } else if (s1_cap && SJ_ABI_RD(int, sh0, SJ_BT_NP_SHAPE_OFF_TYPE) == 28) {
          SjBtParPair *pp = &g_bt_par_pairs[n_par++];
          pp->pair_idx = (uint32_t)i;
          pp->kind = 4;
          pp->swapped = 1;
          pp->pad = 0;
          pp->algo = NULL;
          pp->co0 = co0;
          pp->co1 = co1;
          null_par++;
          continue;
        } else if (g_opt_bullet_v4 && s0_cap &&
                   SJ_ABI_RD(int, sh1, SJ_BT_NP_SHAPE_OFF_TYPE) == 21 &&
                   *(void *const *)sh1 == trimesh_vtbl &&
                   sj_abi_rd_ptr(sh1, SJ_BT_NP_TRIMESH_OFF_BVH) != NULL) {
          SjBtParPair *pp = &g_bt_par_pairs[n_par++];
          pp->pair_idx = (uint32_t)i;
          pp->kind = 5;
          pp->swapped = 0;
          pp->pad = 0;
          pp->algo = NULL;
          pp->co0 = co0;
          pp->co1 = co1;
          bvh_par++;
          continue;
        } else if (g_opt_bullet_v4 && s1_cap &&
                   SJ_ABI_RD(int, sh0, SJ_BT_NP_SHAPE_OFF_TYPE) == 21 &&
                   *(void *const *)sh0 == trimesh_vtbl &&
                   sj_abi_rd_ptr(sh0, SJ_BT_NP_TRIMESH_OFF_BVH) != NULL) {
          SjBtParPair *pp = &g_bt_par_pairs[n_par++];
          pp->pair_idx = (uint32_t)i;
          pp->kind = 5;
          pp->swapped = 1;
          pp->pad = 0;
          pp->algo = NULL;
          pp->co0 = co0;
          pp->co1 = co1;
          bvh_par++;
          continue;
        }
      }
    } else if ((cflags & 0x8u) == 0 && algo != NULL) {
      void *avtbl = *(void **)algo;
      if (avtbl == cc_vtbl) {
        typedef void (*bt_cc_rem_children_fn)(void *algo);
        const uint8_t *cache = (const uint8_t *)sj_abi_rd_ptr(algo, SJ_BT_NP_CC_ALGO_OFF_CHILD_CACHE);
        const uint8_t *sh0 = (const uint8_t *)sj_abi_rd_ptr(co0, SJ_BT_BODY_OFF_COLLISION_SHAPE);
        const uint8_t *sh1 = (const uint8_t *)sj_abi_rd_ptr(co1, SJ_BT_BODY_OFF_COLLISION_SHAPE);
        if (cache &&
            sj_bt_shape_is_single_cap_or_sphere(sh0) &&
            sj_bt_shape_is_single_cap_or_sphere(sh1)) {
          int csz = SJ_ABI_RD(int, cache, SJ_BT_NP_SCACHE_OFF_SIZE);
          if (csz > 0 && g_bt_cc_rem_children_ok) {
            ((bt_cc_rem_children_fn)(g_opt_pie + DST_OFF_BT_CC_REMOVE_CHILDREN))(algo);
            csz = SJ_ABI_RD(int, cache, SJ_BT_NP_SCACHE_OFF_SIZE);
          }
          if (csz == 0) {
            SjBtParPair *pp = &g_bt_par_pairs[n_par++];
            pp->pair_idx = (uint32_t)i;
            pp->kind = 1;
            pp->swapped = 0;
            pp->pad = 0;
            pp->algo = algo;
            pp->co0 = co0;
            pp->co1 = co1;
            continue;
          }
        }
      } else if (avtbl == comp_vtbl) {
        uint8_t swapped = (SJ_ABI_RD(uint8_t, algo, SJ_BT_NP_COMP_ALGO_OFF_IS_SWAPPED) != 0) ? 1u : 0u;
        const uint8_t *compCo  = swapped ? co1 : co0;
        const uint8_t *otherCo = swapped ? co0 : co1;
        const uint8_t *compShape  = (const uint8_t *)sj_abi_rd_ptr(compCo, SJ_BT_BODY_OFF_COLLISION_SHAPE);
        const uint8_t *otherShape = (const uint8_t *)sj_abi_rd_ptr(otherCo, SJ_BT_BODY_OFF_COLLISION_SHAPE);
        if (compShape && otherShape &&
            SJ_ABI_RD(int, compShape, SJ_BT_NP_COMP_OFF_UPD_REV) ==
                SJ_ABI_RD(int, algo, SJ_BT_NP_ALGO_OFF_COMP_REV0) &&
            sj_bt_shape_is_single_cap_or_sphere(compShape)) {
          int otype = SJ_ABI_RD(int, otherShape, SJ_BT_NP_SHAPE_OFF_TYPE);
          if (otype == 28) {
            SjBtParPair *pp = &g_bt_par_pairs[n_par++];
            pp->pair_idx = (uint32_t)i;
            pp->kind = 2;
            pp->swapped = swapped;
            pp->pad = 0;
            pp->algo = algo;
            pp->co0 = co0;
            pp->co1 = co1;
            continue;
          } else if (g_opt_bullet_v4 && otype == 21 &&
                     *(void *const *)otherShape == trimesh_vtbl &&
                     sj_abi_rd_ptr(otherShape, SJ_BT_NP_TRIMESH_OFF_BVH) != NULL &&
                     SJ_ABI_RD(int, algo, SJ_BT_NP_COMP_ALGO_OFF_CHILD_SIZE) == 1) {
            uint8_t *const *carr = (uint8_t *const *)sj_abi_rd_ptr(algo, SJ_BT_NP_COMP_ALGO_OFF_CHILD_DATA);
            const uint8_t *calgo = carr ? carr[0] : NULL;
            if (calgo && *(void *const *)calgo == cc_concave_vtbl) {
              const uint8_t *cman = (const uint8_t *)sj_abi_rd_ptr(calgo, SJ_BT_NP_CONCAVE_ALGO_OFF_MANIFOLD);
              if (!cman || SJ_ABI_RD(int, cman, SJ_BT_NP_MAN_OFF_CACHED_PTS) == 0) {
                SjBtParPair *pp = &g_bt_par_pairs[n_par++];
                pp->pair_idx = (uint32_t)i;
                pp->kind = 5;
                pp->swapped = swapped;
                pp->pad = 0;
                pp->algo = NULL;
                pp->co0 = co0;
                pp->co1 = co1;
                bvh_par++;
                continue;
              }
            }
          }
        }
      }
    }

    if (__builtin_expect(disp_t0 != 0, 0)) {
      if ((cflags & 0x8u) != 0) g_prof_phys.disp_ser_cf++;
      else if (algo == NULL) {
        const uint8_t *sh0 = (const uint8_t *)sj_abi_rd_ptr(co0, SJ_BT_BODY_OFF_COLLISION_SHAPE);
        const uint8_t *sh1 = (const uint8_t *)sj_abi_rd_ptr(co1, SJ_BT_BODY_OFF_COLLISION_SHAPE);
        g_prof_phys.disp_ser_nsh++;
        if (sh0 && sh1) {
          g_prof_phys.disp_ser_s0t = (uint32_t)SJ_ABI_RD(int, sh0, SJ_BT_NP_SHAPE_OFF_TYPE);
          g_prof_phys.disp_ser_s1t = (uint32_t)SJ_ABI_RD(int, sh1, SJ_BT_NP_SHAPE_OFF_TYPE);
        }
      } else {
        void *av = *(void **)algo;
        if (av == cc_vtbl) g_prof_phys.disp_ser_cc++;
        else if (av == comp_vtbl) g_prof_phys.disp_ser_cmp++;
        else {
          g_prof_phys.disp_ser_av++;
          g_prof_phys.disp_ser_vt = (uintptr_t)av - g_opt_pie;
        }
      }
    }
    g_bt_ser_pairs[n_ser++] = (uint32_t)i;
  }

  if (n_par < (size_t)g_bt_mt_min_pairs) {
    /* Not enough parallel pairs after sleeping filter: run serial directly. */
    g_orig_bt_dispatch_all_pairs(dispatcher, pairCache, dispatchInfo, dispArg);
    if (__builtin_expect(disp_t0 != 0, 0)) {
      g_prof_phys.disp_calls++;
      g_prof_phys.disp_total += (uint32_t)pair_count;
      g_prof_phys.disp_ser += (uint32_t)(n_par + n_ser);
      g_prof_phys.ns_disp_total += sj_prof_now_ns() - disp_t0;
    }
    return;
  }

  /* Phase 2 (Parallel): Static disjoint slices across workers. */
  disp_t1 = __builtin_expect(disp_t0 != 0, 0) ? sj_prof_now_ns() : 0;
  {
    SjBtNarrowJob job;
    job.pairs = g_bt_par_pairs;
    job.n_pairs = n_par;
    sj_bt_pool_run(g_bt_mt_pool, sj_bt_narrow_worker_fn, &job);
  }
  disp_t2 = __builtin_expect(disp_t0 != 0, 0) ? sj_prof_now_ns() : 0;

dispatch_phase3:
  /* Phase 3 (Main thread): Deterministic ascending pair_idx commit of new manifolds
     interleaved in exact pair_idx order with serial pairs -> bit-identical m_manifoldsPtr! */
  {
    near_cb_fn near_cb = (near_cb_fn)(g_opt_pie + DST_OFF_BT_DEFAULT_NEAR_CB);
    typedef void *(*disp_find_algo_fn_t)(void *d, const void *w0, const void *w1, void *sm);
    void *const *hoisted_dvtbl = *(void *const *const *)dispatcher;
    disp_find_algo_fn_t hoisted_find_algo =
        (disp_find_algo_fn_t)hoisted_dvtbl[SJ_BT_NP_DISP_VSLOT_FIND_ALGO];
    disp_new_manifold_fn hoisted_new_man =
        (disp_new_manifold_fn)hoisted_dvtbl[SJ_BT_NP_DISP_VSLOT_NEW_MANIFOLD];
    int disp_step_is_discrete =
        (SJ_ABI_RD(int, dispatchInfo, SJ_BT_NP_DINFO_OFF_DISPATCH_FUNC) == 1);
    int nw = g_bt_mt_pool->num_threads;
    int w = 0;
    size_t sw = 0, iser = 0;
    uint32_t null_staged = 0;

    /* Opt 74B-3: Pre-reserve btCollisionDispatcher::m_manifoldsPtr once before
       Pass 3 so Spawn's ~2,500 new manifolds don't realloc+copy repeatedly. */
    if (g_opt_bt_sync_slab_r31 &&
        *(void *const *)dispatcher == (void *)(g_opt_pie + DST_OFF_BT_DISP_VTBL)) {
      typedef void *(*bt_alloc_fn)(size_t sz, int align);
      typedef void (*bt_free_fn)(void *ptr);
      uint8_t *disp = (uint8_t *)dispatcher;
      size_t tot_staged = 0u;
      int wi;
      for (wi = 0; wi < nw; wi++) tot_staged += g_bt_stages[wi].cnt;
      if (tot_staged >= 64u) {
        int32_t m_sz  = SJ_ABI_RD(int32_t, disp, SJ_BT_NP_DISP_OFF_MAN_SIZE);
        int32_t m_cap = SJ_ABI_RD(int32_t, disp, SJ_BT_NP_DISP_OFF_MAN_CAP);
        int64_t want  = (int64_t)m_sz + (int64_t)tot_staged;
        if (m_sz >= 0 && want > m_cap && want <= 131072) {
          int32_t ncap = (m_cap > 0) ? m_cap : 64;
          while ((int64_t)ncap < want) ncap *= 2;
          {
            void **na = (void **)((bt_alloc_fn)(g_opt_pie + DST_OFF_BT_ALIGNED_ALLOC))(
                (size_t)ncap * sizeof(void *), 16);
            if (na) {
              void **old = (void **)sj_abi_rd_ptr(disp, SJ_BT_NP_DISP_OFF_MAN_DATA);
              if (m_sz > 0 && old)
                memcpy(na, old, (size_t)m_sz * sizeof(void *));
              if (old && SJ_ABI_RD(uint8_t, disp, SJ_BT_NP_DISP_OFF_MAN_OWNS) != 0u)
                ((bt_free_fn)(g_opt_pie + DST_OFF_BT_ALIGNED_FREE))(old);
              SJ_ABI_WR(uint8_t, disp, SJ_BT_NP_DISP_OFF_MAN_OWNS, 1u);
              SJ_ABI_WR(void **, disp, SJ_BT_NP_DISP_OFF_MAN_DATA, na);
              SJ_ABI_WR(int32_t, disp, SJ_BT_NP_DISP_OFF_MAN_CAP, ncap);
            }
          }
        }
      }
    }

    while (w < nw && sw >= g_bt_stages[w].cnt) { w++; sw = 0; }

    while (w < nw || iser < n_ser) {
      int take_staged = 0;
      if (w < nw && iser < n_ser) {
        if (g_bt_stages[w].items[sw].pair_idx < g_bt_ser_pairs[iser])
          take_staged = 1;
      } else if (w < nw) {
        take_staged = 1;
      }

      if (take_staged) {
        const SjBtStagedContact *sc = &g_bt_stages[w].items[sw];
        uint8_t *algo = sc->algo;
        /* Opt 72A-3: Software prefetch upcoming staged pair + bodies + shapes. */
        if (g_opt_bt_phys_r29 && sw + 4u < g_bt_stages[w].cnt) {
          const SjBtStagedContact *sc4 = &g_bt_stages[w].items[sw + 4u];
          __builtin_prefetch(pairs_base + (size_t)sc4->pair_idx * SJ_BT_NP_PAIR_STRIDE, 1, 1);
          __builtin_prefetch(sc4->co0, 0, 1);
          __builtin_prefetch(sc4->co1, 0, 1);
          if (sc4->algo) __builtin_prefetch(sc4->algo, 1, 1);
        }
        if (!algo) {
          /* Opt 55B + Opt 60B-3 + Opt 72A-3: For penetrating brand-new Capsule-Capsule
             (kind=3) or Capsule-Plane (kind=4) pairs, workers ALREADY computed exact
             contact (normalOnB, pointOnB, depth) in Phase 2! Call hoisted findAlgorithm
             directly and emit the already-computed contact. */
          uint8_t *pair = pairs_base + (size_t)sc->pair_idx * SJ_BT_NP_PAIR_STRIDE;
          int committed = 0;
          null_staged++;
          if (g_opt_bullet_v5 && (sc->kind == 3 || sc->kind == 4) &&
              disp_step_is_discrete) {
            SjBtObjWrap w0, w1;
            uint8_t *new_algo;
            w0.parent = NULL; w0.shape = sj_abi_rd_ptr(sc->co0, SJ_BT_BODY_OFF_COLLISION_SHAPE);
            w0.colObj = sc->co0; w0.worldTrans = SJ_ABI_CPTR(uint8_t, sc->co0, SJ_BT_BODY_OFF_WORLD_TRANSFORM);
            w0.partId = -1; w0.index = -1;
            w1.parent = NULL; w1.shape = sj_abi_rd_ptr(sc->co1, SJ_BT_BODY_OFF_COLLISION_SHAPE);
            w1.colObj = sc->co1; w1.worldTrans = SJ_ABI_CPTR(uint8_t, sc->co1, SJ_BT_BODY_OFF_WORLD_TRANSFORM);
            w1.partId = -1; w1.index = -1;
            new_algo = (uint8_t *)hoisted_find_algo(dispatcher, &w0, &w1, NULL);
            SJ_ABI_WR(void *, pair, SJ_BT_NP_PAIR_OFF_ALGO, new_algo);
            if (new_algo) {
              void *av = *(void **)new_algo;
              int can_emit = 0;
              if (sc->kind == 3 && av == cc_vtbl) {
                const uint8_t *cache = (const uint8_t *)sj_abi_rd_ptr(new_algo, SJ_BT_NP_CC_ALGO_OFF_CHILD_CACHE);
                if (cache && SJ_ABI_RD(int, cache, SJ_BT_NP_SCACHE_OFF_SIZE) == 0) {
                  SJ_ABI_WR(int, new_algo, SJ_BT_NP_ALGO_OFF_COMP_REV0,
                            SJ_ABI_RD(int, w0.shape, SJ_BT_NP_COMP_OFF_UPD_REV));
                  SJ_ABI_WR(int, new_algo, SJ_BT_NP_ALGO_OFF_COMP_REV1,
                            SJ_ABI_RD(int, w1.shape, SJ_BT_NP_COMP_OFF_UPD_REV));
                  can_emit = 1;
                }
              } else if (sc->kind == 4 && av == comp_vtbl) {
                const uint8_t *cshape = sc->swapped
                    ? (const uint8_t *)w1.shape : (const uint8_t *)w0.shape;
                if ((SJ_ABI_RD(uint8_t, new_algo, SJ_BT_NP_COMP_ALGO_OFF_IS_SWAPPED) != 0) ==
                        (sc->swapped != 0) &&
                    SJ_ABI_RD(int, cshape, SJ_BT_NP_COMP_OFF_UPD_REV) ==
                        SJ_ABI_RD(int, new_algo, SJ_BT_NP_ALGO_OFF_COMP_REV0)) {
                  can_emit = 1;
                }
              }
              if (can_emit) {
                void *adisp = sj_abi_rd_ptr(new_algo, SJ_BT_NP_ALGO_OFF_DISPATCHER);
                void *m = sj_abi_rd_ptr(new_algo, SJ_BT_NP_ALGO_OFF_SHARED_MANIFOLD);
                if (!m) {
                  if (adisp == dispatcher) {
                    m = hoisted_new_man(adisp, sc->co0, sc->co1);
                  } else {
                    void *const *advtbl = *(void *const *const *)adisp;
                    m = ((disp_new_manifold_fn)advtbl[SJ_BT_NP_DISP_VSLOT_NEW_MANIFOLD])(
                        adisp, sc->co0, sc->co1);
                  }
                  if (m) {
                    SJ_ABI_WR(void *, new_algo, SJ_BT_NP_ALGO_OFF_SHARED_MANIFOLD, m);
                    SJ_ABI_WR(uint8_t, new_algo, SJ_BT_NP_ALGO_OFF_OWNS_MANIFOLD, 1u);
                  }
                }
                if (m) {
                  sj_bt_emit_existing_manifold_worker(new_algo, sc->co0, sc->co1, m,
                                                      sc->normalOnB, sc->pointOnB,
                                                      sc->depth);
                  committed = 1;
                }
              }
            } else {
              committed = 1; /* findAlgorithm returned NULL -> stock near_cb returns. */
            }
          }
          if (!committed)
            near_cb(pair, dispatcher, dispatchInfo);
        } else {
          void *m = sj_abi_rd_ptr(algo, SJ_BT_NP_ALGO_OFF_SHARED_MANIFOLD);
          if (!m) {
            void *adisp = sj_abi_rd_ptr(algo, SJ_BT_NP_ALGO_OFF_DISPATCHER);
            if (adisp == dispatcher) {
              m = hoisted_new_man(adisp, sc->co0, sc->co1);
            } else {
              void *const *dvtbl = *(void *const *const *)adisp;
              m = ((disp_new_manifold_fn)dvtbl[SJ_BT_NP_DISP_VSLOT_NEW_MANIFOLD])(
                  adisp, sc->co0, sc->co1);
            }
            if (m) {
              SJ_ABI_WR(void *, algo, SJ_BT_NP_ALGO_OFF_SHARED_MANIFOLD, m);
              SJ_ABI_WR(uint8_t, algo, SJ_BT_NP_ALGO_OFF_OWNS_MANIFOLD, 1u);
            }
          }
          if (m) {
            sj_bt_emit_existing_manifold_worker(algo, sc->co0, sc->co1, m,
                                                sc->normalOnB, sc->pointOnB,
                                                sc->depth);
          }
        }
        sw++;
        while (w < nw && sw >= g_bt_stages[w].cnt) { w++; sw = 0; }
      } else {
        uint32_t pidx = g_bt_ser_pairs[iser++];
        uint8_t *pair = pairs_base + (size_t)pidx * SJ_BT_NP_PAIR_STRIDE;
        if (g_opt_bt_phys_r29 && iser + 3u < n_ser) {
          uint8_t *pr4 = pairs_base + (size_t)g_bt_ser_pairs[iser + 3u] * SJ_BT_NP_PAIR_STRIDE;
          __builtin_prefetch(pr4, 1, 1);
          __builtin_prefetch(sj_abi_rd_ptr(pr4, SJ_BT_NP_PAIR_OFF_PROXY0), 0, 1);
          __builtin_prefetch(sj_abi_rd_ptr(pr4, SJ_BT_NP_PAIR_OFF_PROXY1), 0, 1);
        }
        near_cb(pair, dispatcher, dispatchInfo);
      }
    }
    if (__builtin_expect(disp_t0 != 0, 0)) {
      uint64_t disp_t3 = sj_prof_now_ns();
      g_prof_phys.disp_calls++;
      g_prof_phys.disp_total += (uint32_t)pair_count;
      g_prof_phys.disp_par += (uint32_t)n_par;
      g_prof_phys.disp_ser += (uint32_t)n_ser;
      g_prof_phys.disp_null_par += null_par;
      g_prof_phys.disp_null_staged += null_staged;
      g_prof_phys.disp_bvh_par += bvh_par;
      g_prof_phys.ns_disp_p1 += disp_t1 - disp_t0;
      g_prof_phys.ns_disp_p2 += disp_t2 - disp_t1;
      g_prof_phys.ns_disp_p3 += disp_t3 - disp_t2;
      g_prof_phys.ns_disp_total += disp_t3 - disp_t0;
    }
  }
}

