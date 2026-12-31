/*
** StarveJIT Win64 Unified Dual-Profile Engine — Wave 2 Port of Flagship Linux Opts 33–75D
** (`dst/opt/win64_engine/12_opts_33_75_port.inc`)
**
** Runs on BOTH `dontstarve_steam_x64.exe` (Client / Self-Hosted / DSA) and
** `dontstarve_dedicated_server_nullrenderer_x64.exe` (Dedicated Server) across
** all supported 64-bit builds (`770015`, `768999`, `768736`, `768513`, `765779`), wired
** onto `dst/opt/common/sj_opt_*.h` cross-platform kernels with ZERO MinGW runtime DLL
** imports (`kernel32.dll` ONLY) and ZERO raw magic hex struct offsets:
**
**   1. Opt 66A: Multi-class 16B/64B-aligned thread-safe Bullet slab allocator
**               (`SjBtAlignedSlab` {64, 80, 128, 256, 672B} covering `btRigidBody`
**               664B & `btCapsuleShape` 72B + 64B arena overflow & atomic `.data` swap)
**   2. Opt 46B / 68A / 69C (`EMPU v6`): Self-verifying 4096-slot per-entity
**               active-component bitmask sidecar, `cTransform` no-op Update/WallUpdate
**               skip, sorted component attach, and `Opt 46C/59D-3` Phase D sparse compaction
**   3. Opts 44 / 60A–B / 61C–D / 68B / 73B / 74D-2 (`FindEntities v6` & `SjDstTagSet`):
**               `cTagSet::HasTag` SSE2 detour, inline `add_merged_u32` / `try_remove_u32`,
**               2048-slot `AddTag` + `HashedString` intern caches, 16-slot mutation-exact
**               tag-table query cache + 512-slot `GCstr` tag hash cache + `SJShape` tag
**               tables, top-K partial distance selection, two-circle `CheckSleepers` cull,
**               and targeted 2-cell `SpatialHash` `pos_epoch` invalidation
**   4. Opts 54A / 59D-1 / 65B / 67B / 68C / 70D / 71B / 74B:
**               256-slot UAF-safe metatable `__index` cache for `OnPhysicsWake` read-only
**               skip, 64-slot `btCompoundShape` inertia memoization cache,
**               `synchronizeSingleMotionState` translate-only detour, collision-mask
**               packer, and `ServerSleepPred` hoisted distance/vismask evaluator
**   5. Opts 62A / 73E / 75A:
**               `NOFPRCLOBBER`-safe 1024-slot `GCstr` Klei `StringHash` cache across all
**               proxy/NetVar sites + expanded zero-stack-shift `Luna<T>::thunk` fast-paths
**   6. Opt 42:  Dependency-free pure-Win32 `SRWLOCK` + `CONDITION_VARIABLE` parallel
**               Bullet worker pool (`STARVEJIT_DST_PHYSICS_THREADS`, zero `libwinpthread`)
**               driving parallel motion-state pre-pass, unconstrained motion, transform
**               integration, activation state, `btDbvt` SSE2 AABB batch check, and LPT /
**               128-color constraint batch preparation on Server & Self-Hosted (`!pure_client`)
*/

/* =========================================================================
** 1. Opt 66A: Multi-Class 16B/64B-Aligned Thread-Safe Bullet Slab Allocator
** ========================================================================= */

static SjBtAlignedSlab g_srv_bt_opt66a_slab;
static volatile int    g_srv_bt_opt66a_inited = 0;
static SRWLOCK         g_srv_bt_opt66a_init_lock = SRWLOCK_INIT;

SJ_SRV_API int sj_srv_bt_slab_class_opt66a(size_t size, int alignment)
{
  return sj_common_bt_slab_class_opt66a(size, alignment);
}

