/*
** StarveJIT Cross-Platform Caches, ZIP Indexer, RM3 Re-arm & NetVar Kernels
** (`dst/opt/common/sj_opt_caches_rm3.h`)
**
** Unifies:
**   1. Klei `StringHash` (SDBM case-folded `* 65599`), `GCstr` Klei-hash cache,
**      and `HashedString` StringTable intern cache
**   2. `FindBuild` / `FindAnim` sorted binary search & direct-mapped caches
**   3. Memory-mapped ZIP little-endian, FNV-1a, EOCD locator & LFH data resolver
**   4. RM3 clean-entity NetVar re-arm (`SJ_ENT_OFF_NV_DIRTY_REARM = SJ_ENT_NV_REARM_CLEAN_VAL`,
**      preserving `0x1a9 = 0x02` on Linux and `0x1c1 = 0x02` on Win64!),
**      `BitStream` length headers, `cEntity::SerializeTags` wire encoder,
**      pre-serialize dirty replica tracking, vismask planner & NetVar bitsets
*/

#ifndef SJ_OPT_CACHES_RM3_H
#define SJ_OPT_CACHES_RM3_H

#include "sj_opt_common_base.h"

/* =========================================================================
** 1. Portable Cache, ZIP, RM3 PreSer & Sleep-Predicate Struct Layouts
** ========================================================================= */

#if defined(_WIN32) || !defined(STARVEJIT_OPT_UNIT_TEST)
#define SJ_GCSTR_HASH_CACHE_SIZE_R34 1024u
#define SJ_GCSTR_HASH_CACHE_MASK_R34 (SJ_GCSTR_HASH_CACHE_SIZE_R34 - 1u)
#define SJ_GCSTR_HASH_KEY_MAX_R34    44u

typedef struct SjGcstrHashSlotR34 {
  const void *gs;
  uint32_t    lj_hash;
  uint32_t    len;
  uint32_t    klei_hash;
  char        key[SJ_GCSTR_HASH_KEY_MAX_R34];
} SjGcstrHashSlotR34;

typedef struct SjRm3PreSerDirtyR34 {
  void   **items;
  uint32_t cnt;
  uint32_t cap;
  int      any_set;
  int      overflow;
} SjRm3PreSerDirtyR34;

#define SJ_BUILD_IDX_CACHE_SIZE 1024u
#define SJ_BUILD_IDX_CACHE_MASK (SJ_BUILD_IDX_CACHE_SIZE - 1u)
#define SJ_ANIM_IDX_CACHE_SIZE  2048u
#define SJ_ANIM_IDX_CACHE_MASK  (SJ_ANIM_IDX_CACHE_SIZE - 1u)

typedef struct SjBuildIdxCache {
  uint32_t idx[SJ_BUILD_IDX_CACHE_SIZE];
} SjBuildIdxCache;

typedef struct SjAnimIdxCache {
  uint32_t bank_idx[SJ_ANIM_IDX_CACHE_SIZE];
  uint32_t anim_idx[SJ_ANIM_IDX_CACHE_SIZE];
} SjAnimIdxCache;

typedef struct SjMmapZipEntry {
  uint32_t hash;
  uint32_t name_off;
  uint16_t name_len;
  uint16_t method;
  uint16_t flags;
  uint16_t pad;
  uint32_t lhdr_off;
  uint32_t comp_size;
  uint32_t uncomp_size;
} SjMmapZipEntry;

typedef struct SjMmapZipIndex {
  const uint8_t  *map_base;
  size_t          map_size;
  SjMmapZipEntry *slots;
  uint32_t        mask;
  uint32_t        count;
} SjMmapZipIndex;

#define SJ_FLUSH_CLIENT_SNAP_MAX 64u

typedef struct SjFlushClientEntry {
  const void *player_ent;
  float       px;
  float       pz;
  uint64_t    client_bit;
} SjFlushClientEntry;

typedef struct SjFlushClientSnap {
  int                valid;
  uint32_t           count;
  SjFlushClientEntry entries[SJ_FLUSH_CLIENT_SNAP_MAX];
} SjFlushClientSnap;
#endif

/* Direct-mapped HashedString intern cache (2048 slots, power of two). */
#if defined(_WIN32) || !defined(STARVEJIT_OPT_UNIT_TEST)
#define SJ_HS_INTERN_CACHE_SIZE 2048u
#define SJ_HS_INTERN_CACHE_MASK (SJ_HS_INTERN_CACHE_SIZE - 1u)

typedef struct SjHsInternSlot {
  uint32_t    hash;
  uint32_t    pad;
  const char *interned;
} SjHsInternSlot;
#endif
typedef SjHsInternSlot SjCommonHsInternSlot;

