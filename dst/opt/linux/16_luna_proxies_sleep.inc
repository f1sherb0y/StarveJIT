/* =========================================================================
** Opt 23 (Core Helpers Declared Early for Opt 20C & Opt 23)
** SSE2 cTagSet::HasTag + 64-bit RakNet::BitStream::WriteBits
** ========================================================================= */

/* RakNet::BitStream, cAnimManager, cEntity registered-tag cache & override offsets */
#define SJ_RAK_BS_LIN_OFF_BITS_USED        0x00u /* uint32_t numberOfBitsUsed (0x2ed420) */
#define SJ_RAK_BS_LIN_OFF_BITS_ALLOC       0x04u /* uint32_t numberOfBitsAllocated */
#define SJ_RAK_BS_LIN_OFF_DATA             0x10u /* uint8_t* data */
#define SJ_ANIMMGR_LIN_OFF_ANIMS_BEGIN     0x0c0u /* cAnimManager::mAnims.begin (0x1ec890) */
#define SJ_ANIMMGR_LIN_OFF_ANIMS_END       0x0c8u /* cAnimManager::mAnims.end */
#define SJ_ANIMMGR_LIN_OFF_BUILDS_BEGIN    0x0d8u /* cAnimManager::mBuilds.begin (0x1ecae0) */
#define SJ_ANIMMGR_LIN_OFF_BUILDS_END      0x0e0u /* cAnimManager::mBuilds.end */
#define SJ_ENT_LIN_OFF_REG_TAG_IDS         0x100u /* uint16_t[8] registered tag IDs (0x1bdd30) */
#define SJ_ENT_LIN_OFF_REG_TAG_VALS        0x110u /* {uint8_t val, uint8_t stamp}[8] (0x1bdd30) */
#define SJ_ENT_LIN_OFF_REG_TAG_STAMPS      0x111u /* first stamp byte (+1 in 2B pair) */
#define SJ_SIM_LIN_OFF_SIM_TICK_REM        0x0bcu /* float sub-tick accumulator after SIM_TICK 0xb8 */
#define SJ_ANIM_LIN_OFF_OVR_MULT_COLOUR    0x0c0u /* uint32_t override mult RGBA (0x1e2c50) */
#define SJ_NETCOMP_LIN_OFF_CLIENT_SYSADDR  0x1c8u /* RakNet::SystemAddress (16B) */

SJ_OPT_API uint8_t sj_tagset_has_tag_u32(const uint32_t *arr, uint32_t n,
                                         uint32_t target)
{
  if (n == 0 || !arr) return 0;

  if (n <= 24u) {
    __m128i vkey = _mm_set1_epi32((int)target);
    uint32_t i = 0;
    for (; i + 4u <= n; i += 4u) {
      __m128i v = _mm_loadu_si128((const __m128i *)(arr + i));
      if (_mm_movemask_epi8(_mm_cmpeq_epi32(v, vkey)) != 0)
        return 1;
    }
    for (; i < n; i++) {
      if (arr[i] == target) return 1;
    }
    return 0;
  }

  /* Branchless CMOV binary search over sorted ascending uint32_t array. */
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

static uint8_t sj_tagset_has_tag_hook(const void *tagset,
                                      const uint32_t *hash_ptr)
{
  const SjDstTagSet *ts = (const SjDstTagSet *)tagset;
  uint32_t n = ts->count;
  if (n == 0) return 0;
  return sj_tagset_has_tag_u32(ts->data, n, *hash_ptr);
}

SJ_OPT_API void sj_bs_write_bits_raw(uint32_t *bits_used, uint8_t *data,
                                     const uint8_t *in, uint32_t num_bits,
                                     uint8_t right_aligned)
{
  uint32_t used = *bits_used;
  uint32_t bit_off = used & 7u;
  uint32_t byte_idx = used >> 3;
  uint32_t full_bytes = num_bits >> 3;
  uint32_t rem_bits = num_bits & 7u;
  uint32_t i = 0;

  if (num_bits == 0) return;

  if (bit_off == 0u) {
    if (full_bytes > 0u) {
      memcpy(data + byte_idx, in, full_bytes);
      byte_idx += full_bytes;
    }
    if (rem_bits > 0u) {
      uint8_t b = in[full_bytes];
      if (right_aligned)
        b = (uint8_t)(b << (8u - rem_bits));
      data[byte_idx] = b;
    }
    *bits_used = used + num_bits;
    return;
  }

  /* Unaligned (bit_off in 1..7): 64-bit bulk shifted writes for >= 8 full bytes. */
  {
    uint32_t inv_off = 8u - bit_off;
    while (i + 8u <= full_bytes) {
      uint64_t raw;
      uint64_t w, out64, out_le;
      memcpy(&raw, in + i, sizeof(raw));
      w = __builtin_bswap64(raw);
      out64 = ((uint64_t)data[byte_idx] << 56) | (w >> bit_off);
      out_le = __builtin_bswap64(out64);
      memcpy(data + byte_idx, &out_le, sizeof(out_le));
      data[byte_idx + 8u] = (uint8_t)(w << inv_off);
      byte_idx += 8u;
      i += 8u;
    }
    for (; i < full_bytes; i++) {
      uint8_t b = in[i];
      data[byte_idx] |= (uint8_t)(b >> bit_off);
      data[byte_idx + 1u] = (uint8_t)(b << inv_off);
      byte_idx++;
    }
    if (rem_bits > 0u) {
      uint8_t b = in[full_bytes];
      if (right_aligned)
        b = (uint8_t)(b << (8u - rem_bits));
      data[byte_idx] |= (uint8_t)(b >> bit_off);
      if (inv_off < rem_bits)
        data[byte_idx + 1u] = (uint8_t)(b << inv_off);
    }
  }
  *bits_used = used + num_bits;
}

static void sj_bs_write_bits_hook(void *bs, const uint8_t *in,
                                  uint32_t num_bits, uint8_t right_aligned)
{
  typedef void (*bs_realloc_fn)(void *bs, uint32_t add_bits);
  uint32_t used = SJ_ABI_RD(uint32_t, bs, SJ_RAK_BS_LIN_OFF_BITS_USED);
  uint32_t alloc = SJ_ABI_RD(uint32_t, bs, SJ_RAK_BS_LIN_OFF_BITS_ALLOC);
  uint8_t *data;

  if (num_bits == 0u) return;
  if ((uint64_t)used + (uint64_t)num_bits > (uint64_t)alloc) {
    ((bs_realloc_fn)(g_opt_pie + DST_OFF_BS_ADD_BITS_REALLOC))(bs, num_bits);
    used = SJ_ABI_RD(uint32_t, bs, SJ_RAK_BS_LIN_OFF_BITS_USED);
    alloc = SJ_ABI_RD(uint32_t, bs, SJ_RAK_BS_LIN_OFF_BITS_ALLOC);
    if ((uint64_t)used + (uint64_t)num_bits > (uint64_t)alloc)
      return;
  }
  data = (uint8_t *)sj_abi_rd_ptr(bs, SJ_RAK_BS_LIN_OFF_DATA);
  sj_bs_write_bits_raw(SJ_ABI_PTR(uint32_t, bs, SJ_RAK_BS_LIN_OFF_BITS_USED),
                       data, in, num_bits, right_aligned);
}

static int install_opt_tag_bitstream(void)
{
  /* 0x345fb0: endbr64; mov eax, [rdi+0x40]; xor r8d, r8d; test eax, eax; jne */
  static const uint8_t p_hastag[14] = {
    0xf3,0x0f,0x1e,0xfa, 0x8b,0x47,0x40, 0x45,0x31,0xc0, 0x85,0xc0, 0x75,0x0a
  };
  /* 0x2ed420: endbr64; push r13; mov r13d, ecx; push r12; mov r12, rsi */
  static const uint8_t p_wbits[14] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x55, 0x41,0x89,0xcd, 0x41,0x54, 0x49,0x89,0xf4
  };
  int ok = 0;

  if (opt_install_dropin(DST_OFF_TAGSET_HAS_TAG, p_hastag, sizeof(p_hastag),
                         (void *)sj_tagset_has_tag_hook, "tagset_has_tag"))
    ok = 1;
  if (opt_install_dropin(DST_OFF_BS_WRITE_BITS, p_wbits, sizeof(p_wbits),
                         (void *)sj_bs_write_bits_hook, "bs_write_bits"))
    ok = 1;
  return ok;
}

/* =========================================================================
** Opt 64B: EntityProxy::HasAnyTag (0x1af8c0) & HasAllTags (0x1afa60)
**          Zero-Lua-API TValue + GCstr* Tag-Hash Cache + SSE2 Scan
** ========================================================================= */

#ifndef STARVEJIT_OPT_UNIT_TEST
typedef int (*ent_multitag_fn)(void *proxy, lua_State *L);
static ent_multitag_fn g_orig_ent_has_any_tag = NULL;
static ent_multitag_fn g_orig_ent_has_all_tags = NULL;

static inline uint8_t *sj_resolve_entity_proxy_gen(SjEntityProxy *ep)
{
  uint8_t *ent = (uint8_t *)ep->ent;
  const void *sim = ep->sim;
  if (sim && SJ_ABI_RD(uint32_t, sim, SJ_SIM_OFF_SIM_STEP) > ep->sim_step) {
    uint32_t cur_gen = SJ_ABI_RD(uint32_t, sim, SJ_SIM_OFF_SIM_STEP);
    if (!ent || SJ_ABI_RD(uint32_t, ent, SJ_ENT_OFF_GUID) != ep->guid) {
      ep->ent = NULL;
      ep->sim_step = cur_gen;
      return NULL;
    }
    ep->sim_step = cur_gen;
  }
  return ent;
}

