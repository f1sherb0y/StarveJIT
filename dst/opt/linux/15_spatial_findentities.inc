/* =========================================================================
** Opt 17: Zero-Copy SpatialHash Cell Iteration + Sim::FindEntities rawgeti
** ========================================================================= */

#include "../sj_dst_find_order.h"

#define SJ_SIM_PROXY_LIN_OFF_SIM 0x00u /* cSimLuaProxy::mSim (cSimulation*) */

_Static_assert(SJ_ENT_LIN_OFF_TAGSET + offsetof(SjDstTagSet, data) == 0x150u,
               "cEntity::mTags.data Linux offset");
_Static_assert(SJ_ENT_LIN_OFF_TAGSET + offsetof(SjDstTagSet, count) == 0x160u,
               "cEntity::mTags.count Linux offset");
_Static_assert(SJ_ENT_LIN_OFF_TAGSET + offsetof(SjDstTagSet, dirty) == SJ_ENT_LIN_OFF_TAGS_DIRTY,
               "cEntity::mTags.dirty Linux offset");

SJ_OPT_API void sj_find_ent_sort_items(SjFindEntItem *items, size_t n)
{
  if (g_opt_findents_v4_r30)
    sj_fe_order(items, n);
  else if (items && n > 1)
    sj_find_ent_stock_sort(items, n);
}

/* Exact lower_bound on (cx, cz) matching 0x1b5f80 (used by Opt 17, 44, 60A, 60C). */
SJ_OPT_API const SjSpatialCell *sj_spatial_lower_bound(const SjSpatialCell *begin,
                                                       const SjSpatialCell *end,
                                                       int32_t cx, int32_t cz)
{
  size_t lo = 0, hi = (end > begin) ? (size_t)(end - begin) : 0;
  while (lo < hi) {
    size_t mid = lo + ((hi - lo) >> 1);
    const SjSpatialCell *c = &begin[mid];
    if (c->cx < cx || (c->cx == cx && c->cz < cz))
      lo = mid + 1;
    else
      hi = mid;
  }
  return begin + lo;
}

#ifdef STARVEJIT_OPT_UNIT_TEST
SJ_OPT_API const SjSpatialCell *sj_spatial_find_cell(const SjSpatialCell *begin,
                                                     const SjSpatialCell *end,
                                                     int32_t cx, int32_t cz)
{
  const SjSpatialCell *c = sj_spatial_lower_bound(begin, end, cx, cz);
  if (c < end && c->cx == cx && c->cz == cz)
    return c;
  return NULL;
}
#endif

#ifndef STARVEJIT_OPT_UNIT_TEST
static void sj_sim_find_entities_fill(lua_State *L, int ents_idx,
                                      uint8_t *const *begin,
                                      uint8_t *const *end)
{
  ptrdiff_t cnt = end - begin;
  int has_mt;

  if (cnt <= 0) {
    lua_createtable(L, 0, 0);
    return;
  }

  has_mt = lua_getmetatable(L, ents_idx);
  if (has_mt) lua_pop(L, 1);

#ifdef STARVEJIT_HAS_TABLE_HELPERS
  if (!has_mt && cnt <= (ptrdiff_t)INT32_MAX) {
    uint32_t stack_buf[1024];
    uint32_t *guids = stack_buf;
    ptrdiff_t i;
    if (cnt > 1024)
      guids = (uint32_t *)malloc((size_t)cnt * sizeof(uint32_t));
    if (guids) {
      for (i = 0; i < cnt; i++)
        guids[i] = SJ_ABI_RD(uint32_t, begin[i], SJ_ENT_OFF_GUID);
      starvejit_table_gather_ints(L, ents_idx, guids, (int)cnt);
      if (guids != stack_buf)
        free(guids);
      return;
    }
  }
#endif

  lua_createtable(L, (cnt > (ptrdiff_t)INT32_MAX) ? INT32_MAX : (int)cnt, 0);
  {
    int out_i = 1;
    uint8_t *const *it;
    if (!has_mt) {
      for (it = begin; it < end; it++, out_i++) {
        uint32_t guid = SJ_ABI_RD(uint32_t, *it, SJ_ENT_OFF_GUID);
        if (guid <= (uint32_t)INT32_MAX) {
          lua_rawgeti(L, ents_idx, (int)guid);
        } else {
          lua_pushnumber(L, (lua_Number)guid);
          lua_rawget(L, ents_idx);
        }
        lua_rawseti(L, -2, out_i);
      }
    } else {
      for (it = begin; it < end; it++, out_i++) {
        uint32_t guid = SJ_ABI_RD(uint32_t, *it, SJ_ENT_OFF_GUID);
        lua_pushnumber(L, (lua_Number)guid);
        lua_gettable(L, ents_idx);
        lua_rawseti(L, -2, out_i);
      }
    }
  }
}
#endif

static int install_opt_find_entities(void)
{
  /* 0x1be95c in cEntityManager::FindEntities (zero-copy SpatialHash cell) */
  static const uint8_t p_fe_copy[16] = {
    0x48,0x8b,0x43,0x10,0x48,0x8b,0x73,0x08,0x48,0x89,0xc7,0x48,0x29,0xf7,0x48,0x89
  };
  static const uint8_t p_fe_post[12] = {
    0x48,0x85,0xed,0x0f,0x84,0x47,0xfd,0xff,0xff,0x48,0x89,0xef
  };
  /* 0x1be95c inline zero-copy replacement (38 bytes):
       mov rbp, [rbx+0x08]           ; cell->begin
       mov rcx, [rbx+0x10]           ; cell->end
       cmp rbp, rcx
       je  0x1be8f7                  ; empty cell -> next cell (rel32 = -0x76)
       mov [rsp+0x50], rcx           ; loop end
       mov [rsp+0x70], r13           ; save SpatialHash*
       mov qword ptr [rsp+0x78], 0   ; NULL -> skip operator delete at 0x1beba7
       jmp 0x1be9d8                  ; enter stock entity loop (rel8 = +0x56) */
  static const uint8_t patch_fe_copy[38] = {
    0x48,0x8b,0x6b,0x08,
    0x48,0x8b,0x4b,0x10,
    0x48,0x39,0xcd,
    0x0f,0x84,0x8a,0xff,0xff,0xff,
    0x48,0x89,0x4c,0x24,0x50,
    0x4c,0x89,0x6c,0x24,0x70,
    0x48,0xc7,0x44,0x24,0x78,0x00,0x00,0x00,0x00,
    0xeb,0x56
  };

  /* 0x1b6f52 in UpdateEntitySleepState / CheckSleepers (zero-copy cell) */
  static const uint8_t p_cs_copy[16] = {
    0x48,0x8b,0x45,0x10,0x48,0x8b,0x75,0x08,0x48,0x89,0xc7,0x48,0x29,0xf7,0x48,0x89
  };
  /* 0x1b6f52 inline zero-copy replacement (27 bytes):
       mov r15, [rbp+0x08]           ; cur = cell->begin
       mov rax, [rbp+0x10]           ; end = cell->end
       cmp r15, rax
       je  0x1b6efb                  ; empty cell -> next cell (rel32 = -0x68)
       mov r12d, ebx                 ; save cell_x
       mov rbx, rax                  ; end ptr
       xor ebp, ebp                  ; NULL -> skip operator delete on both exits
       jmp 0x1b6fd5                  ; enter stock functor loop (rel8 = +0x68) */
  static const uint8_t patch_cs_copy[27] = {
    0x4c,0x8b,0x7d,0x08,
    0x48,0x8b,0x45,0x10,
    0x49,0x39,0xc7,
    0x0f,0x84,0x98,0xff,0xff,0xff,
    0x41,0x89,0xdc,
    0x48,0x89,0xc3,
    0x31,0xed,
    0xeb,0x68
  };

  int ok = 0;

  if (opt_verify_bytes(DST_OFF_EM_FIND_ENT_COPY, p_fe_copy, sizeof(p_fe_copy), "find_ent_copy") &&
      opt_verify_bytes(DST_OFF_EM_FIND_ENT_POST_DEL, p_fe_post, sizeof(p_fe_post), "find_ent_post")) {
    /* Verify full 38B room by checking copy head (0x1be95c..0x1be9cf is 115B). */
    long pagesz = sysconf(_SC_PAGESIZE);
    uint8_t *site = (uint8_t *)(g_opt_pie + DST_OFF_EM_FIND_ENT_COPY);
    uintptr_t pstart = ((uintptr_t)site) & ~((uintptr_t)pagesz - 1);
    uintptr_t pend = (((uintptr_t)site + sizeof(patch_fe_copy)) + (uintptr_t)pagesz - 1) & ~((uintptr_t)pagesz - 1);
    if (mprotect((void *)pstart, pend - pstart, PROT_READ | PROT_WRITE | PROT_EXEC) == 0) {
      memcpy(site, patch_fe_copy, sizeof(patch_fe_copy));
      __builtin___clear_cache((char *)site, (char *)(site + sizeof(patch_fe_copy)));
      mprotect((void *)pstart, pend - pstart, PROT_READ | PROT_EXEC);
      ok = 1;
    }
  }

  if (opt_verify_bytes(DST_OFF_EM_SLEEP_CHECK_COPY, p_cs_copy, sizeof(p_cs_copy), "check_sleep_copy")) {
    long pagesz = sysconf(_SC_PAGESIZE);
    uint8_t *site = (uint8_t *)(g_opt_pie + DST_OFF_EM_SLEEP_CHECK_COPY);
    uintptr_t pstart = ((uintptr_t)site) & ~((uintptr_t)pagesz - 1);
    uintptr_t pend = (((uintptr_t)site + sizeof(patch_cs_copy)) + (uintptr_t)pagesz - 1) & ~((uintptr_t)pagesz - 1);
    if (mprotect((void *)pstart, pend - pstart, PROT_READ | PROT_WRITE | PROT_EXEC) == 0) {
      memcpy(site, patch_cs_copy, sizeof(patch_cs_copy));
      __builtin___clear_cache((char *)site, (char *)(site + sizeof(patch_cs_copy)));
      mprotect((void *)pstart, pend - pstart, PROT_READ | PROT_EXEC);
      ok = 1;
    }
  }

#ifndef STARVEJIT_OPT_UNIT_TEST
  {
    /* Opt 20B: patch at 0x1ce89e (before stock lua_createtable at 0x1ce8b4)
       so starvejit_table_gather_ints creates the result table once. */
    static const uint8_t p_sfe_create[16] = {
      0x48,0x8b,0x74,0x24,0x38,0x31,0xd2,0x48,0x89,0xef,0x48,0x2b,0x74,0x24,0x30,0x41
    };
    static const uint8_t p_sfe_after[12] = { SJ_LIN_SIG_SIM_FIND_ENT_AFTER };
    if (opt_verify_bytes(DST_OFF_SIM_FIND_ENT_CREATE, p_sfe_create, sizeof(p_sfe_create), "sim_find_ent_create") &&
        opt_verify_bytes(DST_OFF_SIM_FIND_ENT_AFTER, p_sfe_after, sizeof(p_sfe_after), "sim_find_ent_after")) {
      uint8_t *stub = opt_tramp_alloc(48);
      if (stub) {
        uintptr_t fn_fill = (uintptr_t)sj_sim_find_entities_fill;
        intptr_t rel = (intptr_t)((g_opt_pie + DST_OFF_SIM_FIND_ENT_AFTER) - (uintptr_t)(stub + 35));
        if (rel >= INT32_MIN && rel <= INT32_MAX) {
          int32_t r32 = (int32_t)rel;
          /* Stub (35 bytes):
               mov r12d, eax; mov rdi, rbp; mov esi, eax;
               mov rdx, [rsp+0x30]; mov rcx, [rsp+0x38];
               movabs rax, sj_sim_find_entities_fill; call rax; jmp 0x1ce932 */
          memset(stub, 0x90, 48);
          stub[0]  = 0x41; stub[1]  = 0x89; stub[2]  = 0xc4;
          stub[3]  = 0x48; stub[4]  = 0x89; stub[5]  = 0xef;
          stub[6]  = 0x89; stub[7]  = 0xc6;
          stub[8]  = 0x48; stub[9]  = 0x8b; stub[10] = 0x54; stub[11] = 0x24; stub[12] = 0x30;
          stub[13] = 0x48; stub[14] = 0x8b; stub[15] = 0x4c; stub[16] = 0x24; stub[17] = 0x38;
          stub[18] = 0x48; stub[19] = 0xb8;
          memcpy(stub + 20, &fn_fill, sizeof(fn_fill));
          stub[28] = 0xff; stub[29] = 0xd0;
          stub[30] = 0xe9;
          memcpy(stub + 31, &r32, sizeof(r32));
          if (opt_patch_mid_jmp(DST_OFF_SIM_FIND_ENT_CREATE, p_sfe_create,
                                sizeof(p_sfe_create), stub, 7, "sim_find_ent_create"))
            ok = 1;
        }
      }
    }
  }
#endif

  return ok;
}