static void *sj_srv_bt_opt66a_chunk_alloc(size_t align_bytes, size_t total_bytes)
{
  (void)align_bytes; /* VirtualAlloc reserves on 64 KB boundaries (>= 64B). */
  if (total_bytes == 0u)
    return NULL;
  return VirtualAlloc(NULL, total_bytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
}

static void sj_srv_bt_opt66a_chunk_free(void *chunk_ptr)
{
  if (chunk_ptr)
    VirtualFree(chunk_ptr, 0, MEM_RELEASE);
}

static void sj_srv_bt_opt66a_ensure_init(void)
{
  if (__atomic_load_n(&g_srv_bt_opt66a_inited, __ATOMIC_ACQUIRE) != 0)
    return;
  AcquireSRWLockExclusive(&g_srv_bt_opt66a_init_lock);
  if (__atomic_load_n(&g_srv_bt_opt66a_inited, __ATOMIC_RELAXED) == 0) {
    sj_common_bt_slab_init(&g_srv_bt_opt66a_slab);
    __atomic_store_n(&g_srv_bt_opt66a_inited, 1, __ATOMIC_RELEASE);
  }
  ReleaseSRWLockExclusive(&g_srv_bt_opt66a_init_lock);
}

static void *sj_srv_bt_opt66a_try_alloc(size_t size, int alignment)
{
  int eff_align = alignment;
  if (size == 0u || alignment <= 0 || (alignment & (alignment - 1)) != 0)
    return NULL;
  /* Classes 0 (64B), 2 (128B), 3 (256B), 5 (896B = 14 * 64B) sit at 64B multiples
     from a 64 KB-aligned VirtualAlloc base, so they naturally satisfy alignments
     up to 64B; class 4 (672B = 21 * 32B) satisfies alignments up to 32B; class 1
     (80B = 5 * 16B) satisfies alignments up to 16B. */
  if (alignment > 16) {
    if (alignment <= 64 &&
        (size <= 64u || (size > 80u && size <= 256u) || (size > 672u && size <= 896u)))
      eff_align = 16;
    else if (alignment <= 32 && size > 256u && size <= 672u)
      eff_align = 16;
    else
      return NULL;
  }
  sj_srv_bt_opt66a_ensure_init();
  return sj_common_bt_slab_alloc_ex(&g_srv_bt_opt66a_slab, size, eff_align,
                                    sj_srv_bt_opt66a_chunk_alloc);
}

static int sj_srv_bt_opt66a_try_free(void *ptr)
{
  if (!ptr || __atomic_load_n(&g_srv_bt_opt66a_inited, __ATOMIC_ACQUIRE) == 0)
    return 0;
  return sj_common_bt_slab_free(&g_srv_bt_opt66a_slab, ptr);
}

SJ_SRV_API void sj_srv_bt_opt66a_reset_for_test(void)
{
  AcquireSRWLockExclusive(&g_srv_bt_opt66a_init_lock);
  if (__atomic_load_n(&g_srv_bt_opt66a_inited, __ATOMIC_RELAXED) != 0) {
    sj_common_bt_slab_destroy_ex(&g_srv_bt_opt66a_slab, sj_srv_bt_opt66a_chunk_free);
    sj_common_bt_slab_init(&g_srv_bt_opt66a_slab);
  }
  ReleaseSRWLockExclusive(&g_srv_bt_opt66a_init_lock);
}

/* =========================================================================
** 2. Opt 46B / 68A / 69C (`EMPU v6`): Per-Entity Active-Component Bitmask,
**    `cTransform` No-Op Skip, Sorted Attach & `Opt 46C/59D-3` Compaction
** ========================================================================= */

#define SJ_SRV_EMPU_CACHE_SLOTS 4096u
#define SJ_SRV_EMPU_CACHE_MASK  (SJ_SRV_EMPU_CACHE_SLOTS - 1u)

typedef struct SjSrvEmpuSlot {
  const uint8_t      *ent;
  uint8_t *const     *comps_beg;
  uint8_t *const     *comps_end;
  uint32_t            guid;
  uint32_t            mask;
} SjSrvEmpuSlot;

static SjSrvEmpuSlot g_srv_empu_cache[SJ_SRV_EMPU_CACHE_SLOTS];

SJ_SRV_API void sj_srv_empu_reset(void)
{
  memset(g_srv_empu_cache, 0, sizeof(g_srv_empu_cache));
}

SJ_SRV_API uint32_t sj_srv_empu_classify_comp_vtbl(const void *vtbl,
                                                   uintptr_t exe_base,
                                                   const void *se_vtbl,
                                                   const void *fol_vtbl)
{
  if (!vtbl)
    return 0u;
  if (se_vtbl && vtbl == se_vtbl)
    return SJ_COMP_BIT_SOUND;
  if (fol_vtbl && vtbl == fol_vtbl)
    return SJ_COMP_BIT_FOLLOWER;
  if (exe_base != 0u && g_srv_rvas != NULL && (uintptr_t)vtbl >= exe_base) {
    uintptr_t vrva = (uintptr_t)vtbl - exe_base;
    const SjWin64Rvas_Rm3 *rm3 = &g_srv_rvas->rm3;
    if (vrva == rm3->vtbl_comp_transform)  return SJ_COMP_BIT_TRANSFORM;
    if (vrva == rm3->vtbl_comp_animstate)  return SJ_COMP_BIT_ANIMSTATE;
    if (vrva == rm3->vtbl_comp_physics)    return SJ_COMP_BIT_PHYSICS;
    if (vrva == rm3->vtbl_comp_soundemit || vrva == g_srv_rvas->core.vtbl_soundemitter)
      return SJ_COMP_BIT_SOUND;
    if (vrva == rm3->vtbl_comp_follower || vrva == g_srv_rvas->core.vtbl_follower)
      return SJ_COMP_BIT_FOLLOWER;
    if (vrva == rm3->vtbl_comp_minimap)    return SJ_COMP_BIT_MINIMAP;
    if (vrva == rm3->vtbl_comp_light)      return SJ_COMP_BIT_LIGHT;
    if (vrva == rm3->vtbl_comp_dynshadow || vrva == rm3->vtbl_comp_dynshadow2)
      return SJ_COMP_BIT_DYNSHADOW;
    if (vrva == rm3->vtbl_comp_lightwatch) return SJ_COMP_BIT_NET6C28;
    if (vrva == rm3->vtbl_comp_mapexpl)    return SJ_COMP_BIT_NET7148;
    if (vrva == rm3->vtbl_comp_shardcli)   return SJ_COMP_BIT_NET7BF8;
    if (vrva == rm3->vtbl_netcomp_rm3)     return SJ_COMP_BIT_NETWORK;
    /* Non-networked engine component whose GetNetworkInterface returns NULL
       and is neither SoundEmitter nor Follower (e.g. NetworkComponent main
       vtable, GroundCreepEntity, UI/client non-postupdate component). */
    if (((void *const *)vtbl)[SJ_COMP_VSLOT_GET_NET_IF] ==
        (void *)(exe_base + rm3->comp_getnet_null))
      return SJ_COMP_BIT_UITRANSFORM;
  }
  return SJ_COMP_BIT_OTHER;
}

SJ_SRV_API uint32_t sj_srv_empu_get_entity_mask(const uint8_t *ent,
                                                uintptr_t exe_base,
                                                const void *se_vtbl,
                                                const void *fol_vtbl,
                                                int *out_hit)
{
  uint32_t guid, idx, mask = 0u;
  uint8_t *const *cb;
  uint8_t *const *ce;
  uint8_t *const *it;
  SjSrvEmpuSlot *sl;

  if (out_hit) *out_hit = 0;
  if (!ent)
    return 0u;
  guid = SJ_ABI_RD(uint32_t, ent, SJ_ENT_WIN_OFF_GUID);
  if (guid == 0xffffffffu)
    return 0u;
  cb = *SJ_ABI_PTR(uint8_t *const *const, ent, SJ_ENT_WIN_OFF_COMPS_BEGIN);
  ce = *SJ_ABI_PTR(uint8_t *const *const, ent, SJ_ENT_WIN_OFF_COMPS_END);
  if (!cb || cb >= ce)
    return 0u;

  idx = (guid ^ (uint32_t)((uintptr_t)ent >> 6)) & SJ_SRV_EMPU_CACHE_MASK;
  sl = &g_srv_empu_cache[idx];
  if (sl->ent == ent && sl->guid == guid &&
      sl->comps_beg == cb && sl->comps_end == ce) {
    if (out_hit) *out_hit = 1;
    return sl->mask;
  }

  for (it = cb; it < ce; it++) {
    const uint8_t *c = *it;
    const void *vtbl;
    if (!c)
      continue;
    vtbl = *(const void *const *)c;
    mask |= sj_srv_empu_classify_comp_vtbl(vtbl, exe_base, se_vtbl, fol_vtbl);
  }
  sl->ent       = ent;
  sl->comps_beg = cb;
  sl->comps_end = ce;
  sl->guid      = guid;
  sl->mask      = mask;
  return mask;
}

SJ_SRV_API int sj_srv_transform_update_is_noop(const uint8_t *tr)
{
  return sj_common_transform_wall_update_is_noop(tr);
}

SJ_SRV_API size_t sj_srv_ent_attach_sorted_pos(const uint32_t *tids, size_t n,
                                               uint32_t new_tid, int *out_exists)
{
  return sj_common_ent_attach_sorted_pos_u32(tids, n, new_tid, out_exists);
}

static const void *sj_srv_phase_d_ident_ent(const void *elem)
{
  return elem;
}

static const void *sj_srv_phase_d_comp_owner_ent(const void *elem)
{
  return elem ? SJ_ABI_RD(const void *, elem, SJ_WIN_COMP_OFF_OWNER_ENT) : NULL;
}

SJ_SRV_API size_t sj_srv_phase_d_compact_ents(void **arr, size_t n,
                                              void *const *rem_sorted, size_t k)
{
  return sj_common_phase_d_compact_sorted_ptrs(arr, n, rem_sorted, k,
                                               sj_srv_phase_d_ident_ent,
                                               NULL, NULL);
}

SJ_SRV_API size_t sj_srv_phase_d_compact_comps(void **arr, size_t n,
                                               void *const *rem_sorted, size_t k,
                                               void **out_removed, size_t *io_rem_cnt)
{
  return sj_common_phase_d_compact_sorted_ptrs(arr, n, rem_sorted, k,
                                               sj_srv_phase_d_comp_owner_ent,
                                               out_removed, io_rem_cnt);
}

/* =========================================================================
** 3. Opts 44 / 60A–B / 61C–D / 68B / 73B (`FindEntities v6` & `SjDstTagSet`)
** ========================================================================= */

static SjTagAddSlot    g_srv_tag_add_cache[SJ_TAG_ADD_CACHE_SIZE];
static SjHsInternSlot  g_srv_hs_intern_cache[SJ_HS_INTERN_CACHE_SIZE];
static SjFeStrHashSlot g_srv_fe_str_hcache[SJ_FE_STR_HASH_CACHE_SIZE];

/* Opt 61C: 16-slot self-verifying FindEntities tag-table query cache.
   Avoids re-iterating & deduplicating recurring static tag tables (e.g.
   `MUST_TAGS`, `CANT_TAGS`, `ONEOF_TAGS` module locals) across hundreds of
   FindEntities queries per tick while verifying exact `TValue.u64` elements
   so in-place Lua table mutations are detected immediately with 0 stale risk! */
#define SJ_SRV_FE_TAG_QCACHE_SLOTS 16u
#define SJ_SRV_FE_TAG_QCACHE_MASK  (SJ_SRV_FE_TAG_QCACHE_SLOTS - 1u)
#define SJ_SRV_FE_TAG_QCACHE_MAXA  12u

typedef struct SjSrvFeTagQuerySlot {
  const GCtab *tab;
  uint32_t     asize;
  int32_t      out_cnt;
  uint64_t     raw_tv[SJ_SRV_FE_TAG_QCACHE_MAXA];
  uint32_t     hashes[SJ_SRV_FE_TAG_QCACHE_MAXA];
} SjSrvFeTagQuerySlot;

static SjSrvFeTagQuerySlot g_srv_fe_tag_qcache[SJ_SRV_FE_TAG_QCACHE_SLOTS];

SJ_SRV_API void sj_srv_tag_caches_reset(void)
{
  memset(g_srv_tag_add_cache, 0, sizeof(g_srv_tag_add_cache));
  memset(g_srv_hs_intern_cache, 0, sizeof(g_srv_hs_intern_cache));
  memset(g_srv_fe_str_hcache, 0, sizeof(g_srv_fe_str_hcache));
  memset(g_srv_fe_tag_qcache, 0, sizeof(g_srv_fe_tag_qcache));
}

/* NOFPRCLOBBER-safe (`SJ_OPT_NO_SSE`) integer byte copy for `SjTagAddSlot`. */
SJ_OPT_NO_SSE
static void sj_srv_tag_add_cache_store_nosse(const char *s, uint32_t hash,
                                             const char *interned)
{
  uint32_t idx;
  SjTagAddSlot *sl;
  size_t len = 0u, i;
  if (!s || !s[0] || !interned)
    return;
  while (s[len] != '\0') {
    len++;
    if (len >= SJ_TAG_ADD_KEY_MAX)
      return;
  }
  idx = (uint32_t)((((uintptr_t)s >> 4) ^ ((uintptr_t)s >> 12)) &
                   SJ_TAG_ADD_CACHE_MASK);
  sl = &g_srv_tag_add_cache[idx];
  sl->ptr      = s;
  sl->interned = interned;
  sl->hash     = hash;
  sl->len      = (uint32_t)len;
  for (i = 0u; i <= len; i++)
    sl->key[i] = s[i];
}

/* NOFPRCLOBBER-safe (`SJ_OPT_NO_SSE`) HashedString resolver for Direct-Bridge
   & Luna Entity:AddTag using 2048-slot SjTagAddSlot + SjHsInternSlot caches. */
SJ_OPT_NO_SSE
static void sj_srv_resolve_tag_hs_nosse(const char *s, SjMsvcHashedString *out_hs)
{
  typedef void (*hs_fn)(SjMsvcHashedString *, const char *);
  uint32_t h = 0u;
  const char *interned = NULL;

  if (sj_common_tag_add_cache_lookup(g_srv_tag_add_cache, s, &h, &interned)) {
    out_hs->hash  = h;
    out_hs->pad04 = 0u;
    out_hs->str   = interned;
    return;
  }
  h = sj_srv_strptr_klei_hash(s);
  if (h != 0u) {
    interned = sj_common_hs_intern_cache_lookup(g_srv_hs_intern_cache, h, s);
    if (interned != NULL) {
      out_hs->hash  = h;
      out_hs->pad04 = 0u;
      out_hs->str   = interned;
      sj_srv_tag_add_cache_store_nosse(s, h, interned);
      return;
    }
  }
  out_hs->hash  = 0u;
  out_hs->pad04 = 0u;
  out_hs->str   = g_srv_base
      ? *(const char *const *)(g_srv_base + g_srv_rvas->direct.g_empty_debug_str)
      : NULL;
  if (g_srv_base && g_srv_rvas && g_srv_rvas->direct.fn_hs_intern) {
    ((hs_fn)(g_srv_base + g_srv_rvas->direct.fn_hs_intern))(out_hs, s);
    if (out_hs->hash != 0u && out_hs->str != NULL) {
      sj_common_hs_intern_cache_store(g_srv_hs_intern_cache, out_hs->hash, out_hs->str);
      sj_srv_tag_add_cache_store_nosse(s, out_hs->hash, out_hs->str);
    }
  } else {
    out_hs->hash = h;
  }
}

static inline uint32_t sj_srv_fe_gcstr_tag_hash(const GCstr *s)
{
  uint32_t h = 0u;
  const char *bytes;
  if (!s)
    return 0u;
  bytes = strdata(s);
  if (sj_common_fe_str_hash_lookup(g_srv_fe_str_hcache, s, s->hash, s->len, bytes, &h))
    return h;
  h = sj_srv_gcstr_klei_hash(s);
  sj_common_fe_str_hash_store(g_srv_fe_str_hcache, s, s->hash, s->len, bytes, h);
  return h;
}

static int sj_srv_fe_parse_tag_tv_v6(const TValue *tv, uint32_t *out, int max_n)
{
  const GCtab *t;
  uint32_t asz, i;
  int cnt = 0;

  if (tvisnil(tv))
    return 0;
  if (!tvistab(tv))
    return -1;
  t = tabV(tv);
  if (tabref(t->metatable) != NULL)
    return -1;

#if defined(STARVEJIT) && LJ_GC64
  /* Stock ParseTagTable uses integer array keys (lua_rawgeti 1..n); shaped
     string-keyed tables must fall back (-1) to stock ParseTagTable. */
  if (sj_tab_is_shaped(t))
    return -1;
#endif

  if (t->hmask > 0u || !tvisnil(&noderef(t->node)[0].val))
    return -1;

  asz = t->asize;
  if (asz > 0u && asz <= SJ_SRV_FE_TAG_QCACHE_MAXA && max_n >= (int)SJ_SRV_FE_TAG_QCACHE_MAXA) {
    uint32_t qidx = (uint32_t)((((uintptr_t)t >> 5) ^ ((uintptr_t)t >> 11)) &
                               SJ_SRV_FE_TAG_QCACHE_MASK);
    SjSrvFeTagQuerySlot *qsl = &g_srv_fe_tag_qcache[qidx];
    const TValue *arr = tvref(t->array);
    if (qsl->tab == t && qsl->asize == asz && qsl->out_cnt >= 0 && qsl->out_cnt <= max_n) {
      int match = 1;
      for (i = 0u; i < asz; i++) {
        if (arr[i].u64 != qsl->raw_tv[i]) {
          match = 0;
          break;
        }
      }
      if (match) {
        for (i = 0u; i < (uint32_t)qsl->out_cnt; i++)
          out[i] = qsl->hashes[i];
        return qsl->out_cnt;
      }
    }
    for (i = 0u; i < asz; i++) {
      cTValue *v = &arr[i];
      if (tvisnil(v))
        continue;
      if (!tvisstr(v))
        return -1;
      {
        uint32_t h = sj_srv_fe_gcstr_tag_hash(strV(v));
        int j, dup = 0;
        for (j = 0; j < cnt; j++) {
          if (out[j] == h) { dup = 1; break; }
        }
        if (!dup) {
          if (cnt >= max_n)
            return -1;
          out[cnt++] = h;
        }
      }
    }
    qsl->tab     = t;
    qsl->asize   = asz;
    qsl->out_cnt = cnt;
    for (i = 0u; i < asz; i++)
      qsl->raw_tv[i] = arr[i].u64;
    for (i = 0u; i < (uint32_t)cnt; i++)
      qsl->hashes[i] = out[i];
    return cnt;
  }

  for (i = 0u; i < asz; i++) {
    cTValue *v = arrayslot(t, i);
    if (tvisnil(v))
      continue;
    if (!tvisstr(v))
      return -1;
    {
      uint32_t h = sj_srv_fe_gcstr_tag_hash(strV(v));
      int j, dup = 0;
      for (j = 0; j < cnt; j++) {
        if (out[j] == h) { dup = 1; break; }
      }
      if (!dup) {
        if (cnt >= max_n)
          return -1;
        out[cnt++] = h;
      }
    }
  }
  return cnt;
}

/* Opt 61D: cTagSet::HasTag SSE2 hybrid detour (`spatial.tagset_has_tag`). */
static srv_tagset_has_fn g_srv_orig_ts_has_w8 = NULL;

static uint8_t sj_srv_ts_has_hook(const SjMsvcTagSet *ts, const SjHashedStr *hs)
{
  if (!ts || !hs || ts->count == 0u || !ts->data)
    return 0u;
  return sj_common_tagset_has_tag_sse2(ts->data, ts->count, hs->hash);
}

SJ_SRV_API uint8_t sj_srv_tagset_has_tag_sse2(const uint32_t *tags,
                                              uint32_t count,
                                              uint32_t hash)
{
  return sj_common_tagset_has_tag_sse2(tags, count, hash);
}

SJ_SRV_API int sj_srv_tagset_add_merged(SjMsvcTagSet *ts, uint32_t hash)
{
  return sj_common_tagset_add_merged_u32((uint8_t *)ts, hash);
}

SJ_SRV_API int sj_srv_tagset_try_remove(SjMsvcTagSet *ts, uint32_t hash)
{
  if (!ts || (!ts->data && ts->count != 0u))
    return 0;
  if (sj_common_tagset_try_remove_u32(ts->data, &ts->count, hash)) {
    ts->dirty = 1u;
    return 1;
  }
  return 0;
}

SJ_SRV_API size_t sj_srv_find_ent_topk_select(SjSrvFindEntItem *items,
                                              size_t n, size_t k)
{
  return sj_common_find_ent_topk_select(items, n, k);
}

SJ_SRV_API int sj_srv_spatial_cell_in_two_circles(int32_t cx, int32_t cz,
                                                  float cell_size,
                                                  float c1x, float c1z,
                                                  float c2x, float c2z,
                                                  float r1, float r2,
                                                  float pad)
{
  return sj_common_spatial_cell_in_two_circles(cx, cz, cell_size,
                                               c1x, c1z, c2x, c2z,
                                               r1, r2, pad);
}

/* =========================================================================
** 4. Opts 54A / 59D-1 / 62A / 65B / 70D / 71B / 74B:
**    256-Slot UAF-Safe Metatable `__index` Prover Cache, Compound Inertia
**    Memoization Cache, `synchronizeSingleMotionState` Detour & Sleep Pred
** ========================================================================= */

#define SJ_SRV_PW_MT_CACHE_SLOTS 256u
#define SJ_SRV_PW_MT_CACHE_MASK  (SJ_SRV_PW_MT_CACHE_SLOTS - 1u)

typedef struct SjSrvPwMtSlot {
  const GCtab *mt;
  const Node  *mt_node;
  uint32_t     mt_hmask;
  uint32_t     idx_slot;
  uint64_t     exp_idx_key;
  uint64_t     exp_idx_val;
  const GCtab *base_mt;     /* NULL for 1-level, or parent table for 2-level */
  const Node  *base_node;
  uint32_t     base_hmask;
  uint32_t     base_idx_slot;
  uint64_t     base_exp_key;
  uint64_t     base_exp_val;
  uint8_t      kind;        /* 1 = plain 1-level self-__index,
                               2 = 2-level table __index (mt -> base_mt, base_mt.__index==base_mt),
                               3 = stock Class(props) closure (check t._ + mt!) */
} SjSrvPwMtSlot;

static SjSrvPwMtSlot g_srv_pw_mt_cache[SJ_SRV_PW_MT_CACHE_SLOTS];

static void sj_srv_pw_mt_cache_reset(void)
{
  memset(g_srv_pw_mt_cache, 0, sizeof(g_srv_pw_mt_cache));
}

/* Find unshaped Node index of `key` in `t->node` if present; returns 1 on hit. */
static inline int sj_srv_tab_find_unshaped_str_node(const GCtab *t,
                                                    const GCstr *key,
                                                    const Node **out_base,
                                                    uint32_t *out_hmask,
                                                    uint32_t *out_idx,
                                                    uint64_t *out_key_u64,
                                                    uint64_t *out_val_u64)
{
  const Node *base_nd, *n;
  uint64_t ktv;
  if (!t || !key)
    return 0;
#if defined(STARVEJIT) && LJ_GC64
  if (sj_tab_is_shaped(t))
    return 0;
#endif
  base_nd = noderef(t->node);
  n = hashstr(t, key);
  ktv = ((uint64_t)LJ_TSTR << 47) | (uint64_t)(uintptr_t)key;
  do {
    if (n->key.u64 == ktv) {
      uint32_t nidx = (uint32_t)(n - base_nd);
      if (n >= base_nd && nidx <= t->hmask) {
        *out_base    = base_nd;
        *out_hmask   = t->hmask;
        *out_idx     = nidx;
        *out_key_u64 = ktv;
        *out_val_u64 = n->val.u64;
        return 1;
      }
      return 0;
    }
  } while ((n = nextnode(n)));
  return 0;
}

static int sj_srv_pw_mt_chain_lacks_key_cached(const GCtab *t,
                                               const GCstr *key,
                                               int max_depth,
                                               int *out_cache_hit)
{
  const GCtab *mt;
  uint32_t cidx;
  SjSrvPwMtSlot *sl;

  if (out_cache_hit) *out_cache_hit = 0;
  if (!t)
    return 1;
  if (!key)
    return 0;

  /* 1. Always check leaf instance table `t` first (1 bloom bit test in 31/32 cases). */
  if (sj_common_pw_ro_tab_has_key(t, key))
    return 0;
  mt = tabref(t->metatable);
  if (!mt)
    return 1;

  cidx = (uint32_t)((((uintptr_t)mt >> 5) ^ ((uintptr_t)mt >> 12)) &
                    SJ_SRV_PW_MT_CACHE_MASK);
  sl = &g_srv_pw_mt_cache[cidx];

  /* 2. O(1) UAF-safe cached metatable Node* verification (zero `__index` hash probe!). */
  if (sl->kind != 0u && sl->mt == mt &&
#if defined(STARVEJIT) && LJ_GC64
      !sj_tab_is_shaped(mt) &&
#endif
      noderef(mt->node) == sl->mt_node &&
      mt->hmask == sl->mt_hmask &&
      sl->idx_slot <= mt->hmask &&
      sl->mt_node[sl->idx_slot].key.u64 == sl->exp_idx_key &&
      sl->mt_node[sl->idx_slot].val.u64 == sl->exp_idx_val) {
    if (sl->kind == 1u && tabref(mt->metatable) == NULL) {
      if (out_cache_hit) *out_cache_hit = 1;
      return sj_common_pw_ro_tab_has_key(mt, key) ? 0 : 1;
    }
    if (sl->kind == 2u && sl->base_mt != NULL &&
        tabref(mt->metatable) == sl->base_mt &&
        tabref(sl->base_mt->metatable) == NULL &&
#if defined(STARVEJIT) && LJ_GC64
        !sj_tab_is_shaped(sl->base_mt) &&
#endif
        noderef(sl->base_mt->node) == sl->base_node &&
        sl->base_mt->hmask == sl->base_hmask &&
        sl->base_idx_slot <= sl->base_mt->hmask &&
        sl->base_node[sl->base_idx_slot].key.u64 == sl->base_exp_key &&
        sl->base_node[sl->base_idx_slot].val.u64 == sl->base_exp_val) {
      if (out_cache_hit) *out_cache_hit = 1;
      if (sj_common_pw_ro_tab_has_key(mt, key))
        return 0;
      return sj_common_pw_ro_tab_has_key(sl->base_mt, key) ? 0 : 1;
    }
    if (sl->kind == 3u && tabref(mt->metatable) == NULL &&
        g_srv_pw_ro_str_under != NULL && g_srv_pw_ro_str_metatable != NULL &&
        !sj_common_pw_ro_tab_has_key(mt, g_srv_pw_ro_str_metatable)) {
      cTValue *utv = sj_common_lj_tab_getstr_fast(t, g_srv_pw_ro_str_under);
      if (utv && tvistab(utv)) {
        const GCtab *ut = tabV(utv);
        if (tabref(ut->metatable) == NULL) {
          if (out_cache_hit) *out_cache_hit = 1;
          if (sj_common_pw_ro_tab_has_key(ut, key))
            return 0;
          return sj_common_pw_ro_tab_has_key(mt, key) ? 0 : 1;
        }
      }
    }
  }

  /* 3. Slow path: full bounded read-only metatable chain prover + cache populate. */
  {
    SjCommonPwRoCtx ctx;
    int res;
    ctx.L             = g_srv_pw_ro_L;
    ctx.ents          = g_srv_pw_ro_ents;
    ctx.str_ents      = g_srv_pw_ro_str_ents;
    ctx.str_comps     = g_srv_pw_ro_str_comps;
    ctx.str_index     = g_srv_pw_ro_str_index;
    ctx.str_under     = g_srv_pw_ro_str_under;
    ctx.str_metatable = g_srv_pw_ro_str_metatable;
    ctx.class_idx_fn  = g_srv_pw_ro_class_idx;
    res = sj_common_pw_ro_chain_lacks_key(&ctx, t, key, max_depth);
    if (res && g_srv_pw_ro_str_index != NULL) {
      const Node *nd_base = NULL;
      uint32_t hm = 0u, islot = 0u;
      uint64_t k_u64 = 0ULL, v_u64 = 0ULL;
      if (sj_srv_tab_find_unshaped_str_node(mt, g_srv_pw_ro_str_index,
                                            &nd_base, &hm, &islot,
                                            &k_u64, &v_u64)) {
        cTValue *itv = &nd_base[islot].val;
        if (tvistab(itv) && tabV(itv) == mt && tabref(mt->metatable) == NULL) {
          memset(sl, 0, sizeof(*sl));
          sl->mt          = mt;
          sl->mt_node     = nd_base;
          sl->mt_hmask    = hm;
          sl->idx_slot    = islot;
          sl->exp_idx_key = k_u64;
          sl->exp_idx_val = v_u64;
          sl->kind        = 1u;
        } else if (tvistab(itv) && tabV(itv) == mt && tabref(mt->metatable) != NULL) {
          const GCtab *bmt = tabref(mt->metatable);
          const Node *bnd = NULL;
          uint32_t bhm = 0u, bslot = 0u;
          uint64_t bk = 0ULL, bv = 0ULL;
          if (tabref(bmt->metatable) == NULL &&
              sj_srv_tab_find_unshaped_str_node(bmt, g_srv_pw_ro_str_index,
                                                &bnd, &bhm, &bslot, &bk, &bv) &&
              tvistab(&bnd[bslot].val) && tabV(&bnd[bslot].val) == bmt) {
            memset(sl, 0, sizeof(*sl));
            sl->mt            = mt;
            sl->mt_node       = nd_base;
            sl->mt_hmask      = hm;
            sl->idx_slot      = islot;
            sl->exp_idx_key   = k_u64;
            sl->exp_idx_val   = v_u64;
            sl->base_mt       = bmt;
            sl->base_node     = bnd;
            sl->base_hmask    = bhm;
            sl->base_idx_slot = bslot;
            sl->base_exp_key  = bk;
            sl->base_exp_val  = bv;
            sl->kind          = 2u;
          }
        } else if (tvisfunc(itv) && g_srv_pw_ro_class_idx != NULL &&
                   (const void *)funcV(itv) == g_srv_pw_ro_class_idx &&
                   tabref(mt->metatable) == NULL) {
          memset(sl, 0, sizeof(*sl));
          sl->mt          = mt;
          sl->mt_node     = nd_base;
          sl->mt_hmask    = hm;
          sl->idx_slot    = islot;
          sl->exp_idx_key = k_u64;
          sl->exp_idx_val = v_u64;
          sl->kind        = 3u;
        }
      }
    }
    return res;
  }
}

/* Opt 74B: 64-slot direct-mapped btCompoundShape inertia memoization cache. */
#define SJ_SRV_BT_COMP_INER_SLOTS 64u
#define SJ_SRV_BT_COMP_INER_MASK  (SJ_SRV_BT_COMP_INER_SLOTS - 1u)

typedef struct SjSrvBtCompInerSlot {
  const void *shape;
  int32_t     n_children;
  uint32_t    min_bits[3];
  uint32_t    max_bits[3];
  uint32_t    margin_bits;
  uint32_t    mass_bits;
  float       inertia[3];
} SjSrvBtCompInerSlot;

static SjSrvBtCompInerSlot g_srv_bt_comp_iner_cache[SJ_SRV_BT_COMP_INER_SLOTS];

SJ_SRV_API void sj_srv_bt_comp_iner_cache_reset(void)
{
  memset(g_srv_bt_comp_iner_cache, 0, sizeof(g_srv_bt_comp_iner_cache));
}

SJ_SRV_API void sj_srv_bt_compound_calc_inertia_cached(const void *shape,
                                                       int32_t n_children,
                                                       const float local_aabb_min[3],
                                                       const float local_aabb_max[3],
                                                       float margin, float mass,
                                                       float out_inertia[3],
                                                       int *out_hit)
{
  uint32_t mib[3], mab[3], mgb, msb, idx;
  SjSrvBtCompInerSlot *sl;

  if (out_hit) *out_hit = 0;
  memcpy(mib, local_aabb_min, 12u);
  memcpy(mab, local_aabb_max, 12u);
  memcpy(&mgb, &margin, 4u);
  memcpy(&msb, &mass, 4u);

  idx = (uint32_t)((((uintptr_t)shape >> 4) ^ ((uintptr_t)shape >> 11) ^ msb) &
                   SJ_SRV_BT_COMP_INER_MASK);
  sl = &g_srv_bt_comp_iner_cache[idx];
  if (sl->shape == shape && sl->n_children == n_children &&
      sl->margin_bits == mgb && sl->mass_bits == msb &&
      sl->min_bits[0] == mib[0] && sl->min_bits[1] == mib[1] && sl->min_bits[2] == mib[2] &&
      sl->max_bits[0] == mab[0] && sl->max_bits[1] == mab[1] && sl->max_bits[2] == mab[2]) {
    out_inertia[0] = sl->inertia[0];
    out_inertia[1] = sl->inertia[1];
    out_inertia[2] = sl->inertia[2];
    if (out_hit) *out_hit = 1;
    return;
  }

  sj_common_bt_compound_calc_inertia(local_aabb_min, local_aabb_max,
                                     margin, mass, out_inertia);
  sl->shape       = shape;
  sl->n_children  = n_children;
  sl->min_bits[0] = mib[0];
  sl->min_bits[1] = mib[1];
  sl->min_bits[2] = mib[2];
  sl->max_bits[0] = mab[0];
  sl->max_bits[1] = mab[1];
  sl->max_bits[2] = mab[2];
  sl->margin_bits = mgb;
  sl->mass_bits   = msb;
  sl->inertia[0]  = out_inertia[0];
  sl->inertia[1]  = out_inertia[1];
  sl->inertia[2]  = out_inertia[2];
}

/* Opt 59D-1: btDiscreteDynamicsWorld::synchronizeSingleMotionState detour. */
typedef void (*srv_bt_sync_single_fn)(void *world, void *body);
static srv_bt_sync_single_fn g_srv_orig_bt_sync_single = NULL;

static void sj_srv_bt_sync_single_motion_hook(void *world, void *body_ptr)
{
  typedef void (*tr_setpos_fn)(void *tr, const float pos[3]);
  uint8_t *w = (uint8_t *)world;
  uint8_t *body = (uint8_t *)body_ptr;
  uint8_t *ms;

  if (!w || !body)
    return;
  ms = *SJ_ABI_PTR(uint8_t *const, body, SJ_BT_BODY_WIN_OFF_MOTION_STATE);
  if (!ms || (body[SJ_BT_BODY_WIN_OFF_COLLISION_FLAGS] & 0x03u) != 0u)
    return;

  if (*(const uint8_t *)(g_srv_base + g_srv_rvas->bullet.phys_threaded_flag) == 0u &&
      *(void **)ms == (void *)(g_srv_base + g_srv_rvas->bullet.phys_motion_vtbl)) {
    uint8_t *tr = *SJ_ABI_PTR(uint8_t *const, ms, SJ_WIN_PHYS_MSTATE_OFF_TRANSFORM);
    if (tr) {
      float local_time = SJ_ABI_RD(float, w, SJ_BT_WORLD_WIN_OFF_LOCAL_TIME);
      int lat_comp = (w[SJ_BT_WORLD_WIN_OFF_LATENCY_MOTION_STATE] != 0u);
      float fts = SJ_ABI_RD(float, w, SJ_WIN_BT_WORLD_OFF_FIXED_TIMESTEP);
      float dt = (lat_comp && fts != 0.0f)
          ? (local_time - fts)
          : (local_time * SJ_ABI_RD(float, body, SJ_BT_BODY_WIN_OFF_HIT_FRACTION));
      const float *io = SJ_ABI_CPTR(float, body, SJ_WIN_BT_BODY_OFF_INTERP_ORIGIN);
      const float *iv = SJ_ABI_CPTR(float, body, SJ_BT_BODY_WIN_OFF_INTERP_LIN_VEL);
      float pos[3];
      uint8_t *ent = *SJ_ABI_PTR(uint8_t *const, tr, SJ_TR_WIN_OFF_OWNER_ENT);
      pos[0] = io[0] + dt * iv[0];
      pos[1] = io[1] + dt * iv[1];
      pos[2] = io[2] + dt * iv[2];
      if (ent && sj_srv_bt_sync_motion_can_skip_pos(
              pos[0], pos[1], pos[2],
              SJ_ABI_CPTR(float, tr, SJ_TR_WIN_OFF_LOCAL_POS_X),
              SJ_ABI_CPTR(float, tr, SJ_WIN_TR_OFF_WORLD_POS_X),
              SJ_ABI_RD(uint16_t, tr, SJ_TR_WIN_OFF_DIRTY_REP_FLAGS),
              *SJ_ABI_PTR(void *const, ent, SJ_ENT_WIN_OFF_PARENT),
              *SJ_ABI_PTR(void *const, ent, SJ_ENT_WIN_OFF_PLATFORM_CHILDREN_BEGIN),
              *SJ_ABI_PTR(void *const, ent, SJ_ENT_WIN_OFF_PLATFORM_CHILDREN_END)))
        return;
      sj_srv_bt_sync_setpos_fast(
          tr, ent, pos,
          (tr_setpos_fn)(g_srv_base + g_srv_rvas->bullet.tr_setpos_inner));
      return;
    }
  }
  if (g_srv_orig_bt_sync_single)
    g_srv_orig_bt_sync_single(world, body_ptr);
}

SJ_SRV_API int16_t sj_srv_phys_pack_coll_mask(const uint32_t *masks, int count)
{
  return sj_common_phys_pack_coll_mask(masks, count);
}

SJ_SRV_API int sj_srv_server_sleep_pred_eval(const SjFlushClientSnap *snap,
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
  return sj_common_server_sleep_pred_eval(snap, ent, root_ent, root_x, root_z,
                                          has_net, cur_vismask, cur_sleeping,
                                          is_descendant_of,
                                          out_awake_mask, out_should_sleep);
}

/* =========================================================================
** 5. Opt 42: Pure-Win32 `SRWLOCK` + `CONDITION_VARIABLE` Parallel Bullet
**            Worker Pool (`kernel32.dll` ONLY — ZERO `libwinpthread` DLLs!)
** ========================================================================= */

static SjSrvBtPool g_srv_bt_pool;
static int         g_srv_bt_pool_target_threads = 0;

static DWORD WINAPI sj_srv_bt_pool_worker_proc(LPVOID param)
{
  SjSrvBtWorkerArg *wa = (SjSrvBtWorkerArg *)param;
  SjSrvBtPool *pool = wa->pool;
  int my_idx = wa->worker_idx;
  uint64_t last_gen = 0ULL;

  for (;;) {
    sj_srv_bt_task_fn fn;
    void *ctx;
    int nt;

    AcquireSRWLockExclusive(&pool->lock);
    while (!pool->stop && pool->gen == last_gen)
      SleepConditionVariableSRW(&pool->work_cv, &pool->lock, INFINITE, 0);
    if (pool->stop) {
      ReleaseSRWLockExclusive(&pool->lock);
      return 0;
    }
    last_gen = pool->gen;
    fn  = pool->task_fn;
    ctx = pool->task_ctx;
    nt  = pool->num_threads;
    ReleaseSRWLockExclusive(&pool->lock);

    if (fn)
      fn(my_idx, nt, ctx);

    AcquireSRWLockExclusive(&pool->lock);
    pool->active_workers--;
    if (pool->active_workers == 0)
      WakeAllConditionVariable(&pool->done_cv);
    ReleaseSRWLockExclusive(&pool->lock);
  }
}

SJ_SRV_API int sj_srv_bt_pool_init(SjSrvBtPool *pool, int requested_threads)
{
  int i, spawned = 1;
  if (!pool)
    return 0;
  memset(pool, 0, sizeof(*pool));
  InitializeSRWLock(&pool->lock);
  InitializeConditionVariable(&pool->work_cv);
  InitializeConditionVariable(&pool->done_cv);

  if (requested_threads <= 1) {
    pool->num_threads = 1;
    pool->inited = 1;
    return 1;
  }
  if (requested_threads > SJ_COMMON_BT_POOL_MAX_THREADS)
    requested_threads = SJ_COMMON_BT_POOL_MAX_THREADS;

  pool->num_threads = requested_threads;
  for (i = 1; i < requested_threads; i++) {
    pool->wargs[i].pool       = pool;
    pool->wargs[i].worker_idx = i;
    pool->threads[i] = CreateThread(NULL, 256u * 1024u,
                                    sj_srv_bt_pool_worker_proc,
                                    &pool->wargs[i], 0, NULL);
    if (!pool->threads[i])
      break;
    spawned++;
  }
  if (spawned < requested_threads) {
    /* Partial thread creation failure: cleanly stop any spawned threads and
       fall back deterministically to single-threaded mode. */
    int j;
    AcquireSRWLockExclusive(&pool->lock);
    pool->stop = 1;
    WakeAllConditionVariable(&pool->work_cv);
    ReleaseSRWLockExclusive(&pool->lock);
    for (j = 1; j < spawned; j++) {
      if (pool->threads[j]) {
        WaitForSingleObject(pool->threads[j], INFINITE);
        CloseHandle(pool->threads[j]);
        pool->threads[j] = NULL;
      }
    }
    pool->stop = 0;
    pool->num_threads = 1;
    pool->inited = 1;
    return 1;
  }
  pool->inited = 1;
  return spawned;
}

SJ_SRV_API void sj_srv_bt_pool_shutdown(SjSrvBtPool *pool)
{
  int i, nt;
  if (!pool || !pool->inited)
    return;
  nt = pool->num_threads;
  if (nt > 1) {
    AcquireSRWLockExclusive(&pool->lock);
    while (pool->active_workers > 0)
      SleepConditionVariableSRW(&pool->done_cv, &pool->lock, INFINITE, 0);
    pool->stop = 1;
    WakeAllConditionVariable(&pool->work_cv);
    ReleaseSRWLockExclusive(&pool->lock);

    for (i = 1; i < nt; i++) {
      if (pool->threads[i]) {
        WaitForSingleObject(pool->threads[i], INFINITE);
        CloseHandle(pool->threads[i]);
        pool->threads[i] = NULL;
      }
    }
  }
  pool->num_threads = 0;
  pool->inited = 0;
  pool->stop = 0;
}

SJ_SRV_API void sj_srv_bt_pool_run(SjSrvBtPool *pool,
                                   sj_srv_bt_task_fn fn,
                                   void *ctx)
{
  if (!fn)
    return;
  if (!pool || !pool->inited || pool->num_threads <= 1) {
    fn(0, 1, ctx);
    return;
  }
  AcquireSRWLockExclusive(&pool->lock);
  pool->task_fn        = fn;
  pool->task_ctx       = ctx;
  pool->active_workers = pool->num_threads - 1;
  pool->gen++;
  WakeAllConditionVariable(&pool->work_cv);
  ReleaseSRWLockExclusive(&pool->lock);

  /* Main simulation thread executes worker slice 0 concurrently. */
  fn(0, pool->num_threads, ctx);

  AcquireSRWLockExclusive(&pool->lock);
  while (pool->active_workers > 0)
    SleepConditionVariableSRW(&pool->done_cv, &pool->lock, INFINITE, 0);
  pool->task_fn  = NULL;
  pool->task_ctx = NULL;
  ReleaseSRWLockExclusive(&pool->lock);
}

SJ_SRV_API int sj_srv_bt_resolve_physics_threads_env(const char *phys_env,
                                                     const char *legacy_env,
                                                     int hw_cpus)
{
  const char *env = (phys_env && phys_env[0] != '\0') ? phys_env : legacy_env;
  if (env && env[0] != '\0') {
    char *endp = NULL;
    long val = strtol(env, &endp, 10);
    if (endp == env || val <= 1)
      return 0;
    if (val > SJ_COMMON_BT_POOL_MAX_THREADS)
      val = SJ_COMMON_BT_POOL_MAX_THREADS;
    return (int)val;
  }
  if (hw_cpus <= 1)
    return 0;
  return (hw_cpus < 4) ? hw_cpus : 4;
}

static void sj_srv_bt_pool_configure_env(int want_bullet)
{
  SYSTEM_INFO si;
  int hw_cpus;
  if (!want_bullet) {
    g_srv_bt_pool_target_threads = 0;
    return;
  }
  GetSystemInfo(&si);
  hw_cpus = (si.dwNumberOfProcessors > 0u) ? (int)si.dwNumberOfProcessors : 4;
  g_srv_bt_pool_target_threads = sj_srv_bt_resolve_physics_threads_env(
      getenv("STARVEJIT_DST_PHYSICS_THREADS"),
      getenv("STARVEJIT_DST_OPT_BULLET_THREADS"),
      hw_cpus);
}

/* Lazily start worker pool outside DllMain loader lock, gated on !pure_client! */
static SjSrvBtPool *sj_srv_bt_get_active_pool(void)
{
  if (g_srv_bt_pool_target_threads < 2 || sj_srv_is_pure_client())
    return NULL;
  if (!g_srv_bt_pool.inited) {
    if (sj_srv_bt_pool_init(&g_srv_bt_pool, g_srv_bt_pool_target_threads) < 2)
      return NULL;
  }
  return (g_srv_bt_pool.num_threads >= 2) ? &g_srv_bt_pool : NULL;
}

#ifdef STARVEJIT_WIN64_SRV_UNIT_TEST
static void sj_srv_bt_pool_shutdown_global(void)
{
  if (g_srv_bt_pool.inited)
    sj_srv_bt_pool_shutdown(&g_srv_bt_pool);
}
#endif

/* --- Opt 42 Parallel Bullet Batch Kernels --- */

#define SJ_SRV_BT_PAR_MIN_BODIES 128
#define SJ_SRV_BT_PAR_MIN_PAIRS  256

/* 42A: Parallel predictUnconstrainedMotion (per-worker SjSrvBtDampCache, 100% bit-exact) */
typedef struct SjSrvBtParPredUnconCtx {
  uint8_t        **bodies;
  int32_t          n;
  float            dt;
  uint8_t         *need_fallback;
  SjSrvBtDampCache dc[SJ_COMMON_BT_POOL_MAX_THREADS];
} SjSrvBtParPredUnconCtx;

static SjSrvBtParPredUnconCtx g_srv_bt_par_pred_ctx;
static uint8_t               *g_srv_bt_par_fallback_buf = NULL;
static int32_t                g_srv_bt_par_fallback_cap = 0;

static uint8_t *sj_srv_bt_ensure_fallback_buf(int32_t n)
{
  if (n <= g_srv_bt_par_fallback_cap && g_srv_bt_par_fallback_buf)
    return g_srv_bt_par_fallback_buf;
  {
    int32_t ncap = (n < 512) ? 512 : (n + (n >> 1));
    uint8_t *nb = (uint8_t *)realloc(g_srv_bt_par_fallback_buf, (size_t)ncap);
    if (!nb)
      return NULL;
    g_srv_bt_par_fallback_buf = nb;
    g_srv_bt_par_fallback_cap = ncap;
    return nb;
  }
}

static void sj_srv_bt_par_pred_uncon_worker(int wid, int nt, void *vctx)
{
  SjSrvBtParPredUnconCtx *ctx = (SjSrvBtParPredUnconCtx *)vctx;
  int32_t s = (int32_t)(((int64_t)ctx->n * wid) / nt);
  int32_t e = (int32_t)(((int64_t)ctx->n * (wid + 1)) / nt);
  SjSrvBtDampCache *dc = &ctx->dc[wid];
  int32_t i;

  for (i = s; i < e; i++) {
    uint8_t *body = ctx->bodies[i];
    ctx->need_fallback[i] = 0u;
    if (i + 2 < e)
      __builtin_prefetch(ctx->bodies[i + 2], 1, 1);
    if (!body || (SJ_ABI_RD(uint32_t, body, SJ_BT_BODY_WIN_OFF_COLLISION_FLAGS) & 3u) != 0u)
      continue;
    if (!sj_srv_bt_predict_unconstrained_body(body, ctx->dt, dc))
      ctx->need_fallback[i] = 1u;
  }
}

static int sj_srv_bt_try_parallel_pred_uncon(SjSrvBtPool *pool,
                                             uint8_t **bodies, int32_t n,
                                             float dt,
                                             srv_bt_apply_damp_fn apply_damp,
                                             srv_bt_pred_integ_fn pred_tr)
{
  uint8_t *fb;
  int32_t i;
  if (!pool || !pool->inited || pool->num_threads < 2 || n < SJ_SRV_BT_PAR_MIN_BODIES)
    return 0;
  fb = sj_srv_bt_ensure_fallback_buf(n);
  if (!fb)
    return 0;
  g_srv_bt_par_pred_ctx.bodies        = bodies;
  g_srv_bt_par_pred_ctx.n             = n;
  g_srv_bt_par_pred_ctx.dt            = dt;
  g_srv_bt_par_pred_ctx.need_fallback = fb;
  sj_srv_bt_pool_run(pool, sj_srv_bt_par_pred_uncon_worker, &g_srv_bt_par_pred_ctx);
  for (i = 0; i < n; i++) {
    if (fb[i]) {
      uint8_t *body = bodies[i];
      apply_damp(body, dt);
      pred_tr(body, dt, SJ_ABI_PTR(uint8_t, body, SJ_BT_BODY_WIN_OFF_INTERP_WORLD_TRANSFORM));
    }
  }
  return 1;
}

/* 42B: Parallel integrateTransforms (100% bit-exact) */
typedef struct SjSrvBtParIntegCtx {
  uint8_t **bodies;
  int32_t   n;
  float     dt;
  int       use_ccd;
  uint8_t  *need_fallback;
} SjSrvBtParIntegCtx;

static void sj_srv_bt_par_integ_worker(int wid, int nt, void *vctx)
{
  SjSrvBtParIntegCtx *ctx = (SjSrvBtParIntegCtx *)vctx;
  int32_t s = (int32_t)(((int64_t)ctx->n * wid) / nt);
  int32_t e = (int32_t)(((int64_t)ctx->n * (wid + 1)) / nt);
  int32_t i;

  for (i = s; i < e; i++) {
    uint8_t *body = ctx->bodies[i];
    int32_t act;
    ctx->need_fallback[i] = 0u;
    if (i + 2 < e)
      __builtin_prefetch(ctx->bodies[i + 2], 1, 1);
    SJ_ABI_WR(float, body, SJ_BT_BODY_WIN_OFF_HIT_FRACTION, 1.0f);
    act = SJ_ABI_RD(int32_t, body, SJ_BT_BODY_WIN_OFF_ACTIVATION_STATE);
    if (act == 5 || act == 2 ||
        (SJ_ABI_RD(uint32_t, body, SJ_BT_BODY_WIN_OFF_COLLISION_FLAGS) & 3u) != 0u)
      continue;
    if (!sj_srv_bt_integrate_body_zero_angvel(body, ctx->dt, ctx->use_ccd))
      ctx->need_fallback[i] = 1u;
  }
}

static int sj_srv_bt_try_parallel_integrate(SjSrvBtPool *pool,
                                            uint8_t **bodies, int32_t n,
                                            float dt, int use_ccd)
{
  SjSrvBtParIntegCtx ctx;
  uint8_t *fb;
  int32_t i;
  if (!pool || !pool->inited || pool->num_threads < 2 || n < SJ_SRV_BT_PAR_MIN_BODIES)
    return 0;
  fb = sj_srv_bt_ensure_fallback_buf(n);
  if (!fb)
    return 0;
  ctx.bodies        = bodies;
  ctx.n             = n;
  ctx.dt            = dt;
  ctx.use_ccd       = use_ccd;
  ctx.need_fallback = fb;
  sj_srv_bt_pool_run(pool, sj_srv_bt_par_integ_worker, &ctx);
  for (i = 0; i < n; i++) {
    if (fb[i]) {
      uint8_t *body = bodies[i];
      uint8_t pred_tr[64];
      if (g_srv_orig_bt_pred_integ)
        g_srv_orig_bt_pred_integ(body, dt, pred_tr);
      else
        ((srv_bt_pred_integ_fn)(g_srv_base + g_srv_rvas->bullet.predict_integrated))(body, dt, pred_tr);
      ((srv_bt_proceed_fn)(g_srv_base + g_srv_rvas->bullet.proceed_to_tr))(body, pred_tr);
    }
  }
  return 1;
}

/* 42C: Parallel updateActivationState (100% bit-exact) */
typedef struct SjSrvBtParActCtx {
  uint8_t **bodies;
  int32_t   n;
  float     dt;
  uint8_t   disable_deact;
  float     deact_time;
} SjSrvBtParActCtx;

static void sj_srv_bt_par_act_worker(int wid, int nt, void *vctx)
{
  SjSrvBtParActCtx *ctx = (SjSrvBtParActCtx *)vctx;
  int32_t s = (int32_t)(((int64_t)ctx->n * wid) / nt);
  int32_t e = (int32_t)(((int64_t)ctx->n * (wid + 1)) / nt);
  int32_t i;

  for (i = s; i < e; i++) {
    uint8_t *body = ctx->bodies[i];
    if (i + 2 < e)
      __builtin_prefetch(ctx->bodies[i + 2], 1, 1);
    if (!body)
      continue;
    sj_srv_bt_update_activation_body(body, ctx->dt, ctx->disable_deact, ctx->deact_time);
  }
}

static int sj_srv_bt_try_parallel_activation(SjSrvBtPool *pool,
                                             uint8_t **bodies, int32_t n,
                                             float dt, uint8_t disable_deact,
                                             float deact_time)
{
  SjSrvBtParActCtx ctx;
  if (!pool || !pool->inited || pool->num_threads < 2 || n < SJ_SRV_BT_PAR_MIN_BODIES)
    return 0;
  ctx.bodies        = bodies;
  ctx.n             = n;
  ctx.dt            = dt;
  ctx.disable_deact = disable_deact;
  ctx.deact_time    = deact_time;
  sj_srv_bt_pool_run(pool, sj_srv_bt_par_act_worker, &ctx);
  return 1;
}

/* 42D: Parallel synchronizeMotionStates interpolation & stationary-filter pre-pass
   (evaluates interpolated positions + stationary skip across N cores, then applies
   non-skipped Transform/SpatialHash updates sequentially in exact 0..n-1 order!). */
typedef struct SjSrvBtMotionPrepItem {
  float   pos[3];
  uint8_t action; /* 0 = skip/stationary, 1 = fast setpos, 2 = sync_single */
  uint8_t pad[3];
} SjSrvBtMotionPrepItem;

typedef struct SjSrvBtParSyncCtx {
  uint8_t              **bodies;
  int32_t                n;
  int                    sync_all;
  const void            *motion_vtbl;
  int                    use_base_dt;
  float                  base_dt;
  float                  local_time;
  SjSrvBtMotionPrepItem *out;
} SjSrvBtParSyncCtx;

static SjSrvBtMotionPrepItem *g_srv_bt_motion_prep_buf = NULL;
static int32_t                g_srv_bt_motion_prep_cap = 0;

static void sj_srv_bt_par_sync_worker(int wid, int nt, void *vctx)
{
  SjSrvBtParSyncCtx *ctx = (SjSrvBtParSyncCtx *)vctx;
  int32_t s = (int32_t)(((int64_t)ctx->n * wid) / nt);
  int32_t e = (int32_t)(((int64_t)ctx->n * (wid + 1)) / nt);
  int32_t i;

  for (i = s; i < e; i++) {
    uint8_t *body = ctx->bodies[i];
    uint8_t *ms;
    SjSrvBtMotionPrepItem *it = &ctx->out[i];
    it->action = 0u;
    if (i + 2 < e)
      __builtin_prefetch(ctx->bodies[i + 2], 0, 1);
    if (!body)
      continue;
    if (ctx->sync_all) {
      if ((body[SJ_BT_BODY_WIN_OFF_INTERNAL_TYPE] & 0x02u) == 0u)
        continue;
    } else {
      int32_t act = SJ_ABI_RD(int32_t, body, SJ_BT_BODY_WIN_OFF_ACTIVATION_STATE);
      if (act == 2 || act == 5)
        continue;
    }
    ms = *SJ_ABI_PTR(uint8_t *const, body, SJ_BT_BODY_WIN_OFF_MOTION_STATE);
    if (!ms || (body[SJ_BT_BODY_WIN_OFF_COLLISION_FLAGS] & 0x03u) != 0u)
      continue;
    if (*(const void *const *)ms != ctx->motion_vtbl) {
      it->action = 2u;
      continue;
    }
    {
      const uint8_t *tr = *SJ_ABI_PTR(const uint8_t *const, ms, SJ_WIN_PHYS_MSTATE_OFF_TRANSFORM);
      if (!tr)
        continue;
      {
        float dt = ctx->use_base_dt
            ? ctx->base_dt
            : (ctx->local_time * SJ_ABI_RD(float, body, SJ_BT_BODY_WIN_OFF_HIT_FRACTION));
        const float *io = SJ_ABI_CPTR(float, body, SJ_WIN_BT_BODY_OFF_INTERP_ORIGIN);
        const float *iv = SJ_ABI_CPTR(float, body, SJ_BT_BODY_WIN_OFF_INTERP_LIN_VEL);
        const uint8_t *ent = *SJ_ABI_PTR(const uint8_t *const, tr, SJ_TR_WIN_OFF_OWNER_ENT);
        float px = io[0] + dt * iv[0];
        float py = io[1] + dt * iv[1];
        float pz = io[2] + dt * iv[2];
        if (ent && sj_srv_bt_sync_motion_can_skip_pos(
                px, py, pz,
                SJ_ABI_CPTR(float, tr, SJ_TR_WIN_OFF_LOCAL_POS_X),
                SJ_ABI_CPTR(float, tr, SJ_WIN_TR_OFF_WORLD_POS_X),
                SJ_ABI_RD(uint16_t, tr, SJ_TR_WIN_OFF_DIRTY_REP_FLAGS),
                *SJ_ABI_PTR(void *const, ent, SJ_ENT_WIN_OFF_PARENT),
                *SJ_ABI_PTR(void *const, ent, SJ_ENT_WIN_OFF_PLATFORM_CHILDREN_BEGIN),
                *SJ_ABI_PTR(void *const, ent, SJ_ENT_WIN_OFF_PLATFORM_CHILDREN_END)))
          continue;
        it->pos[0] = px;
        it->pos[1] = py;
        it->pos[2] = pz;
        it->action = 1u;
      }
    }
  }
}

static int sj_srv_bt_try_parallel_sync_motion(SjSrvBtPool *pool, void *world,
                                              uint8_t *w, int sync_all,
                                              const void *motion_vtbl,
                                              int use_base_dt, float base_dt,
                                              float local_time,
                                              void (*sync_single)(void *, void *),
                                              void (*set_pos)(void *, const float[3]))
{
  int32_t cnt_off = sync_all
      ? (int32_t)SJ_BT_WORLD_WIN_OFF_COL_OBJS_COUNT
      : (int32_t)SJ_BT_WORLD_WIN_OFF_NON_STATIC_BODIES_COUNT;
  int32_t dat_off = sync_all
      ? (int32_t)SJ_BT_WORLD_WIN_OFF_COL_OBJS_DATA
      : (int32_t)SJ_BT_WORLD_WIN_OFF_NON_STATIC_BODIES_DATA;
  int32_t n = SJ_ABI_RD(int32_t, w, (size_t)cnt_off);
  uint8_t **arr;
  SjSrvBtParSyncCtx ctx;
  int32_t i;

  if (!pool || !pool->inited || pool->num_threads < 2 || n < SJ_SRV_BT_PAR_MIN_BODIES)
    return 0;
  arr = *SJ_ABI_PTR(uint8_t **const, w, (size_t)dat_off);
  if (!arr)
    return 0;
  if (n > g_srv_bt_motion_prep_cap) {
    int32_t ncap = (n < 512) ? 512 : (n + (n >> 1));
    SjSrvBtMotionPrepItem *nb = (SjSrvBtMotionPrepItem *)realloc(
        g_srv_bt_motion_prep_buf, (size_t)ncap * sizeof(SjSrvBtMotionPrepItem));
    if (!nb)
      return 0;
    g_srv_bt_motion_prep_buf = nb;
    g_srv_bt_motion_prep_cap = ncap;
  }

  ctx.bodies      = arr;
  ctx.n           = n;
  ctx.sync_all    = sync_all;
  ctx.motion_vtbl = motion_vtbl;
  ctx.use_base_dt = use_base_dt;
  ctx.base_dt     = base_dt;
  ctx.local_time  = local_time;
  ctx.out         = g_srv_bt_motion_prep_buf;
  sj_srv_bt_pool_run(pool, sj_srv_bt_par_sync_worker, &ctx);

  for (i = 0; i < n; i++) {
    const SjSrvBtMotionPrepItem *it = &g_srv_bt_motion_prep_buf[i];
    uint8_t **cur_arr;
    uint8_t *body;
    if (it->action == 0u)
      continue;
    cur_arr = *SJ_ABI_PTR(uint8_t **const, w, (size_t)dat_off);
    if (i >= SJ_ABI_RD(int32_t, w, (size_t)cnt_off))
      break;
    body = cur_arr[i];
    if (it->action == 1u) {
      uint8_t *ms = *SJ_ABI_PTR(uint8_t *const, body, SJ_BT_BODY_WIN_OFF_MOTION_STATE);
      uint8_t *tr = ms ? *SJ_ABI_PTR(uint8_t *const, ms, SJ_WIN_PHYS_MSTATE_OFF_TRANSFORM) : NULL;
      if (tr) {
        uint8_t *ent = *SJ_ABI_PTR(uint8_t *const, tr, SJ_TR_WIN_OFF_OWNER_ENT);
        sj_srv_bt_sync_setpos_fast(tr, ent, it->pos, set_pos);
      }
    } else {
      sync_single(world, body);
    }
    /* If a callback mutated body count, finish any remaining bodies safely via stock loop. */
    if (SJ_ABI_RD(int32_t, w, (size_t)cnt_off) != n) {
      int32_t cur_n = SJ_ABI_RD(int32_t, w, (size_t)cnt_off);
      int32_t j;
      for (j = i + 1; j < cur_n; j++) {
        uint8_t **a2 = *SJ_ABI_PTR(uint8_t **const, w, (size_t)dat_off);
        uint8_t *b2 = a2[j];
        if (sync_all) {
          if ((b2[SJ_BT_BODY_WIN_OFF_INTERNAL_TYPE] & 0x02u) == 0u) continue;
        } else {
          int32_t act = SJ_ABI_RD(int32_t, b2, SJ_BT_BODY_WIN_OFF_ACTIVATION_STATE);
          if (act == 2 || act == 5) continue;
        }
        sync_single(world, b2);
        cur_n = SJ_ABI_RD(int32_t, w, (size_t)cnt_off);
      }
      break;
    }
  }
  return 1;
}

/* 42E: Parallel btDbvt SSE2 AABB pair-overlap pre-check (fast-skips sequential
   cleanup scan when all `num_clean` broadphase pairs remain overlapping!). */
typedef struct SjSrvBtParDbvtCheckCtx {
  const uint8_t *pairs;
  int32_t        cnt;
  int32_t        start_idx;
  int32_t        num_clean;
  volatile int   any_separated;
} SjSrvBtParDbvtCheckCtx;

static void sj_srv_bt_par_dbvt_check_worker(int wid, int nt, void *vctx)
{
  SjSrvBtParDbvtCheckCtx *ctx = (SjSrvBtParDbvtCheckCtx *)vctx;
  int32_t s = (int32_t)(((int64_t)ctx->num_clean * wid) / nt);
  int32_t e = (int32_t)(((int64_t)ctx->num_clean * (wid + 1)) / nt);
  int32_t k;

  for (k = s; k < e; k++) {
    int32_t idx;
    const uint8_t *pair, *p0, *p1, *n0, *n1;
    if ((k & 15) == 0 && __atomic_load_n(&ctx->any_separated, __ATOMIC_RELAXED) != 0)
      return;
    idx = (ctx->start_idx + k) % ctx->cnt;
    pair = ctx->pairs + (size_t)idx * SJ_WIN_BT_PAIR_STRIDE;
    p0 = *SJ_ABI_PTR(const uint8_t *const, pair, SJ_WIN_BT_PAIR_OFF_P0);
    p1 = *SJ_ABI_PTR(const uint8_t *const, pair, SJ_WIN_BT_PAIR_OFF_P1);
    n0 = SJ_ABI_RD(const uint8_t *, p0, SJ_WIN_BT_DBVT_PROXY_OFF_LEAF);
    n1 = SJ_ABI_RD(const uint8_t *, p1, SJ_WIN_BT_DBVT_PROXY_OFF_LEAF);
    if (!sj_srv_bt_dbvt_aabb_overlap_sse2(
            SJ_ABI_CPTR(float, n0, SJ_WIN_BT_DBVT_NODE_OFF_VOLUME_MIN),
            SJ_ABI_CPTR(float, n0, SJ_WIN_BT_DBVT_NODE_OFF_VOLUME_MAX),
            SJ_ABI_CPTR(float, n1, SJ_WIN_BT_DBVT_NODE_OFF_VOLUME_MIN),
            SJ_ABI_CPTR(float, n1, SJ_WIN_BT_DBVT_NODE_OFF_VOLUME_MAX))) {
      __atomic_store_n(&ctx->any_separated, 1, __ATOMIC_RELAXED);
      return;
    }
  }
}

static int sj_srv_bt_try_parallel_dbvt_all_overlap(SjSrvBtPool *pool,
                                                   const uint8_t *pairs,
                                                   int32_t cnt,
                                                   int32_t start_idx,
                                                   int32_t num_clean)
{
  SjSrvBtParDbvtCheckCtx ctx;
  if (!pool || !pool->inited || pool->num_threads < 2 ||
      !pairs || cnt <= 0 || num_clean < SJ_SRV_BT_PAR_MIN_PAIRS || num_clean > cnt)
    return 0;
  ctx.pairs         = pairs;
  ctx.cnt           = cnt;
  ctx.start_idx     = start_idx;
  ctx.num_clean     = num_clean;
  ctx.any_separated = 0;
  sj_srv_bt_pool_run(pool, sj_srv_bt_par_dbvt_check_worker, &ctx);
  return (__atomic_load_n(&ctx.any_separated, __ATOMIC_ACQUIRE) == 0) ? 1 : 0;
}

/* 42F: Cross-Platform LPT Island Partitioning, Manifold Counting Sort,
   128-Color Constraint Batch Planner & Worker Delta Merge Kernels. */
SJ_SRV_API void sj_srv_bt_partition_islands_lpt(const int *man_counts,
                                                int n_islands,
                                                int n_workers,
                                                int *out_worker_of_island)
{
  sj_common_bt_partition_islands_lpt(man_counts, n_islands, n_workers,
                                     out_worker_of_island);
}

SJ_SRV_API int sj_srv_bt_counting_sort_manifolds(void **mans, int n,
                                                 const int32_t *ids,
                                                 void **tmp, uint32_t *counts,
                                                 size_t counts_cap)
{
  return sj_common_bt_counting_sort_manifolds(mans, n, ids, tmp, counts, counts_cap);
}

SJ_SRV_API int sj_srv_bt_color_constraints_128(int32_t n_bodies,
                                               const uint8_t *body_is_dyn,
                                               int32_t n_contacts,
                                               const int32_t *c_body_a,
                                               const int32_t *c_body_b,
                                               int32_t n_frics,
                                               const int32_t *f_contact_idx,
                                               int32_t min_color_cnt,
                                               int32_t *out_contact_order,
                                               int32_t *out_c_fric0,
                                               int32_t *out_c_fric1,
                                               int32_t *out_fric_overflow,
                                               SjBtColorPlan128 *out_plan)
{
  return sj_common_bt_color_constraints_128_min(n_bodies, body_is_dyn,
                                                n_contacts, c_body_a, c_body_b,
                                                n_frics, f_contact_idx,
                                                min_color_cnt,
                                                out_contact_order,
                                                out_c_fric0, out_c_fric1,
                                                out_fric_overflow, out_plan);
}

SJ_SRV_API void sj_srv_bt_merge_worker_deltas(uint8_t *main_bodies,
                                              const uint8_t *const *worker_bodies,
                                              int nw, int32_t n_bodies)
{
  sj_common_bt_merge_worker_deltas(main_bodies, worker_bodies, nw, n_bodies);
}

/* =========================================================================
** 6. Wave 2 Additional Detour Installers (`spatial.tagset_has_tag` &
**    `bullet.sync_single_motion`)
** ========================================================================= */

static int sj_srv_install_opt61d_tagset_has(void)
{
  static const uint8_t sig_thas[] = { SJ_WIN_SIG_SPATIAL_TAGSET_HAS_TAG };
  uintptr_t orig = 0;
  if (!sj_srv_install_detour(g_srv_rvas->spatial.tagset_has_tag,
                             sig_thas, sizeof(sig_thas), SJ_WIN_STOLEN_SPATIAL_TAGSET_HAS_TAG,
                             (uintptr_t)sj_srv_ts_has_hook, &orig,
                             "cTagSet::HasTag_sse2"))
    return 0;
  g_srv_orig_ts_has_w8 = (srv_tagset_has_fn)orig;
  return 1;
}

static int sj_srv_install_opt59d_sync_single(void)
{
  static const uint8_t sig_ssm[] = { SJ_WIN_SIG_BULLET_SYNC_SINGLE_MOTION };
  uintptr_t orig = 0;
  if (!sj_srv_install_detour(g_srv_rvas->bullet.sync_single_motion,
                             sig_ssm, sizeof(sig_ssm), SJ_WIN_STOLEN_BULLET_SYNC_SINGLE_MOTION,
                             (uintptr_t)sj_srv_bt_sync_single_motion_hook,
                             &orig, "btDDW::syncSingleMotion_fast"))
    return 0;
  g_srv_orig_bt_sync_single = (srv_bt_sync_single_fn)orig;
  return 1;
}

/* =========================================================================
** 7. Win64 / Don't Starve Alone (DSA) Analytical & Parallel Narrowphase
**    (Opt 21A/B + 42C + Phase 3A/3B Parallel 896B Manifold Init & Emit)
**    Gated on !sj_srv_is_pure_client() (0 worker threads on remote clients).
** ========================================================================= */

#define SJ_WIN_NP_CO_OFF_WORLD_TR          0x010u /* btCollisionObject::m_worldTransform (64B) */
#define SJ_WIN_NP_CO_OFF_PROC_THRESH       0x0c4u /* btCollisionObject::m_contactProcessingThreshold */
#define SJ_WIN_NP_CO_OFF_SHAPE             0x0d0u /* btCollisionObject::m_collisionShape */
#define SJ_WIN_NP_CO_OFF_COMPANION_ID      0x0f0u /* btCollisionObject::m_companionId */
#define SJ_WIN_NP_CO_OFF_CHECK_COLLIDE     0x124u /* btCollisionObject::m_checkCollideWith */
#define SJ_WIN_NP_SHAPE_OFF_TYPE           0x008u /* 31=Compound, 10=Capsule, 8=Sphere, 28=StaticPlane */
#define SJ_WIN_NP_CONVEX_OFF_SCALE         0x020u /* btConvexInternalShape::m_localScaling */
#define SJ_WIN_NP_CONVEX_OFF_DIMS          0x030u /* btConvexInternalShape::m_implicitShapeDimensions */
#define SJ_WIN_NP_CAPSULE_OFF_UP_AXIS      0x050u /* btCapsuleShape::m_upAxis (1 = Y) */
#define SJ_WIN_NP_PLANE_OFF_NORMAL         0x040u /* btStaticPlaneShape::m_planeNormal (float[3]) */
#define SJ_WIN_NP_PLANE_OFF_CONSTANT       0x050u /* btStaticPlaneShape::m_planeConstant */
#define SJ_WIN_NP_COMP_OFF_NUM_CHILDREN    0x01cu /* btCompoundShape::m_children.m_size */
#define SJ_WIN_NP_COMP_OFF_CHILDREN        0x028u /* btCompoundShape::m_children.m_data */
#define SJ_WIN_NP_COMP_OFF_UPD_REV         0x068u /* btCompoundShape::m_updateRevision */
#define SJ_WIN_NP_CHILD_OFF_SHAPE          0x040u /* btCompoundShapeChild::m_childShape */
#define SJ_WIN_NP_ALGO_OFF_DISP            0x008u /* btCollisionAlgorithm::m_dispatcher */
#define SJ_WIN_NP_CC_OFF_CHILD_CACHE       0x010u /* btCompoundCompound::m_childCollisionAlgorithmCache */
#define SJ_WIN_NP_COMP_ALGO_OFF_SWAPPED    0x030u /* btCompoundCollisionAlgorithm::m_isSwapped */
#define SJ_WIN_NP_ALGO_OFF_MANIFOLD        0x038u /* m_sharedManifold */
#define SJ_WIN_NP_ALGO_OFF_OWNS_MAN        0x040u /* m_ownsManifold */
#define SJ_WIN_NP_ALGO_OFF_REV0            0x044u /* m_compoundShapeRevision[0] */
#define SJ_WIN_NP_ALGO_OFF_REV1            0x048u /* m_compoundShapeRevision1 */
#define SJ_WIN_NP_MAN_BYTES                0x380u /* Win64 MSVC sizeof(btPersistentManifold) = 896B */
#define SJ_WIN_NP_MAN_OFF_PT_BASE          0x010u /* m_pointCache[0] */
#define SJ_WIN_NP_MAN_OFF_CACHED_PTS       0x320u /* m_cachedPoints */

typedef struct SjSrvObjWrap {
  const void *parent;
  const void *shape;
  const void *colObj;
  const void *worldTrans;
  int32_t     partId;
  int32_t     index;
} SjSrvObjWrap;

typedef void *(*srv_algo_dtor_fn)(void *self, uint32_t flags);
typedef void  (*srv_algo_proc_fn)(void *self, const void *w0, const void *w1,
                                  const void *dinfo, void *resOut);
typedef void  (*srv_algo_get_mans_fn)(void *self, void *manArr);
typedef void  (*srv_cc_rem_children_fn)(void *self);
typedef void  (*srv_disp_all_pairs_fn)(void *disp, void *pc, const void *dinfo, void *arg);
typedef void  (*srv_near_cb_fn)(void *pair, void *disp, const void *dinfo);
typedef void  (*srv_mres_ctor_fn)(void *res, const void *w0, const void *w1);
typedef void  (*srv_mres_add_cp_fn)(void *res, const float *nOnB, const float *ptInW, float depth);
typedef void  (*srv_man_refresh_fn)(void *man, const void *trA, const void *trB);

static int                    g_srv_np_bind_tried = 0;
static int                    g_srv_np_bound_ok = 0;
static void                  *g_srv_np_disp_vtbl = NULL;
static void                  *g_srv_np_cc_vtbl = NULL;
static void                  *g_srv_np_comp_vtbl = NULL;
static srv_near_cb_fn         g_srv_np_near_cb = NULL;
static srv_mres_ctor_fn       g_srv_np_mr_ctor = NULL;
static srv_mres_add_cp_fn     g_srv_np_mr_add_cp = NULL;
static srv_man_refresh_fn     g_srv_np_man_refresh = NULL;
static srv_cc_rem_children_fn g_srv_np_cc_rem_children = NULL;
static int32_t               *g_srv_np_g_num_man = NULL;
static const float           *g_srv_np_g_brk_thresh = NULL;
static void *const           *g_srv_np_dest_cb_ptr = NULL;
static srv_algo_dtor_fn       g_srv_orig_cc_dtor = NULL;
static srv_algo_proc_fn       g_srv_orig_cc_proc = NULL;
static srv_algo_get_mans_fn   g_srv_orig_cc_get_mans = NULL;
static srv_algo_dtor_fn       g_srv_orig_comp_dtor = NULL;
static srv_algo_proc_fn       g_srv_orig_comp_proc = NULL;
static srv_algo_get_mans_fn   g_srv_orig_comp_get_mans = NULL;
static srv_disp_all_pairs_fn  g_srv_orig_disp_all_pairs = NULL;

static inline int sj_srv_shape_is_single_cap_or_sphere(const uint8_t *comp_shape)
{
  const uint8_t *child, *cs;
  int stype;
  const float *scale;
  if (!comp_shape) return 0;
  if (SJ_ABI_RD(int32_t, comp_shape, SJ_WIN_NP_SHAPE_OFF_TYPE) != 31) return 0;
  if (SJ_ABI_RD(int32_t, comp_shape, SJ_WIN_NP_COMP_OFF_NUM_CHILDREN) != 1) return 0;
  child = *SJ_ABI_PTR(const uint8_t *const, comp_shape, SJ_WIN_NP_COMP_OFF_CHILDREN);
  if (!child) return 0;
  cs = *SJ_ABI_PTR(const uint8_t *const, child, SJ_WIN_NP_CHILD_OFF_SHAPE);
  if (!cs) return 0;
  stype = SJ_ABI_RD(int32_t, cs, SJ_WIN_NP_SHAPE_OFF_TYPE);
  if (stype != 8 && stype != 10) return 0;
  if (stype == 10 && SJ_ABI_RD(int32_t, cs, SJ_WIN_NP_CAPSULE_OFF_UP_AXIS) != 1) return 0;
  scale = SJ_ABI_CPTR(float, cs, SJ_WIN_NP_CONVEX_OFF_SCALE);
  return (scale[0] == 1.0f && scale[1] == 1.0f && scale[2] == 1.0f) ? 1 : 0;
}

static inline int sj_srv_extract_single_cap_or_sphere(const uint8_t *comp_shape,
                                                      const float *parent_tr,
                                                      float out_c[3], float out_u[3],
                                                      float *out_h, float *out_r)
{
  const uint8_t *child, *cs;
  int stype;
  const float *dims;
  if (!sj_srv_shape_is_single_cap_or_sphere(comp_shape))
    return 0;
  child = *SJ_ABI_PTR(const uint8_t *const, comp_shape, SJ_WIN_NP_COMP_OFF_CHILDREN);
  cs    = *SJ_ABI_PTR(const uint8_t *const, child, SJ_WIN_NP_CHILD_OFF_SHAPE);
  stype = SJ_ABI_RD(int32_t, cs, SJ_WIN_NP_SHAPE_OFF_TYPE);
  dims  = SJ_ABI_CPTR(float, cs, SJ_WIN_NP_CONVEX_OFF_DIMS);
  sj_common_bt_compose_center_yaxis(parent_tr, (const float *)child, out_c, out_u);
  *out_r = dims[0];
  *out_h = (stype == 10) ? dims[1] : 0.0f;
  return 1;
}

static void sj_srv_release_owned_manifold(uint8_t *algo)
{
  typedef void (*disp_rel_man_fn)(void *disp, void *man);
  if (SJ_ABI_RD(uint8_t, algo, SJ_WIN_NP_ALGO_OFF_OWNS_MAN) != 0u) {
    void *m = *SJ_ABI_PTR(void *const, algo, SJ_WIN_NP_ALGO_OFF_MANIFOLD);
    SJ_ABI_WR(uint8_t, algo, SJ_WIN_NP_ALGO_OFF_OWNS_MAN, 0u);
    *SJ_ABI_PTR(void *, algo, SJ_WIN_NP_ALGO_OFF_MANIFOLD) = NULL;
    if (m) {
      void *disp = *SJ_ABI_PTR(void *const, algo, SJ_WIN_NP_ALGO_OFF_DISP);
      if (disp) {
        /* Win64 MSVC btDispatcher::releaseManifold is vtable slot 3 (+0x18). */
        void *const *vtbl = *(void *const *const *)disp;
        ((disp_rel_man_fn)vtbl[3])(disp, m);
      }
    }
  }
}

static void sj_srv_man_array_push(void *man_arr_ptr, void *m)
{
  uint8_t *arr = (uint8_t *)man_arr_ptr;
  int32_t sz   = SJ_ABI_RD(int32_t, arr, SJ_WIN_BT_ARR_OFF_SIZE);
  int32_t cap  = SJ_ABI_RD(int32_t, arr, 0x08u);
  void   **dat = *SJ_ABI_PTR(void **const, arr, SJ_WIN_BT_ARR_OFF_DATA);
  if (sz >= cap) {
    int32_t ncap = (cap > 0) ? (cap * 2) : 4;
    void **nd = (void **)sj_srv_bt_slab_alloc((size_t)ncap * sizeof(void *), 16);
    if (!nd) return;
    if (sz > 0 && dat)
      memcpy(nd, dat, (size_t)sz * sizeof(void *));
    if (dat && arr[0x18u] != 0u)
      sj_srv_bt_slab_free(dat);
    *SJ_ABI_PTR(void **, arr, SJ_WIN_BT_ARR_OFF_DATA) = nd;
    SJ_ABI_WR(int32_t, arr, 0x08u, ncap);
    arr[0x18u] = 1u;
    dat = nd;
  }
  dat[sz] = m;
  SJ_ABI_WR(int32_t, arr, SJ_WIN_BT_ARR_OFF_SIZE, sz + 1);
}

static inline int sj_srv_np_custom_contact(const SjSrvObjWrap *w0, const SjSrvObjWrap *w1)
{
  uint32_t f0 = SJ_ABI_RD(uint32_t, w0->colObj, SJ_WIN_NP_CO_OFF_CFLAGS);
  uint32_t f1 = SJ_ABI_RD(uint32_t, w1->colObj, SJ_WIN_NP_CO_OFF_CFLAGS);
  return ((f0 | f1) & 8u) != 0u;
}

static inline void sj_srv_refresh_owned_wrap(const uint8_t *algo,
                                             const SjSrvObjWrap *w0,
                                             const SjSrvObjWrap *w1)
{
  void *m = *SJ_ABI_PTR(void *const, algo, SJ_WIN_NP_ALGO_OFF_MANIFOLD);
  if (SJ_ABI_RD(uint8_t, algo, SJ_WIN_NP_ALGO_OFF_OWNS_MAN) != 0u && m &&
      SJ_ABI_RD(int32_t, m, SJ_WIN_NP_MAN_OFF_CACHED_PTS) > 0) {
    const void *mb0 = *SJ_ABI_PTR(const void *const, m, SJ_WIN_NP_MAN_OFF_BODY0);
    const void *tr0 = (const uint8_t *)w0->colObj + SJ_WIN_NP_CO_OFF_WORLD_TR;
    const void *tr1 = (const uint8_t *)w1->colObj + SJ_WIN_NP_CO_OFF_WORLD_TR;
    g_srv_np_man_refresh(m, (mb0 == w0->colObj) ? tr0 : tr1,
                            (mb0 == w0->colObj) ? tr1 : tr0);
  }
}

static void sj_srv_emit_contact_and_refresh(uint8_t *algo,
                                            const SjSrvObjWrap *w0,
                                            const SjSrvObjWrap *w1,
                                            uint8_t *resOut,
                                            const float normalOnB[3],
                                            const float pointOnB[3],
                                            float depth, float skip_thresh)
{
  typedef void *(*disp_new_man_fn)(void *disp, const void *b0, const void *b1);
  typedef void  (*res_add_cp_fn)(void *res, const float *n, const float *p, float d);
  void *m = *SJ_ABI_PTR(void *const, algo, SJ_WIN_NP_ALGO_OFF_MANIFOLD);
  float n4[4], p4[4];
  if (!m) {
    if (depth > skip_thresh)
      return;
    {
      void *disp = *SJ_ABI_PTR(void *const, algo, SJ_WIN_NP_ALGO_OFF_DISP);
      void *const *dvt = *(void *const *const *)disp;
      /* Win64 MSVC btDispatcher::getNewManifold is vtable slot 2 (+0x10). */
      m = ((disp_new_man_fn)dvt[2])(disp, w0->colObj, w1->colObj);
      if (!m) return;
      *SJ_ABI_PTR(void *, algo, SJ_WIN_NP_ALGO_OFF_MANIFOLD) = m;
      SJ_ABI_WR(uint8_t, algo, SJ_WIN_NP_ALGO_OFF_OWNS_MAN, 1u);
    }
  }
  *SJ_ABI_PTR(void *, resOut, 0x08u) = m;
  SJ_ABI_WR(int32_t, resOut, 0x20u, -1);
  SJ_ABI_WR(int32_t, resOut, 0x24u, -1);
  SJ_ABI_WR(int32_t, resOut, 0x28u, 0);
  SJ_ABI_WR(int32_t, resOut, 0x2cu, 0);
  n4[0] = normalOnB[0]; n4[1] = normalOnB[1]; n4[2] = normalOnB[2]; n4[3] = 0.0f;
  p4[0] = pointOnB[0];  p4[1] = pointOnB[1];  p4[2] = pointOnB[2];  p4[3] = 0.0f;
  {
    void *const *rvt = *(void *const *const *)resOut;
    ((res_add_cp_fn)rvt[3])(resOut, n4, p4, depth);
  }
  sj_srv_refresh_owned_wrap(algo, w0, w1);
}

static void *sj_srv_bt_cc_dtor_hook(void *self, uint32_t flags)
{
  sj_srv_release_owned_manifold((uint8_t *)self);
  return g_srv_orig_cc_dtor(self, flags);
}

static void sj_srv_bt_cc_get_manifolds_hook(void *self, void *manArr)
{
  uint8_t *a = (uint8_t *)self;
  void *m = *SJ_ABI_PTR(void *const, a, SJ_WIN_NP_ALGO_OFF_MANIFOLD);
  if (SJ_ABI_RD(uint8_t, a, SJ_WIN_NP_ALGO_OFF_OWNS_MAN) != 0u && m != NULL)
    sj_srv_man_array_push(manArr, m);
  g_srv_orig_cc_get_mans(self, manArr);
}

static void sj_srv_bt_cc_process_hook(void *self, const void *body0Wrap,
                                      const void *body1Wrap,
                                      const void *dinfo, void *resOut)
{
  uint8_t *a = (uint8_t *)self;
  const SjSrvObjWrap *w0 = (const SjSrvObjWrap *)body0Wrap;
  const SjSrvObjWrap *w1 = (const SjSrvObjWrap *)body1Wrap;
  const uint8_t *s0 = (const uint8_t *)w0->shape;
  const uint8_t *s1 = (const uint8_t *)w1->shape;
  const uint8_t *cache = *SJ_ABI_PTR(const uint8_t *const, a, SJ_WIN_NP_CC_OFF_CHILD_CACHE);
  float c0[3], u0[3], h0, r0, c1[3], u1[3], h1, r1;

  if (s0 && s1 && cache && !sj_srv_np_custom_contact(w0, w1) &&
      sj_srv_extract_single_cap_or_sphere(s0, (const float *)w0->worldTrans, c0, u0, &h0, &r0) &&
      sj_srv_extract_single_cap_or_sphere(s1, (const float *)w1->worldTrans, c1, u1, &h1, &r1)) {
    int32_t csz = SJ_ABI_RD(int32_t, cache, 0x0cu);
    if (csz > 0 && g_srv_np_cc_rem_children) {
      g_srv_np_cc_rem_children(a);
      csz = SJ_ABI_RD(int32_t, cache, 0x0cu);
    }
    if (csz == 0) {
      float nB[3], pB[3], depth;
      SJ_ABI_WR(int32_t, a, SJ_WIN_NP_ALGO_OFF_REV0, SJ_ABI_RD(int32_t, s0, SJ_WIN_NP_COMP_OFF_UPD_REV));
      SJ_ABI_WR(int32_t, a, SJ_WIN_NP_ALGO_OFF_REV1, SJ_ABI_RD(int32_t, s1, SJ_WIN_NP_COMP_OFF_UPD_REV));
      sj_common_bt_capsule_capsule_contact(c0, u0, h0, r0, c1, u1, h1, r1, nB, pB, &depth);
      sj_srv_emit_contact_and_refresh(a, w0, w1, (uint8_t *)resOut, nB, pB, depth,
                                      (r0 + r1) * 0.05f + 0.05f);
      return;
    }
  }
  /* PM-07: Live CF_CUSTOM_MATERIAL_CALLBACK transition hand-off. */
  if (SJ_ABI_RD(uint8_t, a, SJ_WIN_NP_ALGO_OFF_OWNS_MAN) != 0u &&
      s0 && s1 && sj_srv_np_custom_contact(w0, w1) &&
      SJ_ABI_RD(int32_t, s0, SJ_WIN_NP_COMP_OFF_UPD_REV) == SJ_ABI_RD(int32_t, a, SJ_WIN_NP_ALGO_OFF_REV0) &&
      SJ_ABI_RD(int32_t, s1, SJ_WIN_NP_COMP_OFF_UPD_REV) == SJ_ABI_RD(int32_t, a, SJ_WIN_NP_ALGO_OFF_REV1))
    sj_srv_refresh_owned_wrap(a, w0, w1);
  sj_srv_release_owned_manifold(a);
  g_srv_orig_cc_proc(self, body0Wrap, body1Wrap, dinfo, resOut);
}

static void *sj_srv_bt_comp_dtor_hook(void *self, uint32_t flags)
{
  sj_srv_release_owned_manifold((uint8_t *)self);
  return g_srv_orig_comp_dtor(self, flags);
}

static void sj_srv_bt_comp_get_manifolds_hook(void *self, void *manArr)
{
  uint8_t *a = (uint8_t *)self;
  void *m = *SJ_ABI_PTR(void *const, a, SJ_WIN_NP_ALGO_OFF_MANIFOLD);
  if (SJ_ABI_RD(uint8_t, a, SJ_WIN_NP_ALGO_OFF_OWNS_MAN) != 0u && m != NULL)
    sj_srv_man_array_push(manArr, m);
  g_srv_orig_comp_get_mans(self, manArr);
}

static void sj_srv_bt_comp_process_hook(void *self, const void *body0Wrap,
                                        const void *body1Wrap,
                                        const void *dinfo, void *resOut)
{
  uint8_t *a = (uint8_t *)self;
  const SjSrvObjWrap *w0 = (const SjSrvObjWrap *)body0Wrap;
  const SjSrvObjWrap *w1 = (const SjSrvObjWrap *)body1Wrap;
  int swapped = (SJ_ABI_RD(uint8_t, a, SJ_WIN_NP_COMP_ALGO_OFF_SWAPPED) != 0u);
  const SjSrvObjWrap *cw = swapped ? w1 : w0;
  const SjSrvObjWrap *ow = swapped ? w0 : w1;
  const uint8_t *cs = (const uint8_t *)cw->shape;
  const uint8_t *os = (const uint8_t *)ow->shape;
  float c[3], u[3], h, r;

  if (cs && os && !sj_srv_np_custom_contact(w0, w1) &&
      SJ_ABI_RD(int32_t, os, SJ_WIN_NP_SHAPE_OFF_TYPE) == 28 &&
      SJ_ABI_RD(int32_t, cs, SJ_WIN_NP_COMP_OFF_UPD_REV) == SJ_ABI_RD(int32_t, a, SJ_WIN_NP_ALGO_OFF_REV0) &&
      sj_srv_extract_single_cap_or_sphere(cs, (const float *)cw->worldTrans, c, u, &h, &r)) {
    const float *pTr = (const float *)ow->worldTrans;
    const float *ln  = SJ_ABI_CPTR(float, os, SJ_WIN_NP_PLANE_OFF_NORMAL);
    float lconst     = SJ_ABI_RD(float, os, SJ_WIN_NP_PLANE_OFF_CONSTANT);
    float wn[3], wd, nB[3], pB[3], depth;
    wn[0] = pTr[0]*ln[0] + pTr[1]*ln[1] + pTr[2]*ln[2];
    wn[1] = pTr[4]*ln[0] + pTr[5]*ln[1] + pTr[6]*ln[2];
    wn[2] = pTr[8]*ln[0] + pTr[9]*ln[1] + pTr[10]*ln[2];
    wd    = (wn[0]*pTr[12] + wn[1]*pTr[13] + wn[2]*pTr[14]) + lconst;
    sj_common_bt_capsule_plane_contact(c, u, h, r, wn, wd, swapped, nB, pB, &depth);
    sj_srv_emit_contact_and_refresh(a, w0, w1, (uint8_t *)resOut, nB, pB, depth,
                                    r * 0.05f + 0.05f);
    return;
  }
  if (SJ_ABI_RD(uint8_t, a, SJ_WIN_NP_ALGO_OFF_OWNS_MAN) != 0u &&
      cs && sj_srv_np_custom_contact(w0, w1) &&
      SJ_ABI_RD(int32_t, cs, SJ_WIN_NP_COMP_OFF_UPD_REV) == SJ_ABI_RD(int32_t, a, SJ_WIN_NP_ALGO_OFF_REV0))
    sj_srv_refresh_owned_wrap(a, w0, w1);
  sj_srv_release_owned_manifold(a);
  g_srv_orig_comp_proc(self, body0Wrap, body1Wrap, dinfo, resOut);
}

static inline void sj_srv_emit_existing_manifold_worker(uint8_t *algo,
                                                        uint8_t *co0,
                                                        uint8_t *co1,
                                                        void *m,
                                                        const float normalOnB[3],
                                                        const float pointOnB[3],
                                                        float depth)
{
  SjSrvObjWrap w0, w1;
  __attribute__((aligned(16))) uint8_t res[64];
  float n4[4], p4[4];

  w0.parent = NULL; w0.shape = *SJ_ABI_PTR(const void *const, co0, SJ_WIN_NP_CO_OFF_SHAPE);
  w0.colObj = co0;  w0.worldTrans = co0 + SJ_WIN_NP_CO_OFF_WORLD_TR;
  w0.partId = -1;   w0.index = -1;
  w1.parent = NULL; w1.shape = *SJ_ABI_PTR(const void *const, co1, SJ_WIN_NP_CO_OFF_SHAPE);
  w1.colObj = co1;  w1.worldTrans = co1 + SJ_WIN_NP_CO_OFF_WORLD_TR;
  w1.partId = -1;   w1.index = -1;

  g_srv_np_mr_ctor(res, &w0, &w1);
  *SJ_ABI_PTR(void *, res, 0x08u) = m;
  SJ_ABI_WR(int32_t, res, 0x20u, -1);
  SJ_ABI_WR(int32_t, res, 0x24u, -1);
  SJ_ABI_WR(int32_t, res, 0x28u, 0);
  SJ_ABI_WR(int32_t, res, 0x2cu, 0);

  n4[0] = normalOnB[0]; n4[1] = normalOnB[1]; n4[2] = normalOnB[2]; n4[3] = 0.0f;
  p4[0] = pointOnB[0];  p4[1] = pointOnB[1];  p4[2] = pointOnB[2];  p4[3] = 0.0f;
  g_srv_np_mr_add_cp(res, n4, p4, depth);

  if (SJ_ABI_RD(uint8_t, algo, SJ_WIN_NP_ALGO_OFF_OWNS_MAN) != 0u &&
      SJ_ABI_RD(int32_t, m, SJ_WIN_NP_MAN_OFF_CACHED_PTS) > 0) {
    const void *mb0 = *SJ_ABI_PTR(const void *const, m, SJ_WIN_NP_MAN_OFF_BODY0);
    const void *tr0 = co0 + SJ_WIN_NP_CO_OFF_WORLD_TR;
    const void *tr1 = co1 + SJ_WIN_NP_CO_OFF_WORLD_TR;
    g_srv_np_man_refresh(m, (mb0 == (const void *)co0) ? tr0 : tr1,
                            (mb0 == (const void *)co0) ? tr1 : tr0);
  }
}

typedef struct SjSrvNpStaged {
  uint32_t pair_idx;
  uint8_t  kind;
  uint8_t  swapped;
  uint8_t  init_man;
  uint8_t  pad;
  uint8_t *algo;
  uint8_t *co0;
  uint8_t *co1;
  void    *bound_man;
  int32_t  man_index1a;
  float    normalOnB[3];
  float    pointOnB[3];
  float    depth;
} SjSrvNpStaged;

typedef struct SjSrvNpWorkerStage {
  SjSrvNpStaged *items;
  size_t         cnt;
  size_t         cap;
  uint32_t      *ser_idxs;
  size_t         ser_cnt;
  size_t         ser_cap;
} SjSrvNpWorkerStage;

typedef struct SjSrvNpFusedJob {
  uint8_t *pairs_base;
  int32_t  pair_count;
} SjSrvNpFusedJob;

typedef struct SjSrvNpPhase3Job {
  float default_brk_thresh;
  int   use_rel_brk;
} SjSrvNpPhase3Job;

static SjSrvNpWorkerStage g_srv_np_stages[SJ_COMMON_BT_POOL_MAX_THREADS];
static uint32_t          *g_srv_np_ser_merged = NULL;
static size_t             g_srv_np_ser_merged_cap = 0;

static inline void sj_srv_np_push_ser(SjSrvNpWorkerStage *ws, uint32_t pidx)
{
  if (ws->ser_cnt == ws->ser_cap) {
    size_t ncap = (ws->ser_cap > 0u) ? (ws->ser_cap * 2u) : 64u;
    uint32_t *ni = (uint32_t *)realloc(ws->ser_idxs, ncap * sizeof(uint32_t));
    if (!ni) return;
    ws->ser_idxs = ni;
    ws->ser_cap = ncap;
  }
  ws->ser_idxs[ws->ser_cnt++] = pidx;
}

static inline void sj_srv_np_push_stage(SjSrvNpWorkerStage *ws, uint32_t pidx,
                                        uint8_t kind, uint8_t swapped,
                                        uint8_t *algo, uint8_t *co0, uint8_t *co1,
                                        const float nB[3], const float pB[3], float depth)
{
  if (ws->cnt == ws->cap) {
    size_t ncap = (ws->cap > 0u) ? (ws->cap * 2u) : 64u;
    SjSrvNpStaged *ni = (SjSrvNpStaged *)realloc(ws->items, ncap * sizeof(SjSrvNpStaged));
    if (!ni) return;
    ws->items = ni;
    ws->cap = ncap;
  }
  {
    SjSrvNpStaged *sc = &ws->items[ws->cnt++];
    sc->pair_idx = pidx;
    sc->kind     = kind;
    sc->swapped  = swapped;
    sc->init_man = 0u;
    sc->pad      = 0u;
    sc->algo     = algo;
    sc->co0      = co0;
    sc->co1      = co1;
    sc->bound_man   = NULL;
    sc->man_index1a = 0;
    sc->normalOnB[0] = nB[0]; sc->normalOnB[1] = nB[1]; sc->normalOnB[2] = nB[2];
    sc->pointOnB[0]  = pB[0]; sc->pointOnB[1]  = pB[1]; sc->pointOnB[2]  = pB[2];
    sc->depth = depth;
  }
}

static void sj_srv_np_fused_worker(int wid, int nt, void *vctx)
{
  const SjSrvNpFusedJob *job = (const SjSrvNpFusedJob *)vctx;
  SjSrvNpWorkerStage *ws = &g_srv_np_stages[wid];
  uint8_t *pairs_base = job->pairs_base;
  int32_t s = (int32_t)(((int64_t)job->pair_count * wid) / nt);
  int32_t e = (int32_t)(((int64_t)job->pair_count * (wid + 1)) / nt);
  int32_t i;

  ws->cnt = 0u;
  ws->ser_cnt = 0u;

  for (i = s; i < e; i++) {
    uint8_t *pair = pairs_base + (size_t)i * SJ_WIN_BT_PAIR_STRIDE;
    uint8_t *p0, *p1, *co0, *co1, *algo;
    int32_t a0, a1;
    uint32_t cflags;
    uint8_t kind = 0u, swapped = 0u;
    uint8_t *par_algo = NULL;

    if (i + 4 < e) {
      uint8_t *pr4 = pairs_base + (size_t)(i + 4) * SJ_WIN_BT_PAIR_STRIDE;
      __builtin_prefetch(pr4, 0, 1);
      __builtin_prefetch(*SJ_ABI_PTR(void *const, pr4, SJ_WIN_BT_PAIR_OFF_P0), 0, 1);
      __builtin_prefetch(*SJ_ABI_PTR(void *const, pr4, SJ_WIN_BT_PAIR_OFF_P1), 0, 1);
    }

    p0 = *SJ_ABI_PTR(uint8_t *const, pair, SJ_WIN_BT_PAIR_OFF_P0);
    p1 = *SJ_ABI_PTR(uint8_t *const, pair, SJ_WIN_BT_PAIR_OFF_P1);
    co0 = *SJ_ABI_PTR(uint8_t *const, p0, SJ_BT_PROXY_WIN_OFF_CLIENT_OBJECT);
    co1 = *SJ_ABI_PTR(uint8_t *const, p1, SJ_BT_PROXY_WIN_OFF_CLIENT_OBJECT);
    a0 = SJ_ABI_RD(int32_t, co0, SJ_WIN_NP_CO_OFF_ACT_STATE);
    a1 = SJ_ABI_RD(int32_t, co1, SJ_WIN_NP_CO_OFF_ACT_STATE);

    if ((a0 == 2 || a0 == 5) && (a1 == 2 || a1 == 5))
      continue;
    if (SJ_ABI_RD(int32_t, co0, SJ_WIN_NP_CO_OFF_CHECK_COLLIDE) != 0 ||
        SJ_ABI_RD(int32_t, co1, SJ_WIN_NP_CO_OFF_CHECK_COLLIDE) != 0) {
      sj_srv_np_push_ser(ws, (uint32_t)i);
      continue;
    }

    cflags = SJ_ABI_RD(uint32_t, co0, SJ_WIN_NP_CO_OFF_CFLAGS) |
             SJ_ABI_RD(uint32_t, co1, SJ_WIN_NP_CO_OFF_CFLAGS);
    algo = *SJ_ABI_PTR(uint8_t *const, pair, 0x10u);
    if ((cflags & 8u) == 0u && algo == NULL) {
      const uint8_t *sh0 = *SJ_ABI_PTR(const uint8_t *const, co0, SJ_WIN_NP_CO_OFF_SHAPE);
      const uint8_t *sh1 = *SJ_ABI_PTR(const uint8_t *const, co1, SJ_WIN_NP_CO_OFF_SHAPE);
      if (sh0 && sh1) {
        int s0_cap = sj_srv_shape_is_single_cap_or_sphere(sh0);
        int s1_cap = sj_srv_shape_is_single_cap_or_sphere(sh1);
        if (s0_cap && s1_cap) {
          kind = 3u; swapped = 0u;
        } else if (s0_cap && SJ_ABI_RD(int32_t, sh1, SJ_WIN_NP_SHAPE_OFF_TYPE) == 28) {
          kind = 4u; swapped = 0u;
        } else if (s1_cap && SJ_ABI_RD(int32_t, sh0, SJ_WIN_NP_SHAPE_OFF_TYPE) == 28) {
          kind = 4u; swapped = 1u;
        }
      }
    } else if ((cflags & 8u) == 0u && algo != NULL) {
      void *av = *(void *const *)algo;
      if (av == g_srv_np_cc_vtbl) {
        const uint8_t *cache = *SJ_ABI_PTR(const uint8_t *const, algo, SJ_WIN_NP_CC_OFF_CHILD_CACHE);
        const uint8_t *sh0 = *SJ_ABI_PTR(const uint8_t *const, co0, SJ_WIN_NP_CO_OFF_SHAPE);
        const uint8_t *sh1 = *SJ_ABI_PTR(const uint8_t *const, co1, SJ_WIN_NP_CO_OFF_SHAPE);
        if (cache && SJ_ABI_RD(int32_t, cache, 0x0cu) == 0 &&
            sj_srv_shape_is_single_cap_or_sphere(sh0) &&
            sj_srv_shape_is_single_cap_or_sphere(sh1)) {
          kind = 1u; swapped = 0u; par_algo = algo;
        }
      } else if (av == g_srv_np_comp_vtbl) {
        uint8_t sw = (SJ_ABI_RD(uint8_t, algo, SJ_WIN_NP_COMP_ALGO_OFF_SWAPPED) != 0u) ? 1u : 0u;
        const uint8_t *cCo = sw ? co1 : co0;
        const uint8_t *oCo = sw ? co0 : co1;
        const uint8_t *cSh = *SJ_ABI_PTR(const uint8_t *const, cCo, SJ_WIN_NP_CO_OFF_SHAPE);
        const uint8_t *oSh = *SJ_ABI_PTR(const uint8_t *const, oCo, SJ_WIN_NP_CO_OFF_SHAPE);
        if (cSh && oSh &&
            SJ_ABI_RD(int32_t, oSh, SJ_WIN_NP_SHAPE_OFF_TYPE) == 28 &&
            SJ_ABI_RD(int32_t, cSh, SJ_WIN_NP_COMP_OFF_UPD_REV) ==
                SJ_ABI_RD(int32_t, algo, SJ_WIN_NP_ALGO_OFF_REV0) &&
            sj_srv_shape_is_single_cap_or_sphere(cSh)) {
          kind = 2u; swapped = sw; par_algo = algo;
        }
      }
    }

    if (kind == 0u) {
      sj_srv_np_push_ser(ws, (uint32_t)i);
      continue;
    }
    {
      float nB[3], pB[3], depth = 0.0f, skip_thresh = 0.0f;
      if (kind == 1u || kind == 3u) {
        const uint8_t *s0 = *SJ_ABI_PTR(const uint8_t *const, co0, SJ_WIN_NP_CO_OFF_SHAPE);
        const uint8_t *s1 = *SJ_ABI_PTR(const uint8_t *const, co1, SJ_WIN_NP_CO_OFF_SHAPE);
        float c0[3], u0[3], h0, r0, c1[3], u1[3], h1, r1;
        if (!sj_srv_extract_single_cap_or_sphere(s0, (const float *)(co0 + SJ_WIN_NP_CO_OFF_WORLD_TR), c0, u0, &h0, &r0) ||
            !sj_srv_extract_single_cap_or_sphere(s1, (const float *)(co1 + SJ_WIN_NP_CO_OFF_WORLD_TR), c1, u1, &h1, &r1)) {
          sj_srv_np_push_ser(ws, (uint32_t)i);
          continue;
        }
        if (par_algo) {
          SJ_ABI_WR(int32_t, par_algo, SJ_WIN_NP_ALGO_OFF_REV0, SJ_ABI_RD(int32_t, s0, SJ_WIN_NP_COMP_OFF_UPD_REV));
          SJ_ABI_WR(int32_t, par_algo, SJ_WIN_NP_ALGO_OFF_REV1, SJ_ABI_RD(int32_t, s1, SJ_WIN_NP_COMP_OFF_UPD_REV));
        }
        sj_common_bt_capsule_capsule_contact(c0, u0, h0, r0, c1, u1, h1, r1, nB, pB, &depth);
        skip_thresh = (r0 + r1) * 0.05f + 0.05f;
      } else {
        const uint8_t *cCo = swapped ? co1 : co0;
        const uint8_t *oCo = swapped ? co0 : co1;
        const uint8_t *cSh = *SJ_ABI_PTR(const uint8_t *const, cCo, SJ_WIN_NP_CO_OFF_SHAPE);
        const uint8_t *oSh = *SJ_ABI_PTR(const uint8_t *const, oCo, SJ_WIN_NP_CO_OFF_SHAPE);
        const float *pTr   = (const float *)(oCo + SJ_WIN_NP_CO_OFF_WORLD_TR);
        const float *ln    = SJ_ABI_CPTR(float, oSh, SJ_WIN_NP_PLANE_OFF_NORMAL);
        float lconst       = SJ_ABI_RD(float, oSh, SJ_WIN_NP_PLANE_OFF_CONSTANT);
        float c[3], u[3], h, r, wn[3], wd;
        if (!sj_srv_extract_single_cap_or_sphere(cSh, (const float *)(cCo + SJ_WIN_NP_CO_OFF_WORLD_TR), c, u, &h, &r)) {
          sj_srv_np_push_ser(ws, (uint32_t)i);
          continue;
        }
        wn[0] = pTr[0]*ln[0] + pTr[1]*ln[1] + pTr[2]*ln[2];
        wn[1] = pTr[4]*ln[0] + pTr[5]*ln[1] + pTr[6]*ln[2];
        wn[2] = pTr[8]*ln[0] + pTr[9]*ln[1] + pTr[10]*ln[2];
        wd    = (wn[0]*pTr[12] + wn[1]*pTr[13] + wn[2]*pTr[14]) + lconst;
        sj_common_bt_capsule_plane_contact(c, u, h, r, wn, wd, swapped, nB, pB, &depth);
        skip_thresh = r * 0.05f + 0.05f;
      }
      {
        void *m = par_algo ? *SJ_ABI_PTR(void *const, par_algo, SJ_WIN_NP_ALGO_OFF_MANIFOLD) : NULL;
        if (m) {
          if (depth <= skip_thresh || SJ_ABI_RD(int32_t, m, SJ_WIN_NP_MAN_OFF_CACHED_PTS) > 0)
            sj_srv_emit_existing_manifold_worker(par_algo, co0, co1, m, nB, pB, depth);
        } else if (depth <= skip_thresh) {
          sj_srv_np_push_stage(ws, (uint32_t)i, kind, swapped, par_algo, co0, co1, nB, pB, depth);
        }
      }
    }
  }
}

static void sj_srv_np_phase3b_worker(int wid, int nt, void *vctx)
{
  typedef float (*shape_brk_fn)(const void *shape, float def_factor);
  const SjSrvNpPhase3Job *job = (const SjSrvNpPhase3Job *)vctx;
  SjSrvNpWorkerStage *ws = &g_srv_np_stages[wid];
  size_t k, cnt = ws->cnt;
  (void)nt;

  for (k = 0u; k < cnt; k++) {
    SjSrvNpStaged *sc = &ws->items[k];
    void *m = sc->bound_man;
    if (!m || !sc->algo)
      continue;
    if (k + 2u < cnt && ws->items[k + 2u].bound_man)
      __builtin_prefetch(ws->items[k + 2u].bound_man, 1, 1);
    if (sc->init_man) {
      float brk = job->default_brk_thresh;
      float p0_t = SJ_ABI_RD(float, sc->co0, SJ_WIN_NP_CO_OFF_PROC_THRESH);
      float p1_t = SJ_ABI_RD(float, sc->co1, SJ_WIN_NP_CO_OFF_PROC_THRESH);
      float proc = (p1_t < p0_t) ? p1_t : p0_t;
      if (job->use_rel_brk) {
        const void *s0 = *SJ_ABI_PTR(const void *const, sc->co0, SJ_WIN_NP_CO_OFF_SHAPE);
        const void *s1 = *SJ_ABI_PTR(const void *const, sc->co1, SJ_WIN_NP_CO_OFF_SHAPE);
        /* Win64 MSVC btCollisionShape::getContactBreakingThreshold is vtable slot 4 (+0x20). */
        float b1 = ((shape_brk_fn)(*(void *const *const *)s1)[4])(s1, brk);
        float b0 = ((shape_brk_fn)(*(void *const *const *)s0)[4])(s0, brk);
        brk = (b0 < b1) ? b0 : b1;
      }
      /* Win64 MSVC btPersistentManifold (0x380 = 896B): pt_base=0x10, body0=0x310. */
      sj_common_bt_init_persistent_manifold(m, sc->co0, sc->co1, brk, proc,
                                            sc->man_index1a,
                                            SJ_WIN_NP_MAN_OFF_PT_BASE,
                                            SJ_WIN_NP_MAN_OFF_BODY0);
    }
    sj_srv_emit_existing_manifold_worker(sc->algo, sc->co0, sc->co1, m,
                                         sc->normalOnB, sc->pointOnB, sc->depth);
  }
}

static int sj_srv_disp_push_raw_manifold(uint8_t *disp, void *m, int32_t *out_idx1a)
{
  int32_t m_sz  = SJ_ABI_RD(int32_t, disp, 0x14u);
  int32_t m_cap = SJ_ABI_RD(int32_t, disp, 0x18u);
  void  **data  = *SJ_ABI_PTR(void **const, disp, 0x20u);
  if (m_sz >= m_cap) {
    int32_t ncap = (m_cap > 0) ? (m_cap * 2) : 1;
    void **na = (void **)sj_srv_bt_slab_alloc((size_t)ncap * sizeof(void *), 16);
    if (!na)
      return 0;
    if (m_sz > 0 && data)
      memcpy(na, data, (size_t)m_sz * sizeof(void *));
    if (data && disp[0x28u] != 0u)
      sj_srv_bt_slab_free(data);
    disp[0x28u] = 1u;
    *SJ_ABI_PTR(void **, disp, 0x20u) = na;
    SJ_ABI_WR(int32_t, disp, 0x18u, ncap);
    data = na;
  }
  data[m_sz] = m;
  SJ_ABI_WR(int32_t, disp, 0x14u, m_sz + 1);
  *out_idx1a = m_sz;
  return 1;
}

static void sj_srv_bt_dispatch_all_pairs_hook(void *dispatcher, void *pairCache,
                                              const void *dispatchInfo, void *dispArg)
{
  typedef void *(*disp_find_algo_fn)(void *d, const void *w0, const void *w1, void *sm);
  typedef void *(*disp_new_man_fn)(void *d, const void *b0, const void *b1);
  uint8_t *disp = (uint8_t *)dispatcher;
  uint8_t *pc   = (uint8_t *)pairCache;
  SjSrvBtPool *pool;
  int32_t pair_count, i;
  uint8_t *pairs_base;
  int nw, wi, mode, any_awake = 0;
  size_t n_ser = 0u, tot_staged = 0u;

  if (__builtin_expect(g_srv_bt_any_tombstones != 0, 0))
    sj_srv_bt_flush_all_tombstones();

  if (!g_srv_np_bound_ok || sj_srv_is_pure_client() || !disp || !pc || !dispatchInfo ||
      *(const uint8_t *)(g_srv_base + g_srv_rvas->bullet.phys_threaded_flag) != 0u ||
      (g_srv_np_dest_cb_ptr && *g_srv_np_dest_cb_ptr != NULL) ||
      *(void *const *)disp != g_srv_np_disp_vtbl ||
      *(void *const *)pc != (void *)(g_srv_base + g_srv_rvas->bullet.cache_vtable) ||
      *SJ_ABI_PTR(void *const, disp, 0x60u) != (void *)g_srv_np_near_cb ||
      SJ_ABI_RD(int32_t, dispatchInfo, 0x08u) != 1) {
    g_srv_orig_disp_all_pairs(dispatcher, pairCache, dispatchInfo, dispArg);
    return;
  }

  pair_count = ((const SjSrvBtHashedCache *)pc)->m_size;
  if (pair_count < 64) {
    g_srv_orig_disp_all_pairs(dispatcher, pairCache, dispatchInfo, dispArg);
    return;
  }
  pairs_base = (uint8_t *)((const SjSrvBtHashedCache *)pc)->m_data;
  if (!pairs_base) {
    g_srv_orig_disp_all_pairs(dispatcher, pairCache, dispatchInfo, dispArg);
    return;
  }

  for (i = 0; i < pair_count; i++) {
    const uint8_t *pr = pairs_base + (size_t)i * SJ_WIN_BT_PAIR_STRIDE;
    const uint8_t *p0 = *SJ_ABI_PTR(const uint8_t *const, pr, SJ_WIN_BT_PAIR_OFF_P0);
    const uint8_t *p1 = *SJ_ABI_PTR(const uint8_t *const, pr, SJ_WIN_BT_PAIR_OFF_P1);
    const uint8_t *c0 = *SJ_ABI_PTR(const uint8_t *const, p0, SJ_BT_PROXY_WIN_OFF_CLIENT_OBJECT);
    const uint8_t *c1 = *SJ_ABI_PTR(const uint8_t *const, p1, SJ_BT_PROXY_WIN_OFF_CLIENT_OBJECT);
    int32_t a0 = SJ_ABI_RD(int32_t, c0, SJ_WIN_NP_CO_OFF_ACT_STATE);
    int32_t a1 = SJ_ABI_RD(int32_t, c1, SJ_WIN_NP_CO_OFF_ACT_STATE);
    if (!((a0 == 2 || a0 == 5) && (a1 == 2 || a1 == 5))) {
      any_awake = 1;
      break;
    }
  }
  mode = sj_common_bt_dispatch_choose_mode(pair_count, any_awake, 64);
  if (mode == 0)
    return; /* All pairs sleeping -> 0 narrowphase work! */

  pool = (mode == 2) ? sj_srv_bt_get_active_pool() : NULL;
  nw = (pool && pool->inited && pool->num_threads >= 2) ? pool->num_threads : 1;
  if (nw > SJ_COMMON_BT_POOL_MAX_THREADS)
    nw = SJ_COMMON_BT_POOL_MAX_THREADS;

  {
    SjSrvNpFusedJob fjob;
    fjob.pairs_base = pairs_base;
    fjob.pair_count = pair_count;
    if (nw >= 2)
      sj_srv_bt_pool_run(pool, sj_srv_np_fused_worker, &fjob);
    else
      sj_srv_np_fused_worker(0, 1, &fjob);
  }

  for (wi = 0; wi < nw; wi++) {
    tot_staged += g_srv_np_stages[wi].cnt;
    n_ser      += g_srv_np_stages[wi].ser_cnt;
  }
  if (n_ser > g_srv_np_ser_merged_cap) {
    size_t ncap = n_ser + 256u;
    uint32_t *ns = (uint32_t *)realloc(g_srv_np_ser_merged, ncap * sizeof(uint32_t));
    if (!ns) {
      g_srv_orig_disp_all_pairs(dispatcher, pairCache, dispatchInfo, dispArg);
      return;
    }
    g_srv_np_ser_merged = ns;
    g_srv_np_ser_merged_cap = ncap;
  }
  {
    size_t off = 0u;
    for (wi = 0; wi < nw; wi++) {
      size_t c = g_srv_np_stages[wi].ser_cnt;
      if (c > 0u) {
        memcpy(g_srv_np_ser_merged + off, g_srv_np_stages[wi].ser_idxs, c * sizeof(uint32_t));
        off += c;
      }
    }
  }

  /* Pre-reserve disp->m_manifoldsPtr once before Phase 3A. */
  if (tot_staged >= 64u) {
    int32_t m_sz  = SJ_ABI_RD(int32_t, disp, 0x14u);
    int32_t m_cap = SJ_ABI_RD(int32_t, disp, 0x18u);
    int64_t want  = (int64_t)m_sz + (int64_t)tot_staged;
    if (m_sz >= 0 && want > m_cap && want <= 1048576) {
      int32_t ncap = (m_cap > 0) ? m_cap : 64;
      while ((int64_t)ncap < want) ncap *= 2;
      {
        void **na = (void **)sj_srv_bt_slab_alloc((size_t)ncap * sizeof(void *), 16);
        if (na) {
          void **old = *SJ_ABI_PTR(void **const, disp, 0x20u);
          if (m_sz > 0 && old)
            memcpy(na, old, (size_t)m_sz * sizeof(void *));
          if (old && disp[0x28u] != 0u)
            sj_srv_bt_slab_free(old);
          disp[0x28u] = 1u;
          *SJ_ABI_PTR(void **, disp, 0x20u) = na;
          SJ_ABI_WR(int32_t, disp, 0x18u, ncap);
        }
      }
    }
  }

  /* Phase 3A (Main thread): Deterministic ascending pair_idx allocation & commit. */
  {
    void *const *dvt = *(void *const *const *)disp;
    disp_find_algo_fn hoisted_find_algo = (disp_find_algo_fn)dvt[1];
    disp_new_man_fn   hoisted_new_man   = (disp_new_man_fn)dvt[2];
    int can_par_p3b = (nw >= 2 && tot_staged >= 64u &&
                       g_srv_np_g_num_man != NULL && g_srv_np_g_brk_thresh != NULL);
    int w = 0;
    size_t sw = 0u, iser = 0u;

    while (w < nw && sw >= g_srv_np_stages[w].cnt) { w++; sw = 0u; }
    while (w < nw || iser < n_ser) {
      int take_staged = 0;
      if (w < nw && iser < n_ser) {
        if (g_srv_np_stages[w].items[sw].pair_idx < g_srv_np_ser_merged[iser])
          take_staged = 1;
      } else if (w < nw) {
        take_staged = 1;
      }

      if (take_staged) {
        SjSrvNpStaged *sc = &g_srv_np_stages[w].items[sw];
        uint8_t *algo = sc->algo;
        sc->bound_man = NULL;
        sc->init_man  = 0u;
        if (!algo) {
          uint8_t *pair = pairs_base + (size_t)sc->pair_idx * SJ_WIN_BT_PAIR_STRIDE;
          SjSrvObjWrap w0, w1;
          uint8_t *new_algo;
          int committed = 0;
          w0.parent = NULL; w0.shape = *SJ_ABI_PTR(const void *const, sc->co0, SJ_WIN_NP_CO_OFF_SHAPE);
          w0.colObj = sc->co0; w0.worldTrans = sc->co0 + SJ_WIN_NP_CO_OFF_WORLD_TR;
          w0.partId = -1; w0.index = -1;
          w1.parent = NULL; w1.shape = *SJ_ABI_PTR(const void *const, sc->co1, SJ_WIN_NP_CO_OFF_SHAPE);
          w1.colObj = sc->co1; w1.worldTrans = sc->co1 + SJ_WIN_NP_CO_OFF_WORLD_TR;
          w1.partId = -1; w1.index = -1;
          new_algo = (uint8_t *)hoisted_find_algo(dispatcher, &w0, &w1, NULL);
          *SJ_ABI_PTR(void *, pair, 0x10u) = new_algo;
          if (new_algo) {
            void *av = *(void *const *)new_algo;
            int can_emit = 0;
            if (sc->kind == 3u && av == g_srv_np_cc_vtbl) {
              const uint8_t *cache = *SJ_ABI_PTR(const uint8_t *const, new_algo, SJ_WIN_NP_CC_OFF_CHILD_CACHE);
              if (cache && SJ_ABI_RD(int32_t, cache, 0x0cu) == 0) {
                SJ_ABI_WR(int32_t, new_algo, SJ_WIN_NP_ALGO_OFF_REV0,
                          SJ_ABI_RD(int32_t, w0.shape, SJ_WIN_NP_COMP_OFF_UPD_REV));
                SJ_ABI_WR(int32_t, new_algo, SJ_WIN_NP_ALGO_OFF_REV1,
                          SJ_ABI_RD(int32_t, w1.shape, SJ_WIN_NP_COMP_OFF_UPD_REV));
                can_emit = 1;
              }
            } else if (sc->kind == 4u && av == g_srv_np_comp_vtbl) {
              const uint8_t *csh = sc->swapped ? (const uint8_t *)w1.shape : (const uint8_t *)w0.shape;
              if ((SJ_ABI_RD(uint8_t, new_algo, SJ_WIN_NP_COMP_ALGO_OFF_SWAPPED) != 0u) == (sc->swapped != 0u) &&
                  SJ_ABI_RD(int32_t, csh, SJ_WIN_NP_COMP_OFF_UPD_REV) ==
                      SJ_ABI_RD(int32_t, new_algo, SJ_WIN_NP_ALGO_OFF_REV0))
                can_emit = 1;
            }
            if (can_emit) {
              void *adisp = *SJ_ABI_PTR(void *const, new_algo, SJ_WIN_NP_ALGO_OFF_DISP);
              void *m     = *SJ_ABI_PTR(void *const, new_algo, SJ_WIN_NP_ALGO_OFF_MANIFOLD);
              if (!m) {
                if (can_par_p3b && adisp == dispatcher) {
                  int32_t idx1a = 0;
                  *g_srv_np_g_num_man += 1;
                  m = sj_common_bt_pop_raw_manifold(disp, SJ_WIN_NP_MAN_BYTES, sj_srv_bt_slab_alloc);
                  if (m && sj_srv_disp_push_raw_manifold(disp, m, &idx1a)) {
                    *SJ_ABI_PTR(void *, new_algo, SJ_WIN_NP_ALGO_OFF_MANIFOLD) = m;
                    SJ_ABI_WR(uint8_t, new_algo, SJ_WIN_NP_ALGO_OFF_OWNS_MAN, 1u);
                    sc->algo        = new_algo;
                    sc->bound_man   = m;
                    sc->man_index1a = idx1a;
                    sc->init_man    = 1u;
                    committed       = 1;
                  } else if (m) {
                    sj_srv_bt_slab_free(m);
                    m = NULL;
                  } else {
                    committed = 1;
                  }
                } else {
                  m = (adisp == dispatcher)
                      ? hoisted_new_man(adisp, sc->co0, sc->co1)
                      : ((disp_new_man_fn)(*(void *const *const *)adisp)[2])(adisp, sc->co0, sc->co1);
                  if (m) {
                    *SJ_ABI_PTR(void *, new_algo, SJ_WIN_NP_ALGO_OFF_MANIFOLD) = m;
                    SJ_ABI_WR(uint8_t, new_algo, SJ_WIN_NP_ALGO_OFF_OWNS_MAN, 1u);
                  }
                }
              }
              if (!committed && m) {
                if (can_par_p3b) {
                  sc->algo      = new_algo;
                  sc->bound_man = m;
                } else {
                  sj_srv_emit_existing_manifold_worker(new_algo, sc->co0, sc->co1, m,
                                                       sc->normalOnB, sc->pointOnB, sc->depth);
                }
                committed = 1;
              }
            }
          } else {
            committed = 1;
          }
          if (!committed)
            g_srv_np_near_cb(pair, dispatcher, dispatchInfo);
        } else {
          void *m = *SJ_ABI_PTR(void *const, algo, SJ_WIN_NP_ALGO_OFF_MANIFOLD);
          int deferred = 0;
          if (!m) {
            void *adisp = *SJ_ABI_PTR(void *const, algo, SJ_WIN_NP_ALGO_OFF_DISP);
            if (can_par_p3b && adisp == dispatcher) {
              int32_t idx1a = 0;
              *g_srv_np_g_num_man += 1;
              m = sj_common_bt_pop_raw_manifold(disp, SJ_WIN_NP_MAN_BYTES, sj_srv_bt_slab_alloc);
              if (m && sj_srv_disp_push_raw_manifold(disp, m, &idx1a)) {
                *SJ_ABI_PTR(void *, algo, SJ_WIN_NP_ALGO_OFF_MANIFOLD) = m;
                SJ_ABI_WR(uint8_t, algo, SJ_WIN_NP_ALGO_OFF_OWNS_MAN, 1u);
                sc->bound_man   = m;
                sc->man_index1a = idx1a;
                sc->init_man    = 1u;
                deferred        = 1;
              } else if (m) {
                sj_srv_bt_slab_free(m);
                m = NULL;
              } else {
                deferred = 1;
              }
            } else {
              m = (adisp == dispatcher)
                  ? hoisted_new_man(adisp, sc->co0, sc->co1)
                  : ((disp_new_man_fn)(*(void *const *const *)adisp)[2])(adisp, sc->co0, sc->co1);
              if (m) {
                *SJ_ABI_PTR(void *, algo, SJ_WIN_NP_ALGO_OFF_MANIFOLD) = m;
                SJ_ABI_WR(uint8_t, algo, SJ_WIN_NP_ALGO_OFF_OWNS_MAN, 1u);
              }
            }
          }
          if (!deferred && m) {
            if (can_par_p3b)
              sc->bound_man = m;
            else
              sj_srv_emit_existing_manifold_worker(algo, sc->co0, sc->co1, m,
                                                   sc->normalOnB, sc->pointOnB, sc->depth);
          }
        }
        sw++;
        while (w < nw && sw >= g_srv_np_stages[w].cnt) { w++; sw = 0u; }
      } else {
        uint32_t pidx = g_srv_np_ser_merged[iser++];
        g_srv_np_near_cb(pairs_base + (size_t)pidx * SJ_WIN_BT_PAIR_STRIDE,
                         dispatcher, dispatchInfo);
      }
    }

    /* Phase 3B (Parallel across workers): Initialize newly popped 896B manifolds
       and emit contacts concurrently across all worker cores! */
    if (can_par_p3b) {
      SjSrvNpPhase3Job p3job;
      p3job.default_brk_thresh = *g_srv_np_g_brk_thresh;
      p3job.use_rel_brk = ((SJ_ABI_RD(int32_t, disp, 0x08u) & 0x02) != 0) ? 1 : 0;
      sj_srv_bt_pool_run(pool, sj_srv_np_phase3b_worker, &p3job);
    }
  }
}

static void sj_srv_bt_mt_reset_world_bindings(void)
{
  g_srv_np_bind_tried      = 0;
  g_srv_np_bound_ok        = 0;
  g_srv_np_disp_vtbl       = NULL;
  g_srv_np_cc_vtbl         = NULL;
  g_srv_np_comp_vtbl       = NULL;
  g_srv_np_near_cb         = NULL;
  g_srv_np_mr_ctor         = NULL;
  g_srv_np_mr_add_cp       = NULL;
  g_srv_np_man_refresh     = NULL;
  g_srv_np_cc_rem_children = NULL;
  g_srv_np_g_num_man       = NULL;
  g_srv_np_g_brk_thresh    = NULL;
  g_srv_np_dest_cb_ptr     = NULL;
}

static void sj_srv_bt_lazy_bind_world_mt(void *world)
{
  static const uint8_t sig_gnm[]  = { SJ_WIN_SIG_BULLET_DISP_GET_NEW_MANIFOLD };
  static const uint8_t mask_gnm[] = { SJ_WIN_MASK_BULLET_DISP_GET_NEW_MANIFOLD };
  uint8_t *w = (uint8_t *)world;
  uint8_t *disp, *cf_cc, *cf_comp;
  uintptr_t *disp_vt, *cc_vt = NULL, *comp_vt = NULL, *mr_vt;
  const uint8_t *gnm, *ncb, *mr_ctor = NULL, *cc_cr, *comp_cr, *cc_ctor, *comp_ctor, *cc_proc;
  uintptr_t man_refresh = 0, cc_rem_ch = 0;
  int32_t *g_num_man = NULL;
  const float *g_brk = NULL;
  void *const *dest_cb_ptr = NULL;
  size_t k;

  if (g_srv_np_bind_tried || !w || !g_srv_base || !g_srv_rvas)
    return;
  g_srv_np_bind_tried = 1;

  if (*(void *const *)w != (void *)(g_srv_base + g_srv_rvas->bullet.ddw_vtable))
    return;
  disp = *SJ_ABI_PTR(uint8_t *const, w, 0x28u);
  if (!disp)
    return;
  disp_vt = *(uintptr_t **)disp;
  if (!sj_srv_ptr_in_exe((uintptr_t)disp_vt, 15u * sizeof(uintptr_t)) ||
      !sj_srv_ptr_in_exe(disp_vt[2], 0xd0u) ||
      !sj_srv_ptr_in_exe(disp_vt[7], 0x30u))
    return;

  /* 1. Verify getNewManifold (disp_vt[2]) -> gNumManifold & gContactBreakingThreshold. */
  if (disp_vt[2] != g_srv_base + g_srv_rvas->bullet.disp_get_new_manifold ||
      !sj_srv_verify_bytes_masked(g_srv_rvas->bullet.disp_get_new_manifold,
                                  sig_gnm, mask_gnm, sizeof(sig_gnm),
                                  "btCollisionDispatcher::getNewManifold"))
    return;
  gnm = (const uint8_t *)disp_vt[2];
  if (gnm[0x7b] != 0xf3u || gnm[0x7c] != 0x0fu || gnm[0x7d] != 0x10u || gnm[0x7e] != 0x35u)
    return;
  g_num_man = (int32_t *)sj_srv_rel32_target(gnm + 8, 6u, 2u);
  g_brk     = (const float *)sj_srv_rel32_target(gnm + 0x7b, 8u, 4u);
  if (!sj_srv_ptr_in_exe((uintptr_t)g_num_man, 4u) ||
      !sj_srv_ptr_in_exe((uintptr_t)g_brk, 4u))
    return;

  /* 2. Verify disp->m_nearCallback -> btManifoldResult ctor & addContactPoint. */
  ncb = *SJ_ABI_PTR(const uint8_t *const, disp, 0x60u);
  if (!sj_srv_ptr_in_exe((uintptr_t)ncb, 0x160u))
    return;
  for (k = 0u; k < 0x148u; k++) {
    if (ncb[k] == 0x48u && ncb[k + 1] == 0x8du && ncb[k + 2] == 0x8cu &&
        ncb[k + 3] == 0x24u && ncb[k + 4] == 0x80u && ncb[k + 8] == 0xe8u &&
        ncb[k + 13] == 0x83u && ncb[k + 14] == 0x7fu && ncb[k + 15] == 0x08u &&
        ncb[k + 16] == 0x01u) {
      mr_ctor = (const uint8_t *)sj_srv_rel32_target(ncb + k + 8, 5u, 1u);
      break;
    }
  }
  if (!sj_srv_ptr_in_exe((uintptr_t)mr_ctor, 16u) ||
      mr_ctor[0] != 0x48u || mr_ctor[1] != 0x8du || mr_ctor[2] != 0x05u)
    return;
  mr_vt = (uintptr_t *)sj_srv_rel32_target(mr_ctor, 7u, 3u);
  if (!sj_srv_ptr_in_exe((uintptr_t)mr_vt, 4u * sizeof(uintptr_t)) ||
      !sj_srv_ptr_in_exe(mr_vt[3], 32u))
    return;

  /* 3. Extract cc_vtbl ([31][31]) & comp_vtbl ([31][28]) + refreshContactPoints. */
  cf_cc   = *SJ_ABI_PTR(uint8_t *const, disp, 0x78u + (size_t)(31 * 36 + 31) * 8u);
  cf_comp = *SJ_ABI_PTR(uint8_t *const, disp, 0x78u + (size_t)(31 * 36 + 28) * 8u);
  if (!cf_cc || !cf_comp)
    return;
  cc_cr   = (const uint8_t *)(*(uintptr_t *const *)cf_cc)[1];
  comp_cr = (const uint8_t *)(*(uintptr_t *const *)cf_comp)[1];
  if (!sj_srv_ptr_in_exe((uintptr_t)cc_cr, 0x48u) ||
      !sj_srv_ptr_in_exe((uintptr_t)comp_cr, 0x48u) ||
      cc_cr[0x3c] != 0xe8u || comp_cr[0x3c] != 0xe8u)
    return;
  cc_ctor   = (const uint8_t *)sj_srv_rel32_target(cc_cr + 0x3c, 5u, 1u);
  comp_ctor = (const uint8_t *)sj_srv_rel32_target(comp_cr + 0x3c, 5u, 1u);
  if (!sj_srv_ptr_in_exe((uintptr_t)cc_ctor, 0x40u) ||
      !sj_srv_ptr_in_exe((uintptr_t)comp_ctor, 0x40u) ||
      cc_ctor[0x2d] != 0x4cu || cc_ctor[0x2e] != 0x8du || cc_ctor[0x2f] != 0x1du ||
      comp_ctor[0x2e] != 0x4cu || comp_ctor[0x2f] != 0x8du || comp_ctor[0x30] != 0x1du)
    return;
  cc_vt   = (uintptr_t *)sj_srv_rel32_target(cc_ctor + 0x2d, 7u, 3u);
  comp_vt = (uintptr_t *)sj_srv_rel32_target(comp_ctor + 0x2e, 7u, 3u);
  if (!sj_srv_ptr_in_exe((uintptr_t)cc_vt, 4u * sizeof(uintptr_t)) ||
      !sj_srv_ptr_in_exe((uintptr_t)comp_vt, 4u * sizeof(uintptr_t)) ||
      !sj_srv_ptr_in_exe(cc_vt[0], 32u) || !sj_srv_ptr_in_exe(cc_vt[1], 0x300u) ||
      !sj_srv_ptr_in_exe(cc_vt[3], 32u) || !sj_srv_ptr_in_exe(comp_vt[0], 32u) ||
      !sj_srv_ptr_in_exe(comp_vt[1], 0x200u) || !sj_srv_ptr_in_exe(comp_vt[3], 32u))
    return;

  /* Extract removeChildAlgorithms from ~btCompoundCompound (called by cc_vt[0]). */
  {
    const uint8_t *cc_sdel = (const uint8_t *)cc_vt[0];
    for (k = 0u; k < 24u; k++) {
      if (cc_sdel[k] == 0xe8u) {
        const uint8_t *inner = (const uint8_t *)sj_srv_rel32_target(cc_sdel + k, 5u, 1u);
        if (sj_srv_ptr_in_exe((uintptr_t)inner, 0x24u) && inner[0x17] == 0xe8u) {
          uintptr_t rc = sj_srv_rel32_target(inner + 0x17, 5u, 1u);
          if (sj_srv_ptr_in_exe(rc, 32u))
            cc_rem_ch = rc;
        }
        break;
      }
    }
  }

  /* Extract btPersistentManifold::refreshContactPoints & gContactDestroyedCallback from cc_vt[1]. */
  cc_proc = (const uint8_t *)cc_vt[1];
  for (k = 0u; k < 0x2e0u; k++) {
    if (cc_proc[k] == 0x48u && cc_proc[k + 1] == 0x83u &&
        cc_proc[k + 2] == 0xc2u && cc_proc[k + 3] == 0x10u) {
      size_t j;
      for (j = k + 4u; j < k + 20u; j++) {
        if (cc_proc[j] == 0xe8u) {
          man_refresh = sj_srv_rel32_target(cc_proc + j, 5u, 1u);
          break;
        }
      }
      if (man_refresh)
        break;
    }
  }
  if (!sj_srv_ptr_in_exe(man_refresh, 0x340u))
    return;
  {
    const uint8_t *rc = (const uint8_t *)man_refresh;
    uintptr_t proc_cb_slot = 0;
    for (k = 0u; k < 0x330u; k++) {
      /* 48 8b 05 <disp32> 48 85 c0 74 14 4c 8b 87 18 03 00 00 */
      if (rc[k] == 0x48u && rc[k + 1] == 0x8bu && rc[k + 2] == 0x05u &&
          rc[k + 7] == 0x48u && rc[k + 8] == 0x85u && rc[k + 9] == 0xc0u &&
          rc[k + 10] == 0x74u && rc[k + 11] == 0x14u &&
          rc[k + 12] == 0x4cu && rc[k + 13] == 0x8bu && rc[k + 14] == 0x87u &&
          rc[k + 15] == 0x18u) {
        proc_cb_slot = sj_srv_rel32_target(rc + k, 7u, 3u);
        break;
      }
    }
    if (!sj_srv_ptr_in_exe(proc_cb_slot, 8u) || proc_cb_slot < g_srv_base + 8u)
      return;
    dest_cb_ptr = (void *const *)(proc_cb_slot - 8u);
  }

  /* 4. Commit function pointers and atomically patch vtable slots. */
  g_srv_np_disp_vtbl       = disp_vt;
  g_srv_np_cc_vtbl         = cc_vt;
  g_srv_np_comp_vtbl       = comp_vt;
  g_srv_np_near_cb         = (srv_near_cb_fn)ncb;
  g_srv_np_mr_ctor         = (srv_mres_ctor_fn)mr_ctor;
  g_srv_np_mr_add_cp       = (srv_mres_add_cp_fn)mr_vt[3];
  g_srv_np_man_refresh     = (srv_man_refresh_fn)man_refresh;
  g_srv_np_cc_rem_children = (srv_cc_rem_children_fn)cc_rem_ch;
  g_srv_np_g_num_man       = g_num_man;
  g_srv_np_g_brk_thresh    = g_brk;
  g_srv_np_dest_cb_ptr     = dest_cb_ptr;

  {
    uintptr_t o_ccd = 0, o_ccp = 0, o_ccg = 0, o_cpd = 0, o_cpp = 0, o_cpg = 0, o_dsp = 0;
    if (sj_srv_patch_abs_vslot(cc_vt, 0u, cc_vt[0], (uintptr_t)sj_srv_bt_cc_dtor_hook, &o_ccd) &&
        sj_srv_patch_abs_vslot(cc_vt, 1u, cc_vt[1], (uintptr_t)sj_srv_bt_cc_process_hook, &o_ccp) &&
        sj_srv_patch_abs_vslot(cc_vt, 3u, cc_vt[3], (uintptr_t)sj_srv_bt_cc_get_manifolds_hook, &o_ccg) &&
        sj_srv_patch_abs_vslot(comp_vt, 0u, comp_vt[0], (uintptr_t)sj_srv_bt_comp_dtor_hook, &o_cpd) &&
        sj_srv_patch_abs_vslot(comp_vt, 1u, comp_vt[1], (uintptr_t)sj_srv_bt_comp_process_hook, &o_cpp) &&
        sj_srv_patch_abs_vslot(comp_vt, 3u, comp_vt[3], (uintptr_t)sj_srv_bt_comp_get_manifolds_hook, &o_cpg) &&
        sj_srv_patch_abs_vslot(disp_vt, 7u, disp_vt[7], (uintptr_t)sj_srv_bt_dispatch_all_pairs_hook, &o_dsp)) {
      g_srv_orig_cc_dtor        = (srv_algo_dtor_fn)o_ccd;
      g_srv_orig_cc_proc        = (srv_algo_proc_fn)o_ccp;
      g_srv_orig_cc_get_mans    = (srv_algo_get_mans_fn)o_ccg;
      g_srv_orig_comp_dtor      = (srv_algo_dtor_fn)o_cpd;
      g_srv_orig_comp_proc      = (srv_algo_proc_fn)o_cpp;
      g_srv_orig_comp_get_mans  = (srv_algo_get_mans_fn)o_cpg;
      g_srv_orig_disp_all_pairs = (srv_disp_all_pairs_fn)o_dsp;
      g_srv_np_bound_ok = 1;
    } else {
      if (o_ccd) (void)sj_srv_patch_abs_vslot(cc_vt, 0u, cc_vt[0], o_ccd, NULL);
      if (o_ccp) (void)sj_srv_patch_abs_vslot(cc_vt, 1u, cc_vt[1], o_ccp, NULL);
      if (o_ccg) (void)sj_srv_patch_abs_vslot(cc_vt, 3u, cc_vt[3], o_ccg, NULL);
      if (o_cpd) (void)sj_srv_patch_abs_vslot(comp_vt, 0u, comp_vt[0], o_cpd, NULL);
      if (o_cpp) (void)sj_srv_patch_abs_vslot(comp_vt, 1u, comp_vt[1], o_cpp, NULL);
      if (o_cpg) (void)sj_srv_patch_abs_vslot(comp_vt, 3u, comp_vt[3], o_cpg, NULL);
      if (o_dsp) (void)sj_srv_patch_abs_vslot(disp_vt, 7u, disp_vt[7], o_dsp, NULL);
    }
  }
}

#ifdef STARVEJIT_WIN64_SRV_UNIT_TEST
SJ_SRV_API int sj_srv_ut_tag_caches_nonempty_mask(void)
{
  size_t i;
  int mask = 0;
  for (i = 0u; i < SJ_TAG_ADD_CACHE_SIZE; i++) {
    if (g_srv_tag_add_cache[i].ptr != NULL) { mask |= 1; break; }
  }
  for (i = 0u; i < SJ_HS_INTERN_CACHE_SIZE; i++) {
    if (g_srv_hs_intern_cache[i].hash != 0u ||
        g_srv_hs_intern_cache[i].interned != NULL) { mask |= 2; break; }
  }
  for (i = 0u; i < SJ_FE_STR_HASH_CACHE_SIZE; i++) {
    if (g_srv_fe_str_hcache[i].valid != 0u ||
        g_srv_fe_str_hcache[i].str_ptr != NULL) { mask |= 4; break; }
  }
  for (i = 0u; i < SJ_SRV_FE_TAG_QCACHE_SLOTS; i++) {
    if (g_srv_fe_tag_qcache[i].tab != NULL) { mask |= 8; break; }
  }
  return mask;
}

SJ_SRV_API void sj_srv_ut_seed_tag_caches(const char *tag_str,
                                          const char *interned_str)
{
  uint32_t h = sj_srv_strptr_klei_hash(tag_str);
  if (h != 0u && interned_str != NULL) {
    sj_common_hs_intern_cache_store(g_srv_hs_intern_cache, h, interned_str);
    sj_srv_tag_add_cache_store_nosse(tag_str, h, interned_str);
  }
}

SJ_SRV_API const void *sj_srv_ut_get_lua_cache_g(void)
{
  return (const void *)g_srv_lua_cache_g;
}

SJ_SRV_API int sj_srv_ut_fe_parse_tag_tv_v6(lua_State *L, int idx,
                                            uint32_t *out, int max_n)
{
  const TValue *tv = (L && idx > 0 && L->base + (idx - 1) < L->top)
      ? &L->base[idx - 1]
      : niltv(L);
  return sj_srv_fe_parse_tag_tv_v6(tv, out, max_n);
}

SJ_SRV_API int sj_srv_ut_pw_mt_chain_lacks_onpw_cached(const GCtab *t, int *out_hit)
{
  return sj_srv_pw_mt_chain_lacks_key_cached(t, g_srv_pw_ro_str_onpw, 6, out_hit);
}

SJ_SRV_API void sj_srv_ut_call_bt_sync_single_motion(void *world, void *body,
                                                     void *motion_vtbl,
                                                     const uint8_t *threaded_flag_ptr,
                                                     void *fn_setpos_inner,
                                                     void *fn_set_listener,
                                                     void *fn_em_upd_pos,
                                                     void (*fallback_orig)(void *, void *))
{
  g_srv_ut_mock_rvas.bullet.phys_motion_vtbl   = (uintptr_t)motion_vtbl;
  g_srv_ut_mock_rvas.bullet.phys_threaded_flag = (uintptr_t)threaded_flag_ptr;
  g_srv_ut_mock_rvas.bullet.tr_setpos_inner    = (uintptr_t)fn_setpos_inner;
  g_srv_ut_mock_rvas.bullet.tr_set_listener    = (uintptr_t)fn_set_listener;
  g_srv_ut_mock_rvas.spatial.em_upd_ent_pos    = (uintptr_t)fn_em_upd_pos;
  g_srv_rvas = &g_srv_ut_mock_rvas;
  g_srv_base = 0;
  g_srv_orig_bt_sync_single = fallback_orig;
  sj_srv_bt_sync_single_motion_hook(world, body);
  g_srv_orig_bt_sync_single = NULL;
  g_srv_rvas = &g_sj_win64_rvas_srv_active;
}

SJ_SRV_API void sj_srv_ut_call_em_update_fast(void *em_ptr, float dt,
                                              void *noop_fn,
                                              void *tr_vtbl,
                                              void *flush_fn)
{
  g_srv_ut_mock_rvas.core.comp_postupdate_noop = (uintptr_t)noop_fn;
  g_srv_ut_mock_rvas.rm3.vtbl_comp_transform   = (uintptr_t)tr_vtbl;
  g_srv_ut_mock_rvas.core.em_flush_pending     = (uintptr_t)flush_fn;
  g_srv_rvas = &g_srv_ut_mock_rvas;
  g_srv_base = 0;
  sj_srv_em_update_fast(em_ptr, dt);
  g_srv_rvas = &g_sj_win64_rvas_srv_active;
}

typedef struct SjSrvUtPoolTestCtx {
  uint64_t *vals;
  int       n;
  int       worker_hits[SJ_COMMON_BT_POOL_MAX_THREADS];
} SjSrvUtPoolTestCtx;

static void sj_srv_ut_pool_test_worker(int wid, int nt, void *vctx)
{
  SjSrvUtPoolTestCtx *c = (SjSrvUtPoolTestCtx *)vctx;
  int s = (int)(((int64_t)c->n * wid) / nt);
  int e = (int)(((int64_t)c->n * (wid + 1)) / nt);
  int i;
  if (wid >= 0 && wid < SJ_COMMON_BT_POOL_MAX_THREADS)
    c->worker_hits[wid]++;
  for (i = s; i < e; i++)
    c->vals[i] = c->vals[i] * 6364136223846793005ULL + 1442695040888963407ULL;
}

SJ_SRV_API int sj_srv_ut_bt_pool_exercise(int requested_threads,
                                          int iterations,
                                          uint64_t *io_vals,
                                          int n,
                                          int *out_active_workers)
{
  SjSrvBtPool pool;
  SjSrvUtPoolTestCtx ctx;
  int actual = sj_srv_bt_pool_init(&pool, requested_threads);
  int it, w, active = 0;

  memset(&ctx, 0, sizeof(ctx));
  ctx.vals = io_vals;
  ctx.n    = n;
  for (it = 0; it < iterations; it++)
    sj_srv_bt_pool_run(&pool, sj_srv_ut_pool_test_worker, &ctx);
  for (w = 0; w < SJ_COMMON_BT_POOL_MAX_THREADS; w++) {
    if (ctx.worker_hits[w] > 0)
      active++;
  }
  sj_srv_bt_pool_shutdown(&pool);
  if (out_active_workers)
    *out_active_workers = active;
  return actual;
}

SJ_SRV_API int sj_srv_ut_bt_pool_parallel_phases(int requested_threads,
                                                 uint8_t **bodies, int32_t n,
                                                 float dt,
                                                 uint8_t disable_deact,
                                                 float deact_time)
{
  SjSrvBtPool pool;
  int actual = sj_srv_bt_pool_init(&pool, requested_threads);
  int ok1, ok2, ok3;
  ok1 = sj_srv_bt_try_parallel_pred_uncon(&pool, bodies, n, dt, NULL, NULL);
  ok2 = sj_srv_bt_try_parallel_integrate(&pool, bodies, n, dt, 0);
  ok3 = sj_srv_bt_try_parallel_activation(&pool, bodies, n, dt, disable_deact, deact_time);
  sj_srv_bt_pool_shutdown(&pool);
  return (actual >= 2 && ok1 && ok2 && ok3) ? 1 : 0;
}

SJ_SRV_API void sj_srv_ut_set_client_profile_mock(int is_client,
                                                  void **g_netmgr_slot,
                                                  int target_threads)
{
  g_srv_ut_mock_rvas.is_client = is_client;
  g_srv_ut_mock_rvas.g_netmgr  = (uintptr_t)g_netmgr_slot;
  g_srv_rvas = &g_srv_ut_mock_rvas;
  g_srv_base = (g_netmgr_slot != NULL) ? 0u : 0u;
  /* Note: sj_srv_is_pure_client() checks g_srv_base != 0; pass base = (uintptr_t)g_netmgr_slot and g_netmgr = 0 when mocking! */
  if (g_netmgr_slot != NULL) {
    g_srv_base = (uintptr_t)g_netmgr_slot;
    g_srv_ut_mock_rvas.g_netmgr = 0u;
  }
  g_srv_bt_pool_target_threads = target_threads;
}

SJ_SRV_API int sj_srv_ut_bt_is_pool_active_for_profile(void)
{
  SjSrvBtPool *p = sj_srv_bt_get_active_pool();
  int active = (p != NULL && p->inited && p->num_threads >= 2) ? p->num_threads : 0;
  sj_srv_bt_pool_shutdown_global();
  g_srv_bt_pool_target_threads = 0;
  g_srv_base = 0;
  g_srv_rvas = &g_sj_win64_rvas_srv_active;
  return active;
}
#endif /* STARVEJIT_WIN64_SRV_UNIT_TEST */