static inline int sj_ent_multitag_common(void *proxy, lua_State *L,
                                         int require_all,
                                         ent_multitag_fn orig_fn)
{
  SjEntityProxy *ep = (SjEntityProxy *)proxy;
  uint8_t *ent;
  const SjDstTagSet *ts;
  const TValue *base;
  int top, i;
  uint32_t n_tags;
  const uint32_t *arr;
  uint32_t qbuf[16];
  int res;

  if (!g_opt_multitag_fast || !ep || !L)
    return orig_fn(proxy, L);

  ent = sj_resolve_entity_proxy_gen(ep);
  if (!ent) {
    res = 0;
    goto push_res;
  }

  base = L->base;
  top = (int)(L->top - base);
  if (top <= 0) {
    res = 0; /* Both HasAnyTag() and HasAllTags() return false on 0 args (0x1afbd2). */
    goto push_res;
  }
  if (top > 16)
    return orig_fn(proxy, L);

  ts = SJ_ABI_CPTR(SjDstTagSet, ent, SJ_ENT_OFF_TAGSET);
  n_tags = ts->count;
  if (n_tags == 0u) {
    for (i = 0; i < top; i++) {
      if (!tvisstr(&base[i]) && !tvisnumber(&base[i]))
        return orig_fn(proxy, L);
    }
    res = 0;
    goto push_res;
  }
  arr = ts->data;

  for (i = 0; i < top; i++) {
    uint32_t h;
    if (tvisstr(&base[i])) {
      const GCstr *gs = strV(&base[i]);
      if (!sj_fe_str_hash_lookup(g_fe_str_hash_cache, gs, gs->hash, gs->len, &h)) {
        h = sj_string_hash_fast_len(strdata(gs), (size_t)gs->len);
        sj_fe_str_hash_store(g_fe_str_hash_cache, gs, gs->hash, gs->len, h);
      }
    } else if (tvisnumber(&base[i])) {
      h = (uint32_t)(int64_t)numberVnum(&base[i]);
    } else {
      return orig_fn(proxy, L);
    }
    qbuf[i] = h;
  }

  res = sj_tagset_match_multi(arr, arr + n_tags, qbuf, (size_t)top, require_all);

push_res:
  if (L->top < tvref(L->maxstack)) {
    setboolV(L->top, res ? 1 : 0);
    L->top++;
  } else {
    lua_pushboolean(L, res ? 1 : 0);
  }
  return 1;
}

static int sj_ent_has_any_tag_hook(void *proxy, lua_State *L)
{
  return sj_ent_multitag_common(proxy, L, 0, g_orig_ent_has_any_tag);
}

static int sj_ent_has_all_tags_hook(void *proxy, lua_State *L)
{
  return sj_ent_multitag_common(proxy, L, 1, g_orig_ent_has_all_tags);
}

static int install_opt_multitag_fast(void)
{
  /* 0x1af8c0 & 0x1afa60: endbr64; push r15 (2B); push r14 (2B); push r13 (2B) -> 6B stolen */
  static const uint8_t p_mtag[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x49,0x89,0xfc,0x55
  };
  void *o_any = NULL, *o_all = NULL;
  int mask = 0;

  if (opt_install_callorig(DST_OFF_ENT_HAS_ANY_TAG, p_mtag, 6,
                           (void *)sj_ent_has_any_tag_hook, &o_any,
                           "ent_has_any_tag_64b")) {
    g_orig_ent_has_any_tag = (ent_multitag_fn)o_any;
    mask |= 1;
  }
  if (opt_install_callorig(DST_OFF_ENT_HAS_ALL_TAGS, p_mtag, 6,
                           (void *)sj_ent_has_all_tags_hook, &o_all,
                           "ent_has_all_tags_64b")) {
    g_orig_ent_has_all_tags = (ent_multitag_fn)o_all;
    mask |= 2;
  }
  return mask;
}
#else
static int install_opt_multitag_fast(void) { return 0; }
#endif

/* =========================================================================
** Opt 65A: Self-Verifying O(1) cAnimManager::FindBuild & FindAnim Cache
**          (0x1e8eb0 & 0x1e8c80) — Zero Stale-Pointer Risk
** ========================================================================= */

#ifndef STARVEJIT_OPT_UNIT_TEST
#if SJ_DST_CONTRACT_ANIM_FIND_HAS_LOG_FLAG
typedef void *(*anim_find_build_fn)(void *mgr, const uint32_t *build_hs, uint8_t log_on_miss);
typedef void *(*anim_find_anim_fn)(void *mgr, const uint32_t *bank_hs,
                                   const uint32_t *anim_hs, uint32_t facing,
                                   uint8_t log_on_miss);
#else
typedef void *(*anim_find_build_fn)(void *mgr, const uint32_t *build_hs);
typedef void *(*anim_find_anim_fn)(void *mgr, const uint32_t *bank_hs,
                                   const uint32_t *anim_hs, uint32_t facing);
#endif

static anim_find_build_fn g_orig_anim_find_build = NULL;
static anim_find_anim_fn  g_orig_anim_find_anim  = NULL;
static SjBuildIdxCache    g_anim_build_idx_cache;
static SjAnimIdxCache     g_anim_anim_idx_cache;

#if SJ_DST_CONTRACT_ANIM_FIND_HAS_LOG_FLAG
static void *sj_anim_find_build_hook(void *mgr, const uint32_t *build_hs, uint8_t log_on_miss)
#else
static void *sj_anim_find_build_hook(void *mgr, const uint32_t *build_hs)
#endif
{
  if (g_opt_anim_lookup_cache && mgr && build_hs) {
    const uint8_t *beg = (const uint8_t *)sj_abi_rd_ptr(mgr, SJ_ANIMMGR_LIN_OFF_BUILDS_BEGIN);
    const uint8_t *end = (const uint8_t *)sj_abi_rd_ptr(mgr, SJ_ANIMMGR_LIN_OFF_BUILDS_END);
    int found = 0;
    void *res = sj_anim_find_build_lookup(beg, end, *build_hs,
                                          &g_anim_build_idx_cache, &found);
    if (found)
      return res;
  }
#if SJ_DST_CONTRACT_ANIM_FIND_HAS_LOG_FLAG
  return g_orig_anim_find_build(mgr, build_hs, log_on_miss);
#else
  return g_orig_anim_find_build(mgr, build_hs);
#endif
}

#if SJ_DST_CONTRACT_ANIM_FIND_HAS_LOG_FLAG
static void *sj_anim_find_anim_hook(void *mgr, const uint32_t *bank_hs,
                                    const uint32_t *anim_hs, uint32_t facing,
                                    uint8_t log_on_miss)
#else
static void *sj_anim_find_anim_hook(void *mgr, const uint32_t *bank_hs,
                                    const uint32_t *anim_hs, uint32_t facing)
#endif
{
  if (g_opt_anim_lookup_cache && mgr && bank_hs && anim_hs && facing <= 8u) {
    const uint8_t *beg = (const uint8_t *)sj_abi_rd_ptr(mgr, SJ_ANIMMGR_LIN_OFF_ANIMS_BEGIN);
    const uint8_t *end = (const uint8_t *)sj_abi_rd_ptr(mgr, SJ_ANIMMGR_LIN_OFF_ANIMS_END);
    int found = 0;
    void *res = sj_anim_find_anim_lookup(beg, end, *bank_hs, *anim_hs, facing,
                                         &g_anim_anim_idx_cache, &found);
    if (found)
      return res;
  }
#if SJ_DST_CONTRACT_ANIM_FIND_HAS_LOG_FLAG
  return g_orig_anim_find_anim(mgr, bank_hs, anim_hs, facing, log_on_miss);
#else
  return g_orig_anim_find_anim(mgr, bank_hs, anim_hs, facing);
#endif
}

static int install_opt_anim_lookup_cache(void)
{
#if SJ_DST_CONTRACT_ANIM_FIND_HAS_LOG_FLAG
  /* 0x1ecae0: endbr64; mov r9, [rdi+0xe0] (7B) -> 7B stolen after endbr64 */
  static const uint8_t p_fb[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x4c,0x8b,0x8f,0xe0,0x00,0x00,0x00, 0x48,0x8b,0x8f,0xd8,0x00
  };
  /* 0x1ec890: endbr64; push rbp (1B); push rbx (1B); sub rsp,0x18 (4B) -> 6B stolen */
  static const uint8_t p_fa[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x55,0x53,0x48,0x83,0xec,0x18, 0x4c,0x8b,0x97,0xc8,0x00,0x00
  };
#else
  /* 0x1e8eb0: endbr64; mov r8, [rdi+0xe0] (7B) -> 7B stolen after endbr64 */
  static const uint8_t p_fb[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x4c,0x8b,0x87,0xe0,0x00,0x00,0x00, 0x48,0x8b,0x97,0xd8,0x00
  };
  /* 0x1e8c80: endbr64; push r12 (2B); push rbp (1B); mov rbp, rdx (3B) -> 6B stolen */
  static const uint8_t p_fa[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x54,0x55,0x48,0x89,0xd5, 0x48,0xba,0xcd,0xcc,0xcc,0xcc
  };
#endif
  void *o_fb = NULL, *o_fa = NULL;
  int mask = 0;

  if (opt_install_callorig(DST_OFF_ANIM_FIND_BUILD, p_fb, 7,
                           (void *)sj_anim_find_build_hook, &o_fb,
                           "anim_find_build_65a")) {
    g_orig_anim_find_build = (anim_find_build_fn)o_fb;
    mask |= 1;
  }
  if (opt_install_callorig(DST_OFF_ANIM_FIND_ANIM, p_fa, 6,
                           (void *)sj_anim_find_anim_hook, &o_fa,
                           "anim_find_anim_65a")) {
    g_orig_anim_find_anim = (anim_find_anim_fn)o_fa;
    mask |= 2;
  }
  return mask;
}
#else
static int install_opt_anim_lookup_cache(void) { return 0; }
#endif

/* =========================================================================
** Opt 65B: Zero-Lua-API PhysicsProxy::SetCollisionMask (0x12ef50)
**          Varargs TValue stack OR-loop -> direct 0x129340(comp, int16_t mask)
** ========================================================================= */

#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_DIRECT_CFUNC)
typedef int (*phys_setmask_lua_fn)(void *proxy, lua_State *L);
static phys_setmask_lua_fn g_orig_phys_setmask = NULL;