/* =========================================================================
** Opt 60A: Fast SimProxy::FindEntities (0x1ce700) — Direct GCtab Tag Parse,
**          512-slot SDBM Tag Hash Cache, Column-Wise SpatialHash Scan,
**          Inline SSE2 Tag Match, L1 Scalar dist2 Sort, Cached Ents Gather
** ========================================================================= */

#define SJ_FIND_ENT_MAX_TAGS         16u
#define SJ_FIND_ENT_CLASSIFIED_HASH  0x321a0c13U

SJ_OPT_API uint8_t sj_tagset_has_tag_u32(const uint32_t *arr, uint32_t n,
                                         uint32_t target);

SJ_OPT_API int sj_find_ent_add_tag_unique(uint32_t *tags, uint32_t *io_cnt,
                                          uint32_t cap, uint32_t tag)
{
  uint32_t n = *io_cnt;
  uint32_t i;
  for (i = 0; i < n; i++) {
    if (tags[i] == tag)
      return 1;
  }
  if (n >= cap)
    return 0;
  tags[n] = tag;
  *io_cnt = n + 1u;
  return 1;
}

/* Exact match to SimProxy::FindEntities 0x1ce7eb..0x1cea40:
   If neither musttags nor mustoneoftags contains CLASSIFIED (0x321a0c13),
   automatically exclude CLASSIFIED by adding it to canttags. */
SJ_OPT_API void sj_find_ent_apply_classified_rule(const uint32_t *must, uint32_t n_must,
                                                  uint32_t *cant, uint32_t *io_n_cant,
                                                  uint32_t cant_cap,
                                                  const uint32_t *oneof, uint32_t n_oneof)
{
  uint32_t i;
  for (i = 0; i < n_must; i++) {
    if (must[i] == SJ_FIND_ENT_CLASSIFIED_HASH)
      return;
  }
  for (i = 0; i < n_oneof; i++) {
    if (oneof[i] == SJ_FIND_ENT_CLASSIFIED_HASH)
      return;
  }
  (void)sj_find_ent_add_tag_unique(cant, io_n_cant, cant_cap,
                                   SJ_FIND_ENT_CLASSIFIED_HASH);
}

/* Exact match to cEntityManager::FindEntities 0x1bea67..0x1beac6:
   1. oneof (if non-empty): entity must have at least one tag in oneof.
   2. must  (if non-empty): entity must have all tags in must.
   3. cant  (if non-empty): entity must have none of the tags in cant. */
SJ_OPT_API int sj_find_ent_match_tags_u32(const uint32_t *etags, uint32_t ecnt,
                                          const uint32_t *must, uint32_t n_must,
                                          const uint32_t *cant, uint32_t n_cant,
                                          const uint32_t *oneof, uint32_t n_oneof)
{
  uint32_t i;
  if (n_oneof > 0) {
    int hit = 0;
    if (ecnt == 0)
      return 0;
    for (i = 0; i < n_oneof; i++) {
      if (sj_tagset_has_tag_u32(etags, ecnt, oneof[i])) {
        hit = 1;
        break;
      }
    }
    if (!hit)
      return 0;
  }
  if (n_must > 0) {
    if (ecnt < n_must)
      return 0;
    for (i = 0; i < n_must; i++) {
      if (!sj_tagset_has_tag_u32(etags, ecnt, must[i]))
        return 0;
    }
  }
  if (n_cant > 0 && ecnt > 0) {
    for (i = 0; i < n_cant; i++) {
      if (sj_tagset_has_tag_u32(etags, ecnt, cant[i]))
        return 0;
    }
  }
  return 1;
}

/* Opt 61D-2: Inline SSE2 tag search shared by sj_find_ent_match_tags_u32 & scan loop. */
static inline int sj_find_ent_has_tag_inline(const uint32_t *arr, uint32_t n,
                                             uint32_t target)
{
  uint32_t i = 0;
  if (n >= 4u) {
    __m128i vt = _mm_set1_epi32((int)target);
    for (; i + 4u <= n; i += 4u) {
      __m128i v = _mm_loadu_si128((const __m128i *)(arr + i));
      if (_mm_movemask_epi8(_mm_cmpeq_epi32(v, vt)) != 0)
        return 1;
    }
  }
  for (; i < n; i++) {
    if (arr[i] == target)
      return 1;
  }
  return 0;
}

static inline int sj_find_ent_match_tags_inline(const uint32_t *etags, uint32_t ecnt,
                                                const uint32_t *must, uint32_t n_must,
                                                const uint32_t *cant, uint32_t n_cant,
                                                const uint32_t *oneof, uint32_t n_oneof)
{
  uint32_t i;
  if (n_oneof > 0) {
    int hit = 0;
    if (ecnt == 0)
      return 0;
    for (i = 0; i < n_oneof; i++) {
      if (sj_find_ent_has_tag_inline(etags, ecnt, oneof[i])) {
        hit = 1;
        break;
      }
    }
    if (!hit)
      return 0;
  }
  if (n_must > 0) {
    if (ecnt < n_must)
      return 0;
    for (i = 0; i < n_must; i++) {
      if (!sj_find_ent_has_tag_inline(etags, ecnt, must[i]))
        return 0;
    }
  }
  if (n_cant > 0 && ecnt > 0) {
    for (i = 0; i < n_cant; i++) {
      if (sj_find_ent_has_tag_inline(etags, ecnt, cant[i]))
        return 0;
    }
  }
  return 1;
}

/* Opt 61D-1: 8-slot GC-safe & mutation-safe FindEntities tag-table cache.
   Validates (tab, asize, n_elems) AND every element's (GCstr* ptr, hash, len)
   so in-place table mutations and GC pointer reuse are 100% impossible. */
#ifndef STARVEJIT_OPT_UNIT_TEST
#define SJ_FE_TAG_TAB_CACHE_SIZE 8u
#define SJ_FE_TAG_TAB_MAX_ELEMS  8u

