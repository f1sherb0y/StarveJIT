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

#define SJ_NV_MAX_VARS   512u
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

#endif /* STARVEJIT_OPT_UNIT_TEST */

#endif /* SJ_DST_OPT_LINUX_H */