static int sj_phys_setmask_hook(void *proxy, lua_State *L)
{
  typedef void (*phys_setmask_c_fn)(void *comp, int16_t mask);
  uint8_t *comp;
  const TValue *base;
  int top, i;
  uint32_t mask = 0u;

  if (!g_opt_phys_setmask_fast || !proxy || !L)
    return g_orig_phys_setmask(proxy, L);

  comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp)
    return g_orig_phys_setmask(proxy, L);

  base = L->base;
  top = (int)(L->top - base);
  for (i = 0; i < top; i++) {
    if (!tvisnumber(&base[i]))
      return g_orig_phys_setmask(proxy, L);
    mask |= (uint32_t)(int64_t)numberVnum(&base[i]);
  }
  ((phys_setmask_c_fn)(g_opt_pie + DST_OFF_PHYS_SETMASK_FN))(comp, (int16_t)mask);
  return 0;
}

static int install_opt_phys_setmask_fast(void)
{
  /* 0x12ef50: endbr64; push r14 (2B); push r13 (2B); mov r13, rdi (3B) -> 7B stolen */
  static const uint8_t p_sm[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x56,0x41,0x55,0x49,0x89,0xfd, 0x41,0x54,0x55,0x53,0x48
  };
  void *o_sm = NULL;
  if (opt_install_callorig(DST_OFF_PHYS_SETMASK_M, p_sm, 7,
                           (void *)sj_phys_setmask_hook, &o_sm,
                           "phys_setmask_65b")) {
    g_orig_phys_setmask = (phys_setmask_lua_fn)o_sm;
    return 1;
  }
  return 0;
}
#else
static int install_opt_phys_setmask_fast(void) { return 0; }
#endif

/* =========================================================================
** Opt 65C: Fast SimProxy::FindEntities_Registered (0x1ce4d0)
**          Persistent Klei-allocated std::vector<cEntity*> (0 malloc/free),
**          zero-Lua-API TValue args, stock 0x1bdd30 query, direct Ents gather.
** ========================================================================= */

/* The engine's registered-tag lookup probes eight uint16 IDs in slot
** order. On a hit it refreshes an 8-bit minute stamp, even for a negative
** answer. Only skip the stock search if every candidate already has that
** exact negative result AND the refresh would be a no-op. No pointers,
** positions, membership or tag state survive the call. */
SJ_OPT_API int sj_registered_query_empty(const SjSpatialCell *begin,
                                         const SjSpatialCell *end,
                                         float cs, const float pos[3], float r,
                                         uint16_t id, uint8_t stamp)
{
  float x0, x1, z0, z1, r2;
  int32_t minx, maxx, minz, maxz;
  const SjSpatialCell *cell;
  __m128i key;

  if (!begin || begin >= end || !(cs > 0 && isfinite(cs)) ||
      !(r >= 0 && r < 1e20f) || !isfinite(pos[1]) || id >= 0x7fffu)
    return 0;
  x0 = (pos[0] - r) / cs;
  x1 = (pos[0] + r) / cs;
  z0 = (pos[2] - r) / cs;
  z1 = (pos[2] + r) / cs;
  if (!(x0 >= -8388608.0f && x1 < 8388608.0f &&
        z0 >= -8388608.0f && z1 < 8388608.0f))
    return 0;
  minx = (int32_t)floorf(x0);
  maxx = (int32_t)floorf(x1);
  minz = (int32_t)floorf(z0);
  maxz = (int32_t)floorf(z1);
  r2 = r * r;
  key = _mm_set1_epi16((int16_t)(id | 0x8000u));

  /* A rectangle is a superset of the stock circle/box test. Extra cells
  ** can only cause a conservative fallback. Visit populated columns only. */
  cell = sj_spatial_lower_bound(begin, end, minx, minz);
  while (cell < end && cell->cx <= maxx) {
    void *const *it;
    if (cell->cz < minz) {
      cell = sj_spatial_lower_bound(cell + 1, end, cell->cx, minz);
      continue;
    }
    if (cell->cz > maxz) {
      cell = sj_spatial_lower_bound(cell + 1, end, cell->cx + 1, minz);
      continue;
    }
    for (it = cell->begin; it < cell->end; ++it) {
      const uint8_t *e = (const uint8_t *)*it;
      __m128i ids = _mm_loadu_si128(SJ_ABI_CPTR(__m128i, e, SJ_ENT_LIN_OFF_REG_TAG_IDS));
      unsigned hits = (unsigned)_mm_movemask_epi8(_mm_cmpeq_epi16(ids, key));
      if (hits) {
        unsigned off = (unsigned)__builtin_ctz(hits);
        if (!SJ_ABI_RD(uint8_t, e, SJ_ENT_LIN_OFF_REG_TAG_VALS + off) &&
            SJ_ABI_RD(uint8_t, e, SJ_ENT_LIN_OFF_REG_TAG_STAMPS + off) == stamp)
          continue;
      }
      if (!SJ_ABI_RD(uint8_t, e, SJ_ENT_OFF_RETIRED)) {
        float dx = pos[0] - SJ_ABI_RD(float, e, SJ_ENT_OFF_CACHED_POS_X);
        float dy = pos[1] - SJ_ABI_RD(float, e, SJ_ENT_OFF_CACHED_POS_Y);
        float dz = pos[2] - SJ_ABI_RD(float, e, SJ_ENT_OFF_CACHED_POS_Z);
        if (!(dx * dx + dy * dy + dz * dz > r2)) return 0;
      }
    }
    ++cell;
  }
  return 1;
}

#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_DIRECT_CFUNC)
typedef int (*sim_find_ents_reg_fn)(void *sim_proxy, lua_State *L);
static sim_find_ents_reg_fn g_orig_sim_find_ents_reg = NULL;

typedef struct SjStdEntVec {
  void **beg;
  void **end;
  void **cap;
} SjStdEntVec;

static SjStdEntVec g_fer_vec = { NULL, NULL, NULL };
static int         g_fer_in_use = 0;