typedef struct SjFeTagTabSlot {
  const void *tab;
  uint32_t    asize;
  uint32_t    n_elems;
  uint32_t    n_tags;
  uint8_t     valid;
  const void *str_ptrs[SJ_FE_TAG_TAB_MAX_ELEMS];
  uint32_t    str_hashes[SJ_FE_TAG_TAB_MAX_ELEMS];
  uint32_t    str_lens[SJ_FE_TAG_TAB_MAX_ELEMS];
  uint32_t    tags[SJ_FE_TAG_TAB_MAX_ELEMS];
} SjFeTagTabSlot;

typedef struct SjFeTagTabCache {
  SjFeTagTabSlot slots[SJ_FE_TAG_TAB_CACHE_SIZE];
  uint32_t       next_evict;
} SjFeTagTabCache;
#endif

SJ_OPT_API int sj_fe_tag_tab_cache_lookup(const SjFeTagTabCache *cache,
                                          const void *tab,
                                          uint32_t asize, uint32_t n_elems,
                                          const void *const *str_ptrs,
                                          const uint32_t *str_hashes,
                                          const uint32_t *str_lens,
                                          uint32_t *out_tags, uint32_t *out_cnt,
                                          uint32_t max_tags)
{
  uint32_t i, j;
  if (!cache || !tab || n_elems == 0 || n_elems > SJ_FE_TAG_TAB_MAX_ELEMS)
    return 0;
  for (i = 0; i < SJ_FE_TAG_TAB_CACHE_SIZE; i++) {
    const SjFeTagTabSlot *sl = &cache->slots[i];
    if (!sl->valid || sl->tab != tab || sl->asize != asize || sl->n_elems != n_elems)
      continue;
    if (sl->n_tags > max_tags)
      return 0;
    for (j = 0; j < n_elems; j++) {
      if (sl->str_ptrs[j] != str_ptrs[j] ||
          sl->str_hashes[j] != str_hashes[j] ||
          sl->str_lens[j] != str_lens[j])
        break;
    }
    if (j == n_elems) {
      memcpy(out_tags, sl->tags, sl->n_tags * sizeof(uint32_t));
      *out_cnt = sl->n_tags;
      return 1;
    }
  }
  return 0;
}

SJ_OPT_API void sj_fe_tag_tab_cache_insert(SjFeTagTabCache *cache,
                                           const void *tab,
                                           uint32_t asize, uint32_t n_elems,
                                           const void *const *str_ptrs,
                                           const uint32_t *str_hashes,
                                           const uint32_t *str_lens,
                                           const uint32_t *tags, uint32_t n_tags)
{
  uint32_t i, slot_idx;
  SjFeTagTabSlot *sl;
  if (!cache || !tab || n_elems == 0 || n_elems > SJ_FE_TAG_TAB_MAX_ELEMS ||
      n_tags > SJ_FE_TAG_TAB_MAX_ELEMS)
    return;
  slot_idx = SJ_FE_TAG_TAB_CACHE_SIZE;
  for (i = 0; i < SJ_FE_TAG_TAB_CACHE_SIZE; i++) {
    if (cache->slots[i].valid && cache->slots[i].tab == tab) {
      slot_idx = i;
      break;
    }
  }
  if (slot_idx == SJ_FE_TAG_TAB_CACHE_SIZE) {
    slot_idx = cache->next_evict & (SJ_FE_TAG_TAB_CACHE_SIZE - 1u);
    cache->next_evict = slot_idx + 1u;
  }
  sl = &cache->slots[slot_idx];
  sl->tab = tab;
  sl->asize = asize;
  sl->n_elems = n_elems;
  sl->n_tags = n_tags;
  sl->valid = 1u;
  memcpy(sl->str_ptrs, str_ptrs, n_elems * sizeof(const void *));
  memcpy(sl->str_hashes, str_hashes, n_elems * sizeof(uint32_t));
  memcpy(sl->str_lens, str_lens, n_elems * sizeof(uint32_t));
  if (n_tags > 0)
    memcpy(sl->tags, tags, n_tags * sizeof(uint32_t));
}

/* Opt 73B-3: 64-slot direct-mapped tag-table cache replacing 8-entry linear scan. */
#ifndef STARVEJIT_OPT_UNIT_TEST
#define SJ_FE_TAG_TAB_HT64_SIZE 64u
#define SJ_FE_TAG_TAB_HT64_MASK (SJ_FE_TAG_TAB_HT64_SIZE - 1u)

typedef struct SjFeTagTabHt64 {
  SjFeTagTabSlot slots[SJ_FE_TAG_TAB_HT64_SIZE];
} SjFeTagTabHt64;
#endif

static inline uint32_t sj_fe_tag_tab_ht64_idx(const void *tab)
{
  uintptr_t u = (uintptr_t)tab;
  return (uint32_t)(((u >> 4) ^ (u >> 10)) & SJ_FE_TAG_TAB_HT64_MASK);
}

SJ_OPT_API int sj_fe_tag_tab_ht64_lookup_r30(const SjFeTagTabHt64 *cache,
                                             const void *tab,
                                             uint32_t asize, uint32_t n_elems,
                                             const void *const *str_ptrs,
                                             const uint32_t *str_hashes,
                                             const uint32_t *str_lens,
                                             uint32_t *out_tags, uint32_t *out_cnt,
                                             uint32_t max_tags)
{
  const SjFeTagTabSlot *sl;
  uint32_t j;
  if (!cache || !tab || n_elems == 0 || n_elems > SJ_FE_TAG_TAB_MAX_ELEMS)
    return 0;
  sl = &cache->slots[sj_fe_tag_tab_ht64_idx(tab)];
  if (!sl->valid || sl->tab != tab || sl->asize != asize || sl->n_elems != n_elems)
    return 0;
  if (sl->n_tags > max_tags)
    return 0;
  for (j = 0u; j < n_elems; j++) {
    if (sl->str_ptrs[j] != str_ptrs[j] ||
        sl->str_hashes[j] != str_hashes[j] ||
        sl->str_lens[j] != str_lens[j])
      return 0;
  }
  memcpy(out_tags, sl->tags, sl->n_tags * sizeof(uint32_t));
  *out_cnt = sl->n_tags;
  return 1;
}

SJ_OPT_API void sj_fe_tag_tab_ht64_insert_r30(SjFeTagTabHt64 *cache,
                                              const void *tab,
                                              uint32_t asize, uint32_t n_elems,
                                              const void *const *str_ptrs,
                                              const uint32_t *str_hashes,
                                              const uint32_t *str_lens,
                                              const uint32_t *tags, uint32_t n_tags)
{
  SjFeTagTabSlot *sl;
  if (!cache || !tab || n_elems == 0 || n_elems > SJ_FE_TAG_TAB_MAX_ELEMS ||
      n_tags > SJ_FE_TAG_TAB_MAX_ELEMS)
    return;
  sl = &cache->slots[sj_fe_tag_tab_ht64_idx(tab)];
  sl->tab = tab;
  sl->asize = asize;
  sl->n_elems = n_elems;
  sl->n_tags = n_tags;
  sl->valid = 1u;
  memcpy(sl->str_ptrs, str_ptrs, n_elems * sizeof(const void *));
  memcpy(sl->str_hashes, str_hashes, n_elems * sizeof(uint32_t));
  memcpy(sl->str_lens, str_lens, n_elems * sizeof(uint32_t));
  if (n_tags > 0)
    memcpy(sl->tags, tags, n_tags * sizeof(uint32_t));
}

/* Packed snapshots hold a conservative tag mask and the cell traversal
   order. Position and membership changes invalidate the snapshot. Additions
   are represented by the accumulated mask or a new cell epoch. */
#define SJ_FE_CELL_SNAP_SLOTS   64u
#define SJ_FE_CELL_SNAP_MASK    (SJ_FE_CELL_SNAP_SLOTS - 1u)
#define SJ_FE_CELL_SNAP_MAX_ENT 2048u

typedef struct SjFePackedEntR31 {
  float x, y, z;
  uint32_t guid;
  uint64_t bloom64;
  const uint8_t *ent;
} SjFePackedEntR31;

/* Dense cells are searched many times between position updates. Keep
   candidate indices for sparse positive tag conditions, in traversal
   order. A removal can only leave extra candidates. The regular scan
   checks their live tag arrays, exclusions and retirement every time.
   When an addition could introduce a new candidate, bypass this index
   until the owning snapshot is rebuilt. */
#define SJ_FE_INDEX_SLOTS 8u
#define SJ_FE_INDEX_LIMIT 32u
typedef struct SjFeTagIndex {
  uint32_t first, second;
  uint16_t count;
  uint16_t positions[SJ_FE_INDEX_LIMIT];
} SjFeTagIndex;

typedef struct SjFeCellSnapSlotR31 {
  const SjSpatialCell *cell;
  void *const *cell_begin;
  void *const *cell_end;
  uint64_t epoch;
  uint64_t pos_epoch;
  uint32_t count;
  uint32_t cap;
  SjFePackedEntR31 *items;
  unsigned nindex;
  SjFeTagIndex index[SJ_FE_INDEX_SLOTS];
} SjFeCellSnapSlotR31;

static SjFeCellSnapSlotR31 g_fe_cell_snaps[SJ_FE_CELL_SNAP_SLOTS];

static void sj_fe_cell_snap_clear_r31(int free_mem)
{
  uint32_t i;
  sj_fe_global_inval_r34();
  for (i = 0u; i < SJ_FE_CELL_SNAP_SLOTS; i++) {
    g_fe_cell_snaps[i].cell = NULL;
    g_fe_cell_snaps[i].cell_begin = NULL;
    g_fe_cell_snaps[i].cell_end = NULL;
    g_fe_cell_snaps[i].epoch = 0ULL;
    g_fe_cell_snaps[i].pos_epoch = 0ULL;
    g_fe_cell_snaps[i].count = 0u;
    if (free_mem && g_fe_cell_snaps[i].items) {
      free(g_fe_cell_snaps[i].items);
      g_fe_cell_snaps[i].items = NULL;
      g_fe_cell_snaps[i].cap = 0u;
    }
  }
}

