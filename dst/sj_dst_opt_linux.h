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

#endif /* STARVEJIT_OPT_UNIT_TEST */

#endif /* SJ_DST_OPT_LINUX_H */
