/*
** StarveJIT Cross-Platform Bullet Slab, EMPU v6 & Physics Pipeline Kernels
** (`dst/opt/common/sj_opt_bullet_empu.h`)
**
** Unifies:
**   1. Platform-neutral `Opt 66A` 16B/64B-aligned multi-class Bullet size-class
**      slab allocator core (supporting both chunked `posix_memalign`/`_aligned_malloc`
**      pools and contiguous `VirtualAlloc` arena pools via thin platform hooks!)
**   2. Portable `EMPU v6` active-component classification bitmask, `PostUpdate`
**      pointer-filter hash table, sorted component attach & Phase D compaction
**   3. Cross-ABI Bullet Physics kernels (`SJ_BT_BODY_OFF_*` / `SJ_BT_PROXY_OFF_*` /
**      `SJ_TR_OFF_*`): cached damping, zero-angvel predict/integrate, identity
**      inertia tensor, activation state, `btUnionFind` counting sort, `btCompoundShape`
**      cached inertia, `btDbvt` SSE2 AABB overlap & `collideTV`, in-place collision
**      filter plan, translate-only Transform sync, and `UpdateEntityPosition` fast path
**   4. Portable Linux Opts 42/55D/71C/72A/73D LPT island partitioning, manifold
**      counting sort & 128-color giant-island constraint coloring for Wave-2 `win64-opts`
*/

#ifndef SJ_OPT_BULLET_EMPU_H
#define SJ_OPT_BULLET_EMPU_H

#include "sj_opt_common_base.h"
#include "sj_opt_tagset_spatial.h"

/* =========================================================================
** 1. Unified Platform-Neutral `Opt 66A` Bullet Multi-Class Slab Allocator Core
** ========================================================================= */

#if defined(_WIN32) || !defined(STARVEJIT_OPT_UNIT_TEST)
#define SJ_BT_SLAB_NUM_CLASSES 6u
#define SJ_BT_SLAB_MAX_CHUNKS  64u

typedef struct SjBtSlabChunk {
  uintptr_t base;
  uintptr_t end;
} SjBtSlabChunk;

typedef struct SjBtSlabClass {
  size_t        slot_size;
  size_t        chunk_slots;
  void         *freelist;
  uint8_t      *bump;
  uint8_t      *bump_end;
  uint32_t      nchunks;
  uintptr_t     min_addr;
  uintptr_t     max_addr;
  SjBtSlabChunk chunks[SJ_BT_SLAB_MAX_CHUNKS];
} SjBtSlabClass;

typedef struct SjBtAlignedSlab {
  volatile int  lock;
  uintptr_t     global_min;
  uintptr_t     global_max;
  SjBtSlabClass cls[SJ_BT_SLAB_NUM_CLASSES];
} SjBtAlignedSlab;
#endif

typedef void *(*sj_bt_slab_chunk_alloc_fn)(size_t align_bytes, size_t total_bytes);
typedef void  (*sj_bt_slab_chunk_free_fn)(void *chunk_ptr);

/* Opt 66A 6-class mapping (64/80/128/256/672/896B, alignment <= 16; covers
   btRigidBody 664B AND btPersistentManifold 816B Linux / 896B Win64). */
SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_bt_slab_class_manifold6(size_t size, int alignment)
{
  if (size == 0u || alignment <= 0 || alignment > 16)
    return -1;
  if (size <= 64u)  return 0; /* btDbvtNode (48B), btDbvtProxy (56B), small arrays */
  if (size <= 80u)  return 1; /* btCapsuleShape (72B), btSphereShape, btCylinderShape */
  if (size <= 128u) return 2; /* btCompoundShape (120B), btHashedSimplePairCache (112B) */
  if (size <= 256u) return 3; /* collision algorithms */
  if (size <= 672u) return 4; /* btRigidBody (664B = 0x298) */
  if (size <= 896u) return 5; /* btPersistentManifold (816B = 0x330 Linux / 896B = 0x380 Win64) */
  return -1;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_bt_slab_class_opt66a(size_t size, int alignment)
{
  int ci = sj_common_bt_slab_class_manifold6(size, alignment);
#if SJ_BT_SLAB_NUM_CLASSES < 6u
  if (ci >= (int)SJ_BT_SLAB_NUM_CLASSES)
    return -1;
#endif
  return ci;
}

/* Contiguous-arena 4-class power-of-two mapping (64/128/256/512B, alignment <= 64 pow2). */
SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_bt_slab_class_arena4(size_t size, int alignment)
{
  if (size == 0u || size > 512u)
    return -1;
  if (alignment <= 0 || alignment > 64 || (alignment & (alignment - 1)) != 0)
    return -1;
  if (size <= 64u)  return 0;
  if (size <= 128u) return 1;
  if (size <= 256u) return 2;
  return 3;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE void sj_common_bt_slab_spin_lock(volatile int *lk)
{
  while (__atomic_test_and_set(lk, __ATOMIC_ACQUIRE)) {
    while (__atomic_load_n(lk, __ATOMIC_RELAXED))
      __builtin_ia32_pause();
  }
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE void sj_common_bt_slab_spin_unlock(volatile int *lk)
{
  __atomic_clear(lk, __ATOMIC_RELEASE);
}

SJ_OPT_UNUSED_INLINE void sj_common_bt_slab_init(SjBtAlignedSlab *s)
{
  static const size_t k_slot_sizes[6]  = { 64u, 80u, 128u, 256u, 672u, 896u };
  static const size_t k_chunk_slots[6] = { 4096u, 2048u, 2048u, 1024u, 2048u, 2048u };
  uint32_t i;
  if (!s)
    return;
  memset(s, 0, sizeof(*s));
  for (i = 0u; i < SJ_BT_SLAB_NUM_CLASSES; i++) {
    s->cls[i].slot_size   = k_slot_sizes[i];
    s->cls[i].chunk_slots = k_chunk_slots[i];
  }
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE void *
sj_common_bt_slab_alloc_unlocked_ex(SjBtAlignedSlab *s, size_t size, int alignment,
                                    sj_bt_slab_chunk_alloc_fn alloc_chunk)
{
  int ci;
  SjBtSlabClass *c;
  void *slot;

  if (!s || !alloc_chunk)
    return NULL;
  ci = sj_common_bt_slab_class_opt66a(size, alignment);
  if (ci < 0)
    return NULL;

  c = &s->cls[ci];
  slot = c->freelist;
  if (slot) {
    c->freelist = *(void **)slot;
    return slot;
  }
  if (c->bump < c->bump_end) {
    uint8_t *r = c->bump;
    c->bump += c->slot_size;
    return (void *)r;
  }
  if (c->nchunks >= SJ_BT_SLAB_MAX_CHUNKS)
    return NULL;
  {
    size_t bytes = c->slot_size * c->chunk_slots;
    void *mem = alloc_chunk(64u, bytes);
    uintptr_t b, e;
    if (!mem)
      return NULL;
    b = (uintptr_t)mem;
    e = b + bytes;
    c->chunks[c->nchunks].base = b;
    c->chunks[c->nchunks].end  = e;
    c->nchunks++;
    if (c->min_addr == 0u || b < c->min_addr) c->min_addr = b;
    if (e > c->max_addr) c->max_addr = e;
    if (s->global_min == 0u || b < s->global_min) s->global_min = b;
    if (e > s->global_max) s->global_max = e;
    c->bump = (uint8_t *)mem + c->slot_size;
    c->bump_end = (uint8_t *)mem + bytes;
    return mem;
  }
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE void *
sj_common_bt_slab_alloc_ex(SjBtAlignedSlab *s, size_t size, int alignment,
                           sj_bt_slab_chunk_alloc_fn alloc_chunk)
{
  void *ret;
  if (!s || !alloc_chunk)
    return NULL;
  if (sj_common_bt_slab_class_opt66a(size, alignment) < 0)
    return NULL;
  sj_common_bt_slab_spin_lock(&s->lock);
  ret = sj_common_bt_slab_alloc_unlocked_ex(s, size, alignment, alloc_chunk);
  sj_common_bt_slab_spin_unlock(&s->lock);
  return ret;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_bt_slab_free(SjBtAlignedSlab *s, void *ptr)
{
  uintptr_t a;
  uint32_t ci, k;

  if (!s || !ptr)
    return 0;
  a = (uintptr_t)ptr;
  sj_common_bt_slab_spin_lock(&s->lock);
  if (s->global_min == 0u || a < s->global_min || a >= s->global_max) {
    sj_common_bt_slab_spin_unlock(&s->lock);
    return 0;
  }
  for (ci = 0u; ci < SJ_BT_SLAB_NUM_CLASSES; ci++) {
    SjBtSlabClass *c = &s->cls[ci];
    if (c->nchunks == 0u || a < c->min_addr || a >= c->max_addr)
      continue;
    for (k = 0u; k < c->nchunks; k++) {
      if (a >= c->chunks[k].base && a < c->chunks[k].end) {
        *(void **)ptr = c->freelist;
        c->freelist = ptr;
        sj_common_bt_slab_spin_unlock(&s->lock);
        return 1;
      }
    }
  }
  sj_common_bt_slab_spin_unlock(&s->lock);
  return 0;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE void
sj_common_bt_slab_destroy_ex(SjBtAlignedSlab *s,
                             sj_bt_slab_chunk_free_fn free_chunk)
{
  uint32_t ci, k;
  if (!s)
    return;
  sj_common_bt_slab_spin_lock(&s->lock);
  for (ci = 0u; ci < SJ_BT_SLAB_NUM_CLASSES; ci++) {
    SjBtSlabClass *c = &s->cls[ci];
    if (free_chunk) {
      for (k = 0u; k < c->nchunks; k++)
        free_chunk((void *)c->chunks[k].base);
    }
    c->nchunks = 0u;
    c->freelist = NULL;
    c->bump = c->bump_end = NULL;
    c->min_addr = c->max_addr = 0u;
  }
  s->global_min = s->global_max = 0u;
  sj_common_bt_slab_spin_unlock(&s->lock);
}

/* Lock-held freelist/committed-arena pop helper for contiguous VirtualAlloc/mmap arenas. */
SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE void *
sj_common_bt_arena_class_pop_or_bump(uint8_t *cls_base,
                                     size_t slot_sz,
                                     size_t class_max_bytes,
                                     size_t commit_step_bytes,
                                     void **io_free_head,
                                     size_t *io_bump,
                                     size_t *io_committed,
                                     int (*commit_fn)(void *addr, size_t bytes))
{
  size_t next_bump;
  if (*io_free_head) {
    void *ret = *io_free_head;
    *io_free_head = *(void **)ret;
    return ret;
  }
  next_bump = *io_bump + slot_sz;
  if (next_bump > class_max_bytes)
    return NULL;
  if (next_bump > *io_committed) {
    size_t new_comm = *io_committed + commit_step_bytes;
    if (new_comm > class_max_bytes)
      new_comm = class_max_bytes;
    if (commit_fn(cls_base + *io_committed, new_comm - *io_committed))
      *io_committed = new_comm;
  }
  if (next_bump <= *io_committed) {
    void *ret = cls_base + *io_bump;
    *io_bump = next_bump;
    return ret;
  }
  return NULL;
}

/* =========================================================================
** 2. Portable `EMPU v6` Active-Component Bitmask, PostUpdate & Phase D Kernels
** ========================================================================= */

typedef enum SjCommonCompClassBit {
  SJ_COMP_BIT_TRANSFORM   = (1u << 0),
  SJ_COMP_BIT_ANIMSTATE   = (1u << 1),
  SJ_COMP_BIT_NETWORK     = (1u << 2),
  SJ_COMP_BIT_SOUND       = (1u << 3),
  SJ_COMP_BIT_PHYSICS     = (1u << 4),
  SJ_COMP_BIT_FOLLOWER    = (1u << 5),
  SJ_COMP_BIT_MINIMAP     = (1u << 6),
  SJ_COMP_BIT_LIGHT       = (1u << 7),
  SJ_COMP_BIT_DYNSHADOW   = (1u << 8),
  SJ_COMP_BIT_NET6C28     = (1u << 9),
  SJ_COMP_BIT_NET7148     = (1u << 10),
  SJ_COMP_BIT_NET7BF8     = (1u << 11),
  SJ_COMP_BIT_UITRANSFORM = (1u << 12),
  SJ_COMP_BIT_PHYSWAKER   = (1u << 13),
  SJ_COMP_BIT_OTHER       = (1u << 31)
} SjCommonCompClassBit;

/* EMPU v6 active-component masks: only SoundEmitter & Follower implement
   non-noop server PostUpdate; 10 concrete component classes replicate via RM3. */
#define SJ_COMMON_EMPU_POSTUPDATE_ACTIVE_MASK \
  ((uint32_t)(SJ_COMP_BIT_SOUND | SJ_COMP_BIT_FOLLOWER))

#define SJ_COMMON_EMPU_RM3_NET_SERIALIZE_MASK \
  ((uint32_t)(SJ_COMP_BIT_TRANSFORM | SJ_COMP_BIT_ANIMSTATE | \
              SJ_COMP_BIT_PHYSICS   | SJ_COMP_BIT_SOUND     | \
              SJ_COMP_BIT_MINIMAP   | SJ_COMP_BIT_LIGHT     | \
              SJ_COMP_BIT_DYNSHADOW | SJ_COMP_BIT_NET6C28   | \
              SJ_COMP_BIT_NET7148   | SJ_COMP_BIT_NET7BF8))

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE uint32_t sj_common_empu_comp_tid_to_bit(uint32_t tid)
{
  switch (tid) {
  case SJ_DST_COMP_TYPEID_TRANSFORM:   return SJ_COMP_BIT_TRANSFORM;
  case SJ_DST_COMP_TYPEID_ANIMSTATE:   return SJ_COMP_BIT_ANIMSTATE;
  case SJ_DST_COMP_TYPEID_NETWORK:     return SJ_COMP_BIT_NETWORK;
  case SJ_DST_COMP_TYPEID_SOUND:       return SJ_COMP_BIT_SOUND;
  case SJ_DST_COMP_TYPEID_PHYSICS:     return SJ_COMP_BIT_PHYSICS;
  case SJ_DST_COMP_TYPEID_FOLLOWER:    return SJ_COMP_BIT_FOLLOWER;
  case SJ_DST_COMP_TYPEID_MINIMAP:     return SJ_COMP_BIT_MINIMAP;
  case SJ_DST_COMP_TYPEID_LIGHT:       return SJ_COMP_BIT_LIGHT;
  case SJ_DST_COMP_TYPEID_DYNSHADOW:   return SJ_COMP_BIT_DYNSHADOW;
  case SJ_DST_COMP_TYPEID_NET6C28:     return SJ_COMP_BIT_NET6C28;
  case SJ_DST_COMP_TYPEID_NET7148:     return SJ_COMP_BIT_NET7148;
  case SJ_DST_COMP_TYPEID_NET7BF8:     return SJ_COMP_BIT_NET7BF8;
  case SJ_DST_COMP_TYPEID_UITRANSFORM: return SJ_COMP_BIT_UITRANSFORM;
  case SJ_DST_COMP_TYPEID_PHYSWAKER:   return SJ_COMP_BIT_PHYSWAKER;
  default:                             return SJ_COMP_BIT_OTHER;
  }
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_empu_complist_is_noop_vfn(void *const *beg,
                                                             void *const *end,
                                                             size_t vtbl_byte_off,
                                                             const void *noop_fn)
{
  const void *c0;
  const uint8_t *vtbl0;
  if (!beg || !end || beg >= end)
    return 1;
  if (!noop_fn)
    return 0;
  c0 = beg[0];
  if (!c0)
    return 0;
  vtbl0 = *(const uint8_t *const *)c0;
  if (!vtbl0 || *(const void *const *)(vtbl0 + vtbl_byte_off) != noop_fn)
    return 0;
  if (end - beg > 1) {
    const void *c1 = end[-1];
    const uint8_t *vtbl1;
    if (!c1)
      return 0;
    vtbl1 = *(const uint8_t *const *)c1;
    if (!vtbl1 || *(const void *const *)(vtbl1 + vtbl_byte_off) != noop_fn)
      return 0;
  }
  return 1;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_postupdate_pool_is_noop(void *const *begin,
                                                           void *const *end,
                                                           const void *noop_fn)
{
  const void *comp0;
  void *const *vtbl0;
  if (!begin || begin >= end)
    return 1;
  comp0 = *begin;
  if (!comp0)
    return 0;
  vtbl0 = *(void *const *const *)comp0;
  return (vtbl0 && vtbl0[SJ_COMP_VSLOT_POST_UPDATE] == noop_fn) ? 1 : 0;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_empu_postupdate_pool_is_noop(void *const *begin,
                                                                void *const *end,
                                                                const void *noop_fn)
{
  return sj_common_postupdate_pool_is_noop(begin, end, noop_fn);
}

SJ_OPT_UNUSED_INLINE int sj_common_transform_wall_update_is_noop(const uint8_t *tr)
{
  if (!tr)
    return 1;
  /* Exact match to cTransform::WallUpdate: client-only interpolation queues are NULL on server. */
  return (sj_abi_rd_ptr(tr, SJ_TR_AUX_OFF_INTERP_Q1) == NULL &&
          sj_abi_rd_ptr(tr, SJ_TR_AUX_OFF_INTERP_Q0) == NULL) ? 1 : 0;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_empu_should_defer_add_awake(int in_flush_phase_a,
                                                               int phase_b_batch_ok,
                                                               uint8_t ent_flushed)
{
  return (in_flush_phase_a != 0 && phase_b_batch_ok != 0 && ent_flushed == 0u) ? 1 : 0;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE size_t sj_common_ptr_hash_idx(uintptr_t ptr, size_t mask)
{
  uint64_t h = (uint64_t)ptr * 11400714819323198485ULL;
  h ^= h >> 32;
  return (size_t)h & mask;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE size_t sj_common_empu_ptr_hash_idx(uintptr_t ptr, size_t mask)
{
  return sj_common_ptr_hash_idx(ptr, mask);
}

SJ_OPT_UNUSED_INLINE void
sj_common_postupdate_build_filter_vec(void **fb, void **fe,
                                      uintptr_t *stack_buf, size_t stack_cap,
                                      uintptr_t **out_ht, size_t *out_mask,
                                      int *out_heap, int *out_has_null,
                                      void ***out_fbegin, void ***out_fend,
                                      size_t *out_cnt)
{
  size_t n = (fe > fb) ? (size_t)(fe - fb) : 0u;
  size_t cap, mask, i;
  uintptr_t *ht;

  *out_fbegin = fb;
  *out_fend   = fe;
  *out_cnt    = n;
  *out_has_null = 0;

  if (n <= 4u) {
    if (*out_heap) {
      free(*out_ht);
      *out_heap = 0;
    }
    *out_ht   = NULL;
    *out_mask = 0u;
    return;
  }

  cap = 16u;
  while (cap < n * 2u)
    cap <<= 1;

  if (cap <= stack_cap) {
    if (*out_heap) {
      free(*out_ht);
      *out_heap = 0;
    }
    ht = stack_buf;
    memset(ht, 0, cap * sizeof(uintptr_t));
  } else {
    if (*out_heap)
      free(*out_ht);
    ht = (uintptr_t *)calloc(cap, sizeof(uintptr_t));
    if (!ht) {
      *out_heap = 0;
      *out_ht   = NULL;
      *out_mask = 0u;
      return;
    }
    *out_heap = 1;
  }

  mask = cap - 1u;
  for (i = 0u; i < n; i++) {
    uintptr_t k = (uintptr_t)fb[i];
    size_t idx;
    if (k == 0u) {
      *out_has_null = 1;
      continue;
    }
    idx = sj_common_ptr_hash_idx(k, mask);
    while (ht[idx] != 0u && ht[idx] != k)
      idx = (idx + 1u) & mask;
    ht[idx] = k;
  }
  *out_ht   = ht;
  *out_mask = mask;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int
sj_common_postupdate_filter_match(uintptr_t ent,
                                  void *const *fbegin,
                                  void *const *fend,
                                  size_t fcnt,
                                  const uintptr_t *ht,
                                  size_t ht_mask,
                                  int has_null)
{
  if (fcnt <= 4u) {
    size_t k;
    for (k = 0u; k < fcnt; k++) {
      if ((uintptr_t)fbegin[k] == ent)
        return 1;
    }
    return 0;
  }
  if (ht) {
    if (ent == 0u)
      return has_null;
    {
      size_t idx = sj_common_ptr_hash_idx(ent, ht_mask);
      while (ht[idx] != 0u) {
        if (ht[idx] == ent)
          return 1;
        idx = (idx + 1u) & ht_mask;
      }
    }
    return 0;
  }
  {
    void *const *p;
    for (p = fbegin; p != fend; p++) {
      if ((uintptr_t)(*p) == ent)
        return 1;
    }
  }
  return 0;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int
sj_common_empu_pu_filter_match(uintptr_t ent,
                               void *const *fbegin,
                               void *const *fend,
                               size_t fcnt,
                               const uintptr_t *ht,
                               size_t ht_mask,
                               int has_null)
{
  return sj_common_postupdate_filter_match(ent, fbegin, fend, fcnt,
                                           ht, ht_mask, has_null);
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int
sj_common_postupdate_should_use_ent_driven(size_t fcnt,
                                           size_t total_pool_ents,
                                           int only_sound_follower,
                                           int n_active_pools)
{
  if (!only_sound_follower || n_active_pools <= 0 || fcnt == 0u)
    return 0;
  return (fcnt * 2u < total_pool_ents) ? 1 : 0;
}

/* Opt 68A: Sorted insertion-index finder for cEntity::mComponents TypeIDs. */
SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE size_t
sj_common_ent_attach_sorted_pos_u32(const uint32_t *tids, size_t n,
                                    uint32_t new_tid, int *out_exists)
{
  size_t lo = 0u, hi = n;
  if (out_exists) *out_exists = 0;
  while (lo < hi) {
    size_t mid = lo + ((hi - lo) >> 1);
    if (tids[mid] < new_tid)
      lo = mid + 1u;
    else
      hi = mid;
  }
  if (lo < n && tids[lo] == new_tid) {
    if (out_exists) *out_exists = 1;
  }
  return lo;
}

/* Opt 46C / Opt 59D-3: Sorted pointer-vector compaction with sparse binary
   search + gap memmove (O(K log N) when K*32 < N) and early tail memmove. */
SJ_OPT_UNUSED_INLINE size_t
sj_common_phase_d_compact_sorted_ptrs(void **arr, size_t n,
                                      void *const *rem_sorted, size_t k,
                                      const void *(*get_ent)(const void *elem),
                                      void **out_removed, size_t *io_rem_cnt)
{
  uint32_t first_guid;
  size_t lo, hi, r, w, j;

  if (n == 0u || k == 0u)
    return n;

  first_guid = SJ_ABI_RD(uint32_t, rem_sorted[0], SJ_ENT_OFF_GUID);
  lo = 0u;
  hi = n;
  while (lo < hi) {
    size_t mid = lo + ((hi - lo) >> 1);
    const void *e = get_ent(arr[mid]);
    if (SJ_ABI_RD(uint32_t, e, SJ_ENT_OFF_GUID) < first_guid)
      lo = mid + 1u;
    else
      hi = mid;
  }
  if (lo >= n)
    return n;

  if (k * 32u < (n - lo)) {
    w = lo;
    r = lo;
    j = 0u;
    while (j < k && r < n) {
      uint32_t tg = SJ_ABI_RD(uint32_t, rem_sorted[j], SJ_ENT_OFF_GUID);
      size_t s_lo = r, s_hi = n;
      while (s_lo < s_hi) {
        size_t mid = s_lo + ((s_hi - s_lo) >> 1);
        const void *e = get_ent(arr[mid]);
        if (SJ_ABI_RD(uint32_t, e, SJ_ENT_OFF_GUID) < tg)
          s_lo = mid + 1u;
        else
          s_hi = mid;
      }
      if (s_lo > r) {
        size_t seg = s_lo - r;
        if (w != r)
          memmove(arr + w, arr + r, seg * sizeof(void *));
        w += seg;
        r = s_lo;
      }
      if (r >= n)
        break;
      {
        size_t j_end = j + 1u;
        while (j_end < k &&
               SJ_ABI_RD(uint32_t, rem_sorted[j_end], SJ_ENT_OFF_GUID) == tg)
          j_end++;
        while (r < n) {
          const void *e = get_ent(arr[r]);
          uint32_t g = SJ_ABI_RD(uint32_t, e, SJ_ENT_OFF_GUID);
          size_t jj;
          int matched = 0;
          if (g != tg)
            break;
          for (jj = j; jj < j_end; jj++) {
            if (rem_sorted[jj] == e) {
              matched = 1;
              break;
            }
          }
          if (matched) {
            if (out_removed && io_rem_cnt)
              out_removed[(*io_rem_cnt)++] = arr[r];
          } else {
            if (w != r)
              arr[w] = arr[r];
            w++;
          }
          r++;
        }
        j = j_end;
      }
    }
    if (r < n) {
      size_t tail = n - r;
      if (w != r)
        memmove(arr + w, arr + r, tail * sizeof(void *));
      w += tail;
    }
    return w;
  }

  w = lo;
  j = 0u;
  for (r = lo; r < n; r++) {
    void *elem = arr[r];
    const void *e = get_ent(elem);
    uint32_t eg = SJ_ABI_RD(uint32_t, e, SJ_ENT_OFF_GUID);
    while (j < k && SJ_ABI_RD(uint32_t, rem_sorted[j], SJ_ENT_OFF_GUID) < eg)
      j++;
    if (j >= k) {
      size_t tail = n - r;
      if (w != r)
        memmove(arr + w, arr + r, tail * sizeof(void *));
      w += tail;
      break;
    }
    if (rem_sorted[j] == e) {
      if (out_removed && io_rem_cnt)
        out_removed[(*io_rem_cnt)++] = elem;
      continue;
    }
    if (SJ_ABI_RD(uint32_t, rem_sorted[j], SJ_ENT_OFF_GUID) == eg) {
      size_t j2 = j + 1u;
      int hit = 0;
      while (j2 < k && SJ_ABI_RD(uint32_t, rem_sorted[j2], SJ_ENT_OFF_GUID) == eg) {
        if (rem_sorted[j2] == e) { hit = 1; break; }
        j2++;
      }
      if (hit) {
        if (out_removed && io_rem_cnt)
          out_removed[(*io_rem_cnt)++] = elem;
        continue;
      }
    }
    arr[w++] = elem;
  }
  return w;
}

#include "sj_opt_bullet_pipeline.h"

#endif /* SJ_OPT_BULLET_EMPU_H */