SJ_OPT_API uint64_t sj_fe_tag_bloom_hash_r31(uint32_t tag)
{
  uint32_t h1 = tag * 0x9e3779b1u;
  uint32_t h2 = (tag ^ (tag >> 16)) * 0x85ebca6bu;
  return (1ULL << (h1 >> 26)) | (1ULL << (h2 >> 26));
}

SJ_OPT_API uint64_t sj_fe_tags_bloom_mask_r31(const uint32_t *tags, uint32_t n)
{
  uint64_t m = 0ULL;
  uint32_t i;
  if (!tags)
    return 0ULL;
  for (i = 0u; i < n; i++)
    m |= sj_fe_tag_bloom_hash_r31(tags[i]);
  return m;
}

SJ_OPT_API int sj_fe_bloom_may_match_r31(uint64_t ent_bloom,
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

#ifdef STARVEJIT_OPT_UNIT_TEST
static unsigned sj_fe_test_hits;
void sj_fe_test_snapshots(int enable)
{
  sj_fe_cell_snap_clear_r31(!enable);
  g_fe_inval_hooks_ok = enable;
  sj_fe_test_hits = 0;
}
void sj_fe_test_move_cell(int32_t x, int32_t z)
{
  sj_fe_inval_cell_coord_r34(x, z);
}
void sj_fe_test_add_tag(uint32_t tag)
{
  sj_fe_bloom_add_tag_r34(&g_fe_added_bloom_r34, &g_fe_cell_epoch, tag);
}
unsigned sj_fe_test_index_calls(void)
{
  return sj_fe_test_hits;
}
#endif

static const SjFeTagIndex *sj_fe_index_candidates(SjFeCellSnapSlotR31 *sl,
                                                   uint32_t first, uint32_t second,
                                                   uint64_t added_bl)
{
  uint64_t a = sj_fe_tag_bloom_hash_r31(first);
  uint64_t b = sj_fe_tag_bloom_hash_r31(second);
  SjFeTagIndex *entry;
  uint32_t i, n;
  if ((added_bl & a) == a || (added_bl & b) == b)
    return NULL;
  for (i = 0; i < sl->nindex; ++i) {
    entry = &sl->index[i];
    if (entry->first == first && entry->second == second)
      return entry->count <= SJ_FE_INDEX_LIMIT ? entry : NULL;
  }
  if (sl->nindex == SJ_FE_INDEX_SLOTS)
    return NULL;
  entry = &sl->index[sl->nindex++];
  entry->first = first;
  entry->second = second;
  entry->count = SJ_FE_INDEX_LIMIT + 1u;
  n = 0;
  for (i = 0; i < sl->count; ++i) {
    const SjFePackedEntR31 *p = sl->items + i;
    uint64_t mask = p->bloom64;
    if ((mask & a) != a && (mask & b) != b) continue;
    if (SJ_ABI_RD(uint8_t, p->ent, SJ_ENT_OFF_RETIRED) == 0u) {
      const SjDstTagSet *ts = SJ_ABI_CPTR(SjDstTagSet, p->ent, SJ_ENT_OFF_TAGSET);
      const uint32_t *tags = ts->data;
      uint32_t len = ts->count, k;
      for (k = 0; k < len; ++k)
        if (tags[k] == first || tags[k] == second) break;
      if (k == len) continue;
    }
    if (n == SJ_FE_INDEX_LIMIT) return NULL;
    entry->positions[n++] = (uint16_t)i;
  }
  entry->count = (uint16_t)n;
  return entry;
}

/* The first overflow copies the stack prefix. Subsequent growth preserves
   it through realloc. No Lua calls occur while scanning cells. */
static __attribute__((noinline)) int sj_fe_extend(SjFindEntBuffer *spill,
                                                  SjFindEntItem *items,
                                                  size_t used)
{
  SjFindEntItem *next;
  size_t cap;
  if (used > SIZE_MAX / (2u * sizeof(*next))) return 0;
  cap = used < 128u ? 256u : used * 2u;
  if (spill->items) {
    next = (SjFindEntItem *)realloc(spill->items, cap * sizeof(*next));
    if (!next) return 0;
  } else {
    next = (SjFindEntItem *)malloc(cap * sizeof(*next));
    if (!next) return 0;
    if (used) memcpy(next, items, used * sizeof(*next));
  }
  spill->items = next;
  spill->capacity = cap;
  return 1;
}

/* Column-wise SpatialHash scan matching cEntityManager::FindEntities 0x1be67f..0x1bebdd:
   1 lower_bound per cx column (monotonically advancing cells_beg) + sequential cz
   scan + exact 0x1be858..0x1be8f5 circle-box skip + inline SSE2 tag filter.
   With no spill, keep counting past the output limit. Otherwise grow on
   demand and return SIZE_MAX on allocation failure, retaining ownership. */
SJ_OPT_API size_t sj_find_ent_scan_cells_grow(const SjSpatialCell *cells_beg,
                                              const SjSpatialCell *cells_end,
                                              float cell_sz,
                                              float qx, float qy, float qz, float r,
                                              const uint32_t *must, uint32_t n_must,
                                              const uint32_t *cant, uint32_t n_cant,
                                              const uint32_t *oneof, uint32_t n_oneof,
                                              SjFindEntItem *out_items, size_t max_items,
                                              SjFindEntBuffer *spill)
{
  float f_x0, f_z0, f_x1, f_z1, r2;
  int32_t min_cx, min_cz, max_cx, max_cz, cx;
  int check_circle;
  const SjSpatialCell *cur_beg = cells_beg;
  size_t total = 0;
  int use_snap = (g_opt_findents_v5_r31 && g_fe_inval_hooks_ok) ? 1 : 0;
  uint64_t must_mask = 0ULL, oneof_mask = 0ULL, cant_mask = 0ULL;
  int has_must_or_oneof = (n_must != 0u || n_oneof != 0u) ? 1 : 0;

  if (spill && spill->items) {
    out_items = spill->items;
    max_items = spill->capacity;
  }
  if (!cells_beg || cells_beg >= cells_end || !(cell_sz > 0.0f) || !(r >= 0.0f))
    return 0;

  f_x0 = (qx - r) / cell_sz;
  f_z0 = (qz - r) / cell_sz;
  f_x1 = (qx + r) / cell_sz;
  f_z1 = (qz + r) / cell_sz;
  min_cx = (int32_t)f_x0; if ((float)min_cx > f_x0) min_cx--;
  min_cz = (int32_t)f_z0; if ((float)min_cz > f_z0) min_cz--;
  max_cx = (int32_t)f_x1; if ((float)max_cx > f_x1) max_cx--;
  max_cz = (int32_t)f_z1; if ((float)max_cz > f_z1) max_cz--;

  if (min_cx > max_cx || min_cz > max_cz)
    return 0;

  r2 = r * r;
  check_circle = (cell_sz <= 2.0f * r) ? 1 : 0;
  if (use_snap) {
    if (n_must > 0u) must_mask = sj_fe_tags_bloom_mask_r31(must, n_must);
    if (n_oneof > 0u) oneof_mask = sj_fe_tags_bloom_mask_r31(oneof, n_oneof);
    if (n_cant > 0u) cant_mask = sj_fe_tags_bloom_mask_r31(cant, n_cant);
  }

  for (cx = min_cx; cx <= max_cx; cx++) {
    const SjSpatialCell *cell = sj_spatial_lower_bound(cur_beg, cells_end, cx, min_cz);
    if (cell >= cells_end)
      break;
    cur_beg = cell;
    if (cell->cx > max_cx)
      break;
    if (cell->cx > cx) {
      cx = cell->cx - 1; /* jump straight to next populated column! */
      continue;
    }
    for (; cell < cells_end && cell->cx == cx && cell->cz <= max_cz; cell++) {
      void *const *ebeg;
      void *const *eend;
      if (check_circle) {
        float x0 = (float)cx * cell_sz;
        float x1 = x0 + cell_sz;
        float z0 = (float)cell->cz * cell_sz;
        float z1 = z0 + cell_sz;
        if (!((qx >= x0 && qx < x1) || (qz >= z0 && qz < z1))) {
          float px = (qx < x0) ? x0 : ((qx > x1) ? x1 : qx);
          float pz = (qz < z0) ? z0 : ((qz > z1) ? z1 : qz);
          float dx = qx - px;
          float dz = qz - pz;
          if (dx * dx + dz * dz > r2)
            continue;
        }
      }
      ebeg = cell->begin;
      eend = cell->end;
      if (use_snap && eend > ebeg) {
        size_t cnt_sz = (size_t)(eend - ebeg);
        if (cnt_sz >= 8u && cnt_sz <= SJ_FE_CELL_SNAP_MAX_ENT) {
          uint32_t cnt = (uint32_t)cnt_sz;
          uintptr_t cu = (uintptr_t)cell;
          uint64_t cur_pos_ep = g_opt_opt75b_r34
              ? g_fe_pos_epochs_r34[sj_fe_pos_epoch_idx_r34(cell->cx, cell->cz)]
              : 0ULL;
          SjFeCellSnapSlotR31 *sl =
              &g_fe_cell_snaps[((cu >> 5) ^ (cu >> 11)) & SJ_FE_CELL_SNAP_MASK];
          if (sl->cell == cell && sl->cell_begin == ebeg && sl->cell_end == eend &&
              sl->epoch == g_fe_cell_epoch &&
              (!g_opt_opt75b_r34 || sl->pos_epoch == cur_pos_ep) &&
              sl->count == cnt && sl->items) {
            const SjFePackedEntR31 *pitems = sl->items;
            uint64_t added_bl = g_opt_opt75b_r34 ? g_fe_added_bloom_r34 : 0ULL;
            const SjFeTagIndex *index = NULL;
            SjFePackedEntR31 compact[SJ_FE_INDEX_LIMIT];
            uint32_t pi;
            if (cnt >= 64u) {
              if (n_must)
                index = sj_fe_index_candidates(sl, must[0], must[0], added_bl);
              else if (n_oneof == 1u || n_oneof == 2u)
                index = sj_fe_index_candidates(sl, oneof[0], oneof[n_oneof-1u], added_bl);
            }
            if (index) {
#ifdef STARVEJIT_OPT_UNIT_TEST
              ++sj_fe_test_hits;
#endif
              cnt = index->count;
              for (pi = 0; pi < cnt; ++pi)
                compact[pi] = pitems[index->positions[pi]];
              pitems = compact;
            }
            for (pi = 0u; pi < cnt; pi++) {
              const SjFePackedEntR31 *pe = &pitems[pi];
              float dx = qx - pe->x;
              float dy = qy - pe->y;
              float dz = qz - pe->z;
              float d2 = dx * dx + dy * dy + dz * dz;
              uint64_t eff_bloom;
              if (!(d2 <= r2))
                continue;
              eff_bloom = sj_fe_bloom_eff_r34(pe->bloom64, added_bl);
              if (has_must_or_oneof &&
                  !sj_fe_bloom_may_match_r31(eff_bloom, must_mask, oneof_mask, n_oneof))
                continue;
              {
                const uint8_t *ent = pe->ent;
                if (SJ_ABI_RD(uint8_t, ent, SJ_ENT_OFF_RETIRED) != 0u)
                  continue;
                if (has_must_or_oneof || (n_cant != 0u && (eff_bloom & cant_mask) != 0ULL)) {
                  const SjDstTagSet *ts = SJ_ABI_CPTR(SjDstTagSet, ent, SJ_ENT_OFF_TAGSET);
                  const uint32_t *etags = ts->data;
                  uint32_t ecnt = ts->count;
                  uint32_t n_cant_eff = ((eff_bloom & cant_mask) == 0ULL) ? 0u : n_cant;
                  int matched = g_opt_sleep_findents_r26
                      ? sj_find_ent_match_tags_sse2_r26(etags, ecnt,
                                                        must, n_must, cant, n_cant_eff,
                                                        oneof, n_oneof)
                      : (g_opt_find_ent_v3
                         ? sj_find_ent_match_tags_inline(etags, ecnt,
                                                         must, n_must, cant, n_cant_eff,
                                                         oneof, n_oneof)
                         : sj_find_ent_match_tags_u32(etags, ecnt,
                                                      must, n_must, cant, n_cant_eff,
                                                      oneof, n_oneof));
                  if (!matched)
                    continue;
                }
                if (total >= max_items && spill) {
                  if (!sj_fe_extend(spill, out_items, max_items)) return SIZE_MAX;
                  out_items = spill->items;
                  max_items = spill->capacity;
                }
                if (total < max_items) {
                  out_items[total].dist2 = d2;
                  out_items[total].guid = pe->guid;
                }
                total++;
              }
            }
            continue;
          }
          if (cnt > sl->cap) {
            uint32_t ncap = (cnt + 31u) & ~31u;
            SjFePackedEntR31 *ni = (SjFePackedEntR31 *)realloc(
                sl->items, (size_t)ncap * sizeof(SjFePackedEntR31));
            if (ni) {
              sl->items = ni;
              sl->cap = ncap;
            }
          }
          if (sl->items && cnt <= sl->cap) {
            SjFePackedEntR31 *pitems = sl->items;
            uint32_t pi;
            /* A spill can fail partway through this refill. Publish only a complete snapshot. */
            sl->cell = NULL;
            for (pi = 0u; pi < cnt; pi++) {
              const uint8_t *ent = (const uint8_t *)ebeg[pi];
              const SjDstTagSet *ts = SJ_ABI_CPTR(SjDstTagSet, ent, SJ_ENT_OFF_TAGSET);
              const uint32_t *etags = ts->data;
              uint32_t ecnt = ts->count;
              float ex = SJ_ABI_RD(float, ent, SJ_ENT_OFF_CACHED_POS_X);
              float ey = SJ_ABI_RD(float, ent, SJ_ENT_OFF_CACHED_POS_Y);
              float ez = SJ_ABI_RD(float, ent, SJ_ENT_OFF_CACHED_POS_Z);
              uint32_t eguid = SJ_ABI_RD(uint32_t, ent, SJ_ENT_OFF_GUID);
              uint64_t bloom = sj_fe_tags_bloom_mask_r31(etags, ecnt);
              if (pi + 4u < cnt) {
                const uint8_t *e4 = (const uint8_t *)ebeg[pi + 4u];
                __builtin_prefetch(SJ_ABI_CPTR(float, e4, SJ_ENT_OFF_CACHED_POS_X), 0, 1);
                __builtin_prefetch(&SJ_ABI_CPTR(SjDstTagSet, e4, SJ_ENT_OFF_TAGSET)->data, 0, 1);
              }
              pitems[pi].x = ex;
              pitems[pi].y = ey;
              pitems[pi].z = ez;
              pitems[pi].guid = eguid;
              pitems[pi].bloom64 = bloom;
              pitems[pi].ent = ent;
              if (SJ_ABI_RD(uint8_t, ent, SJ_ENT_OFF_RETIRED) == 0u) {
                float dx = qx - ex;
                float dy = qy - ey;
                float dz = qz - ez;
                float d2 = dx * dx + dy * dy + dz * dz;
                if (d2 <= r2) {
                  if (!has_must_or_oneof ||
                      sj_fe_bloom_may_match_r31(bloom, must_mask, oneof_mask, n_oneof)) {
                    int matched = 1;
                    if (has_must_or_oneof || (n_cant != 0u && (bloom & cant_mask) != 0ULL)) {
                      uint32_t n_cant_eff = ((bloom & cant_mask) == 0ULL) ? 0u : n_cant;
                      matched = g_opt_sleep_findents_r26
                          ? sj_find_ent_match_tags_sse2_r26(etags, ecnt,
                                                            must, n_must, cant, n_cant_eff,
                                                            oneof, n_oneof)
                          : (g_opt_find_ent_v3
                             ? sj_find_ent_match_tags_inline(etags, ecnt,
                                                             must, n_must, cant, n_cant_eff,
                                                             oneof, n_oneof)
                             : sj_find_ent_match_tags_u32(etags, ecnt,
                                                          must, n_must, cant, n_cant_eff,
                                                          oneof, n_oneof));
                    }
                    if (matched) {
                      if (total >= max_items && spill) {
                        if (!sj_fe_extend(spill, out_items, max_items)) return SIZE_MAX;
                        out_items = spill->items;
                        max_items = spill->capacity;
                      }
                      if (total < max_items) {
                        out_items[total].dist2 = d2;
                        out_items[total].guid = eguid;
                      }
                      total++;
                    }
                  }
                }
              }
            }
            sl->nindex = 0;
            sl->cell = cell;
            sl->cell_begin = ebeg;
            sl->cell_end = eend;
            sl->epoch = g_fe_cell_epoch;
            sl->pos_epoch = cur_pos_ep;
            sl->count = cnt;
            continue;
          }
        }
      }
      {
        int has_tags = (n_must != 0u || n_cant != 0u || n_oneof != 0u) ? 1 : 0;
        for (; ebeg < eend; ebeg++) {
          const uint8_t *ent = (const uint8_t *)(*ebeg);
          float dx, dy, dz, d2;
          if (g_opt_findents_v4_r30) {
            if (ebeg + 4 < eend) {
              const uint8_t *e4 = (const uint8_t *)ebeg[4];
              __builtin_prefetch(SJ_ABI_CPTR(float, e4, SJ_ENT_OFF_CACHED_POS_X), 0, 1);
              if (has_tags)
                __builtin_prefetch(&SJ_ABI_CPTR(SjDstTagSet, e4, SJ_ENT_OFF_TAGSET)->data, 0, 1);
            }
            if (has_tags && ebeg + 2 < eend) {
              const uint8_t *e2 = (const uint8_t *)ebeg[2];
              const void *tarr = SJ_ABI_CPTR(SjDstTagSet, e2, SJ_ENT_OFF_TAGSET)->data;
              if (tarr)
                __builtin_prefetch(tarr, 0, 1);
            }
          } else if (ebeg + 2 < eend) {
            __builtin_prefetch(ebeg[2], 0, 1);
          }
          if (SJ_ABI_RD(uint8_t, ent, SJ_ENT_OFF_RETIRED) != 0)
            continue;
          dx = qx - SJ_ABI_RD(float, ent, SJ_ENT_OFF_CACHED_POS_X);
          dy = qy - SJ_ABI_RD(float, ent, SJ_ENT_OFF_CACHED_POS_Y);
          dz = qz - SJ_ABI_RD(float, ent, SJ_ENT_OFF_CACHED_POS_Z);
          d2 = dx * dx + dy * dy + dz * dz;
          if (!(d2 <= r2))
            continue;
          {
            const SjDstTagSet *ts = SJ_ABI_CPTR(SjDstTagSet, ent, SJ_ENT_OFF_TAGSET);
            const uint32_t *etags = ts->data;
            uint32_t ecnt = ts->count;
            int matched = g_opt_sleep_findents_r26
                ? sj_find_ent_match_tags_sse2_r26(etags, ecnt,
                                                  must, n_must, cant, n_cant,
                                                  oneof, n_oneof)
                : (g_opt_find_ent_v3
                   ? sj_find_ent_match_tags_inline(etags, ecnt,
                                                   must, n_must, cant, n_cant,
                                                   oneof, n_oneof)
                   : sj_find_ent_match_tags_u32(etags, ecnt,
                                                must, n_must, cant, n_cant,
                                                oneof, n_oneof));
            if (!matched)
              continue;
          }
          if (total >= max_items && spill) {
            if (!sj_fe_extend(spill, out_items, max_items)) return SIZE_MAX;
            out_items = spill->items;
            max_items = spill->capacity;
          }
          if (total < max_items) {
            out_items[total].dist2 = d2;
            out_items[total].guid = SJ_ABI_RD(uint32_t, ent, SJ_ENT_OFF_GUID);
          }
          total++;
        }
      }
    }
    cur_beg = cell;
  }
  return total;
}

#ifdef STARVEJIT_OPT_UNIT_TEST
SJ_OPT_API size_t sj_find_ent_scan_cells_raw(const SjSpatialCell *cells_beg,
                                             const SjSpatialCell *cells_end,
                                             float cell_sz,
                                             float qx, float qy, float qz, float r,
                                             const uint32_t *must, uint32_t n_must,
                                             const uint32_t *cant, uint32_t n_cant,
                                             const uint32_t *oneof, uint32_t n_oneof,
                                             SjFindEntItem *out_items, size_t max_items)
{
  return sj_find_ent_scan_cells_grow(cells_beg, cells_end, cell_sz, qx, qy, qz, r,
                                     must, n_must, cant, n_cant, oneof, n_oneof,
                                     out_items, max_items, NULL);
}
#endif

#ifndef STARVEJIT_OPT_UNIT_TEST
typedef int (*sim_proxy_find_ent_fn)(void *sim_proxy, lua_State *L);
static sim_proxy_find_ent_fn g_orig_sim_proxy_find_ent = NULL;
static SjNvHashSlot g_fe_tag_hash_cache[SJ_NV_HASH_CACHE_SIZE];
static SjFeTagTabCache g_fe_tag_tab_cache;
static SjFeTagTabHt64 g_fe_tag_tab_ht64;
static SjFeStrHashSlot g_fe_str_hash_cache[SJ_FE_STR_HASH_CACHE_SIZE];
static global_State *g_fe_ents_g = NULL;
static int g_fe_ents_ref = LUA_NOREF;
static const GCtab *g_fe_ents_tab = NULL;
static uint32_t g_fe_ents_hmask = 0u;
static uint32_t g_fe_ents_hmod = 0u;
static uint64_t g_fe_ents_inv = 0ULL;

static inline uint32_t sj_fe_resolve_gcstr_tag(const GCstr *s)
{
  uint32_t h = 0;
  if (g_opt_direct_r19 &&
      sj_fe_str_hash_lookup(g_fe_str_hash_cache, s, s->hash, s->len, &h))
    return h;
  h = sj_nv_hash_cached(g_fe_tag_hash_cache, strdata(s), s->len);
  if (g_opt_direct_r19)
    sj_fe_str_hash_store(g_fe_str_hash_cache, s, s->hash, s->len, h);
  return h;
}

static int sj_fe_ensure_ents_ref(lua_State *L)
{
  global_State *g = G(L);
  if (g != g_fe_ents_g) {
    g_fe_ents_g = g;
    g_fe_ents_ref = LUA_NOREF;
    g_fe_ents_tab = NULL;
    g_fe_ents_hmask = 0u;
    g_fe_ents_hmod = 0u;
    g_fe_ents_inv = 0ULL;
  }
  /* A mod can replace Ents without freeing the old table. Resolve the
     current raw binding before using a cached pointer or registry slot. */
  lua_pushliteral(L, "Ents");
  lua_rawget(L, LUA_GLOBALSINDEX);
  if (!tvistab(L->top - 1) || tabref(tabV(L->top - 1)->metatable)) {
    lua_pop(L, 1);
    g_fe_ents_tab = NULL;
    return 0;
  }
  if (g_fe_ents_ref != LUA_NOREF) {
    lua_rawgeti(L, LUA_REGISTRYINDEX, g_fe_ents_ref);
    if (L->top[-1].u64 == L->top[-2].u64) {
      g_fe_ents_tab = tabV(L->top - 1);
      lua_pop(L, 2);
      return 1;
    }
    if (tvistab(L->top - 1) && tabV(L->top - 1) == g_fe_ents_tab)
      luaL_unref(L, LUA_REGISTRYINDEX, g_fe_ents_ref);
    lua_pop(L, 1);
  }
  g_fe_ents_tab = tabV(L->top - 1);
  g_fe_ents_hmask = g_fe_ents_tab->hmask;
  g_fe_ents_hmod = g_fe_ents_hmask | 1u;
  g_fe_ents_inv = sj_fastmod_u32_compute_inv(g_fe_ents_hmod);
  g_fe_ents_ref = luaL_ref(L, LUA_REGISTRYINDEX);
  return 1;
}

/* Direct GCtab* tag table parser (zero lua_next / stack churn / HashedString lock).
   Returns 1 on success, 0 if caller should fall back to stock SimProxy::FindEntities. */
static int sj_fe_parse_tag_arg(const TValue *tv, uint32_t *out_tags,
                               uint32_t *out_cnt, uint32_t max_tags)
{
  const GCtab *t;
  const TValue *arr;
  uint32_t asize, i;

  *out_cnt = 0;
  if (!tvistab(tv))
    return 1; /* Stock 0x1cddd0 ignores non-table args (nil, false, etc.). */
  t = tabV(tv);
  if (tabref(t->metatable) != NULL)
    return 0; /* Custom metatable -> safe stock fallback. */

  asize = t->asize;
  arr = tvref(t->array);

  /* Opt 61D-1: Fast mutation-safe & GC-safe tag-table cache for pure array
     tables (e.g. self.ignoretags = {"FX", "DECOR", "INLIMBO", "burnt"}). */
  if (g_opt_find_ent_v3 && t->hmask == 0 && asize >= 2u && asize <= SJ_FE_TAG_TAB_MAX_ELEMS + 2u &&
      tvisnil(&arr[0])) {
    const void *ptrs[SJ_FE_TAG_TAB_MAX_ELEMS];
    uint32_t shashes[SJ_FE_TAG_TAB_MAX_ELEMS];
    uint32_t slens[SJ_FE_TAG_TAB_MAX_ELEMS];
    uint32_t n_str = 0;
    int all_str_or_nil = 1;
    for (i = 1u; i < asize; i++) {
      if (tvisstr(&arr[i])) {
        if (n_str >= SJ_FE_TAG_TAB_MAX_ELEMS) {
          all_str_or_nil = 0;
          break;
        }
        const GCstr *s = strV(&arr[i]);
        ptrs[n_str] = s;
        shashes[n_str] = s->hash;
        slens[n_str] = s->len;
        n_str++;
      } else if (!tvisnil(&arr[i])) {
        all_str_or_nil = 0;
        break;
      }
    }
    if (all_str_or_nil && n_str > 0 && n_str <= max_tags) {
      if (g_opt_findents_v4_r30) {
        if (sj_fe_tag_tab_ht64_lookup_r30(&g_fe_tag_tab_ht64, t, asize, n_str,
                                          ptrs, shashes, slens,
                                          out_tags, out_cnt, max_tags))
          return 1;
      } else {
        if (sj_fe_tag_tab_cache_lookup(&g_fe_tag_tab_cache, t, asize, n_str,
                                       ptrs, shashes, slens,
                                       out_tags, out_cnt, max_tags))
          return 1;
      }
      for (i = 0; i < n_str; i++) {
        const GCstr *s = (const GCstr *)ptrs[i];
        uint32_t h = sj_fe_resolve_gcstr_tag(s);
        if (!sj_find_ent_add_tag_unique(out_tags, out_cnt, max_tags, h))
          return 0;
      }
      if (g_opt_findents_v4_r30) {
        sj_fe_tag_tab_ht64_insert_r30(&g_fe_tag_tab_ht64, t, asize, n_str,
                                      ptrs, shashes, slens, out_tags, *out_cnt);
      } else {
        sj_fe_tag_tab_cache_insert(&g_fe_tag_tab_cache, t, asize, n_str,
                                   ptrs, shashes, slens, out_tags, *out_cnt);
      }
      return 1;
    }
  }

  for (i = 0; i < asize; i++) {
    if (tvisstr(&arr[i])) {
      const GCstr *s = strV(&arr[i]);
      uint32_t h = sj_fe_resolve_gcstr_tag(s);
      if (!sj_find_ent_add_tag_unique(out_tags, out_cnt, max_tags, h))
        return 0;
    }
  }
#if defined(STARVEJIT) && LJ_GC64
  if (sj_tab_is_shaped(t)) {
    const SJShape *sh = sj_tab_shape(t);
    const TValue *slots = tvref(t->array);
    uint32_t nk = (uint32_t)sh->nkeys;
    for (i = 0; i < nk; i++) {
      if (!tvisnil(&slots[i]) && tvisstr(&slots[i])) {
        const GCstr *s = strV(&slots[i]);
        uint32_t h = sj_fe_resolve_gcstr_tag(s);
        if (!sj_find_ent_add_tag_unique(out_tags, out_cnt, max_tags, h))
          return 0;
      }
    }
  } else
#endif
  if (t->hmask > 0) {
    const Node *nodes = noderef(t->node);
    uint32_t hmask = t->hmask;
    for (i = 0; i <= hmask; i++) {
      if (!tvisnil(&nodes[i].val) && tvisstr(&nodes[i].val)) {
        const GCstr *s = strV(&nodes[i].val);
        uint32_t h = sj_fe_resolve_gcstr_tag(s);
        if (!sj_find_ent_add_tag_unique(out_tags, out_cnt, max_tags, h))
          return 0;
      }
    }
  }
  return 1;
}

/* Opt 71F-3: Reusable FindEntities >1024-entity scratch buffers (eliminates
   per-call malloc/free during dense 1,060-entity snowball/spawn queries). */
static SjFindEntBuffer g_fe_scratch;
static uint32_t *g_fe_scratch_guids = NULL;
static size_t g_fe_scratch_guids_cap = 0u;
static int g_fe_scratch_in_use = 0;

static int sj_sim_proxy_find_entities_impl(void *sim_proxy, lua_State *L, int arg_off)
{
  uint8_t *sim, *em, *sh;
  const TValue *args;
  int nargs;
  float qx, qy, qz, r, cell_sz;
  float f_x0, f_z0, f_x1, f_z1;
  uint32_t must[SJ_FIND_ENT_MAX_TAGS], cant[SJ_FIND_ENT_MAX_TAGS], oneof[SJ_FIND_ENT_MAX_TAGS];
  uint32_t n_must = 0, n_cant = 0, n_oneof = 0;
  SjFindEntItem stack_items[1024];
  SjFindEntItem *items = stack_items;
  int items_is_scratch = 0;
  size_t total;

  if (!g_opt_find_ent_v2 || !sim_proxy || !L)
    return arg_off ? -1 : g_orig_sim_proxy_find_ent(sim_proxy, L);

  sim = (uint8_t *)sj_abi_rd_ptr(sim_proxy, SJ_SIM_PROXY_LIN_OFF_SIM);
  if (!sim)
    return arg_off ? -1 : g_orig_sim_proxy_find_ent(sim_proxy, L);
  em = (uint8_t *)sj_abi_rd_ptr(sim, SJ_SIM_OFF_ENTITY_MGR);
  if (!em)
    return arg_off ? -1 : g_orig_sim_proxy_find_ent(sim_proxy, L);
  sh = (uint8_t *)sj_abi_rd_ptr(em, SJ_EM_OFF_SPATIAL_HASH);
  if (!sh)
    return arg_off ? -1 : g_orig_sim_proxy_find_ent(sim_proxy, L);

  nargs = (int)(L->top - L->base) - arg_off;
  if (nargs < 4)
    return arg_off ? -1 : g_orig_sim_proxy_find_ent(sim_proxy, L);

  args = L->base + arg_off;
  if (!tvisnumber(&args[0]) || !tvisnumber(&args[1]) ||
      !tvisnumber(&args[2]) || !tvisnumber(&args[3]))
    return arg_off ? -1 : g_orig_sim_proxy_find_ent(sim_proxy, L);

  qx = (float)numberVnum(&args[0]);
  qy = (float)numberVnum(&args[1]);
  qz = (float)numberVnum(&args[2]);
  r  = (float)numberVnum(&args[3]);
  cell_sz = SJ_ABI_RD(float, sh, SJ_SH_OFF_CELL_SIZE);

  if (!(cell_sz > 0.0f) || !(r >= 0.0f) ||
      !(fabsf(qx) < 1e20f && fabsf(qy) < 1e20f && fabsf(qz) < 1e20f && r < 1e20f))
    return arg_off ? -1 : g_orig_sim_proxy_find_ent(sim_proxy, L);

  f_x0 = (qx - r) / cell_sz;
  f_z0 = (qz - r) / cell_sz;
  f_x1 = (qx + r) / cell_sz;
  f_z1 = (qz + r) / cell_sz;
  if (!(f_x0 >= -8388608.0f && f_x1 < 8388608.0f &&
        f_z0 >= -8388608.0f && f_z1 < 8388608.0f))
    return arg_off ? -1 : g_orig_sim_proxy_find_ent(sim_proxy, L);

  if (nargs >= 5 && !sj_fe_parse_tag_arg(&args[4], must, &n_must, SJ_FIND_ENT_MAX_TAGS))
    return arg_off ? -1 : g_orig_sim_proxy_find_ent(sim_proxy, L);
  if (nargs >= 6 && !sj_fe_parse_tag_arg(&args[5], cant, &n_cant, SJ_FIND_ENT_MAX_TAGS - 1u))
    return arg_off ? -1 : g_orig_sim_proxy_find_ent(sim_proxy, L);
  if (nargs >= 7 && !sj_fe_parse_tag_arg(&args[6], oneof, &n_oneof, SJ_FIND_ENT_MAX_TAGS))
    return arg_off ? -1 : g_orig_sim_proxy_find_ent(sim_proxy, L);

  sj_find_ent_apply_classified_rule(must, n_must, cant, &n_cant,
                                    SJ_FIND_ENT_MAX_TAGS, oneof, n_oneof);

  if (!sj_fe_ensure_ents_ref(L))
    return arg_off ? -1 : g_orig_sim_proxy_find_ent(sim_proxy, L);

  {
    const SjSpatialCell *cells_beg = (const SjSpatialCell *)sj_abi_rd_ptr(sh, SJ_SH_OFF_CELLS_BEGIN);
    const SjSpatialCell *cells_end = (const SjSpatialCell *)sj_abi_rd_ptr(sh, SJ_SH_OFF_CELLS_END);
    SjFindEntBuffer local = { NULL, 0 };
    SjFindEntBuffer *spill = g_opt_misc_r28 && !g_fe_scratch_in_use
                              ? &g_fe_scratch : &local;
    total = sj_find_ent_scan_cells_grow(cells_beg, cells_end, cell_sz,
                                        qx, qy, qz, r,
                                        must, n_must, cant, n_cant, oneof, n_oneof,
                                        stack_items, sizeof(stack_items) / sizeof(stack_items[0]),
                                        spill);
    if (total == SIZE_MAX) {
      free(local.items);
      return arg_off ? -1 : g_orig_sim_proxy_find_ent(sim_proxy, L);
    }
    if (spill->items) {
      items = spill->items;
      if (spill == &g_fe_scratch)
        g_fe_scratch_in_use = items_is_scratch = 1;
    }
  }

  if (total == 0) {
    if (items_is_scratch) g_fe_scratch_in_use = 0;
    else if (items != stack_items) free(items);
    lua_createtable(L, 0, 0);
    return 1;
  }

  if (total == 1u && g_opt_find_ent_v3 && !g_opt_sleep_findents_r26) {
    uint32_t guid = items[0].guid;
    if (items_is_scratch) g_fe_scratch_in_use = 0;
    else if (items != stack_items) free(items);
    lua_rawgeti(L, LUA_REGISTRYINDEX, g_fe_ents_ref);
    lua_createtable(L, 1, 0);
    if (guid <= (uint32_t)INT32_MAX) {
      lua_rawgeti(L, -2, (int)guid);
    } else {
      lua_pushnumber(L, (lua_Number)guid);
      lua_rawget(L, -3);
    }
    lua_rawseti(L, -2, 1);
    lua_remove(L, -2);
    return 1;
  }

  if (total > 1u)
    sj_find_ent_sort_items(items, total);

  /* Opt 73B-2: Zero-idiv, zero-copy, 8-ahead prefetched direct Ents gather
     into newly allocated white GCtab array part! */
  if ((g_opt_findents_v4_r30 ||
       (total == 1u && g_opt_find_ent_v3 && g_opt_sleep_findents_r26)) &&
      g_fe_ents_tab && total <= (size_t)INT32_MAX &&
      tabref(g_fe_ents_tab->metatable) == NULL) {
    const GCtab *et = g_fe_ents_tab;
    sj_guid_new_result(L, et, (int)total);
    {
      GCtab *res = tabV(L->top - 1);
      if (res && res->asize > (uint32_t)total && !isblack(obj2gco(res))) {
        TValue *res_arr = tvref(res->array);
        uint32_t hm = et->hmask;
        uint32_t hmod;
        uint64_t inv;
        size_t i;
        if (hm != g_fe_ents_hmask || g_fe_ents_hmod == 0u) {
          g_fe_ents_hmask = hm;
          g_fe_ents_hmod  = hm | 1u;
          g_fe_ents_inv   = sj_fastmod_u32_compute_inv(g_fe_ents_hmod);
        }
        hmod = g_fe_ents_hmod;
        inv  = g_fe_ents_inv;
        for (i = 0u; i < total; i++) {
          if (i + 8u < total)
            sj_lj_tab_prefetch_u32_fastmod(et, items[i + 8u].guid, inv, hmod);
          {
            cTValue *tv = sj_lj_tab_getu32_fastmod(et, items[i].guid, inv, hmod);
            if (tv)
              res_arr[i + 1u].u64 = tv->u64;
            else
              setnilV(&res_arr[i + 1u]);
          }
        }
        if (items_is_scratch) g_fe_scratch_in_use = 0;
        else if (items != stack_items) free(items);
        return 1;
      }
      lua_pop(L, 1);
    }
  }

  lua_rawgeti(L, LUA_REGISTRYINDEX, g_fe_ents_ref);
  {
    int ents_idx = lua_gettop(L);
#ifdef STARVEJIT_HAS_TABLE_HELPERS
    if (total <= (size_t)INT32_MAX) {
      uint32_t stack_guids[1024];
      uint32_t *guids = stack_guids;
      int guids_is_scratch = 0;
      size_t i;
      if (total > 1024u) {
        if (g_opt_misc_r28 && items_is_scratch) {
          if (total > g_fe_scratch_guids_cap) {
            size_t ncap = (total + 255u) & ~255u;
            uint32_t *ng = (uint32_t *)realloc(g_fe_scratch_guids,
                                               ncap * sizeof(uint32_t));
            if (ng) {
              g_fe_scratch_guids = ng;
              g_fe_scratch_guids_cap = ncap;
            }
          }
          if (total <= g_fe_scratch_guids_cap && g_fe_scratch_guids) {
            guids = g_fe_scratch_guids;
            guids_is_scratch = 1;
          }
        }
        if (!guids_is_scratch)
          guids = (uint32_t *)malloc(total * sizeof(uint32_t));
      }
      if (guids) {
        for (i = 0; i < total; i++)
          guids[i] = items[i].guid;
        starvejit_table_gather_ints(L, ents_idx, guids, (int)total);
        if (!guids_is_scratch && guids != stack_guids) free(guids);
        if (items_is_scratch) g_fe_scratch_in_use = 0;
        else if (items != stack_items) free(items);
        lua_remove(L, ents_idx);
        return 1;
      }
    }
#endif
    {
      size_t i;
      lua_createtable(L, (total > (size_t)INT32_MAX) ? INT32_MAX : (int)total, 0);
      for (i = 0; i < total; i++) {
        uint32_t guid = items[i].guid;
        if (guid <= (uint32_t)INT32_MAX) {
          lua_rawgeti(L, ents_idx, (int)guid);
        } else {
          lua_pushnumber(L, (lua_Number)guid);
          lua_rawget(L, ents_idx);
        }
        lua_rawseti(L, -2, (int)(i + 1u));
      }
      if (items_is_scratch) g_fe_scratch_in_use = 0;
      else if (items != stack_items) free(items);
      lua_remove(L, ents_idx);
      return 1;
    }
  }
}

static int sj_sim_proxy_find_entities_hook(void *sim_proxy, lua_State *L)
{
  return sj_sim_proxy_find_entities_impl(sim_proxy, L, 0);
}

/* Opt 74D-2: C++ invalidation hooks for cTagSet::AddTag (0x3463f0),
   cTagSet::RemoveTag (0x346230), and cEntity::UpdateCachedPosition (0x1aa4d0)
   guaranteeing zero stale reads in the 64-slot packed cell snapshot cache. */
typedef uintptr_t (*tagset_mut_fn)(void *ts, const void *hs);
typedef void (*ent_upd_cached_pos_fn)(void *ent);
static tagset_mut_fn g_orig_tagset_add_r31 = NULL;
static tagset_mut_fn g_orig_tagset_rem_r31 = NULL;
static ent_upd_cached_pos_fn g_orig_ent_upd_cached_pos_r31 = NULL;

static uintptr_t sj_tagset_add_hook_r31(void *ts, const void *hs)
{
  const SjDstTagSet *tagset = (const SjDstTagSet *)ts;
  uint32_t old_cnt = tagset ? tagset->count : 0u;
  uintptr_t rv = g_orig_tagset_add_r31(ts, hs);
  if (tagset && tagset->count != old_cnt) {
    if (g_opt_opt75b_r34 && hs)
      (void)sj_fe_bloom_add_tag_r34(&g_fe_added_bloom_r34, &g_fe_cell_epoch,
                                    ((const SjDstHashedString *)hs)->hash);
    else
      sj_fe_global_inval_r34();
  }
  return rv;
}

static uintptr_t sj_tagset_rem_hook_r31(void *ts, const void *hs)
{
  const SjDstTagSet *tagset = (const SjDstTagSet *)ts;
  uint32_t old_cnt = tagset ? tagset->count : 0u;
  uintptr_t rv = g_orig_tagset_rem_r31(ts, hs);
  if (!g_opt_opt75b_r34 && tagset && tagset->count != old_cnt)
    sj_fe_global_inval_r34();
  return rv;
}

static void sj_ent_upd_cached_pos_hook_r31(void *ent_ptr)
{
  const uint8_t *e = (const uint8_t *)ent_ptr;
  uint64_t old_xy = e ? sj_abi_rd_u64(e, SJ_ENT_OFF_CACHED_POS_X) : 0ULL;
  uint32_t old_z  = e ? SJ_ABI_RD(uint32_t, e, SJ_ENT_OFF_CACHED_POS_Z) : 0u;
  float old_x  = e ? SJ_ABI_RD(float, e, SJ_ENT_OFF_CACHED_POS_X) : 0.0f;
  float old_zf = e ? SJ_ABI_RD(float, e, SJ_ENT_OFF_CACHED_POS_Z) : 0.0f;
  g_orig_ent_upd_cached_pos_r31(ent_ptr);
  if (e && (sj_abi_rd_u64(e, SJ_ENT_OFF_CACHED_POS_X) != old_xy ||
            SJ_ABI_RD(uint32_t, e, SJ_ENT_OFF_CACHED_POS_Z) != old_z)) {
    const uint8_t *sim = (const uint8_t *)sj_abi_rd_ptr(e, SJ_ENT_OFF_SIM);
    const uint8_t *em  = sim ? (const uint8_t *)sj_abi_rd_ptr(sim, SJ_SIM_OFF_ENTITY_MGR) : NULL;
    const uint8_t *sh  = em  ? (const uint8_t *)sj_abi_rd_ptr(em, SJ_EM_OFF_SPATIAL_HASH) : NULL;
    sj_fe_inval_pos_cells_r34(e, sh, old_x, old_zf,
                              SJ_ABI_RD(float, e, SJ_ENT_OFF_CACHED_POS_X),
                              SJ_ABI_RD(float, e, SJ_ENT_OFF_CACHED_POS_Z));
  }
}

static int install_opt_findents_v5_r31(void)
{
  /* 0x3463f0: endbr64; push r14 (2B); push r13 (2B); push r12 (2B) -> 6B stolen */
  static const uint8_t p_ts_add[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x56,0x41,0x55,0x41,0x54, 0x49,0x89,0xfc, 0x41,0x8b,0x44
  };
  /* 0x346230: endbr64; mov edx,[rdi+0x40] (3B); mov r9,rsi (3B) -> 6B stolen */
  static const uint8_t p_ts_rem[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x8b,0x57,0x40, 0x49,0x89,0xf1, 0x48,0x8b,0x47,0x30, 0x41,0x8b
  };
  /* 0x1aa4d0: endbr64; push rbx (1B); mov rbx,rdi (3B); mov rdi,[rdi+0x1d8] (7B) -> 11B stolen */
  static const uint8_t p_ucp[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x53, 0x48,0x89,0xfb, 0x48,0x8b,0xbf,0xd8,0x01,0x00,0x00, 0x48
  };
  void *o_add = NULL, *o_rem = NULL, *o_ucp = NULL;
  int ok_cnt = 0;

  if (!g_opt_findents_v5_r31)
    return 0;
  if (opt_install_callorig(DST_OFF_DB_TAGSET_ADD, p_ts_add, 6,
                           (void *)sj_tagset_add_hook_r31, &o_add, "tagset_add_74d")) {
    g_orig_tagset_add_r31 = (tagset_mut_fn)o_add;
    ok_cnt++;
  }
  if (opt_install_callorig(DST_OFF_TAGSET_REM_FN, p_ts_rem, 6,
                           (void *)sj_tagset_rem_hook_r31, &o_rem, "tagset_rem_74d")) {
    g_orig_tagset_rem_r31 = (tagset_mut_fn)o_rem;
    ok_cnt++;
  }
  if (opt_install_callorig(DST_OFF_ENT_UPD_CACHED_POS_FN, p_ucp, 11,
                           (void *)sj_ent_upd_cached_pos_hook_r31, &o_ucp, "ent_ucp_74d")) {
    g_orig_ent_upd_cached_pos_r31 = (ent_upd_cached_pos_fn)o_ucp;
    ok_cnt++;
  }
  if (ok_cnt == 3 && g_em_flush_hooked && g_orig_sh_update_pos && g_em_update_ent_pos_hooked_r31) {
    g_fe_inval_hooks_ok = 1;
    return 1;
  }
  /* Even if packed cell cache hooks couldn't all arm, 74D-1 Luna zero-shift still works. */
  return 1;
}

static int install_opt_find_entities_v2(void)
{
  /* 0x1ce700: endbr64; push r15 (2B); push r14 (2B); push r13 (2B) -> 6B stolen */
  static const uint8_t p_sfe[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x49,0x89,0xfc,0x48
  };
  void *o_sfe = NULL;
  if (opt_install_callorig(DST_OFF_SIM_PROXY_FIND_ENTITIES, p_sfe, 6,
                           (void *)sj_sim_proxy_find_entities_hook, &o_sfe,
                           "sim_proxy_find_entities")) {
    g_orig_sim_proxy_find_ent = (sim_proxy_find_ent_fn)o_sfe;
    return 1;
  }
  return 0;
}
#else
static int install_opt_find_entities_v2(void) { return 0; }
static int install_opt_findents_v5_r31(void) { return 0; }
#endif