/* =========================================================================
** 2. Klei `StringHash`, `GCstr` Hash Cache & `HashedString` Intern Cache
** ========================================================================= */

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE uint32_t sj_common_klei_string_hash(const char *s)
{
  uint32_t h = 0u;
  const unsigned char *p = (const unsigned char *)s;
  if (!p)
    return 0u;
  for (;;) {
    unsigned char uc = *p++;
    if (uc == 0u)
      return h;
    if (__builtin_expect(uc >= 0x80u, 0)) {
#ifdef _WIN32
      int32_t c = (int32_t)(int8_t)uc;
      h = (uint32_t)c + h * 65599u;
#else
      int c = tolower((int)(signed char)uc);
      h = (uint32_t)c + h * 65599u;
#endif
    } else {
      uint32_t c = (uint32_t)uc;
      c += ((c - (uint32_t)'A') < 26u) ? 32u : 0u;
      h = c + h * 65599u;
    }
  }
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE uint32_t sj_common_klei_string_hash_len(const char *s,
                                                             size_t len)
{
  uint32_t h = 0u;
  const unsigned char *p = (const unsigned char *)s;
  size_t i;
  if (!p)
    return 0u;
  for (i = 0u; i < len; i++) {
    unsigned char uc = p[i];
    if (uc == 0u)
      break;
    if (__builtin_expect(uc >= 0x80u, 0)) {
#ifdef _WIN32
      int32_t c = (int32_t)(int8_t)uc;
      h = (uint32_t)c + h * 65599u;
#else
      int c = tolower((int)(signed char)uc);
      h = (uint32_t)c + h * 65599u;
#endif
    } else {
      uint32_t c = (uint32_t)uc;
      c += ((c - (uint32_t)'A') < 26u) ? 32u : 0u;
      h = c + h * 65599u;
    }
  }
  return h;
}

SJ_OPT_UNUSED_INLINE uint32_t
sj_common_gcstr_hash_cache_lookup(SjGcstrHashSlotR34 *cache,
                                  const void *gs_ptr,
                                  uint32_t lj_hash,
                                  uint32_t len,
                                  const char *s)
{
  uint32_t h;
  if (!s || len == 0u || s[0] == '\0')
    return 0u;
  if (!cache || len > SJ_GCSTR_HASH_KEY_MAX_R34)
    return sj_common_klei_string_hash_len(s, (size_t)len);
  {
    SjGcstrHashSlotR34 *sl = &cache[lj_hash & SJ_GCSTR_HASH_CACHE_MASK_R34];
    if (__builtin_expect(sl->gs == gs_ptr && sl->lj_hash == lj_hash &&
                         sl->len == len && memcmp(sl->key, s, len) == 0, 1))
      return sl->klei_hash;
    h = sj_common_klei_string_hash_len(s, (size_t)len);
    sl->gs = gs_ptr;
    sl->lj_hash = lj_hash;
    sl->len = len;
    sl->klei_hash = h;
    memcpy(sl->key, s, len);
    return h;
  }
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int
sj_common_hs_ascii_ieq_nosse(const char *a, const char *b)
{
  size_t i = 0u;
  if (!a || !b)
    return 0;
  if (a == b)
    return 1;
  for (;;) {
    unsigned char ca = (unsigned char)a[i];
    unsigned char cb = (unsigned char)b[i];
    if (ca != cb) {
      unsigned char la = (ca >= (unsigned char)'A' && ca <= (unsigned char)'Z')
                         ? (unsigned char)(ca + 32u) : ca;
      unsigned char lb = (cb >= (unsigned char)'A' && cb <= (unsigned char)'Z')
                         ? (unsigned char)(cb + 32u) : cb;
      if (la != lb)
        return 0;
    }
    if (ca == 0u)
      return 1;
    i++;
  }
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE const char *
sj_common_hs_intern_cache_lookup(const SjCommonHsInternSlot *cache, uint32_t h,
                                 const char *s)
{
  const SjCommonHsInternSlot *sl;
  if (!cache || h == 0u || !s)
    return NULL;
  sl = &cache[h & SJ_HS_INTERN_CACHE_MASK];
  if (sl->hash != h || !sl->interned)
    return NULL;
  return sj_common_hs_ascii_ieq_nosse(sl->interned, s) ? sl->interned : NULL;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE void
sj_common_hs_intern_cache_store(SjCommonHsInternSlot *cache,
                                uint32_t h, const char *str)
{
  SjCommonHsInternSlot *sl;
  if (!cache || h == 0u || !str)
    return;
  sl = &cache[h & SJ_HS_INTERN_CACHE_MASK];
  sl->hash     = h;
  sl->interned = str;
}

/* =========================================================================
** 3. `FindBuild` / `FindAnim` Direct-Mapped Index Cache & Binary Search
** ========================================================================= */

/* Cross-ABI sorted BuildEntry (24B on both Linux & Win64) lookup with optional
   64-slot direct-mapped index cache. */
SJ_OPT_UNUSED_INLINE void *
sj_common_anim_find_build_lookup(const uint8_t *beg, const uint8_t *end,
                                 uint32_t hash, SjBuildIdxCache *cache,
                                 int *out_found)
{
  size_t n, lo, hi;
  uint32_t slot = 0u;

  if (out_found) *out_found = 0;
  if (!beg || !end || end <= beg)
    return NULL;
  n = (size_t)(end - beg) / (size_t)SJ_ANIM_BUILD_ENTRY_BYTES;
  if (n == 0u)
    return NULL;

  if (cache) {
    uint32_t idx;
    slot = (hash * 2654435761u) & SJ_BUILD_IDX_CACHE_MASK;
    idx = cache->idx[slot];
    if ((size_t)idx < n) {
      const uint8_t *e = beg + (size_t)idx * (size_t)SJ_ANIM_BUILD_ENTRY_BYTES;
      if (sj_abi_rd_u32(e, 0u) == hash) {
        if (out_found) *out_found = 1;
        return sj_abi_rd_ptr(e, SJ_ANIM_BUILD_OFF_PTR);
      }
    }
  }

  lo = 0u;
  hi = n;
  while (lo < hi) {
    size_t mid = lo + ((hi - lo) >> 1);
    uint32_t kh = sj_abi_rd_u32(beg + mid * (size_t)SJ_ANIM_BUILD_ENTRY_BYTES, 0u);
    if (kh < hash)
      lo = mid + 1u;
    else
      hi = mid;
  }
  if (lo < n) {
    const uint8_t *e = beg + lo * (size_t)SJ_ANIM_BUILD_ENTRY_BYTES;
    if (sj_abi_rd_u32(e, 0u) == hash) {
      if (cache)
        cache->idx[slot] = (uint32_t)lo;
      if (out_found) *out_found = 1;
      return sj_abi_rd_ptr(e, SJ_ANIM_BUILD_OFF_PTR);
    }
  }
  return NULL;
}

/* Cross-ABI sorted BankEntry + AnimDefEntry (80B) entry resolver with optional
   256-slot (bank_idx, anim_idx) cache. Returns pointer to matched 80B AnimDef
   entry, or NULL on miss. */
SJ_OPT_UNUSED_INLINE const uint8_t *
sj_common_anim_find_anim_entry(const uint8_t *banks_beg,
                               const uint8_t *banks_end,
                               uint32_t bank_hash, uint32_t anim_hash,
                               SjAnimIdxCache *cache)
{
  size_t nb, bi, na, ai, lo, hi;
  const uint8_t *be = NULL;
  const uint8_t *ab, *ae;
  uint32_t slot = 0u;

  if (!banks_beg || !banks_end || banks_end <= banks_beg)
    return NULL;
  nb = (size_t)(banks_end - banks_beg) / (size_t)SJ_ANIM_BANK_ENTRY_BYTES;
  if (nb == 0u)
    return NULL;

  if (cache) {
    slot = ((bank_hash * 2654435761u) ^ (anim_hash * 2246822519u)) &
           SJ_ANIM_IDX_CACHE_MASK;
    bi = (size_t)cache->bank_idx[slot];
    if (bi < nb) {
      const uint8_t *cand_b = banks_beg + bi * (size_t)SJ_ANIM_BANK_ENTRY_BYTES;
      if (sj_abi_rd_u32(cand_b, 0u) == bank_hash) {
        be = cand_b;
        ab = (const uint8_t *)sj_abi_rd_ptr(be, SJ_ANIM_BANK_OFF_ANIMS_BEGIN);
        ae = (const uint8_t *)sj_abi_rd_ptr(be, SJ_ANIM_BANK_OFF_ANIMS_END);
        na = (ab && ae > ab) ? (size_t)(ae - ab) / (size_t)SJ_ANIM_DEF_ENTRY_BYTES : 0u;
        ai = (size_t)cache->anim_idx[slot];
        if (ai < na) {
          const uint8_t *an = ab + ai * (size_t)SJ_ANIM_DEF_ENTRY_BYTES;
          if (sj_abi_rd_u32(an, 0u) == anim_hash)
            return an;
        }
      }
    }
  }

  if (!be) {
    lo = 0u;
    hi = nb;
    while (lo < hi) {
      size_t mid = lo + ((hi - lo) >> 1);
      uint32_t kh = sj_abi_rd_u32(banks_beg + mid * (size_t)SJ_ANIM_BANK_ENTRY_BYTES, 0u);
      if (kh < bank_hash)
        lo = mid + 1u;
      else
        hi = mid;
    }
    if (lo >= nb ||
        sj_abi_rd_u32(banks_beg + lo * (size_t)SJ_ANIM_BANK_ENTRY_BYTES, 0u) != bank_hash)
      return NULL;
    bi = lo;
    be = banks_beg + bi * (size_t)SJ_ANIM_BANK_ENTRY_BYTES;
  }

  ab = (const uint8_t *)sj_abi_rd_ptr(be, SJ_ANIM_BANK_OFF_ANIMS_BEGIN);
  ae = (const uint8_t *)sj_abi_rd_ptr(be, SJ_ANIM_BANK_OFF_ANIMS_END);
  if (!ab || !ae || ae <= ab)
    return NULL;
  na = (size_t)(ae - ab) / (size_t)SJ_ANIM_DEF_ENTRY_BYTES;
  lo = 0u;
  hi = na;
  while (lo < hi) {
    size_t mid = lo + ((hi - lo) >> 1);
    uint32_t kh = sj_abi_rd_u32(ab + mid * (size_t)SJ_ANIM_DEF_ENTRY_BYTES, 0u);
    if (kh < anim_hash)
      lo = mid + 1u;
    else
      hi = mid;
  }
  if (lo >= na)
    return NULL;
  {
    const uint8_t *an = ab + lo * (size_t)SJ_ANIM_DEF_ENTRY_BYTES;
    if (sj_abi_rd_u32(an, 0u) != anim_hash)
      return NULL;
    if (cache) {
      cache->bank_idx[slot] = (uint32_t)bi;
      cache->anim_idx[slot] = (uint32_t)lo;
    }
    return an;
  }
}

SJ_OPT_UNUSED_INLINE void *
sj_common_anim_find_anim_lookup_facing(const uint8_t *banks_beg,
                                       const uint8_t *banks_end,
                                       uint32_t bank_hash, uint32_t anim_hash,
                                       uint32_t facing, SjAnimIdxCache *cache,
                                       int *out_found)
{
  static const uint8_t k_facing_off[9] = {
    0x30u, 0x18u, 0x10u, 0x38u, 0x28u, 0x20u, 0x48u, 0x40u, 0x30u
  };
  const uint8_t *an;
  if (out_found) *out_found = 0;
  if (facing > 8u)
    return NULL;
  an = sj_common_anim_find_anim_entry(banks_beg, banks_end, bank_hash,
                                      anim_hash, cache);
  if (!an)
    return NULL;
  if (out_found) *out_found = 1;
  return sj_abi_rd_ptr(an, (size_t)k_facing_off[facing]);
}

/* =========================================================================
** 4. Memory-Mapped ZIP Little-Endian, FNV-1a, EOCD & Local-Header Helpers
** ========================================================================= */

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE uint16_t sj_common_rd_le16(const uint8_t *p)
{
  return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE uint32_t sj_common_rd_le32(const uint8_t *p)
{
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
         ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE uint32_t sj_common_zip_fnv1a(const char *s, size_t n)
{
  uint32_t h = 2166136261u;
  size_t i;
  for (i = 0u; i < n; i++) {
    h ^= (uint8_t)s[i];
    h *= 16777619u;
  }
  return (h == 0u) ? 1u : h;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE uint32_t sj_common_zip_path_hash_norm(const char *s,
                                                           size_t len)
{
  uint32_t h = 2166136261u;
  size_t i;
  for (i = 0u; i < len; i++) {
    uint8_t c = (uint8_t)s[i];
    if (c == '\\') c = '/';
    if (c >= 'A' && c <= 'Z') c = (uint8_t)(c + 32u);
    h ^= c;
    h *= 16777619u;
  }
  return h ? h : 1u;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_zip_path_eq_norm(const char *a, size_t alen,
                                                    const char *b, size_t blen)
{
  size_t i;
  if (alen != blen)
    return 0;
  for (i = 0u; i < alen; i++) {
    uint8_t ca = (uint8_t)a[i];
    uint8_t cb = (uint8_t)b[i];
    if (ca == '\\') ca = '/';
    if (cb == '\\') cb = '/';
    if (ca >= 'A' && ca <= 'Z') ca = (uint8_t)(ca + 32u);
    if (cb >= 'A' && cb <= 'Z') cb = (uint8_t)(cb + 32u);
    if (ca != cb)
      return 0;
  }
  return 1;
}

/* Locate non-ZIP64 single-disk EOCD and validate Central Directory bounds. */
SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_zip_locate_cd(const uint8_t *buf, size_t len,
                                                 uint16_t *out_nentries,
                                                 size_t *out_cd_off,
                                                 size_t *out_cd_size,
                                                 size_t *out_eocd_pos)
{
  size_t min_eocd, pos, cd_off, cd_size;
  int found = 0;
  uint16_t disk_no, cd_disk, n_disk, n_total;

  if (!buf || len < 22u || len > (size_t)UINT32_MAX)
    return 0;
  min_eocd = (len > 65557u) ? (len - 65557u) : 0u;
  for (pos = len - 22u; ; pos--) {
    if (sj_common_rd_le32(buf + pos) == 0x06054b50u) {
      uint16_t cmt_len = sj_common_rd_le16(buf + pos + 20u);
      if (pos + 22u + (size_t)cmt_len == len) {
        found = 1;
        break;
      }
    }
    if (pos == min_eocd)
      break;
  }
  if (!found)
    return 0;

  disk_no = sj_common_rd_le16(buf + pos + 4u);
  cd_disk = sj_common_rd_le16(buf + pos + 6u);
  n_disk  = sj_common_rd_le16(buf + pos + 8u);
  n_total = sj_common_rd_le16(buf + pos + 10u);
  cd_size = (size_t)sj_common_rd_le32(buf + pos + 12u);
  cd_off  = (size_t)sj_common_rd_le32(buf + pos + 16u);
  if (disk_no != 0u || cd_disk != 0u || n_disk != n_total ||
      n_total == 0xffffu || cd_size == 0xffffffffu || cd_off == 0xffffffffu)
    return 0;
  if (cd_off > len || cd_size > len - cd_off || cd_off + cd_size > pos)
    return 0;

  *out_nentries = n_total;
  *out_cd_off   = cd_off;
  *out_cd_size  = cd_size;
  if (out_eocd_pos)
    *out_eocd_pos = pos;
  return 1;
}

/* Validate ZIP Local File Header (`PK\x03\x04`) and resolve payload slice. */
SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_zip_resolve_lfh_slice(const uint8_t *base,
                                                         size_t map_size,
                                                         uint32_t lhdr_off,
                                                         uint32_t comp_size,
                                                         const uint8_t **out_ptr,
                                                         uint32_t *out_comp_size)
{
  size_t loff = (size_t)lhdr_off;
  size_t nlen, xlen, data_off;
  const uint8_t *lh;
  if (!base || !out_ptr || !out_comp_size)
    return 0;
  if (loff > map_size || map_size - loff < 30u)
    return 0;
  lh = base + loff;
  if (sj_common_rd_le32(lh) != 0x04034b50u)
    return 0;
  nlen = (size_t)sj_common_rd_le16(lh + 26u);
  xlen = (size_t)sj_common_rd_le16(lh + 28u);
  if (30u + nlen + xlen > map_size - loff)
    return 0;
  data_off = loff + 30u + nlen + xlen;
  if ((size_t)comp_size > map_size - data_off)
    return 0;
  *out_ptr = base + data_off;
  *out_comp_size = comp_size;
  return 1;
}

/* =========================================================================
** 5. RM3 Clean-Entity Re-arm (`0x1a9`/`0x1c1 = 0x02`), BitStream & NetVar Kernels
** ========================================================================= */

/* Mandatory RM3 NetVar re-arm (`AGENTS.md` §2.5):
   Stock `cEntity::PostSerialize` writes `0x02` (`SJ_ENT_NV_REARM_CLEAN_VAL`)
   into `ent + SJ_ENT_OFF_NV_DIRTY_REARM` (`0x1a9` on Linux, `0x1c1` on Win64)
   so future NetVar mutations trigger wire replication. */
SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE void sj_common_rm3_rearm_entity_clean(uint8_t *ent)
{
  SJ_ABI_WR(uint8_t, ent, SJ_ENT_OFF_NV_DIRTY_REARM, SJ_ENT_NV_REARM_CLEAN_VAL);
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE void sj_common_rm3_postser_finish_clean(uint8_t *ent,
                                                             uint8_t *netcomp,
                                                             uint8_t *bs)
{
  sj_common_rm3_rearm_entity_clean(ent);
  SJ_ABI_WR(uint32_t, netcomp, SJ_NETCOMP_OFF_LAST_SER_MODE, 0u);
  SJ_ABI_WR(uint32_t, bs, SJ_RAK_BS_OFF_BITS_USED, 0u);
  SJ_ABI_WR(uint32_t, bs, SJ_RAK_BS_OFF_READ_OFF, 0u);
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_rm3_send_serialize_decide(int is_netcomp_vtbl,
                                                             int has_net_id,
                                                             int force_send,
                                                             int is_initial,
                                                             int nm_disallowed,
                                                             int ent_invalid,
                                                             uint32_t last_mode,
                                                             uint32_t bs_bits,
                                                             int all_clean)
{
  if (!is_netcomp_vtbl || !has_net_id || force_send || is_initial ||
      nm_disallowed || ent_invalid)
    return 0;
  if (last_mode == 2u && bs_bits == 0u)
    return 1;
  if (last_mode == 0u && bs_bits == 0u && all_clean)
    return 2;
  return 0;
}

/* Clean-skip cookie stamped into `nc->mBitStream.readOffset` ONLY when
   `SendSerializeIfChanged` proves `all_clean == 1` (`dec == 2`, `Serialize`
   never ran). Distinguishes proven all-clean skip from `Serialize` running and
   emitting 0 bits (`ShardClient` mutating `+0x41 = 1` on a quiet tick, muted
   `SoundEmitter`, or `Transform`+`Follower` 0-bit `SetWriteOffset(0)` rollback),
   and is automatically cleared to `0` by stock `BitStream::Reset()` if a later
   client in the same tick triggers an initial/incremental mode-switch. */
#define SJ_RM3_BS_CLEAN_SKIP_COOKIE 0x534a434cu

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int
sj_common_rm3_postser_can_skip_clean_cookie(uint32_t last_mode,
                                            uint32_t bs_bits,
                                            uint32_t bs_read_off,
                                            uint8_t tag_dirty,
                                            uint8_t nv_ever_dirty)
{
  return (last_mode == 2u && bs_bits == 0u &&
          bs_read_off == SJ_RM3_BS_CLEAN_SKIP_COOKIE &&
          tag_dirty == 0u && nv_ever_dirty == 0u) ? 1 : 0;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_rm3_postser_can_skip_clean(uint32_t last_mode,
                                                              uint32_t bs_bits,
                                                              uint8_t tag_dirty,
                                                              uint8_t nv_ever_dirty)
{
  return sj_common_rm3_postser_can_skip_clean_cookie(last_mode, bs_bits, 0u,
                                                     tag_dirty, nv_ever_dirty);
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_rm3_ent_header_is_clean(uint8_t tag_dirty,
                                                           uint8_t ent_flags,
                                                           uint64_t nv_count)
{
  if (tag_dirty != 0u) return 0;
  if ((ent_flags & 0xfcu) != 0u) return 0;
  if ((ent_flags & 0x02u) != 0u && nv_count != 0ULL) return 0;
  return 1;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_rm3_ent_postser_rearm_only(uint8_t tag_dirty,
                                                              uint8_t ent_flags,
                                                              uint64_t nv_count)
{
  if (tag_dirty != 0u) return 0;
  if ((ent_flags & 0xfdu) != 0u) return 0;
  if ((ent_flags & 0x02u) != 0u && nv_count != 0ULL) return 0;
  return 1;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE void sj_common_rm3_bs_write_len_hdr(uint8_t *buf,
                                                         uint32_t bit_ofs,
                                                         uint32_t len_bits,
                                                         int is32,
                                                         int is_net_order)
{
  uint8_t *p = buf + (bit_ofs >> 3);
  if (is32) {
    if (is_net_order) {
      p[0] = (uint8_t)(len_bits & 0xffu);
      p[1] = (uint8_t)((len_bits >> 8) & 0xffu);
      p[2] = (uint8_t)((len_bits >> 16) & 0xffu);
      p[3] = (uint8_t)((len_bits >> 24) & 0xffu);
    } else {
      p[0] = (uint8_t)((len_bits >> 24) & 0xffu);
      p[1] = (uint8_t)((len_bits >> 16) & 0xffu);
      p[2] = (uint8_t)((len_bits >> 8) & 0xffu);
      p[3] = (uint8_t)(len_bits & 0xffu);
    }
  } else {
    if (is_net_order) {
      p[0] = (uint8_t)(len_bits & 0xffu);
      p[1] = (uint8_t)((len_bits >> 8) & 0xffu);
    } else {
      p[0] = (uint8_t)((len_bits >> 8) & 0xffu);
      p[1] = (uint8_t)(len_bits & 0xffu);
    }
  }
}

SJ_OPT_UNUSED_INLINE int
sj_common_bs_write_aligned_zeros(uint8_t *bs, uint32_t nbytes,
                                 void (*fallback_write_bits)(void *, const uint8_t *, uint32_t, uint8_t))
{
  static const uint8_t k_zeros[4] = { 0u, 0u, 0u, 0u };
  uint32_t bits = (SJ_ABI_RD(uint32_t, bs, SJ_RAK_BS_OFF_BITS_USED) + 7u) & ~7u;
  uint32_t alloc = SJ_ABI_RD(uint32_t, bs, SJ_RAK_BS_OFF_BITS_ALLOC);
  uint8_t *data = (uint8_t *)sj_abi_rd_ptr(bs, SJ_RAK_BS_OFF_DATA);
  uint32_t nbits = nbytes << 3;
  SJ_ABI_WR(uint32_t, bs, SJ_RAK_BS_OFF_BITS_USED, bits);
  if (data && bits + nbits <= alloc) {
    uint8_t *p = data + (bits >> 3);
    p[0] = 0u;
    p[1] = 0u;
    if (nbytes == 4u) {
      p[2] = 0u;
      p[3] = 0u;
    }
    SJ_ABI_WR(uint32_t, bs, SJ_RAK_BS_OFF_BITS_USED, bits + nbits);
    return 1;
  }
  if (fallback_write_bits) {
    fallback_write_bits(bs, k_zeros, nbits, 1u);
    return 1;
  }
  return 0;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE void sj_common_bs_buf_write_bit(uint8_t *buf,
                                                     uint32_t *bit_pos,
                                                     int bit)
{
  uint32_t bp = *bit_pos;
  uint32_t byte_i = bp >> 3;
  uint32_t bit_mod = bp & 7u;
  if (bit_mod == 0u)
    buf[byte_i] = 0u;
  if (bit)
    buf[byte_i] |= (uint8_t)(0x80u >> bit_mod);
  *bit_pos = bp + 1u;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE void sj_common_bs_buf_write_bits_u8_ra(uint8_t *buf,
                                                            uint32_t *bit_pos,
                                                            uint8_t val,
                                                            uint32_t nbits)
{
  uint32_t k;
  for (k = 0u; k < nbits; k++) {
    uint32_t shift = (nbits - 1u) - k;
    sj_common_bs_buf_write_bit(buf, bit_pos, (int)((val >> shift) & 1u));
  }
}

SJ_OPT_UNUSED_INLINE void sj_common_bs_buf_write_u32_wire(uint8_t *buf,
                                                          uint32_t *bit_pos,
                                                          uint32_t val,
                                                          int is_net_order)
{
  uint32_t w = is_net_order ? val : __builtin_bswap32(val);
  uint32_t bp = *bit_pos;
  uint32_t byte_i = bp >> 3;
  uint32_t bit_mod = bp & 7u;
  if (bit_mod == 0u) {
    memcpy(buf + byte_i, &w, 4u);
    *bit_pos = bp + 32u;
  } else {
    const uint8_t *sb = (const uint8_t *)&w;
    uint32_t rshift = bit_mod;
    uint32_t lshift = 8u - bit_mod;
    buf[byte_i + 0u] |= (uint8_t)(sb[0] >> rshift);
    buf[byte_i + 1u]  = (uint8_t)((sb[0] << lshift) | (sb[1] >> rshift));
    buf[byte_i + 2u]  = (uint8_t)((sb[1] << lshift) | (sb[2] >> rshift));
    buf[byte_i + 3u]  = (uint8_t)((sb[2] << lshift) | (sb[3] >> rshift));
    buf[byte_i + 4u]  = (uint8_t)(sb[3] << lshift);
    *bit_pos = bp + 32u;
  }
}

/* Opt 71E-3: Zero-alloc bit-exact cEntity::SerializeTags wire encoder. */
SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int
sj_common_ent_serialize_tags_encode(const uint32_t *cur, uint32_t n_cur,
                                    const uint32_t *prev, uint32_t n_prev,
                                    int has_prev_vec, uint8_t dirty_flag,
                                    uint8_t ever_tags_bit, uint8_t full_sync,
                                    int is_net_order, uint8_t *out_buf,
                                    uint32_t out_cap_bits, uint32_t *io_bit_pos)
{
  uint32_t bp;
  if (!out_buf || !io_bit_pos)
    return -1;
  bp = *io_bit_pos;

  if ((ever_tags_bit == 0u || full_sync == 0u) && dirty_flag == 0u) {
    if (bp + 3u > out_cap_bits) return -1;
    sj_common_bs_buf_write_bit(out_buf, &bp, 0);
    sj_common_bs_buf_write_bit(out_buf, &bp, 0);
    sj_common_bs_buf_write_bit(out_buf, &bp, 0);
    *io_bit_pos = bp;
    return 0;
  }
  if (n_cur > 63u || n_prev > 63u)
    return -1;

  if (!has_prev_vec || n_prev == 0u) {
    if (n_cur == 0u) {
      if (full_sync) {
        if (bp + 2u > out_cap_bits) return -1;
        sj_common_bs_buf_write_bit(out_buf, &bp, 0);
        sj_common_bs_buf_write_bit(out_buf, &bp, 1);
        *io_bit_pos = bp;
        return 1;
      } else {
        if (bp + 3u > out_cap_bits) return -1;
        sj_common_bs_buf_write_bit(out_buf, &bp, 0);
        sj_common_bs_buf_write_bit(out_buf, &bp, 0);
        sj_common_bs_buf_write_bit(out_buf, &bp, 0);
        *io_bit_pos = bp;
        return 0;
      }
    }
    {
      uint32_t i;
      if (bp + 8u + n_cur * 32u > out_cap_bits) return -1;
      sj_common_bs_buf_write_bit(out_buf, &bp, 1);
      sj_common_bs_buf_write_bit(out_buf, &bp, 1);
      sj_common_bs_buf_write_bits_u8_ra(out_buf, &bp, (uint8_t)n_cur, 6u);
      for (i = 0u; i < n_cur; i++)
        sj_common_bs_buf_write_u32_wire(out_buf, &bp, cur[i], is_net_order);
      *io_bit_pos = bp;
      return 1;
    }
  }

  if (n_cur == 0u) {
    if (bp + 2u > out_cap_bits) return -1;
    sj_common_bs_buf_write_bit(out_buf, &bp, 0);
    sj_common_bs_buf_write_bit(out_buf, &bp, 1);
    *io_bit_pos = bp;
    return 1;
  }

  if (full_sync) {
    uint32_t i;
    if (bp + 8u + n_cur * 32u > out_cap_bits) return -1;
    sj_common_bs_buf_write_bit(out_buf, &bp, 1);
    sj_common_bs_buf_write_bit(out_buf, &bp, 1);
    sj_common_bs_buf_write_bits_u8_ra(out_buf, &bp, (uint8_t)n_cur, 6u);
    for (i = 0u; i < n_cur; i++)
      sj_common_bs_buf_write_u32_wire(out_buf, &bp, cur[i], is_net_order);
    *io_bit_pos = bp;
    return 1;
  }

  {
    uint32_t out_tags[64];
    uint32_t n_out = 0u, ic = 0u, ip = 0u, k;
    while (ic < n_cur) {
      if (ip < n_prev && cur[ic] >= prev[ip]) {
        if (cur[ic] == prev[ip])
          ic++;
        ip++;
      } else {
        out_tags[n_out++] = cur[ic++];
      }
    }
    if (n_out < n_cur) {
      ic = 0u;
      ip = 0u;
      while (ic < n_cur && ip < n_prev) {
        if (cur[ic] < prev[ip]) ic++;
        else if (cur[ic] > prev[ip]) ip++;
        else { out_tags[n_out++] = cur[ic++]; ip++; }
      }
    }
    if (bp + 8u + n_out * 32u > out_cap_bits) return -1;
    sj_common_bs_buf_write_bit(out_buf, &bp, 1);
    sj_common_bs_buf_write_bit(out_buf, &bp, 1);
    sj_common_bs_buf_write_bits_u8_ra(out_buf, &bp, (uint8_t)n_out, 6u);
    for (k = 0u; k < n_out; k++)
      sj_common_bs_buf_write_u32_wire(out_buf, &bp, out_tags[k], is_net_order);
    *io_bit_pos = bp;
    return 1;
  }
}

SJ_OPT_UNUSED_INLINE int sj_common_bs_fast_copy_reset(uint8_t *dst_data,
                                                      uint32_t dst_alloc_bits,
                                                      uint32_t *dst_bits_used,
                                                      uint32_t *dst_read_off,
                                                      const uint8_t *src_data,
                                                      uint32_t src_bits_used,
                                                      uint32_t *src_read_off)
{
  uint32_t nbytes;
  if (!dst_data || !dst_bits_used || !dst_read_off || !src_read_off)
    return 0;
  if (*dst_bits_used != 0u || *src_read_off != 0u)
    return 0;
  if (src_bits_used == 0u)
    return 1;
  if (!src_data || src_bits_used > dst_alloc_bits)
    return 0;
  nbytes = (src_bits_used + 7u) >> 3;
  memcpy(dst_data, src_data, nbytes);
  if ((src_bits_used & 7u) != 0u) {
    uint8_t mask = (uint8_t)(0xffu << (8u - (src_bits_used & 7u)));
    dst_data[nbytes - 1u] &= mask;
  }
  *dst_bits_used = src_bits_used;
  *src_read_off = src_bits_used;
  return 1;
}

/* Opt 75C: Sparse pre-serialize dirty replica tracking & vismask planners. */
SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE void sj_common_rm3_preser_record(SjRm3PreSerDirtyR34 *st,
                                                      void *rep)
{
  if (!st || !rep)
    return;
  st->any_set = 1;
  if (st->overflow)
    return;
  if (!st->items || st->cnt >= st->cap) {
    st->overflow = 1;
    return;
  }
  st->items[st->cnt++] = rep;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE void sj_common_rm3_preser_remove(SjRm3PreSerDirtyR34 *st,
                                                      void *rep)
{
  uint32_t i;
  if (!st || !rep || !st->items || st->cnt == 0u)
    return;
  for (i = 0u; i < st->cnt; i++) {
    if (st->items[i] == rep) {
      st->cnt--;
      st->items[i] = st->items[st->cnt];
      return;
    }
  }
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE uint32_t
sj_common_rm3_preser_drain(SjRm3PreSerDirtyR34 *st,
                           void *const *all_reps,
                           uint32_t all_cnt,
                           size_t preser_dirty_off)
{
  uint32_t i, cleared = 0u;
  if (!st || !st->any_set)
    return 0u;
  if (!st->overflow && st->items) {
    for (i = 0u; i < st->cnt; i++) {
      uint8_t *r = (uint8_t *)st->items[i];
      if (r) {
        SJ_ABI_WR(uint8_t, r, preser_dirty_off, 0u);
        cleared++;
      }
    }
  } else if (all_reps) {
    for (i = 0u; i < all_cnt; i++) {
      uint8_t *r = (uint8_t *)all_reps[i];
      if (r) {
        SJ_ABI_WR(uint8_t, r, preser_dirty_off, 0u);
        cleared++;
      }
    }
  }
  st->cnt = 0u;
  st->any_set = 0;
  st->overflow = 0;
  return cleared;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int
sj_common_rm3_vismask_plan_ex(uint64_t new_mask, uint64_t changed_bits,
                              const uint32_t slot_sizes[64],
                              int *out_rem_bits, int *out_n_rem,
                              int *out_ins_bits, int *out_n_ins,
                              int *out_skipped_empty)
{
  uint64_t rem = changed_bits;
  int nr = 0, ni = 0, skipped = 0;
  while (rem != 0ULL) {
    int b = __builtin_ctzll(rem);
    uint64_t bit = 1ULL << b;
    rem &= rem - 1ULL;
    if ((new_mask & bit) != 0ULL) {
      if (slot_sizes && slot_sizes[b] == 0u) {
        skipped++;
      } else {
        if (out_rem_bits) out_rem_bits[nr] = b;
        nr++;
      }
    } else {
      if (out_ins_bits) out_ins_bits[ni] = b;
      ni++;
    }
  }
  if (out_n_rem) *out_n_rem = nr;
  if (out_n_ins) *out_n_ins = ni;
  if (out_skipped_empty) *out_skipped_empty = skipped;
  return nr + ni;
}

/* =========================================================================
** 6. Portable NetVar Dirty-Bitset, Scalar Apply & Event/Sleep Skip Kernels
** ========================================================================= */

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE void sj_common_nv_bitset_set(uint64_t mask[4], uint32_t idx)
{
  if (idx < 256u)
    mask[idx >> 6] |= (1ULL << (idx & 63u));
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE void sj_common_nv_bitset_clear(uint64_t mask[4], uint32_t idx)
{
  if (idx < 256u)
    mask[idx >> 6] &= ~(1ULL << (idx & 63u));
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE uint64_t sj_common_nv_bitset_any4(const uint64_t mask[4])
{
  return mask[0] | mask[1] | mask[2] | mask[3];
}

SJ_OPT_UNUSED_INLINE int sj_common_nv_scalar_apply_num(uint8_t *nv,
                                                       int nv_kind,
                                                       double v)
{
  int changed = 0;
  if (!nv)
    return 0;
  switch (nv_kind) {
  case 0: {
    float fv = (float)v;
    float old = SJ_ABI_RD(float, nv, SJ_NETVAR_OFF_VAL);
    if (!(fv == old)) {
      SJ_ABI_WR(float, nv, SJ_NETVAR_OFF_VAL, fv);
      changed = 1;
    }
    break;
  }
  case 1: {
    uint8_t val = (uint8_t)(int32_t)v;
    if (SJ_ABI_RD(uint8_t, nv, SJ_NETVAR_OFF_VAL) != val) {
      SJ_ABI_WR(uint8_t, nv, SJ_NETVAR_OFF_VAL, val);
      changed = 1;
    }
    break;
  }
  case 2: {
    int16_t val = (int16_t)(int32_t)v;
    if (SJ_ABI_RD(int16_t, nv, SJ_NETVAR_OFF_VAL) != val) {
      SJ_ABI_WR(int16_t, nv, SJ_NETVAR_OFF_VAL, val);
      changed = 1;
    }
    break;
  }
  case 3: {
    uint16_t val = (uint16_t)(int32_t)v;
    if (SJ_ABI_RD(uint16_t, nv, SJ_NETVAR_OFF_VAL) != val) {
      SJ_ABI_WR(uint16_t, nv, SJ_NETVAR_OFF_VAL, val);
      changed = 1;
    }
    break;
  }
  case 4: {
    int32_t val = (int32_t)v;
    if (SJ_ABI_RD(int32_t, nv, SJ_NETVAR_OFF_VAL) != val) {
      SJ_ABI_WR(int32_t, nv, SJ_NETVAR_OFF_VAL, val);
      changed = 1;
    }
    break;
  }
  case 5: {
    uint32_t val = (uint32_t)(int64_t)v;
    if (SJ_ABI_RD(uint32_t, nv, SJ_NETVAR_OFF_VAL) != val) {
      SJ_ABI_WR(uint32_t, nv, SJ_NETVAR_OFF_VAL, val);
      changed = 1;
    }
    break;
  }
  default:
    return -1;
  }
  return (changed ||
          (SJ_ABI_RD(uint8_t, nv, SJ_NETVAR_OFF_DIRTY_FLAGS) & SJ_NV_FLAG_LOCAL_SET))
             ? 1
             : 0;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_nv_scalar_apply_bool(uint8_t *nv, int b)
{
  uint8_t val;
  int changed = 0;
  if (!nv)
    return 0;
  val = (b != 0) ? 1u : 0u;
  if (SJ_ABI_RD(uint8_t, nv, SJ_NETVAR_OFF_VAL) != val) {
    SJ_ABI_WR(uint8_t, nv, SJ_NETVAR_OFF_VAL, val);
    changed = 1;
  }
  return (changed ||
          (SJ_ABI_RD(uint8_t, nv, SJ_NETVAR_OFF_DIRTY_FLAGS) & SJ_NV_FLAG_LOCAL_SET))
             ? 1
             : 0;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_nv_scalar_apply_hash(uint8_t *nv,
                                                        uint32_t hash)
{
  SjDstHashedString *hs;
  int changed = 0;
  if (!nv)
    return 0;
  hs = SJ_ABI_PTR(SjDstHashedString, nv, SJ_NETVAR_OFF_VAL);
  if (hs->hash != hash) {
    hs->hash = hash;
    hs->pad04 = 0u;
    hs->str = NULL;
    changed = 1;
  }
  return (changed ||
          (SJ_ABI_RD(uint8_t, nv, SJ_NETVAR_OFF_DIRTY_FLAGS) & SJ_NV_FLAG_LOCAL_SET))
             ? 1
             : 0;
}

SJ_OPT_UNUSED_INLINE int sj_common_nv_apply_f32_local_mode(uint8_t *nv,
                                                           float v,
                                                           int is_local)
{
  if (is_local) {
    uint8_t fl = SJ_ABI_RD(uint8_t, nv, SJ_NETVAR_OFF_DIRTY_FLAGS);
    SJ_ABI_WR(float, nv, SJ_NETVAR_OFF_VAL, v);
    if (fl != (uint8_t)(SJ_NV_FLAG_EVENT_PENDING | SJ_NV_FLAG_WIRE_DIRTY | SJ_NV_FLAG_NONDEFAULT))
      SJ_ABI_WR(uint8_t, nv, SJ_NETVAR_OFF_DIRTY_FLAGS,
                (uint8_t)(fl | SJ_NV_FLAG_LOCAL_SET | SJ_NV_FLAG_NONDEFAULT));
    return 0;
  }
  if (SJ_ABI_RD(float, nv, SJ_NETVAR_OFF_VAL) != v) {
    SJ_ABI_WR(float, nv, SJ_NETVAR_OFF_VAL, v);
    return 1;
  }
  return (SJ_ABI_RD(uint8_t, nv, SJ_NETVAR_OFF_DIRTY_FLAGS) & SJ_NV_FLAG_LOCAL_SET) ? 1 : 0;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_nv_apply_u8_local_mode(uint8_t *nv,
                                                          uint8_t v,
                                                          int is_local)
{
  if (is_local) {
    uint8_t fl = SJ_ABI_RD(uint8_t, nv, SJ_NETVAR_OFF_DIRTY_FLAGS);
    SJ_ABI_WR(uint8_t, nv, SJ_NETVAR_OFF_VAL, v);
    if (fl != (uint8_t)(SJ_NV_FLAG_EVENT_PENDING | SJ_NV_FLAG_WIRE_DIRTY | SJ_NV_FLAG_NONDEFAULT))
      SJ_ABI_WR(uint8_t, nv, SJ_NETVAR_OFF_DIRTY_FLAGS,
                (uint8_t)(fl | SJ_NV_FLAG_LOCAL_SET | SJ_NV_FLAG_NONDEFAULT));
    return 0;
  }
  if (SJ_ABI_RD(uint8_t, nv, SJ_NETVAR_OFF_VAL) != v) {
    SJ_ABI_WR(uint8_t, nv, SJ_NETVAR_OFF_VAL, v);
    return 1;
  }
  return (SJ_ABI_RD(uint8_t, nv, SJ_NETVAR_OFF_DIRTY_FLAGS) & SJ_NV_FLAG_LOCAL_SET) ? 1 : 0;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_nv_apply_u16_local_mode(uint8_t *nv,
                                                           uint16_t v,
                                                           int is_local)
{
  if (is_local) {
    uint8_t fl = SJ_ABI_RD(uint8_t, nv, SJ_NETVAR_OFF_DIRTY_FLAGS);
    SJ_ABI_WR(uint16_t, nv, SJ_NETVAR_OFF_VAL, v);
    if (fl != (uint8_t)(SJ_NV_FLAG_EVENT_PENDING | SJ_NV_FLAG_WIRE_DIRTY | SJ_NV_FLAG_NONDEFAULT))
      SJ_ABI_WR(uint8_t, nv, SJ_NETVAR_OFF_DIRTY_FLAGS,
                (uint8_t)(fl | SJ_NV_FLAG_LOCAL_SET | SJ_NV_FLAG_NONDEFAULT));
    return 0;
  }
  if (SJ_ABI_RD(uint16_t, nv, SJ_NETVAR_OFF_VAL) != v) {
    SJ_ABI_WR(uint16_t, nv, SJ_NETVAR_OFF_VAL, v);
    return 1;
  }
  return (SJ_ABI_RD(uint8_t, nv, SJ_NETVAR_OFF_DIRTY_FLAGS) & SJ_NV_FLAG_LOCAL_SET) ? 1 : 0;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_nv_apply_u32_local_mode(uint8_t *nv,
                                                           uint32_t v,
                                                           int is_local)
{
  if (is_local) {
    uint8_t fl = SJ_ABI_RD(uint8_t, nv, SJ_NETVAR_OFF_DIRTY_FLAGS);
    SJ_ABI_WR(uint32_t, nv, SJ_NETVAR_OFF_VAL, v);
    if (fl != (uint8_t)(SJ_NV_FLAG_EVENT_PENDING | SJ_NV_FLAG_WIRE_DIRTY | SJ_NV_FLAG_NONDEFAULT))
      SJ_ABI_WR(uint8_t, nv, SJ_NETVAR_OFF_DIRTY_FLAGS,
                (uint8_t)(fl | SJ_NV_FLAG_LOCAL_SET | SJ_NV_FLAG_NONDEFAULT));
    return 0;
  }
  if (SJ_ABI_RD(uint32_t, nv, SJ_NETVAR_OFF_VAL) != v) {
    SJ_ABI_WR(uint32_t, nv, SJ_NETVAR_OFF_VAL, v);
    return 1;
  }
  return (SJ_ABI_RD(uint8_t, nv, SJ_NETVAR_OFF_DIRTY_FLAGS) & SJ_NV_FLAG_LOCAL_SET) ? 1 : 0;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_set_pristine_can_skip_nv(uint64_t node_count,
                                                            uint8_t ever_dirty,
                                                            uint8_t cur_dirty)
{
  return (node_count == 0ULL || (ever_dirty == 0u && cur_dirty == 0u)) ? 1 : 0;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_nv_preflush_should_skip_cache(uint8_t post_flushed,
                                                                 int has_existing_cache)
{
  return (post_flushed == 0u && !has_existing_cache) ? 1 : 0;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_nv_pristine_tail_pop(void **q_beg,
                                                        void ***q_end_ptr,
                                                        const void *ent)
{
  int popped = 0;
  if (!q_beg || !q_end_ptr || !ent)
    return 0;
  while (*q_end_ptr > q_beg && *(*q_end_ptr - 1) == ent) {
    (*q_end_ptr)--;
    popped++;
  }
  return popped;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_push_event_skip_decide(int stock_ok,
                                                          int has_any_field,
                                                          int has_listener_key)
{
  return (stock_ok && has_any_field == 0 && has_listener_key == 0) ? 1 : 0;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_push_all_events_skip_decide(int stock_ok,
                                                               int has_any_field,
                                                               int listeners_empty)
{
  return (stock_ok && has_any_field == 0 && listeners_empty == 1) ? 1 : 0;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_push_event_skip_decide_ex(int stock_ok,
                                                             int has_method_override,
                                                             int has_listener,
                                                             int sg_listens,
                                                             int brain_listens)
{
  return (stock_ok && has_method_override == 0 && has_listener == 0 &&
          sg_listens == 0 && brain_listens == 0) ? 1 : 0;
}

/* Opt 43: Klei Class(Base, ...) shallow-copy metatable verification decision. */
SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_ev_verify_class_method_decide(int raw_is_nil,
                                                                 int raw_matches_stock,
                                                                 int mt_is_table,
                                                                 int mt_index_is_self,
                                                                 int mt_method_matches_stock,
                                                                 int events_is_plain_table)
{
  if (!events_is_plain_table)
    return 0;
  if (raw_matches_stock)
    return 1;
  if (!raw_is_nil)
    return 0;
  return (mt_is_table && mt_index_is_self && mt_method_matches_stock) ? 1 : 0;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_entity_sleep_skip_decide(int stock_ok,
                                                            int has_any_field,
                                                            int has_sleep_listener,
                                                            int comps_no_sleep)
{
  return (stock_ok && has_any_field == 0 &&
          has_sleep_listener == 0 && comps_no_sleep == 1) ? 1 : 0;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_entity_wake_skip_decide(int stock_ok,
                                                           int has_any_field,
                                                           int has_wake_listener,
                                                           int comps_empty)
{
  return (stock_ok && has_any_field == 0 &&
          has_wake_listener == 0 && comps_empty == 1) ? 1 : 0;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_wake_skip_clear_pending_decide(int stock_ok,
                                                                  int mt_no_newindex,
                                                                  int has_any_field,
                                                                  int has_ev,
                                                                  int comps_no_wake)
{
  return (stock_ok && mt_no_newindex && has_any_field == 0 &&
          has_ev == 0 && comps_no_wake == 1) ? 1 : 0;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_sleep_unchanged_skip_decide(int num_clients,
                                                               int prev_state,
                                                               int final_state,
                                                               int cur_is_sleeping)
{
  int want_sleep;
  if (num_clients != 1 || prev_state != 0)
    return 0;
  want_sleep = (final_state == 1 || final_state == 4) ? 1 : 0;
  return (want_sleep == (cur_is_sleeping ? 1 : 0)) ? 1 : 0;
}

/* Opt 71B: Hoisted ServerSleepPred::operator() distance & vismask evaluator. */
SJ_OPT_UNUSED_INLINE int
sj_common_server_sleep_pred_eval(const SjFlushClientSnap *snap,
                                 const void *ent,
                                 const void *root_ent,
                                 float root_x, float root_z,
                                 int has_net,
                                 uint64_t cur_vismask,
                                 uint8_t cur_sleeping,
                                 int (*is_descendant_of)(const void *ent, const void *anc),
                                 uint64_t *out_awake_mask,
                                 uint8_t *out_should_sleep)
{
  static const float k_wake_r2  = 4096.0f;         /* 64.0^2 */
  static const float k_sleep_r2 = 5898.240234375f; /* 76.8^2 */
  uint64_t awake_mask = 0ULL;
  uint8_t should_sleep;
  uint32_t i;

  if (!snap || !snap->valid || !out_awake_mask || !out_should_sleep)
    return 0;
  (void)root_ent;

  if (snap->count == 0u) {
    *out_awake_mask = 0ULL;
    *out_should_sleep = 1u;
    return 1;
  }

  if (has_net) {
    for (i = 0u; i < snap->count; i++) {
      const SjFlushClientEntry *ce = &snap->entries[i];
      if (is_descendant_of && is_descendant_of(ent, ce->player_ent)) {
        awake_mask |= ce->client_bit;
        continue;
      }
      {
        int is_sleeping_for_c = ((cur_vismask & ce->client_bit) != 0ULL) ? 1 : 0;
        float thresh = is_sleeping_for_c ? k_wake_r2 : k_sleep_r2;
        float dx = root_x - ce->px;
        float dz = root_z - ce->pz;
        float d2 = dx * dx + dz * dz;
        if (!(d2 > thresh))
          awake_mask |= ce->client_bit;
      }
    }
    should_sleep = (awake_mask == 0ULL) ? 1u : 0u;
  } else {
    should_sleep = 1u;
    for (i = 0u; i < snap->count; i++) {
      const SjFlushClientEntry *ce = &snap->entries[i];
      float thresh = cur_sleeping ? k_wake_r2 : k_sleep_r2;
      float dx = root_x - ce->px;
      float dz = root_z - ce->pz;
      float d2 = dx * dx + dz * dz;
      if (!(d2 > thresh)) {
        should_sleep = 0u;
        break;
      }
    }
  }

  *out_awake_mask = awake_mask;
  *out_should_sleep = should_sleep;
  return 1;
}

#endif /* SJ_OPT_CACHES_RM3_H */
