/*
** StarveJIT Cross-Platform TagSet, SpatialHash & FindEntities Kernels
** (`dst/opt/common/sj_opt_tagset_spatial.h`)
**
** Unifies `SjDstTagSet` (`0x50`B on both Linux SysV & Win64 MSVC), `SjDstSpatialCell`
** (`40`B on both ABIs), 64-slot cell hash cache, 64-bit tag bloom filter,
** circle-cell bounds / distance-squared cull, `QueryTwoCircles` (`CheckSleepers`),
** `FindEntities` insertion/top-K/distance sort, and safeguarded GUID search.
**
** IMPORTANT (`NOFPRCLOBBER` / `target("no-sse")` boundary):
**   - `sj_common_tagset_bsearch_u32`, `sj_common_tagset_has_all_bsearch`,
**     `sj_common_tagset_has_any_bsearch`, and `sj_common_tagset_match_multi_bsearch`
**     are strictly `SJ_OPT_NO_SSE` integer kernels (zero XMM touches) and safe
**     for `SJ_DCALL_NOFPRCLOBBER` Direct-Bridge leaves.
**   - SSE2/float helpers (`*_sse2`, `*_f32`, `sj_fe_order`) MUST NOT be called
**     from `SJ_DCALL_NOFPRCLOBBER` / `target("no-sse")` integer detour hooks.
*/

#ifndef SJ_OPT_TAGSET_SPATIAL_H
#define SJ_OPT_TAGSET_SPATIAL_H

#include "sj_opt_common_base.h"

/* =========================================================================
** 1. Cross-Platform SpatialCell, Cell Hash Cache & Tag Cache Types
** ========================================================================= */

#ifdef _WIN32
typedef SjDstSpatialCell SjCommonSpatialCell;
#ifndef STARVEJIT_WIN64_SRV_UNIT_TEST
#define SJ_SRV_SH_CELL_HT64_SIZE 64u
typedef struct SjSrvShCellHt64Slot {
  const void          *sh;
  const SjDstSpatialCell *beg;
  const SjDstSpatialCell *end;
  const SjDstSpatialCell *cell;
  int32_t              cx;
  int32_t              cz;
} SjSrvShCellHt64Slot;
typedef struct SjSrvShCellHt64 {
  SjSrvShCellHt64Slot slots[SJ_SRV_SH_CELL_HT64_SIZE];
} SjSrvShCellHt64;
#endif
typedef SjSrvShCellHt64Slot SjCommonShCellHt64Slot;
typedef SjSrvShCellHt64     SjCommonShCellHt64;
#else
#ifndef STARVEJIT_OPT_UNIT_TEST
typedef struct SjSpatialCell {
  int32_t cx;
  int32_t cz;
  void  **begin;
  void  **end;
  void  **cap;
} SjSpatialCell;
#define SJ_SH_CELL_HT64_SIZE 64u
#define SJ_SH_CELL_HT64_MASK (SJ_SH_CELL_HT64_SIZE - 1u)
typedef struct SjShCellHt64Slot {
  const void          *sh;
  const SjSpatialCell *beg;
  const SjSpatialCell *end;
  const SjSpatialCell *cell;
  int32_t              cx;
  int32_t              cz;
} SjShCellHt64Slot;
typedef struct SjShCellHt64 {
  SjShCellHt64Slot slots[SJ_SH_CELL_HT64_SIZE];
} SjShCellHt64;
#endif
typedef SjSpatialCell    SjCommonSpatialCell;
typedef SjShCellHt64Slot SjCommonShCellHt64Slot;
typedef SjShCellHt64     SjCommonShCellHt64;
#endif

#define SJ_COMMON_SH_CELL_HT64_SIZE 64u
#define SJ_COMMON_SH_CELL_HT64_MASK (SJ_COMMON_SH_CELL_HT64_SIZE - 1u)

_Static_assert(sizeof(SjCommonSpatialCell) == sizeof(SjDstSpatialCell),
               "SjCommonSpatialCell must match 40B SjDstSpatialCell");

/* Opt 68B: Portable 2048-slot pointer-indexed AddTag (hash + interned ptr) cache */
#if defined(_WIN32) || !defined(STARVEJIT_OPT_UNIT_TEST)
#define SJ_TAG_ADD_CACHE_SIZE 2048u
#define SJ_TAG_ADD_CACHE_MASK (SJ_TAG_ADD_CACHE_SIZE - 1u)
#define SJ_TAG_ADD_KEY_MAX    48u

