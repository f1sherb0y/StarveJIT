/*
** StarveJIT Linux x86-64 DST Dedicated Server C++ Engine Optimizations
** (Build 765779 — PIE ELF64)
**
** Isolated engine-level optimizations installed only after GNU Build-ID
** verification succeeds in sj_dst_inject.c. Every hook verifies exact
** expected prologue bytes or vtable slot contents before patching.
**
** Zero network protocol changes. Zero official DST Lua script modifications.
*/

#ifndef SJ_DST_OPT_LINUX_H
#define SJ_DST_OPT_LINUX_H

#include <stddef.h>
#include <stdint.h>

/* Install enabled Linux dedicated-server C++ engine optimizations for
   DST build 765779 at the verified PIE load address pie_base. */
void sj_dst_opt_linux_init(uintptr_t pie_base);

/* Register verified direct-to-native C++ JIT intrinsics on a newly created
   Lua state (no-op if STARVEJIT_DST_DIRECT_BRIDGE=0 or build unverified).
   Returns the number of registered intrinsics. */
struct lua_State;
int sj_dst_opt_linux_register_direct(struct lua_State *L);

#ifdef STARVEJIT_OPT_UNIT_TEST

/* Expose pure algorithmic kernels directly for host C unit testing. */

float *sj_mat4_mul(float *out, const float *a, const float *b);

typedef struct SjBtPairLinks {
  void *p0;
  void *p1;
  int32_t prev0;
  int32_t next0;
  int32_t prev1;
  int32_t next1;
} SjBtPairLinks;

typedef struct SjBtProxySlot {
  uintptr_t key;  /* 0 = empty, 1 = tombstone, else proxy pointer */
  int32_t head;
  int32_t pad;
} SjBtProxySlot;

typedef struct SjBtAdjIndex {
  void *cache;
  SjBtPairLinks *links;
  int32_t links_cap;
  int32_t tracked_count;
  SjBtProxySlot *pmap;
  uint32_t pmap_cap;
  uint32_t pmap_size;
  uint32_t pmap_used;
} SjBtAdjIndex;

void sj_bt_adj_init(SjBtAdjIndex *adj, void *cache);
void sj_bt_adj_free(SjBtAdjIndex *adj);
void sj_bt_adj_on_add(SjBtAdjIndex *adj, int32_t idx, void *p0, void *p1);
void sj_bt_adj_on_remove(SjBtAdjIndex *adj, int32_t idx, int32_t last_idx);
int32_t sj_bt_adj_head(const SjBtAdjIndex *adj, void *proxy);
int32_t sj_bt_adj_next(const SjBtAdjIndex *adj, int32_t idx, void *proxy);

void *sj_search_entity_vec(uint8_t *const *begin, uint8_t *const *end,
                           uint32_t guid);

void sj_bs_write_zero_bits_raw(uint32_t *bits_used, uint8_t *data,
                               uint32_t count);

#define SJ_NV_MAX_VARS   256u
#define SJ_NV_MASK_WORDS (SJ_NV_MAX_VARS / 64u)

typedef struct SjEntNetCache {
  void *ent;
  uint8_t **vars;
  uint64_t dirty_mask[SJ_NV_MASK_WORDS];
  uint64_t nondefault_mask[SJ_NV_MASK_WORDS];
  uint64_t event_mask[SJ_NV_MASK_WORDS];
  uint32_t layout_gen;
  uint16_t count;
  uint16_t vars_cap;
  uint8_t mask_words;
  uint8_t layout_dirty;
  uint8_t has_unknown_dirty;
  uint8_t in_wall_queue;
  uint8_t *inline_vars[8];
} SjEntNetCache;

int  sj_ent_cache_rebuild(uint8_t *ent, SjEntNetCache *c);
void sj_ent_cache_on_set(SjEntNetCache *c, uint8_t *nv);
void sj_ent_cache_on_set_local(SjEntNetCache *c, uint8_t *nv);
void sj_ent_cache_on_post_serialize_fast(SjEntNetCache *c, uint8_t *ent_dirty,
                                         uint8_t *ent_ever);
void sj_ent_cache_on_set_pristine(SjEntNetCache *c);
void sj_ent_cache_free_vars(SjEntNetCache *c);

/* Opt 14: cSimulation::FixedUpdate backlog pacing kernel */
typedef struct SjFixedUpdatePacer {
  void *last_sim;
  float backlog;
} SjFixedUpdatePacer;

float sj_fixed_update_pace(SjFixedUpdatePacer *pacer, void *sim, float dt,
                           float time_scale, float sim_acc, float static_acc,
                           int paused_or_reset);

/* Opt 16: cEntityManager mAwakeEntities O(1) hash-index kernel */
typedef struct SjAwakeSlot {
  uintptr_t key; /* 0 = empty, 1 = tombstone, else cEntity* */
  uint32_t idx;
  uint32_t pad;
} SjAwakeSlot;

typedef struct SjAwakeIndex {
  void *mgr;
  SjAwakeSlot *slots;
  uint32_t cap;
  uint32_t size;
  uint32_t used;
  size_t tracked_count;
} SjAwakeIndex;

void sj_awake_idx_init(SjAwakeIndex *ai, void *mgr);
void sj_awake_idx_free(SjAwakeIndex *ai);
void sj_awake_idx_clear(SjAwakeIndex *ai);
void sj_awake_idx_rebuild(SjAwakeIndex *ai, void *const *begin, size_t len);
int  sj_awake_idx_remove(SjAwakeIndex *ai, void **vec_begin, void ***vec_end_ptr,
                         void *ent);