static int sj_sim_find_ents_reg_hook(void *sim_proxy, lua_State *L)
{
  typedef void *(*op_new_fn)(size_t n);
  typedef void (*op_del_fn)(void *p);
  typedef void (*em_find_reg_fn)(void *em, const float *pos3, uint32_t reg_id,
                                 SjStdEntVec *out_vec, float radius);
  uint8_t *sim, *em;
  const TValue *base;
  int top;
  float pos[3], r;
  uint16_t reg_id;
  SjStdEntVec local_vec;
  SjStdEntVec *vec;
  int use_persist = 0;
  size_t total;

  if (!g_opt_findents_reg_fast || !sim_proxy || !L)
    return g_orig_sim_find_ents_reg(sim_proxy, L);

  sim = (uint8_t *)sj_abi_rd_ptr(sim_proxy, SJ_SIM_PROXY_LIN_OFF_SIM);
  if (!sim)
    return g_orig_sim_find_ents_reg(sim_proxy, L);
  em = (uint8_t *)sj_abi_rd_ptr(sim, SJ_SIM_OFF_ENTITY_MGR);
  if (!em)
    return g_orig_sim_find_ents_reg(sim_proxy, L);

  base = L->base;
  top = (int)(L->top - base);
  if (top < 5 ||
      !tvisnumber(&base[0]) || !tvisnumber(&base[1]) ||
      !tvisnumber(&base[2]) || !tvisnumber(&base[3]) ||
      !tvisnumber(&base[4]))
    return g_orig_sim_find_ents_reg(sim_proxy, L);

  if (!sj_fe_ensure_ents_ref(L))
    return g_orig_sim_find_ents_reg(sim_proxy, L);

  base = L->base;  /* Registry setup may have relocated the stack. */
  pos[0] = (float)numberVnum(&base[0]);
  pos[1] = (float)numberVnum(&base[1]);
  pos[2] = (float)numberVnum(&base[2]);
  r      = (float)numberVnum(&base[3]);
  reg_id = sj_find_ent_reg_id_from_double(numberVnum(&base[4]));

  if (reg_id < *(const uint16_t *)(g_opt_pie + DST_OFF_FIND_TAG_REG_COUNT)) {
    const uint8_t *sh = (const uint8_t *)sj_abi_rd_ptr(em, SJ_EM_OFF_SPATIAL_HASH);
    const uint8_t *clock = (const uint8_t *)sj_abi_rd_ptr(em, SJ_EM_OFF_SIM);
    if (sh && clock) {
      float seconds = (float)SJ_ABI_RD(uint32_t, clock, SJ_SIM_OFF_SIM_TICK) * SJ_FU_TICK_DT
                      + SJ_ABI_RD(float, clock, SJ_SIM_LIN_OFF_SIM_TICK_REM);
      int minute = _mm_cvttss_si32(_mm_set_ss(seconds)) / 60;
      if (sj_registered_query_empty((const SjSpatialCell *)sj_abi_rd_ptr(sh, SJ_SH_OFF_CELLS_BEGIN),
                                    (const SjSpatialCell *)sj_abi_rd_ptr(sh, SJ_SH_OFF_CELLS_END),
                                    SJ_ABI_RD(float, sh, SJ_SH_OFF_CELL_SIZE), pos, r,
                                    reg_id, (uint8_t)minute)) {
        lua_createtable(L, 0, 0);
        return 1;
      }
    }
  }

  if (!g_fer_in_use) {
    g_fer_in_use = 1;
    use_persist = 1;
    if (!g_fer_vec.beg) {
      void **mem = (void **)((op_new_fn)(g_opt_pie + DST_OFF_OP_NEW))(64u * sizeof(void *));
      if (mem) {
        g_fer_vec.beg = mem;
        g_fer_vec.end = mem;
        g_fer_vec.cap = mem + 64u;
      }
    } else {
      g_fer_vec.end = g_fer_vec.beg;
    }
    vec = &g_fer_vec;
  } else {
    local_vec.beg = local_vec.end = local_vec.cap = NULL;
    vec = &local_vec;
  }

  ((em_find_reg_fn)(g_opt_pie + DST_OFF_EM_FIND_ENTS_REG_FN))(
      em, pos, (uint32_t)reg_id, vec, r);

  total = (vec->beg && vec->end >= vec->beg) ? (size_t)(vec->end - vec->beg) : 0u;
  if (total == 0u) {
    if (use_persist) {
      g_fer_vec.end = g_fer_vec.beg;
      g_fer_in_use = 0;
    } else if (local_vec.beg) {
      ((op_del_fn)(g_opt_pie + DST_OFF_OP_DELETE))(local_vec.beg);
    }
    lua_createtable(L, 0, 0);
    return 1;
  }

  if (total == 1u) {
    uint32_t guid = SJ_ABI_RD(uint32_t, vec->beg[0], SJ_ENT_OFF_GUID);
    if (use_persist) {
      g_fer_vec.end = g_fer_vec.beg;
      g_fer_in_use = 0;
    } else if (local_vec.beg) {
      ((op_del_fn)(g_opt_pie + DST_OFF_OP_DELETE))(local_vec.beg);
    }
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

  {
    uint32_t stack_guids[256];
    uint32_t *guids = stack_guids;
    size_t i;
    int ents_idx;
    if (total > 256u)
      guids = (uint32_t *)malloc(total * sizeof(uint32_t));
    if (guids) {
      for (i = 0u; i < total; i++)
        guids[i] = SJ_ABI_RD(uint32_t, vec->beg[i], SJ_ENT_OFF_GUID);
    }
    if (use_persist) {
      g_fer_vec.end = g_fer_vec.beg;
      g_fer_in_use = 0;
    } else if (local_vec.beg) {
      ((op_del_fn)(g_opt_pie + DST_OFF_OP_DELETE))(local_vec.beg);
    }

    if (!guids)
      return g_orig_sim_find_ents_reg(sim_proxy, L);

    lua_rawgeti(L, LUA_REGISTRYINDEX, g_fe_ents_ref);
    ents_idx = lua_gettop(L);
#ifdef STARVEJIT_HAS_TABLE_HELPERS
    if (total <= (size_t)INT32_MAX) {
      starvejit_table_gather_ints(L, ents_idx, guids, (int)total);
      if (guids != stack_guids) free(guids);
      lua_remove(L, ents_idx);
      return 1;
    }
#endif
    lua_createtable(L, (total > (size_t)INT32_MAX) ? INT32_MAX : (int)total, 0);
    for (i = 0u; i < total; i++) {
      uint32_t guid = guids[i];
      if (guid <= (uint32_t)INT32_MAX) {
        lua_rawgeti(L, ents_idx, (int)guid);
      } else {
        lua_pushnumber(L, (lua_Number)guid);
        lua_rawget(L, ents_idx);
      }
      lua_rawseti(L, -2, (int)(i + 1u));
    }
    if (guids != stack_guids) free(guids);
    lua_remove(L, ents_idx);
    return 1;
  }
}

static int install_opt_findents_reg_fast(void)
{
  /* 0x1ce4d0: endbr64; push r13 (2B); push r12 (2B); push rbp (1B); mov rbp, rsi (3B) -> 8B stolen */
  static const uint8_t p_fer[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x55,0x41,0x54,0x55,0x48,0x89,0xf5, 0x53,0x48,0x89,0xfb
  };
  void *o_fer = NULL;
  if (opt_install_callorig(DST_OFF_SIM_FIND_ENTS_REG_M, p_fer, 8,
                           (void *)sj_sim_find_ents_reg_hook, &o_fer,
                           "sim_find_ents_reg_65c")) {
    g_orig_sim_find_ents_reg = (sim_find_ents_reg_fn)o_fer;
    return 1;
  }
  return 0;
}
#else
static int install_opt_findents_reg_fast(void) { return 0; }
#endif

/* =========================================================================
** Opt 65D: Zero-Lua-API PathfinderProxy::IsClear (0x0aaca0)
**          Direct TValue coord & plain option-table parse -> 0x1398e0 + 0x13afd0
** ========================================================================= */

static inline int sj_pf_parse_flags_tab_linux(const GCtab *ot, uint8_t flags[6],
                                              uint32_t (*hash_fn)(const GCstr *))
{
  uint32_t i;
  if (!ot || tabref(ot->metatable) != NULL)
    return 0;
#if defined(STARVEJIT) && LJ_GC64
  if (sj_tab_is_shaped(ot)) {
    const SJShape *sh = sj_tab_shape(ot);
    const TValue *slots = tvref(ot->array);
    uint32_t nk = (uint32_t)sh->nkeys;
    for (i = 0u; i < nk; i++) {
      uint32_t h;
      int slot;
      if (tvisnil(&slots[i]))
        continue;
      h = hash_fn(sh->keys[i]);
      slot = sj_pathfinder_opt_hash_to_slot(h);
      if (slot >= 0) {
        if (!tvisbool(&slots[i]))
          return 0;
        flags[slot] = boolV(&slots[i]) ? 1u : 0u;
      }
    }
    return 1;
  }
#endif
  if (ot->asize > 0u || ot->hmask > 31u)
    return 0;
  {
    const Node *nd = noderef(ot->node);
    uint32_t hm = ot->hmask;
    for (i = 0u; i <= hm; i++) {
      uint32_t h;
      int slot;
      if (tvisnil(&nd[i].val))
        continue;
      if (!tvisstr(&nd[i].key))
        return 0;
      h = hash_fn(strV(&nd[i].key));
      slot = sj_pathfinder_opt_hash_to_slot(h);
      if (slot >= 0) {
        if (!tvisbool(&nd[i].val))
          return 0;
        flags[slot] = boolV(&nd[i].val) ? 1u : 0u;
      }
    }
  }
  return 1;
}

#ifdef STARVEJIT_OPT_UNIT_TEST
static uint32_t sj_ut_gcstr_hash_linux(const GCstr *s)
{
  return sj_string_hash_fast(strdata(s));
}

SJ_OPT_API int sj_opt_ut_pf_parse_flags_tab(const GCtab *ot, uint8_t flags[6])
{
  return sj_pf_parse_flags_tab_linux(ot, flags, sj_ut_gcstr_hash_linux);
}
#endif

#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_DIRECT_CFUNC)
typedef int (*pf_isclear_lua_fn)(void *pf_proxy, lua_State *L);
static pf_isclear_lua_fn g_orig_pf_isclear = NULL;

typedef struct SjPfTile {
  uint32_t mode;
  int32_t  tx;
  int32_t  ty;
} SjPfTile;

static int sj_pf_isclear_hook(void *pf_proxy, lua_State *L)
{
  typedef void (*pf_pos_to_tile_fn)(void *pf, const float *pos3, int32_t *out_xy);
  typedef uint8_t (*pf_isclear_c_fn)(void *pf, const SjPfTile *t1,
                                     const SjPfTile *t2, const uint8_t *flags6);
  void *pf;
  const TValue *base;
  int top;
  uint8_t flags[6];
  float p1[3], p2[3];
  SjPfTile t1, t2;
  uint8_t res;

  if (!g_opt_pf_isclear_fast || !pf_proxy || !L)
    return g_orig_pf_isclear(pf_proxy, L);

  pf = ((const SjComponentProxy *)pf_proxy)->comp;
  if (!pf)
    return g_orig_pf_isclear(pf_proxy, L);

  base = L->base;
  top = (int)(L->top - base);
  if (top < 6 ||
      !tvisnumber(&base[0]) || !tvisnumber(&base[1]) || !tvisnumber(&base[2]) ||
      !tvisnumber(&base[3]) || !tvisnumber(&base[4]) || !tvisnumber(&base[5]))
    return g_orig_pf_isclear(pf_proxy, L);

  memset(flags, 0, sizeof(flags));
  if (top >= 7 && !tvisnil(&base[6])) {
    if (!tvistab(&base[6]) ||
        !sj_pf_parse_flags_tab_linux(tabV(&base[6]), flags, sj_fe_resolve_gcstr_tag))
      return g_orig_pf_isclear(pf_proxy, L);
  }

  p1[0] = (float)numberVnum(&base[0]);
  p1[1] = (float)numberVnum(&base[1]);
  p1[2] = (float)numberVnum(&base[2]);
  p2[0] = (float)numberVnum(&base[3]);
  p2[1] = (float)numberVnum(&base[4]);
  p2[2] = (float)numberVnum(&base[5]);

  t1.mode = 2u; t1.tx = 0; t1.ty = 0;
  t2.mode = 2u; t2.tx = 0; t2.ty = 0;
  ((pf_pos_to_tile_fn)(g_opt_pie + DST_OFF_PF_POS_TO_TILE_FN))(pf, p1, &t1.tx);
  ((pf_pos_to_tile_fn)(g_opt_pie + DST_OFF_PF_POS_TO_TILE_FN))(pf, p2, &t2.tx);
  res = ((pf_isclear_c_fn)(g_opt_pie + DST_OFF_PF_ISCLEAR_FN))(pf, &t1, &t2, flags);

  if (L->top < tvref(L->maxstack)) {
    setboolV(L->top, res ? 1 : 0);
    L->top++;
  } else {
    lua_pushboolean(L, res ? 1 : 0);
  }
  return 1;
}

static int install_opt_pf_isclear_fast(void)
{
  /* 0x0aaca0: endbr64; push r14 (2B); push r13 (2B); push r12 (2B) -> 6B stolen */
  static const uint8_t p_pf[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x56,0x41,0x55,0x41,0x54, 0x55,0x48,0x89,0xf5,0xbe,0x01
  };
  void *o_pf = NULL;
  if (opt_install_callorig(DST_OFF_PF_ISCLEAR_M, p_pf, 6,
                           (void *)sj_pf_isclear_hook, &o_pf,
                           "pf_isclear_65d")) {
    g_orig_pf_isclear = (pf_isclear_lua_fn)o_pf;
    return 1;
  }
  return 0;
}
#else
static int install_opt_pf_isclear_fast(void) { return 0; }
#endif

/* =========================================================================
** Opt 66B + Opt 67C: Zero-Lua-API Hot Luna Thunks (7 -> 33 C++ proxy & net_* classes)
**          Replaces luaL_checkudata + lua_objlen + lua_remove + lua_touserdata
**          with live registry-verified GCudata check + register arg shift!
** ========================================================================= */

#if defined(STARVEJIT_OPT_UNIT_TEST) || defined(STARVEJIT_HAS_DIRECT_CFUNC)
typedef int (*luna_thunk_fn)(lua_State *L);
typedef int (*luna_method_fn)(void *this_ptr, lua_State *L);

typedef struct SjLunaThunkSlot {
  const char   *label;
  uintptr_t     thunk_rva;
  uintptr_t     cn_rva;
  luna_thunk_fn orig_fn;
  global_State *g;
  const GCstr  *cn_str;
  int           cn_ref;
  const GCtab  *cached_reg_tab;
  const Node   *cached_reg_node;
  uint32_t      cached_reg_hmask;
  uint32_t      cached_node_idx;
  const GCtab  *cached_mt;
} SjLunaThunkSlot;

static inline int sj_luna_mt_matches(lua_State *L, SjLunaThunkSlot *sl,
                                     const GCtab *mt)
{
  const TValue *reg_tv;
  const GCtab *reg_tab;
  const Node *reg_node;
  cTValue *mt_tv;
  if (!mt || !sl->cn_str) return 0;
  reg_tv = registry(L);
  if (!tvistab(reg_tv)) return 0;
  reg_tab = tabV(reg_tv);
  reg_node = noderef(reg_tab->node);
  /* Opt 70D + Opt 75D-1 (P0-2 UAF-safe): Validate reg_tab, reg_node base,
     hmask, and cached_node_idx BEFORE ever indexing reg_node[idx] or reading
     cn->key / cn->val (prevents UAF on lj_tab_resize even with equal hmask). */
  if (g_opt_luna_thunk_v2 && sl->cached_reg_node != NULL) {
    uint32_t hmask = reg_tab->hmask;
    uint32_t idx = sl->cached_node_idx;
    if (__builtin_expect(sl->cached_reg_tab == reg_tab &&
                         sl->cached_reg_node == reg_node &&
                         sl->cached_reg_hmask == hmask &&
                         idx <= hmask, 1)) {
      const Node *cn = &reg_node[idx];
      if (g_opt_opt75d_r34) {
        uint64_t exp_key = ((uint64_t)LJ_TSTR << 47) | (uint64_t)(uintptr_t)sl->cn_str;
        uint64_t exp_val = ((uint64_t)LJ_TTAB << 47) | (uint64_t)(uintptr_t)mt;
        if (__builtin_expect(sl->cached_mt == mt &&
                             cn->key.u64 == exp_key &&
                             cn->val.u64 == exp_val, 1))
          return 1;
      } else if (__builtin_expect(
              sj_luna_cached_mt_valid_r27(
                  reg_tab, sl->cached_reg_tab,
                  hmask, sl->cached_reg_hmask,
                  cn,
                  tvisstr(&cn->key) ? (const void *)strV(&cn->key) : NULL,
                  sl->cn_str,
                  tvistab(&cn->val) ? 1 : 0,
                  tvistab(&cn->val) ? (const void *)tabV(&cn->val) : NULL,
                  mt), 1)) {
        return 1;
      }
    }
  }
  if (g_opt_luna_thunk_v2) {
    const Node *n = hashstr(reg_tab, sl->cn_str);
    uint64_t ktv = ((uint64_t)LJ_TSTR << 47) | (uint64_t)(uintptr_t)sl->cn_str;
    do {
      if (n->key.u64 == ktv) {
        if (tvistab(&n->val)) {
          const GCtab *found_mt = tabV(&n->val);
          uint32_t nidx = (uint32_t)(n - reg_node);
          if (n >= reg_node && nidx <= reg_tab->hmask) {
            sl->cached_reg_tab = reg_tab;
            sl->cached_reg_node = reg_node;
            sl->cached_reg_hmask = reg_tab->hmask;
            sl->cached_node_idx = nidx;
            sl->cached_mt = found_mt;
          } else {
            sl->cached_reg_node = NULL;
          }
          return (found_mt == mt) ? 1 : 0;
        }
        return 0;
      }
    } while ((n = nextnode(n)));
    return 0;
  }
  mt_tv = sj_lj_tab_getstr_fast(reg_tab, sl->cn_str);
  return (mt_tv && tvistab(mt_tv) && tabV(mt_tv) == mt) ? 1 : 0;
}
#endif /* STARVEJIT_OPT_UNIT_TEST || STARVEJIT_HAS_DIRECT_CFUNC */

#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_DIRECT_CFUNC)

#define SJ_LUNA_THUNK_BASE_COUNT 7
#define SJ_LUNA_THUNK_COUNT      33
#define SJ_LUNA_TAG_CACHE_SIZE   256u
#define SJ_LUNA_TAG_CACHE_MASK   (SJ_LUNA_TAG_CACHE_SIZE - 1u)

typedef struct SjLunaTagStrEntry {
  const GCstr *gs;
  uint32_t     lj_hash;
  uint32_t     len;
  uint32_t     klei_hash;
} SjLunaTagStrEntry;

static SjLunaTagStrEntry g_luna_tag_str_cache[SJ_LUNA_TAG_CACHE_SIZE];

static inline uint32_t sj_luna_hash_gcstr_r27(const GCstr *gs)
{
  uint32_t slot = ((uint32_t)((uintptr_t)gs >> 4) ^ gs->hash) & SJ_LUNA_TAG_CACHE_MASK;
  SjLunaTagStrEntry *e = &g_luna_tag_str_cache[slot];
  if (__builtin_expect(e->gs == gs && e->lj_hash == gs->hash && e->len == gs->len, 1))
    return e->klei_hash;
  {
    uint32_t h = sj_string_hash_fast_len(strdata(gs), (size_t)gs->len);
    e->gs = gs;
    e->lj_hash = gs->hash;
    e->len = gs->len;
    e->klei_hash = h;
    return h;
  }
}

static SjLunaThunkSlot g_luna_slots[SJ_LUNA_THUNK_COUNT] = {
  /* Opt 66B (7 hottest core proxies) */
  { "luna_entity_66b",     DST_OFF_DB_ENTITY_THUNK,       DST_OFF_DB_ENTITY_CN,       NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_sim_66b",        DST_OFF_DB_SIM_THUNK,          DST_OFF_DB_SIM_CN,          NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_physics_66b",    DST_OFF_DB_PHYSICS_THUNK,      DST_OFF_DB_PHYSICS_CN,      NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_anim_66b",       DST_OFF_DB_ANIM_THUNK,         DST_OFF_DB_ANIM_CN,         NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_transform_66b",  DST_OFF_DB_TRANSFORM_THUNK,    DST_OFF_DB_TRANSFORM_CN,    NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_map_66b",        DST_OFF_DB_MAP_THUNK,          DST_OFF_DB_MAP_CN,          NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_net_66b",        DST_OFF_DB_NET_THUNK,          DST_OFF_DB_NET_CN,          NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  /* Opt 67C (+11 hot game proxies) */
  { "luna_network_67c",    DST_OFF_DB_NETWORK_THUNK,      DST_OFF_DB_NETWORK_CN,      NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_sound_67c",      DST_OFF_DB_SOUND_THUNK,        DST_OFF_DB_SOUND_CN,        NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_dynshad_67c",    DST_OFF_DB_DYNSHAD_THUNK,      DST_OFF_DB_DYNSHAD_CN,      NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_light_67c",      DST_OFF_DB_LIGHT_THUNK,        DST_OFF_DB_LIGHT_CN,        NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_minimap_67c",    DST_OFF_DB_MINIMAP_THUNK,      DST_OFF_DB_MINIMAP_CN,      NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_follower_67c",   DST_OFF_DB_FOLLOWER_THUNK,     DST_OFF_DB_FOLLOWER_CN,     NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_pathfinder_67c", DST_OFF_DB_PATHFINDER_THUNK,   DST_OFF_DB_PATHFINDER_CN,   NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_lw_67c",         DST_OFF_DB_LW_THUNK,           DST_OFF_DB_LW_CN,           NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_gcreep_67c",     DST_OFF_DB_GCREEP_THUNK,       DST_OFF_DB_GCREEP_CN,       NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_gcreepent_67c",  DST_OFF_DB_GCREEPENT_THUNK,    DST_OFF_DB_GCREEPENT_CN,    NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_roadmgr_67c",    DST_OFF_DB_ROADMGR_THUNK,      DST_OFF_DB_ROADMGR_CN,      NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  /* Opt 67C (+15 ALL net_* NetVar classes) */
  { "luna_nv_float_67c",   DST_OFF_DB_NV_FLOAT_THUNK,     DST_OFF_DB_NV_FLOAT_CN,     NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_nv_byte_67c",    DST_OFF_DB_NV_BYTE_THUNK,      DST_OFF_DB_NV_BYTE_CN,      NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_nv_short_67c",   DST_OFF_DB_NV_SHORT_THUNK,     DST_OFF_DB_NV_SHORT_CN,     NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_nv_ushort_67c",  DST_OFF_DB_NV_USHORT_THUNK,    DST_OFF_DB_NV_USHORT_CN,    NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_nv_int_67c",     DST_OFF_DB_NV_INT_THUNK,       DST_OFF_DB_NV_INT_CN,       NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_nv_uint_67c",    DST_OFF_DB_NV_UINT_THUNK,      DST_OFF_DB_NV_UINT_CN,      NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_nv_bool_67c",    DST_OFF_DB_NV_BOOL_THUNK,      DST_OFF_DB_NV_BOOL_CN,      NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_nv_hash_67c",    DST_OFF_DB_NV_HASH_THUNK,      DST_OFF_DB_NV_HASH_CN,      NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_nv_str_67c",     DST_OFF_DB_NV_STRING_THUNK,    DST_OFF_DB_NV_STRING_CN,    NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_nv_ent_67c",     DST_OFF_DB_NV_ENTITY_THUNK,    DST_OFF_DB_NV_ENTITY_CN,    NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_nv_barr_67c",    DST_OFF_DB_NV_BYTEARR_THUNK,   DST_OFF_DB_NV_BYTEARR_CN,   NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_nv_tbyte_67c",   DST_OFF_DB_NV_TINYBYTE_THUNK,  DST_OFF_DB_NV_TINYBYTE_CN,  NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_nv_sbyte_67c",   DST_OFF_DB_NV_SMBYTE_THUNK,    DST_OFF_DB_NV_SMBYTE_CN,    NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_nv_sbarr_67c",   DST_OFF_DB_NV_SMBYTEARR_THUNK, DST_OFF_DB_NV_SMBYTEARR_CN, NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_nv_usarr_67c",   DST_OFF_DB_NV_USHORTARR_THUNK, DST_OFF_DB_NV_USHORTARR_CN, NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL }
};

static inline int sj_luna_pin_cn_str(lua_State *L, SjLunaThunkSlot *sl)
{
  const char *cn = *(const char *const *)(g_opt_pie + sl->cn_rva);
  if (!cn) return 0;
  lua_pushstring(L, cn);
  sl->cn_str = tvisstr(L->top - 1) ? strV(L->top - 1) : NULL;
  sl->cn_ref = luaL_ref(L, LUA_REGISTRYINDEX);
  sl->g = G(L);
  sl->cached_reg_tab = NULL;
  sl->cached_reg_node = NULL;
  sl->cached_reg_hmask = 0u;
  sl->cached_node_idx = 0u;
  sl->cached_mt = NULL;
  return (sl->cn_str != NULL);
}

/* Opt 71A-Part2: Pinned "entity" GCstr for zero-stack-shift net_entity:set(inst). */
static global_State *g_nv_ent_key_g = NULL;
static GCstr        *g_nv_ent_key_str = NULL;
static int           g_nv_ent_key_ref = LUA_NOREF;

/* Opt 75D-1: Pinned "Network" GCstr for zero-stack-shift Network:SetClassifiedTarget. */
static global_State *g_net_key_g_r34 = NULL;
static GCstr        *g_net_key_str_r34 = NULL;
static int           g_net_key_ref_r34 = LUA_NOREF;

static inline GCstr *sj_net_get_network_key_str_r34(lua_State *L)
{
  if (__builtin_expect(g_net_key_g_r34 == G(L) && g_net_key_str_r34 != NULL, 1))
    return g_net_key_str_r34;
  g_net_key_g_r34 = G(L);
  g_net_key_str_r34 = NULL;
  g_net_key_ref_r34 = LUA_NOREF;
  lua_pushliteral(L, "Network");
  if (tvisstr(L->top - 1)) {
    g_net_key_str_r34 = strV(L->top - 1);
    g_net_key_ref_r34 = luaL_ref(L, LUA_REGISTRYINDEX);
  } else {
    lua_pop(L, 1);
  }
  return g_net_key_str_r34;
}

static inline GCstr *sj_nv_get_entity_key_str(lua_State *L)
{
  if (__builtin_expect(g_nv_ent_key_g == G(L) && g_nv_ent_key_str != NULL, 1))
    return g_nv_ent_key_str;
  g_nv_ent_key_g = G(L);
  g_nv_ent_key_str = NULL;
  g_nv_ent_key_ref = LUA_NOREF;
  lua_pushliteral(L, "entity");
  if (tvisstr(L->top - 1)) {
    g_nv_ent_key_str = strV(L->top - 1);
    g_nv_ent_key_ref = luaL_ref(L, LUA_REGISTRYINDEX);
  } else {
    lua_pop(L, 1);
  }
  return g_nv_ent_key_str;
}

static int sj_sim_spawn_prefab_luna_r29(void *sim_proxy, lua_State *L);

static int sj_luna_thunk_dispatch(lua_State *L, int idx)
{
  SjLunaThunkSlot *sl = &g_luna_slots[idx];
  TValue *base, *top;
  GCudata *ud;
  const SjLunaUserdata *lud;
  void *proxy;
  GCfunc *cf;
  const TValue *uv0;
  const SjLunaRegSysV *reg;
  uintptr_t fn_addr = 0;
  void *this_ptr = NULL;

  if (!g_opt_luna_thunk_fast || !L)
    return sl->orig_fn(L);
  if (idx >= SJ_LUNA_THUNK_BASE_COUNT && !g_opt_luna_thunk_r24)
    return sl->orig_fn(L);

  if (__builtin_expect(sl->g != G(L) || !sl->cn_str, 0)) {
    (void)sj_luna_pin_cn_str(L, sl);
    return sl->orig_fn(L);
  }

  base = L->base;
  top  = L->top;
  if (base >= top || !tvisudata(base))
    return sl->orig_fn(L);

  ud = udataV(base);
  if (ud->len < sizeof(SjLunaUserdata))
    return sl->orig_fn(L);

  lud = (const SjLunaUserdata *)uddata(ud);
  if ((const void *)lud->class_tag != (const void *)(g_opt_pie + sl->cn_rva))
    return sl->orig_fn(L);

  proxy = lud->obj;
  if (!proxy)
    return sl->orig_fn(L);

  if (!sj_luna_mt_matches(L, sl, tabref(ud->metatable)))
    return sl->orig_fn(L);

  cf = curr_func(L);
  if (!iscfunc(cf) || cf->c.nupvalues < 1u)
    return sl->orig_fn(L);
  uv0 = &cf->c.upvalue[0];
  if (!tvislightud(uv0))
    return sl->orig_fn(L);

  reg = (const SjLunaRegSysV *)lightudV(G(L), uv0);
  if (!reg)
    return sl->orig_fn(L);

  /* Opt 70D: Zero-stack-shift inline fast paths for hottest Entity methods */
  if (idx == 0 && g_opt_luna_thunk_v2) {
    uintptr_t reg_off = (uintptr_t)reg - g_opt_pie;
    if (reg_off == DST_OFF_DB_ENTITY_ISVALID) {
      uint8_t *ent;
      SJ_RESOLVE_ENTITY_PROXY(proxy, ent);
      setboolV(base, (ent != NULL && SJ_ABI_RD(uint8_t, ent, SJ_ENT_OFF_RETIRED) == 0u) ? 1 : 0);
      L->top = base + 1;
      return 1;
    } else if (reg_off == DST_OFF_DB_ENTITY_HASTAG &&
               top == base + 2 && tvisstr(&base[1])) {
      uint8_t *ent;
      int has = 0;
      SJ_RESOLVE_ENTITY_PROXY(proxy, ent);
      if (ent) {
        const SjDstTagSet *ts = SJ_ABI_CPTR(SjDstTagSet, ent, SJ_ENT_OFF_TAGSET);
        uint32_t n = ts->count;
        if (n > 0u) {
          uint32_t h = sj_luna_hash_gcstr_r27(strV(&base[1]));
          has = sj_tagset_contains_u32(ts->data, n, h);
        }
      }
      setboolV(base, has);
      L->top = base + 1;
      return 1;
    } else if (reg_off == DST_OFF_DB_ENT_HASANYTAG ||
               reg_off == DST_OFF_DB_ENT_HASALLTAGS) {
      int is_all = (reg_off == DST_OFF_DB_ENT_HASALLTAGS);
      int nargs = (int)(top - base) - 1;
      if (nargs >= 1) {
        uint8_t *ent;
        SJ_RESOLVE_ENTITY_PROXY(proxy, ent);
        if (!ent) {
          setboolV(base, 0);
          L->top = base + 1;
          return 1;
        }
        {
          const SjDstTagSet *ts = SJ_ABI_CPTR(SjDstTagSet, ent, SJ_ENT_OFF_TAGSET);
          uint32_t n = ts->count;
          const uint32_t *tags = (n > 0u) ? ts->data : NULL;
          int k, ok_args = 1;
          int res = is_all ? 1 : 0;
          for (k = 1; k <= nargs; k++) {
            if (!tvisstr(&base[k])) {
              ok_args = 0;
              break;
            }
            {
              int hit = (n > 0u && sj_tagset_contains_u32(tags, n, sj_luna_hash_gcstr_r27(strV(&base[k]))));
              if (!is_all && hit) { res = 1; break; }
              if (is_all && !hit) { res = 0; break; }
            }
          }
          if (ok_args) {
            setboolV(base, res);
            L->top = base + 1;
            return 1;
          }
        }
      }
    } else if (reg_off == DST_OFF_DB_ENTITY_RETIRE && top >= base + 1) {
      typedef void (*ent_retire_fn)(void *ent);
      return sj_luna_ent_retire_impl_linux(
          L, proxy, (ent_retire_fn)(g_opt_pie + DST_OFF_DB_ENTITY_RETIRE_FN));
    } else if (g_opt_opt75d_r34 && top == base + 1 &&
               (reg_off == DST_OFF_DB_ENTITY_GETPARENT ||
                reg_off == DST_OFF_DB_ENTITY_GETPLATFORM) &&
               sj_fe_ensure_ents_ref(L) &&
               tabref(g_fe_ents_tab->metatable) == NULL) {
      uint8_t *ent;
      const uint8_t *rel;
      SJ_RESOLVE_ENTITY_PROXY(proxy, ent);
      if (!ent) {
        L->top = base;
        return 0;
      }
      rel = (const uint8_t *)sj_abi_rd_ptr(
          ent, (reg_off == DST_OFF_DB_ENTITY_GETPARENT) ? SJ_ENT_OFF_PARENT : SJ_ENT_OFF_PLATFORM);
      if (!rel) {
        setnilV(base);
      } else {
        uint32_t guid = SJ_ABI_RD(uint32_t, rel, SJ_ENT_OFF_GUID);
        cTValue *tv = sj_lj_tab_getu32_fast(g_fe_ents_tab, guid);
        if (tv && !tvisnil(tv))
          base[0].u64 = tv->u64;
        else
          setnilV(base);
      }
      L->top = base + 1;
      return 1;
    }
  } else if (idx == 1) {
    uintptr_t reg_off = (uintptr_t)reg - g_opt_pie;
    if (g_opt_spawnprefab_r29 && reg_off == DST_OFF_DB_SIM_SPAWNPREFAB) {
      int rc_sp = sj_sim_spawn_prefab_luna_r29(proxy, L);
      if (rc_sp >= 0)
        return rc_sp;
    } else if (g_opt_findents_v5_r31 && g_opt_find_ent_v2 &&
               reg_off == DST_OFF_DB_SIM_FINDENT) {
      int rc_fe = sj_sim_proxy_find_entities_impl(proxy, L, 1);
      if (rc_fe >= 0)
        return rc_fe;
    }
  } else if (idx == 2) {
    uintptr_t reg_off = (uintptr_t)reg - g_opt_pie;
    if (g_opt_findents_v5_r31 && g_opt_phys_setmask_fast &&
        reg_off == DST_OFF_DB_PHYSICS_SETCMASK) {
      uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
      if (comp) {
        typedef void (*phys_setmask_c_fn)(void *comp, int16_t mask);
        uint32_t mask = 0u;
        const TValue *p;
        int all_num = 1;
        for (p = base + 1; p < top; p++) {
          if (!tvisnumber(p)) {
            all_num = 0;
            break;
          }
          mask |= (uint32_t)(int64_t)numberVnum(p);
        }
        if (all_num) {
          ((phys_setmask_c_fn)(g_opt_pie + DST_OFF_PHYS_SETMASK_FN))(comp, (int16_t)mask);
          L->top = base;
          return 0;
        }
      }
    } else if (g_opt_opt75d_r34 && reg_off == DST_OFF_DB_PHYS_SETLOCALCMASK &&
               top >= base + 2 && tvisnumber(&base[1])) {
      uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
      if (comp) {
        typedef void (*phys_setlocal_fn)(void *comp, int16_t mask);
        int16_t mask = (int16_t)(int64_t)numberVnum(&base[1]);
        ((phys_setlocal_fn)(g_opt_pie + DST_OFF_DB_PHYS_SETLOCALCMASK_FN))(comp, mask);
        L->top = base;
        return 0;
      }
    } else if (g_opt_opt75d_r34 && reg_off == DST_OFF_DB_PHYS_CLRLOCALCMASK) {
      uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
      if (comp) {
        typedef void (*phys_setlocal_fn)(void *comp, int16_t mask);
        ((phys_setlocal_fn)(g_opt_pie + DST_OFF_DB_PHYS_SETLOCALCMASK_FN))(comp, -1);
        L->top = base;
        return 0;
      }
    }
  } else if (idx == 3 && g_opt_opt75d_r34) {
    uintptr_t reg_off = (uintptr_t)reg - g_opt_pie;
    if (reg_off == DST_OFF_DB_ANIM_SETADDCOLOUR ||
        reg_off == DST_OFF_DB_ANIM_SETMULTCOLOUR) {
      if (top >= base + 5 &&
          tvisnumber(&base[1]) && tvisnumber(&base[2]) &&
          tvisnumber(&base[3]) && tvisnumber(&base[4])) {
        uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
        if (comp) {
          typedef void (*anim_col_fn)(void *comp, const uint32_t *rgba);
          uint32_t rgba = sj_anim_pack_rgba(numberVnum(&base[1]), numberVnum(&base[2]),
                                            numberVnum(&base[3]), numberVnum(&base[4]));
          if (reg_off == DST_OFF_DB_ANIM_SETADDCOLOUR) {
            if (!g_opt_anim_rgba_dedup || SJ_ABI_RD(uint32_t, comp, SJ_ANIM_OFF_ADD_COLOUR) != rgba)
              ((anim_col_fn)(g_opt_pie + DST_OFF_ANIM_SETADDCOL_FN))(comp, &rgba);
          } else {
            if (!g_opt_anim_rgba_dedup || SJ_ABI_RD(uint32_t, comp, SJ_ANIM_OFF_MULT_COLOUR) != rgba)
              ((anim_col_fn)(g_opt_pie + DST_OFF_ANIM_SETMULTCOL_FN))(comp, &rgba);
          }
          L->top = base;
          return 0;
        }
      }
    } else if (reg_off == DST_OFF_DB_ANIM_OVRMULTCOLOUR) {
      uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
      if (comp) {
        typedef void (*anim_col_fn)(void *comp, const uint32_t *rgba);
        if (top == base + 1 || tvisnil(&base[1])) {
          if ((SJ_ABI_RD(uint8_t, comp, SJ_ANIM_OFF_OVERRIDE_FLAGS) & 2u) != 0u)
            ((anim_col_fn)(g_opt_pie + DST_OFF_DB_ANIM_OVRMULTCOLOUR_FN))(comp, NULL);
          L->top = base;
          return 0;
        } else if (top >= base + 5 &&
                   tvisnumber(&base[1]) && tvisnumber(&base[2]) &&
                   tvisnumber(&base[3]) && tvisnumber(&base[4])) {
          uint32_t rgba = sj_anim_pack_rgba(numberVnum(&base[1]), numberVnum(&base[2]),
                                            numberVnum(&base[3]), numberVnum(&base[4]));
          if (!g_opt_anim_rgba_dedup ||
              (SJ_ABI_RD(uint8_t, comp, SJ_ANIM_OFF_OVERRIDE_FLAGS) & 2u) == 0u ||
              SJ_ABI_RD(uint32_t, comp, SJ_ANIM_LIN_OFF_OVR_MULT_COLOUR) != rgba)
            ((anim_col_fn)(g_opt_pie + DST_OFF_DB_ANIM_OVRMULTCOLOUR_FN))(comp, &rgba);
          L->top = base;
          return 0;
        }
      }
    }
  } else if (idx == 7 && g_opt_opt75d_r34 &&
             (uintptr_t)reg - g_opt_pie == DST_OFF_DB_NET_SETCLASSTARGET) {
    const uint8_t *nm = *(const uint8_t *const *)(g_opt_pie + DST_OFF_NM_GLOBAL_PTR);
    if (!nm || SJ_ABI_RD(uint8_t, nm, SJ_NM_LIN_OFF_IS_SERVER) == 0u) {
      L->top = base;
      return 0;
    }
    {
      uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
      if (comp) {
        typedef void (*net_setct_fn)(void *comp, const void *addr);
        typedef uint8_t (*sysaddr_ne_fn)(const void *a, const void *b);
        typedef const void *(*nm_local_addr_fn)(void *nm_ptr);
        const void *unassigned = (const void *)(g_opt_pie + DST_OFF_DB_NET_UNASSIGNED_ADDR);
        if (top == base + 1 || tvisnil(&base[1])) {
          ((net_setct_fn)(g_opt_pie + DST_OFF_DB_NET_SETCLASSTARGET_FN))(comp, unassigned);
          L->top = base;
          return 0;
        } else if (tvistab(&base[1])) {
          GCstr *nkey = sj_net_get_network_key_str_r34(L);
          if (nkey) {
            cTValue *ntv = sj_lj_tab_getstr_fast(tabV(&base[1]), nkey);
            if (ntv && tvisudata(ntv)) {
              GCudata *nud = udataV(ntv);
              if (nud->len >= sizeof(SjLunaUserdata)) {
                const SjLunaUserdata *nlud = (const SjLunaUserdata *)uddata(nud);
                if ((const void *)nlud->class_tag ==
                        (const void *)(g_opt_pie + DST_OFF_DB_NETWORK_CN) &&
                    nlud->obj != NULL &&
                    sj_luna_mt_matches(L, &g_luna_slots[7], tabref(nud->metatable))) {
                  uint8_t *tcomp = sj_resolve_comp_proxy((uint8_t *)nlud->obj);
                  if (tcomp) {
                    const void *taddr = SJ_ABI_CPTR(uint8_t, tcomp, SJ_NETCOMP_LIN_OFF_CLIENT_SYSADDR);
                    const void *addr = ((sysaddr_ne_fn)(g_opt_pie + DST_OFF_SYSADDR_NE))(taddr, unassigned)
                        ? taddr
                        : ((nm_local_addr_fn)(g_opt_pie + DST_OFF_DB_NET_GET_LOCAL_ADDR_FN))((void *)nm);
                    ((net_setct_fn)(g_opt_pie + DST_OFF_DB_NET_SETCLASSTARGET_FN))(comp, addr);
                    L->top = base;
                    return 0;
                  }
                }
              }
            }
          }
        }
      }
    }
  } else if (idx == 27 && g_opt_misc_r28 && g_direct_bridge_r28_ok) {
    uintptr_t reg_off = (uintptr_t)reg - g_opt_pie;
    if (reg_off == DST_OFF_DB_NV_ENTITY_VALUE && top == base + 1 &&
        *(const uintptr_t *)proxy == g_opt_pie + DST_OFF_NV_VTBL_ENTITY) {
      uint64_t nid = SJ_ABI_RD(uint64_t, proxy, SJ_NETVAR_OFF_VAL);
      if (nid == UINT64_MAX) {
        setnilV(base);
        L->top = base + 1;
        return 1;
      }
      if (sj_fe_ensure_ents_ref(L) &&
          tabref(g_fe_ents_tab->metatable) == NULL) {
        typedef void *(*nm_get_ent_fn)(void *nm, uint64_t netid);
        void *nm = *(void *const *)(g_opt_pie + DST_OFF_NM_GLOBAL_PTR);
        uint8_t *ent = nm
            ? (uint8_t *)((nm_get_ent_fn)(g_opt_pie + DST_OFF_NM_GET_ENT_BY_NETID_FN))(nm, nid)
            : NULL;
        if (!ent) {
          setnilV(base);
        } else {
          uint32_t guid = SJ_ABI_RD(uint32_t, ent, SJ_ENT_OFF_GUID);
          cTValue *tv = sj_lj_tab_getu32_fast(g_fe_ents_tab, guid);
          if (tv && !tvisnil(tv))
            base[0].u64 = tv->u64;
          else
            setnilV(base);
        }
        L->top = base + 1;
        return 1;
      }
    } else if (g_opt_r28_71a && g_opt_netvar_on &&
               (reg_off == DST_OFF_DB_NV_ENTITY_SET ||
                reg_off == DST_OFF_DB_NV_ENTITY_SETLOCAL) &&
               *(const uintptr_t *)proxy == g_opt_pie + DST_OFF_NV_VTBL_ENTITY) {
      uint8_t *n = (uint8_t *)proxy;
      uint64_t nid = UINT64_MAX;
      int resolved = 0;
      if (top == base + 1 || tvisnil(&base[1])) {
        nid = UINT64_MAX;
        resolved = 1;
      } else if (tvistab(&base[1])) {
        GCtab *inst_t = tabV(&base[1]);
        GCstr *ekey = sj_nv_get_entity_key_str(L);
        if (ekey) {
          cTValue *etv = sj_lj_tab_getstr_fast(inst_t, ekey);
          if (etv && tvisudata(etv)) {
            GCudata *eud = udataV(etv);
            if (eud->len >= sizeof(SjLunaUserdata)) {
              const SjLunaUserdata *elud = (const SjLunaUserdata *)uddata(eud);
              if ((const void *)elud->class_tag == (const void *)(g_opt_pie + DST_OFF_DB_ENTITY_CN)) {
                void *eproxy = elud->obj;
                if (eproxy) {
                  uint8_t *ent;
                  SJ_RESOLVE_ENTITY_PROXY(eproxy, ent);
                  nid = sj_nv_entity_extract_netid_r28(ent);
                  resolved = 1;
                }
              }
            }
          }
        }
      }
      if (resolved) {
        if (reg_off == DST_OFF_DB_NV_ENTITY_SET) {
          if (SJ_ABI_RD(uint64_t, n, SJ_NETVAR_OFF_VAL) != nid) {
            SJ_ABI_WR(uint64_t, n, SJ_NETVAR_OFF_VAL, nid);
            sj_nv_mark_dirty_and_queue(n);
          } else if (SJ_ABI_RD(uint8_t, n, SJ_NETVAR_OFF_DIRTY_FLAGS) & 0x04u) {
            sj_nv_mark_dirty_and_queue(n);
          }
        } else {
          SJ_ABI_WR(uint64_t, n, SJ_NETVAR_OFF_VAL, nid);
          sj_nv_mark_set_local(n);
        }
        L->top = base;
        return 0;
      }
    }
  }

  if (!sj_luna_resolve_mfunc(reg->mfunc_ptr_or_voff,
                             reg->mfunc_this_adj,
                             proxy, &fn_addr, &this_ptr))
    return sl->orig_fn(L);

  /* Replace lua_remove(L, 1): shift stack slots down by 1 in-place. */
  {
    TValue *p = base;
    TValue *end = top - 1;
    while (p < end) {
      *p = *(p + 1);
      p++;
    }
    L->top = end;
  }
  return ((luna_method_fn)fn_addr)(this_ptr, L);
}

#define SJ_DEF_LUNA_THUNK(N) \
  static int sj_luna_thunk_##N(lua_State *L) { return sj_luna_thunk_dispatch(L, N); }
SJ_DEF_LUNA_THUNK(0)  SJ_DEF_LUNA_THUNK(1)  SJ_DEF_LUNA_THUNK(2)  SJ_DEF_LUNA_THUNK(3)
SJ_DEF_LUNA_THUNK(4)  SJ_DEF_LUNA_THUNK(5)  SJ_DEF_LUNA_THUNK(6)  SJ_DEF_LUNA_THUNK(7)
SJ_DEF_LUNA_THUNK(8)  SJ_DEF_LUNA_THUNK(9)  SJ_DEF_LUNA_THUNK(10) SJ_DEF_LUNA_THUNK(11)
SJ_DEF_LUNA_THUNK(12) SJ_DEF_LUNA_THUNK(13) SJ_DEF_LUNA_THUNK(14) SJ_DEF_LUNA_THUNK(15)
SJ_DEF_LUNA_THUNK(16) SJ_DEF_LUNA_THUNK(17) SJ_DEF_LUNA_THUNK(18) SJ_DEF_LUNA_THUNK(19)
SJ_DEF_LUNA_THUNK(20) SJ_DEF_LUNA_THUNK(21) SJ_DEF_LUNA_THUNK(22) SJ_DEF_LUNA_THUNK(23)
SJ_DEF_LUNA_THUNK(24) SJ_DEF_LUNA_THUNK(25) SJ_DEF_LUNA_THUNK(26) SJ_DEF_LUNA_THUNK(27)
SJ_DEF_LUNA_THUNK(28) SJ_DEF_LUNA_THUNK(29) SJ_DEF_LUNA_THUNK(30) SJ_DEF_LUNA_THUNK(31)
SJ_DEF_LUNA_THUNK(32)
#undef SJ_DEF_LUNA_THUNK

static int install_opt_luna_thunk_fast(void)
{
  /* All 33 Luna thunks share identical prologue:
     endbr64; push rbp (1B); mov $1, %esi (5B) -> 6B stolen after endbr64 */
  static const uint8_t p_luna[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x55,0xbe,0x01,0x00,0x00,0x00, 0x48,0x89,0xfd,0x53,0x48,0x83
  };
  static luna_thunk_fn const k_hooks[SJ_LUNA_THUNK_COUNT] = {
    sj_luna_thunk_0,  sj_luna_thunk_1,  sj_luna_thunk_2,  sj_luna_thunk_3,
    sj_luna_thunk_4,  sj_luna_thunk_5,  sj_luna_thunk_6,  sj_luna_thunk_7,
    sj_luna_thunk_8,  sj_luna_thunk_9,  sj_luna_thunk_10, sj_luna_thunk_11,
    sj_luna_thunk_12, sj_luna_thunk_13, sj_luna_thunk_14, sj_luna_thunk_15,
    sj_luna_thunk_16, sj_luna_thunk_17, sj_luna_thunk_18, sj_luna_thunk_19,
    sj_luna_thunk_20, sj_luna_thunk_21, sj_luna_thunk_22, sj_luna_thunk_23,
    sj_luna_thunk_24, sj_luna_thunk_25, sj_luna_thunk_26, sj_luna_thunk_27,
    sj_luna_thunk_28, sj_luna_thunk_29, sj_luna_thunk_30, sj_luna_thunk_31,
    sj_luna_thunk_32
  };
  int i, count = 0;
  int limit = g_opt_luna_thunk_r24 ? SJ_LUNA_THUNK_COUNT : SJ_LUNA_THUNK_BASE_COUNT;

  for (i = 0; i < limit; i++) {
    void *orig = NULL;
    if (opt_install_callorig(g_luna_slots[i].thunk_rva, p_luna, 6,
                             (void *)k_hooks[i], &orig, g_luna_slots[i].label)) {
      g_luna_slots[i].orig_fn = (luna_thunk_fn)orig;
      count++;
    }
  }
  return count;
}

/* =========================================================================
** Opt 66C-1: Zero-Lua-API EntityProxy::SetParent (0x1b0380)
** ========================================================================= */

typedef int (*ent_setparent_lua_fn)(void *proxy, lua_State *L);
static ent_setparent_lua_fn g_orig_ent_setparent = NULL;

static int sj_ent_setparent_hook(void *proxy, lua_State *L)
{
  typedef void (*ent_setparent_c_fn)(void *child, void *parent, uint8_t arg2);
  uint8_t *child;
  const TValue *base;
  int top;
  SjLunaThunkSlot *ent_sl = &g_luna_slots[0];

  if (!g_opt_ent_spawn_r23 || !proxy || !L)
    return g_orig_ent_setparent(proxy, L);

  child = sj_resolve_entity_proxy_gen((SjEntityProxy *)proxy);
  if (!child)
    return 0;

  base = L->base;
  top = (int)(L->top - base);
  if (top == 0 || tvisnil(&base[0])) {
    ((ent_setparent_c_fn)(g_opt_pie + DST_OFF_ENT_SETPARENT_FN))(child, NULL, 0u);
    return 0;
  }

  if (ent_sl->g != G(L) || !ent_sl->cn_str) {
    (void)sj_luna_pin_cn_str(L, ent_sl);
    return g_orig_ent_setparent(proxy, L);
  }

  if (tvisudata(&base[0])) {
    GCudata *ud = udataV(&base[0]);
    if (ud->len >= sizeof(SjLunaUserdata)) {
      const SjLunaUserdata *lud = (const SjLunaUserdata *)uddata(ud);
      SjEntityProxy *pproxy = (SjEntityProxy *)lud->obj;
      if (pproxy &&
          (const void *)lud->class_tag == (const void *)(g_opt_pie + DST_OFF_DB_ENTITY_CN) &&
          sj_luna_mt_matches(L, ent_sl, tabref(ud->metatable))) {
        uint8_t *parent = sj_resolve_entity_proxy_gen(pproxy);
        if (!parent)
          return 0;
        uint8_t flag = (top >= 2 && !tvisfalse(&base[1])) ? 1u : 0u;
        ((ent_setparent_c_fn)(g_opt_pie + DST_OFF_ENT_SETPARENT_FN))(child, parent, flag);
        return 0;
      }
    }
  }
  return g_orig_ent_setparent(proxy, L);
}

static int install_opt_ent_setparent_fast(void)
{
  /* 0x1b0380: endbr64; push r13 (2B); push r12 (2B); push rbp (1B); mov rbp, rsi (3B) -> 8B stolen */
  static const uint8_t p_sp[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x55,0x41,0x54,0x55,0x48,0x89,0xf5, 0x53,0x48,0x89,0xfb
  };
  void *o_sp = NULL;
  if (opt_install_callorig(DST_OFF_ENT_SETPARENT_M, p_sp, 8,
                           (void *)sj_ent_setparent_hook, &o_sp,
                           "ent_setparent_66c")) {
    g_orig_ent_setparent = (ent_setparent_lua_fn)o_sp;
    return 1;
  }
  return 0;
}
#else
static int install_opt_luna_thunk_fast(void) { return 0; }
static int install_opt_ent_setparent_fast(void) { return 0; }
#endif