typedef struct SjTagAddSlot {
  const char *ptr;
  const char *interned;
  uint32_t    hash;
  uint32_t    len;
  char        key[SJ_TAG_ADD_KEY_MAX];
} SjTagAddSlot;
#endif

/* Opt 61C / 62B-3: Portable FindEntities Lua GCstr -> Klei tag hash direct-mapped cache */
#if defined(_WIN32) || !defined(STARVEJIT_OPT_UNIT_TEST)
#ifdef _WIN32
#define SJ_FE_STR_HASH_CACHE_SIZE 512u
#else
#define SJ_FE_STR_HASH_CACHE_SIZE 256u
#endif
#define SJ_FE_STR_HASH_CACHE_MASK (SJ_FE_STR_HASH_CACHE_SIZE - 1u)
#define SJ_FE_STR_HASH_KEY_MAX    44u

typedef struct SjFeStrHashSlot {
  const void *str_ptr;
  uint32_t    lua_hash;
  uint32_t    len;
  uint32_t    tag_hash;
  uint8_t     valid;
  char        key[SJ_FE_STR_HASH_KEY_MAX];
} SjFeStrHashSlot;
#endif

/* =========================================================================
** 2. `NOFPRCLOBBER`-Safe Integer `SjDstTagSet` Binary Search & SBO Mutations
** ========================================================================= */

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_tagset_bsearch_u32(const uint32_t *tags,
                                                      uint32_t count,
                                                      uint32_t hash)
{
  uint32_t lo = 0u, hi = count;
  if (!tags || count == 0u)
    return 0;
  while (lo < hi) {
    uint32_t mid = lo + ((hi - lo) >> 1);
    if (tags[mid] < hash)
      lo = mid + 1u;
    else
      hi = mid;
  }
  return (lo < count && tags[lo] == hash) ? 1 : 0;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_tagset_has_tag(const SjDstTagSet *ts,
                                                  uint32_t hash)
{
  if (!ts || ts->count == 0u)
    return 0;
  return sj_common_tagset_bsearch_u32(ts->data, ts->count, hash);
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_tagset_has_all_bsearch(const uint32_t *tags,
                                                          uint32_t count,
                                                          const uint32_t *query,
                                                          size_t nq)
{
  size_t i;
  if (!query || nq == 0u || !tags || count == 0u)
    return 0;
  for (i = 0u; i < nq; i++) {
    if (!sj_common_tagset_bsearch_u32(tags, count, query[i]))
      return 0;
  }
  return 1;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_tagset_has_any_bsearch(const uint32_t *tags,
                                                          uint32_t count,
                                                          const uint32_t *query,
                                                          size_t nq)
{
  size_t i;
  if (!query || nq == 0u || !tags || count == 0u)
    return 0;
  for (i = 0u; i < nq; i++) {
    if (sj_common_tagset_bsearch_u32(tags, count, query[i]))
      return 1;
  }
  return 0;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_tagset_match_multi_bsearch(const uint32_t *tags,
                                                              uint32_t count,
                                                              const uint32_t *query,
                                                              size_t nq,
                                                              int require_all)
{
  return require_all
             ? sj_common_tagset_has_all_bsearch(tags, count, query, nq)
             : sj_common_tagset_has_any_bsearch(tags, count, query, nq);
}

/* Sorted uint32 tag removal in-place (returns 1 if removed, 0 if absent).
   Pure integer loop (`SJ_OPT_NO_SSE` / `NOFPRCLOBBER` safe: zero XMM/memmove). */
SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_tagset_try_remove_u32(uint32_t *arr,
                                                         uint32_t *io_count,
                                                         uint32_t target)
{
  uint32_t n = io_count ? *io_count : 0u;
  uint32_t lo = 0u, hi = n, i;
  if (!arr || n == 0u)
    return 0;
  while (lo < hi) {
    uint32_t mid = lo + ((hi - lo) >> 1);
    if (arr[mid] < target)
      lo = mid + 1u;
    else
      hi = mid;
  }
  if (lo >= n || arr[lo] != target)
    return 0;
  for (i = lo; i + 1u < n; i++)
    arr[i] = arr[i + 1u];
  *io_count = n - 1u;
  return 1;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE void *sj_common_tagset_heap_ptr(const SjDstTagSet *ts)
{
  if (!ts)
    return NULL;
#ifdef _WIN32
  return ts->heap_or_alloc;
#else
  return ts->heap_buf;
#endif
}

/* Opt 68B: Single-binary-search merged presence check + inline sorted insert
   for 0x50B SjDstTagSet (12-tag SBO inline_tags or existing heap buffer).
   Returns: 1 = already present (no-op), 2 = inserted inline (dirty=1),
            0 = SBO spill or heap grow needed (caller invokes stock Add). */
SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_tagset_add_merged_u32(uint8_t *tagset,
                                                         uint32_t hash)
{
  SjDstTagSet *ts = (SjDstTagSet *)tagset;
  uint32_t *ptr = ts ? ts->data : NULL;
  uint32_t *heap = (uint32_t *)sj_common_tagset_heap_ptr(ts);
  uint32_t n = ts ? ts->count : 0u;
  uint32_t cap = ts ? ts->cap : 0u;
  uint32_t lo = 0u, hi = n, i;

  if (!ptr)
    return 0;

  while (lo < hi) {
    uint32_t mid = lo + ((hi - lo) >> 1);
    if (ptr[mid] < hash)
      lo = mid + 1u;
    else
      hi = mid;
  }
  if (lo < n && ptr[lo] == hash)
    return 1;

  if (ptr == ts->inline_tags) {
    if (n >= 12u)
      return 0;
  } else if (ptr == heap) {
    if (n >= cap)
      return 0;
  } else {
    return 0;
  }

  for (i = n; i > lo; i--)
    ptr[i] = ptr[i - 1u];
  ptr[lo] = hash;
  ts->count = n + 1u;
  ts->dirty = 1u;
  return 2;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_tag_add_cache_lookup(const SjTagAddSlot *cache,
                                                        const char *s,
                                                        uint32_t *out_hash,
                                                        const char **out_interned)
{
  uint32_t idx;
  const SjTagAddSlot *sl;
  size_t k = 0u;

  if (!cache || !s || !s[0])
    return 0;
  idx = (uint32_t)((((uintptr_t)s >> 4) ^ ((uintptr_t)s >> 12)) &
                   SJ_TAG_ADD_CACHE_MASK);
  sl = &cache[idx];
  if (sl->ptr != s || !sl->interned)
    return 0;
  while (sl->key[k] == s[k]) {
    if (sl->key[k] == '\0') {
      if (out_hash) *out_hash = sl->hash;
      if (out_interned) *out_interned = sl->interned;
      return 1;
    }
    k++;
  }
  return 0;
}

SJ_OPT_UNUSED_INLINE void sj_common_tag_add_cache_store(SjTagAddSlot *cache,
                                                        const char *s,
                                                        size_t len,
                                                        uint32_t hash,
                                                        const char *interned)
{
  uint32_t idx;
  SjTagAddSlot *sl;
  if (!cache || !s || !interned || len == 0u || len >= SJ_TAG_ADD_KEY_MAX)
    return;
  idx = (uint32_t)((((uintptr_t)s >> 4) ^ ((uintptr_t)s >> 12)) &
                   SJ_TAG_ADD_CACHE_MASK);
  sl = &cache[idx];
  sl->ptr = s;
  sl->interned = interned;
  sl->hash = hash;
  sl->len = (uint32_t)len;
  memcpy(sl->key, s, len + 1u);
}

/* =========================================================================
** 3. SSE2 Hybrid `SjDstTagSet` Scan & Register-Resident `FindEntities` Filter
**    (Non-`NOFPRCLOBBER` callers ONLY!)
** ========================================================================= */

SJ_OPT_UNUSED_INLINE uint8_t sj_common_tagset_has_tag_sse2(const uint32_t *arr,
                                                           uint32_t n,
                                                           uint32_t target)
{
  if (n == 0u || !arr)
    return 0u;

  if (n <= 24u) {
    __m128i vkey = _mm_set1_epi32((int)target);
    uint32_t i = 0u;
    for (; i + 4u <= n; i += 4u) {
      __m128i v = _mm_loadu_si128((const __m128i *)(const void *)(arr + i));
      if (_mm_movemask_epi8(_mm_cmpeq_epi32(v, vkey)) != 0)
        return 1u;
    }
    for (; i < n; i++) {
      if (arr[i] == target)
        return 1u;
    }
    return 0u;
  }

  /* Branchless CMOV binary search over sorted ascending uint32_t array. */
  {
    const uint32_t *base = arr;
    uint32_t len = n;
    while (len > 1u) {
      uint32_t half = len >> 1;
      const uint32_t *mid = base + half;
      base = (*mid <= target) ? mid : base;
      len -= half;
    }
    return (*base == target) ? 1u : 0u;
  }
}

SJ_OPT_UNUSED_INLINE int sj_common_tagset_match_multi_sse2(const uint32_t *tags,
                                                           uint32_t count,
                                                           const uint32_t *query,
                                                           size_t nq,
                                                           int require_all)
{
  size_t i;
  if (!query || nq == 0u || !tags || count == 0u)
    return 0;
  if (require_all) {
    for (i = 0u; i < nq; i++) {
      if (!sj_common_tagset_has_tag_sse2(tags, count, query[i]))
        return 0;
    }
    return 1;
  }
  for (i = 0u; i < nq; i++) {
    if (sj_common_tagset_has_tag_sse2(tags, count, query[i]))
      return 1;
  }
  return 0;
}

SJ_OPT_ALWAYS_INLINE int
sj_common_find_ent_excludes_sse2(const uint32_t *etags, uint32_t ecnt,
                                 const uint32_t *cant, uint32_t n)
{
  __m128i vc[5], hit = _mm_setzero_si128();
  uint32_t i, j;
  for (j = 0u; j < n; j++)
    vc[j] = _mm_set1_epi32((int)cant[j]);
  for (i = 0u; i + 4u <= ecnt; i += 4u) {
    __m128i v = _mm_loadu_si128((const __m128i *)(const void *)(etags + i));
    for (j = 0u; j < n; j++)
      hit = _mm_or_si128(hit, _mm_cmpeq_epi32(v, vc[j]));
  }
  if (i < ecnt) {
    __m128i v = _mm_loadu_si128((const __m128i *)(const void *)(etags + ecnt - 4u));
    for (j = 0u; j < n; j++)
      hit = _mm_or_si128(hit, _mm_cmpeq_epi32(v, vc[j]));
  }
  return _mm_movemask_epi8(hit) == 0;
}

/* Opt 69D-3: Unified single-pass SSE2 register-resident FindEntities tag filter
   (with unrolled 1..5-cant exclude fast path + general binary-search fallback). */
SJ_OPT_UNUSED_INLINE int
sj_common_tagset_matches_filter_sse2(const uint32_t *etags, uint32_t ecnt,
                                     const uint32_t *must, uint32_t n_must,
                                     const uint32_t *cant, uint32_t n_cant,
                                     const uint32_t *oneof, uint32_t n_oneof)
{
  uint32_t i, j;
  uint32_t must_mask, oneof_hit;

  if (n_oneof > 0u && ecnt == 0u)
    return 0;
  if (n_must > ecnt)
    return 0;
  if (n_must == 0u && n_cant == 0u && n_oneof == 0u)
    return 1;
  if (ecnt == 0u)
    return 1;

  if (n_must == 0u && n_oneof == 0u && ecnt >= 4u) {
    switch (n_cant) {
    case 1u: return sj_common_find_ent_excludes_sse2(etags, ecnt, cant, 1u);
    case 2u: return sj_common_find_ent_excludes_sse2(etags, ecnt, cant, 2u);
    case 3u: return sj_common_find_ent_excludes_sse2(etags, ecnt, cant, 3u);
    case 4u: return sj_common_find_ent_excludes_sse2(etags, ecnt, cant, 4u);
    case 5u: return sj_common_find_ent_excludes_sse2(etags, ecnt, cant, 5u);
    default: break;
    }
  }

  if (n_must <= 4u && n_cant <= 8u && n_oneof <= 4u) {
    __m128i vm[4], vc[8], vo[4];
    uint32_t want_must = (n_must > 0u) ? ((1u << n_must) - 1u) : 0u;
    must_mask = 0u;
    oneof_hit = (n_oneof == 0u) ? 1u : 0u;

    for (j = 0u; j < n_must; j++)  vm[j] = _mm_set1_epi32((int)must[j]);
    for (j = 0u; j < n_cant; j++)  vc[j] = _mm_set1_epi32((int)cant[j]);
    for (j = 0u; j < n_oneof; j++) vo[j] = _mm_set1_epi32((int)oneof[j]);

    i = 0u;
    for (; i + 4u <= ecnt; i += 4u) {
      __m128i v = _mm_loadu_si128((const __m128i *)(const void *)(etags + i));
      if (n_cant > 0u) {
        __m128i acc = _mm_cmpeq_epi32(v, vc[0]);
        for (j = 1u; j < n_cant; j++)
          acc = _mm_or_si128(acc, _mm_cmpeq_epi32(v, vc[j]));
        if (_mm_movemask_epi8(acc) != 0)
          return 0;
      }
      if (must_mask != want_must) {
        for (j = 0u; j < n_must; j++) {
          if ((must_mask & (1u << j)) == 0u &&
              _mm_movemask_epi8(_mm_cmpeq_epi32(v, vm[j])) != 0)
            must_mask |= (1u << j);
        }
      }
      if (!oneof_hit) {
        __m128i acc = _mm_cmpeq_epi32(v, vo[0]);
        for (j = 1u; j < n_oneof; j++)
          acc = _mm_or_si128(acc, _mm_cmpeq_epi32(v, vo[j]));
        if (_mm_movemask_epi8(acc) != 0)
          oneof_hit = 1u;
      }
    }
    for (; i < ecnt; i++) {
      uint32_t t = etags[i];
      for (j = 0u; j < n_cant; j++) {
        if (t == cant[j])
          return 0;
      }
      if (must_mask != want_must) {
        for (j = 0u; j < n_must; j++) {
          if (t == must[j])
            must_mask |= (1u << j);
        }
      }
      if (!oneof_hit) {
        for (j = 0u; j < n_oneof; j++) {
          if (t == oneof[j]) {
            oneof_hit = 1u;
            break;
          }
        }
      }
    }
    return (must_mask == want_must && oneof_hit != 0u) ? 1 : 0;
  }

  for (j = 0u; j < n_cant; j++) {
    if (sj_common_tagset_bsearch_u32(etags, ecnt, cant[j]))
      return 0;
  }
  for (j = 0u; j < n_must; j++) {
    if (!sj_common_tagset_bsearch_u32(etags, ecnt, must[j]))
      return 0;
  }
  if (n_oneof > 0u) {
    for (j = 0u; j < n_oneof; j++) {
      if (sj_common_tagset_bsearch_u32(etags, ecnt, oneof[j]))
        return 1;
    }
    return 0;
  }
  return 1;
}

/* =========================================================================
** 4. SpatialHash Cell Binary Search, 64-Slot HT64, Circle Bounds & Bloom
** ========================================================================= */

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE const SjCommonSpatialCell *
sj_common_spatial_lower_bound(const SjCommonSpatialCell *begin,
                              const SjCommonSpatialCell *end,
                              int32_t cx, int32_t cz)
{
  size_t lo = 0u;
  size_t hi = (begin && end && end > begin) ? (size_t)(end - begin) : 0u;
  while (lo < hi) {
    size_t mid = lo + ((hi - lo) >> 1);
    const SjCommonSpatialCell *c = &begin[mid];
    if (c->cx < cx || (c->cx == cx && c->cz < cz))
      lo = mid + 1u;
    else
      hi = mid;
  }
  return begin + lo;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE const SjCommonSpatialCell *
sj_common_spatial_find_cell(const SjCommonSpatialCell *begin,
                            const SjCommonSpatialCell *end,
                            int32_t cx, int32_t cz)
{
  const SjCommonSpatialCell *c;
  if (!begin || !end || end <= begin)
    return NULL;
  c = sj_common_spatial_lower_bound(begin, end, cx, cz);
  if (c < end && c->cx == cx && c->cz == cz)
    return c;
  return NULL;
}

/* Opt 72B-1: 64-slot direct-mapped (cx, cz) SpatialHash cell hash cache. */
SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE const SjCommonSpatialCell *
sj_common_sh_cell_ht64_find(SjCommonShCellHt64 *ht,
                            const void *sh,
                            const SjCommonSpatialCell *beg,
                            const SjCommonSpatialCell *end,
                            int32_t cx, int32_t cz)
{
  size_t n = (beg && end && end > beg) ? (size_t)(end - beg) : 0u;
  const SjCommonSpatialCell *c;
  uint32_t h;

  if (n == 0u)
    return NULL;
  h = (((uint32_t)cx * 2654435761u) ^ ((uint32_t)cz * 2246822519u));
  h = (h ^ (h >> 16)) & SJ_COMMON_SH_CELL_HT64_MASK;
  if (ht) {
    const SjCommonShCellHt64Slot *sl = &ht->slots[h];
    if (sl->sh == sh && sl->beg == beg && sl->end == end &&
        sl->cx == cx && sl->cz == cz && sl->cell >= beg && sl->cell < end &&
        sl->cell->cx == cx && sl->cell->cz == cz) {
      return sl->cell;
    }
  }
  c = sj_common_spatial_find_cell(beg, end, cx, cz);
  if (c && ht) {
    SjCommonShCellHt64Slot *sl = &ht->slots[h];
    sl->sh   = sh;
    sl->beg  = beg;
    sl->end  = end;
    sl->cell = c;
    sl->cx   = cx;
    sl->cz   = cz;
  }
  return c;
}

/* Exact SpatialHash circle-cell integer grid bounds & XZ squared-distance cull. */
SJ_OPT_UNUSED_INLINE int
sj_common_spatial_circle_cell_bounds(float qx, float qz, float radius,
                                     float inv_cell_size,
                                     int32_t *out_min_cx, int32_t *out_max_cx,
                                     int32_t *out_min_cz, int32_t *out_max_cz,
                                     float *out_r2)
{
  float fmin_x, fmax_x, fmin_z, fmax_z;
  if (!(radius >= 0.0f) || !(inv_cell_size > 0.0f))
    return 0;
  fmin_x = floorf((qx - radius) * inv_cell_size);
  fmax_x = floorf((qx + radius) * inv_cell_size);
  fmin_z = floorf((qz - radius) * inv_cell_size);
  fmax_z = floorf((qz + radius) * inv_cell_size);
  if (!(fmin_x >= -1000000.0f && fmax_x <= 1000000.0f &&
        fmin_z >= -1000000.0f && fmax_z <= 1000000.0f))
    return 0;
  *out_min_cx = (int32_t)fmin_x;
  *out_max_cx = (int32_t)fmax_x;
  *out_min_cz = (int32_t)fmin_z;
  *out_max_cz = (int32_t)fmax_z;
  if (out_r2)
    *out_r2 = radius * radius;
  return 1;
}

SJ_OPT_UNUSED_INLINE int sj_common_dist2_xz_cull(float ex, float ez,
                                                 float qx, float qz,
                                                 float r2, float *out_dist2)
{
  float dx = ex - qx;
  float dz = ez - qz;
  float d2 = dx * dx + dz * dz;
  if (!(d2 <= r2))
    return 0;
  if (out_dist2)
    *out_dist2 = d2;
  return 1;
}

/* Opt 44 / Opt 48B: SpatialHash::QueryTwoCircles (CheckSleepers) cell geometry. */
SJ_OPT_UNUSED_INLINE int sj_common_box_intersects_circle_f32(float x0, float x1,
                                                             float z0, float z1,
                                                             float cx, float cz,
                                                             float r)
{
  float px = cx < x0 ? x0 : (cx > x1 ? x1 : cx);
  float pz = cz < z0 ? z0 : (cz > z1 ? z1 : cz);
  float dx = cx - px;
  float dz = cz - pz;
  return (dx * dx + dz * dz) <= (r * r);
}

SJ_OPT_UNUSED_INLINE int sj_common_box_inside_circle_f32(float x0, float x1,
                                                         float z0, float z1,
                                                         float cx, float cz,
                                                         float r)
{
  float dx0 = fabsf(cx - x0), dx1 = fabsf(cx - x1);
  float dz0 = fabsf(cz - z0), dz1 = fabsf(cz - z1);
  float dx = dx0 > dx1 ? dx0 : dx1;
  float dz = dz0 > dz1 ? dz0 : dz1;
  return (dx * dx + dz * dz) < (r * r);
}

SJ_OPT_UNUSED_INLINE int
sj_common_spatial_cell_in_two_circles(int32_t cx, int32_t cz, float cell_size,
                                      float c1x, float c1z,
                                      float c2x, float c2z,
                                      float r1, float r2, float pad)
{
  float x0 = (float)cx * cell_size;
  float x1 = x0 + cell_size;
  float z0 = (float)cz * cell_size;
  float z1 = z0 + cell_size;
  float r1_out = r1 + pad, r2_out = r2 + pad;
  float r1_in  = r1 - pad, r2_in  = r2 - pad;

  if (!sj_common_box_intersects_circle_f32(x0, x1, z0, z1, c1x, c1z, r1_out) &&
      !sj_common_box_intersects_circle_f32(x0, x1, z0, z1, c2x, c2z, r2_out))
    return 0;
  if (sj_common_box_inside_circle_f32(x0, x1, z0, z1, c2x, c2z, r1_in) &&
      sj_common_box_inside_circle_f32(x0, x1, z0, z1, c1x, c1z, r2_in))
    return 0;
  return 1;
}

/* Opt 74D / Opt 75B-1: 2-bit-per-tag 64-bit FindEntities tag bloom & 256-bucket pos epochs. */
#define SJ_COMMON_FE_POS_EPOCH_SLOTS 256u
#define SJ_COMMON_FE_POS_EPOCH_MASK  (SJ_COMMON_FE_POS_EPOCH_SLOTS - 1u)

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE uint64_t sj_common_fe_tag_bloom_hash(uint32_t tag)
{
  uint32_t h1 = tag * 0x9e3779b1u;
  uint32_t h2 = (tag ^ (tag >> 16)) * 0x85ebca6bu;
  return (1ULL << (h1 >> 26)) | (1ULL << (h2 >> 26));
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE uint64_t sj_common_fe_tags_bloom_mask(const uint32_t *tags,
                                                           uint32_t n)
{
  uint64_t m = 0ULL;
  uint32_t i;
  if (!tags)
    return 0ULL;
  for (i = 0u; i < n; i++)
    m |= sj_common_fe_tag_bloom_hash(tags[i]);
  return m;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_fe_bloom_may_match(uint64_t ent_bloom,
                                                      uint64_t must_mask,
                                                      uint64_t oneof_mask,
                                                      uint32_t n_oneof)
{
  if ((ent_bloom & must_mask) != must_mask)
    return 0;
  if (n_oneof == 1u) {
    if ((ent_bloom & oneof_mask) != oneof_mask)
      return 0;
  } else if (n_oneof > 1u) {
    if ((ent_bloom & oneof_mask) == 0ULL)
      return 0;
  }
  return 1;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE uint32_t sj_common_fe_pos_epoch_idx(int32_t cx, int32_t cz)
{
  uint32_t h = ((uint32_t)cx * 73856093u) ^ ((uint32_t)cz * 19349663u);
  return h & SJ_COMMON_FE_POS_EPOCH_MASK;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_fe_bloom_add_tag(uint64_t *added_bloom,
                                                    uint64_t *global_epoch,
                                                    uint32_t tag_hash)
{
  uint64_t next;
  if (!added_bloom || !global_epoch)
    return 0;
  next = (*added_bloom) | sj_common_fe_tag_bloom_hash(tag_hash);
  if (__builtin_popcountll(next) >= 8) {
    *added_bloom = 0ULL;
    (*global_epoch)++;
    return 1;
  }
  *added_bloom = next;
  return 0;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE uint64_t sj_common_fe_bloom_eff(uint64_t ent_bloom,
                                                     uint64_t added_bloom)
{
  return ent_bloom | added_bloom;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_fe_str_hash_lookup(const SjFeStrHashSlot *cache,
                                                      const void *str_ptr,
                                                      uint32_t lua_hash,
                                                      uint32_t len,
                                                      const char *str_bytes,
                                                      uint32_t *out_tag)
{
  uint32_t idx, i;
  const SjFeStrHashSlot *sl;
  if (!cache || !str_ptr || !str_bytes || !out_tag ||
      len > SJ_FE_STR_HASH_KEY_MAX)
    return 0;
  idx = (uint32_t)(((uintptr_t)str_ptr >> 4) ^ ((uintptr_t)str_ptr >> 12)) &
        SJ_FE_STR_HASH_CACHE_MASK;
  sl = &cache[idx];
  if (sl->valid && sl->str_ptr == str_ptr && sl->lua_hash == lua_hash &&
      sl->len == len) {
    for (i = 0u; i < len; i++) {
      if (sl->key[i] != str_bytes[i])
        return 0;
    }
    *out_tag = sl->tag_hash;
    return 1;
  }
  return 0;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE void sj_common_fe_str_hash_store(SjFeStrHashSlot *cache,
                                                      const void *str_ptr,
                                                      uint32_t lua_hash,
                                                      uint32_t len,
                                                      const char *str_bytes,
                                                      uint32_t tag_hash)
{
  uint32_t idx, i;
  SjFeStrHashSlot *sl;
  if (!cache || !str_ptr || !str_bytes || len > SJ_FE_STR_HASH_KEY_MAX)
    return;
  idx = (uint32_t)(((uintptr_t)str_ptr >> 4) ^ ((uintptr_t)str_ptr >> 12)) &
        SJ_FE_STR_HASH_CACHE_MASK;
  sl = &cache[idx];
  sl->str_ptr  = str_ptr;
  sl->lua_hash = lua_hash;
  sl->len      = len;
  sl->tag_hash = tag_hash;
  for (i = 0u; i < len; i++)
    sl->key[i] = str_bytes[i];
  sl->valid    = 1u;
}

/* Opt 65C: Exact FindEntities_Registered double -> uint16 tag-registration ID. */
SJ_OPT_UNUSED_INLINE uint16_t sj_common_find_ent_reg_id_from_double(double d)
{
  if (d >= 0.0 && d < 65535.0)
    return (uint16_t)(int32_t)d;
  return 0xffffu;
}

/* =========================================================================
** 5. FindEntities Insertion / Top-K / Distance Sort & Safeguarded GUID Search
** ========================================================================= */

#include "../sj_dst_find_order.h"

SJ_OPT_UNUSED_INLINE void sj_common_find_ent_sort_items(SjFindEntItem *items,
                                                        size_t n,
                                                        int use_fast_order)
{
  if (!items || n <= 1u)
    return;
  if (use_fast_order)
    sj_fe_order(items, n);
  else
    sj_find_ent_stock_sort(items, n);
}

/* Top-K partial distance selection (max-heap of size k followed by ascending
   sort of the k closest items; used for FindFirstEntity / top-K queries). */
SJ_OPT_UNUSED_INLINE size_t sj_common_find_ent_topk_select(SjFindEntItem *items,
                                                           size_t n,
                                                           size_t k)
{
  size_t i, out_k;
  if (!items || n == 0u || k == 0u)
    return 0u;
  if (k >= n) {
    sj_fe_order(items, n);
    return n;
  }
  if (k == 1u) {
    size_t best = 0u;
    for (i = 1u; i < n; i++) {
      if (items[i].dist2 < items[best].dist2)
        best = i;
    }
    if (best != 0u) {
      SjFindEntItem tmp = items[0];
      items[0] = items[best];
      items[best] = tmp;
    }
    return 1u;
  }
  out_k = k;
  for (i = k / 2u; i > 0u; i--)
    sj_find_ent_heap_adjust(items, i - 1u, k, items[i - 1u]);
  for (i = k; i < n; i++) {
    if (items[i].dist2 < items[0].dist2)
      sj_find_ent_heap_adjust(items, 0u, k, items[i]);
  }
  while (k > 1u) {
    size_t last = --k;
    SjFindEntItem tmp = items[last];
    items[last] = items[0];
    sj_find_ent_heap_adjust(items, 0u, last, tmp);
  }
  return out_k;
}

/* Opt 16 / Opt 6: Safeguarded 3-step interpolation + binary fallback search
   over GUID-sorted cEntity* vector (`SJ_ENT_OFF_GUID`). */
SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE void *sj_common_search_entity_vec_guid(uint8_t *const *begin,
                                                            uint8_t *const *end,
                                                            uint32_t guid)
{
  size_t lo, hi;
  uint32_t lo_g, hi_g;
  int interp_steps;

  if (!begin || !end || begin >= end)
    return NULL;
  lo = 0u;
  hi = (size_t)(end - begin) - 1u;
  lo_g = SJ_ABI_RD(uint32_t, begin[lo], SJ_ENT_OFF_GUID);
  if (guid <= lo_g)
    return (guid == lo_g) ? (void *)begin[lo] : NULL;
  if (lo == hi)
    return NULL;
  hi_g = SJ_ABI_RD(uint32_t, begin[hi], SJ_ENT_OFF_GUID);
  if (guid >= hi_g)
    return (guid == hi_g) ? (void *)begin[hi] : NULL;

  interp_steps = 3;
  while (lo + 1u < hi) {
    size_t mid;
    uint8_t *ent;
    uint32_t g;
    if (interp_steps > 0 && hi_g > lo_g && (hi - lo) > 8u) {
      uint64_t span = (uint64_t)(hi - lo);
      uint64_t off = ((uint64_t)(guid - lo_g) * span) / (uint64_t)(hi_g - lo_g);
      mid = lo + (size_t)off;
      if (mid <= lo) mid = lo + 1u;
      else if (mid >= hi) mid = hi - 1u;
      interp_steps--;
    } else {
      mid = lo + ((hi - lo) >> 1);
    }
    ent = begin[mid];
    g = SJ_ABI_RD(uint32_t, ent, SJ_ENT_OFF_GUID);
    if (g == guid)
      return (void *)ent;
    if (g < guid) {
      lo = mid;
      lo_g = g;
    } else {
      hi = mid;
      hi_g = g;
    }
  }
  return NULL;
}

#endif /* SJ_OPT_TAGSET_SPATIAL_H */