int  sj_awake_idx_contains(const SjAwakeIndex *ai, void *const *vec_begin,
                           size_t len, void *ent);
void sj_awake_idx_record_add(SjAwakeIndex *ai, void *ent, uint32_t new_idx);

/* Opt 17: SpatialHash zero-copy cell binary search kernel */
typedef struct SjSpatialCell {
  int32_t cx;
  int32_t cz;
  void **begin;
  void **end;
  void **cap;
} SjSpatialCell;

const SjSpatialCell *sj_spatial_find_cell(const SjSpatialCell *begin,
                                          const SjSpatialCell *end,
                                          int32_t cx, int32_t cz);

/* Opt 18: Deferred cPhysicsComponent broadphase queue kernel */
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

void  sj_phys_defer_init(SjPhysDeferQueue *q);
void  sj_phys_defer_free(SjPhysDeferQueue *q);
int   sj_phys_defer_contains(const SjPhysDeferQueue *q, const void *phys);
int   sj_phys_defer_add(SjPhysDeferQueue *q, void *phys);
int   sj_phys_defer_remove(SjPhysDeferQueue *q, const void *phys);
void *sj_phys_defer_pop(SjPhysDeferQueue *q);
int   sj_phys_should_be_active(const uint8_t *phys);
int   sj_phys_should_be_in_world(const uint8_t *phys);

/* Opt 20C: Lua-only OnEntityWake FIFO burst pacing kernel */
typedef struct SjWakeFifoEntry {
  uint32_t guid;
  uint32_t gen;
} SjWakeFifoEntry;

typedef struct SjWakeHashSlot {
  uint32_t key;  /* 0 = empty, 0xffffffffu = tombstone, else guid */
  uint32_t gen;  /* active generation for this guid */
} SjWakeHashSlot;

typedef struct SjWakeFifo {
  void *owner_sim;
  SjWakeFifoEntry *ring;
  uint32_t ring_cap;
  uint32_t head;
  uint32_t tail;
  SjWakeHashSlot *map;
  uint32_t map_cap;
  uint32_t map_size;
  uint32_t map_used;
  uint32_t next_gen;
  int wakes_this_frame;
  int budget;
  int active;
} SjWakeFifo;

void sj_wake_fifo_init(SjWakeFifo *q, int budget);
void sj_wake_fifo_free(SjWakeFifo *q);
void sj_wake_fifo_clear(SjWakeFifo *q);
int  sj_wake_fifo_contains(const SjWakeFifo *q, uint32_t guid);
int  sj_wake_fifo_push(SjWakeFifo *q, uint32_t guid);
int  sj_wake_fifo_cancel(SjWakeFifo *q, uint32_t guid);
int  sj_wake_fifo_pop(SjWakeFifo *q, uint32_t *out_guid);
void sj_wake_fifo_on_frame_begin(SjWakeFifo *q, void *sim);
int  sj_wake_fifo_on_wake(SjWakeFifo *q, void *sim, uint32_t guid,
                          int sim_playing, int is_exempt);

/* Opt 21A/B/D: Bullet analytical narrowphase & SSE2 AABB kernels */
void sj_bt_capsule_capsule_contact(const float c0[3], const float u0[3],
                                   float h0, float r0,
                                   const float c1[3], const float u1[3],
                                   float h1, float r1,
                                   float normalOnB[3], float pointOnB[3],
                                   float *out_depth);
void sj_bt_capsule_plane_contact(const float c[3], const float u[3],
                                 float h, float r,
                                 const float planeN[3], float planeD,
                                 int is_swapped,
                                 float normalOnB[3], float pointOnB[3],
                                 float *out_depth);
void sj_bt_capsule_get_aabb_raw(const float dims[3], int up_axis, float margin,
                                const float trans[16],
                                float aabbMin[4], float aabbMax[4]);
void sj_bt_trimesh_get_aabb_raw(const float localMin[3], const float localMax[3],
                                float margin, const float trans[16],
                                float aabbMin[4], float aabbMax[4]);
int  sj_bt_aabb_overlap_sse2(const float min0[4], const float max0[4],
                             const float min1[4], const float max1[4]);
int  sj_bt_aabb_contains_sse2(const float outerMin[4], const float outerMax[4],
                              const float innerMin[4], const float innerMax[4]);

/* Opt 22: cTransform closed-form TRS + Inverse & SSE2 Matrix4x4::Inverse */
void   sj_transform_compute_trs_inv(const float pos[3], const float scale[3],
                                    float rot_rad, float out_local[16],
                                    float out_inv[16]);
float *sj_mat4_inv(float *out, const float *in);

/* Opt 23: SSE2 cTagSet::HasTag & 64-bit RakNet::BitStream::WriteBits */
uint8_t sj_tagset_has_tag_u32(const uint32_t *arr, uint32_t n, uint32_t target);
void    sj_bs_write_bits_raw(uint32_t *bits_used, uint8_t *data,
                             const uint8_t *in, uint32_t num_bits,
                             uint8_t right_aligned);

#endif /* STARVEJIT_OPT_UNIT_TEST */

#endif /* SJ_DST_OPT_LINUX_H */
