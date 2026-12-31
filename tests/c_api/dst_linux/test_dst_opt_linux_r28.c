/*
** StarveJIT Round 28B (Opts 71B-71F) Linux Server C++ Engine Opt Unit Tests
*/

#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

#include "sj_dst_opt_linux.h"
#include "builds/active_meta.inc"
#include "builds/active_linux_rvas.inc"
#include "common/sj_opt_caches_rm3.h"

/* =========================================================================
** 71B: Hoisted ServerSleepPred::operator() (0x2747c0) client snapshot eval
** ========================================================================= */
static const void *g_test_desc_ent = NULL;
static const void *g_test_desc_anc = NULL;

static int test_is_descendant_cb(const void *ent, const void *anc)
{
  return (ent == g_test_desc_ent && anc == g_test_desc_anc) ? 1 : 0;
}

static void test_71b_server_sleep_pred_eval(void)
{
  SjFlushClientSnap snap;
  uint64_t awake_mask = 0xdeadbeefULL;
  uint8_t should_sleep = 99u;
  int dummy_ent = 1, dummy_root = 2, dummy_p0 = 3, dummy_p1 = 4;

  /* 1. Invalid snapshot -> returns 0 (caller falls back to stock). */
  memset(&snap, 0, sizeof(snap));
  snap.valid = 0;
  assert(sj_server_sleep_pred_eval_r28(&snap, &dummy_ent, &dummy_root,
                                       0.0f, 0.0f, 1, 0ULL, 0u,
                                       test_is_descendant_cb,
                                       &awake_mask, &should_sleep) == 0);

  /* 2. Empty client snapshot (headless 0 players): everything sleeps, mask=0. */
  snap.valid = 1;
  snap.count = 0u;
  assert(sj_server_sleep_pred_eval_r28(&snap, &dummy_ent, &dummy_root,
                                       10.0f, 20.0f, 1, 0x7ULL, 0u,
                                       test_is_descendant_cb,
                                       &awake_mask, &should_sleep) == 1);
  assert(awake_mask == 0ULL);
  assert(should_sleep == 1u);

  /* 3. Single client at (0, 0), bit 0x4:
        Wake threshold^2 = 4096.0f (r = 64.0), Sleep threshold^2 = 5898.240234375f (r = 76.8). */
  snap.count = 1u;
  snap.entries[0].player_ent = &dummy_p0;
  snap.entries[0].px = 0.0f;
  snap.entries[0].pz = 0.0f;
  snap.entries[0].client_bit = (1ULL << 2);

  /* Inside wake radius (dist = 50 -> r2 = 2500 < 4096): wakes even if sleeping & vismask=0! */
  assert(sj_server_sleep_pred_eval_r28(&snap, &dummy_ent, &dummy_root,
                                       30.0f, 40.0f, 1, 0ULL, 1u,
                                       test_is_descendant_cb,
                                       &awake_mask, &should_sleep) == 1);
  assert(awake_mask == (1ULL << 2));
  assert(should_sleep == 0u);

  /* Hysteresis band (dist = 70 -> r2 = 4900, between 4096 and 5898.24):
     net+0x1c0 is mSleepMask (~awake_mask): bit CLEAR = awake, bit SET = sleeping!
     - If currently awake for client (cur_vismask has bit CLEAR = 0): stays awake!
     - If currently sleeping for client (cur_vismask has bit SET): stays asleep! */
  assert(sj_server_sleep_pred_eval_r28(&snap, &dummy_ent, &dummy_root,
                                       70.0f, 0.0f, 1, 0ULL, 0u,
                                       test_is_descendant_cb,
                                       &awake_mask, &should_sleep) == 1);
  assert(awake_mask == (1ULL << 2));
  assert(should_sleep == 0u);

  assert(sj_server_sleep_pred_eval_r28(&snap, &dummy_ent, &dummy_root,
                                       70.0f, 0.0f, 1, (1ULL << 2), 1u,
                                       test_is_descendant_cb,
                                       &awake_mask, &should_sleep) == 1);
  assert(awake_mask == 0ULL);
  assert(should_sleep == 1u);

  /* Outside sleep radius (dist = 80 -> r2 = 6400 > 5898.24): sleeps even if was awake. */
  assert(sj_server_sleep_pred_eval_r28(&snap, &dummy_ent, &dummy_root,
                                       80.0f, 0.0f, 1, 0ULL, 0u,
                                       test_is_descendant_cb,
                                       &awake_mask, &should_sleep) == 1);
  assert(awake_mask == 0ULL);
  assert(should_sleep == 1u);

  /* Non-networked entity (has_net == 0): uses cur_sleeping instead of vismask for hysteresis! */
  assert(sj_server_sleep_pred_eval_r28(&snap, &dummy_ent, &dummy_root,
                                       70.0f, 0.0f, 0, 0ULL, 0u,
                                       test_is_descendant_cb,
                                       &awake_mask, &should_sleep) == 1);
  assert(should_sleep == 0u);

  assert(sj_server_sleep_pred_eval_r28(&snap, &dummy_ent, &dummy_root,
                                       70.0f, 0.0f, 0, 0ULL, 1u,
                                       test_is_descendant_cb,
                                       &awake_mask, &should_sleep) == 1);
  assert(should_sleep == 1u);

  /* 4. Descendant of player is ALWAYS awake for that client even at dist = 1000! */
  snap.count = 2u;
  snap.entries[1].player_ent = &dummy_p1;
  snap.entries[1].px = 500.0f;
  snap.entries[1].pz = 500.0f;
  snap.entries[1].client_bit = (1ULL << 5);
  g_test_desc_ent = &dummy_ent;
  g_test_desc_anc = &dummy_p1;
  assert(sj_server_sleep_pred_eval_r28(&snap, &dummy_ent, &dummy_root,
                                       -1000.0f, -1000.0f, 1, 0ULL, 1u,
                                       test_is_descendant_cb,
                                       &awake_mask, &should_sleep) == 1);
  assert(awake_mask == (1ULL << 5));
  assert(should_sleep == 0u);
  g_test_desc_ent = NULL;
  g_test_desc_anc = NULL;

  printf("  [PASS] 71B server_sleep_pred_eval\n");
}

/* =========================================================================
** 71C-1: SSE2 btDbvt::collideTV vs brute-force scalar reference
** ========================================================================= */
typedef struct MockDbvtNode {
  float mins[4]; /* +0x00 */
  float maxs[4]; /* +0x10 */
  void *parent;  /* +0x20 */
  void *child0;  /* +0x28 (or data proxy when child1 == NULL) */
  void *child1;  /* +0x30 (NULL for leaf) */
} MockDbvtNode;

typedef struct MockDbvtProxy {
  uint8_t pad0[8];
  int16_t group; /* +0x08 */
  int16_t mask;  /* +0x0a */
  uint8_t pad1[12];
  int32_t uid;   /* +0x18 */
  uint8_t pad2[36];
  MockDbvtNode *leaf; /* +0x40 */
} MockDbvtProxy;

static uint32_t xorshift32(uint32_t *st)
{
  uint32_t x = *st;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  *st = x;
  return x;
}

static MockDbvtNode *build_mock_dbvt(MockDbvtNode *pool, int *pool_used,
                                     MockDbvtNode **leaves, int lo, int hi)
{
  if (hi - lo == 1)
    return leaves[lo];
  {
    int mid = lo + (hi - lo) / 2;
    MockDbvtNode *n = &pool[(*pool_used)++];
    MockDbvtNode *c0 = build_mock_dbvt(pool, pool_used, leaves, lo, mid);
    MockDbvtNode *c1 = build_mock_dbvt(pool, pool_used, leaves, mid, hi);
    int k;
    memset(n, 0, sizeof(*n));
    n->child0 = c0;
    n->child1 = c1;
    c0->parent = n;
    c1->parent = n;
    for (k = 0; k < 3; k++) {
      n->mins[k] = (c0->mins[k] < c1->mins[k]) ? c0->mins[k] : c1->mins[k];
      n->maxs[k] = (c0->maxs[k] > c1->maxs[k]) ? c0->maxs[k] : c1->maxs[k];
    }
    return n;
  }
}

static int ptr_cmp(const void *a, const void *b)
{
  uintptr_t pa = *(const uintptr_t *)a;
  uintptr_t pb = *(const uintptr_t *)b;
  return (pa < pb) ? -1 : (pa > pb ? 1 : 0);
}

static void test_71c1_dbvt_collide_tv_sse2(void)
{
  enum { N = 160 };
  static MockDbvtProxy proxies[N];
  static MockDbvtNode leaf_nodes[N];
  static MockDbvtNode internal_pool[N * 2];
  MockDbvtNode *leaf_ptrs[N];
  MockDbvtNode *root;
  int pool_used = 0;
  uint32_t rng = 0x12345678u;
  int i, j;
  int32_t prev_gid = 80; /* first 80 are old, last 80 are newly bulk-inserted */

  for (i = 0; i < N; i++) {
    float cx = (float)((int32_t)(xorshift32(&rng) % 200u) - 100) * 0.25f;
    float cy = (float)((int32_t)(xorshift32(&rng) % 40u) - 20) * 0.25f;
    float cz = (float)((int32_t)(xorshift32(&rng) % 200u) - 100) * 0.25f;
    float ex = 1.0f + (float)(xorshift32(&rng) % 30u) * 0.2f;
    float ey = 1.0f + (float)(xorshift32(&rng) % 20u) * 0.2f;
    float ez = 1.0f + (float)(xorshift32(&rng) % 30u) * 0.2f;
    memset(&proxies[i], 0, sizeof(proxies[i]));
    memset(&leaf_nodes[i], 0, sizeof(leaf_nodes[i]));
    proxies[i].uid = i + 1;
    proxies[i].group = (int16_t)(1u << (xorshift32(&rng) % 4u));
    proxies[i].mask  = (int16_t)(xorshift32(&rng) & 0x0fu);
    proxies[i].leaf  = &leaf_nodes[i];
    leaf_nodes[i].mins[0] = cx - ex; leaf_nodes[i].maxs[0] = cx + ex;
    leaf_nodes[i].mins[1] = cy - ey; leaf_nodes[i].maxs[1] = cy + ey;
    leaf_nodes[i].mins[2] = cz - ez; leaf_nodes[i].maxs[2] = cz + ez;
    leaf_nodes[i].mins[3] = 0.0f;    leaf_nodes[i].maxs[3] = 0.0f;
    leaf_nodes[i].child0 = &proxies[i];
    leaf_nodes[i].child1 = NULL;
    leaf_ptrs[i] = &leaf_nodes[i];
  }

  root = build_mock_dbvt(internal_pool, &pool_used, leaf_ptrs, 0, N);

  /* Verify EVERY new proxy matches brute-force scalar reference for both
     check_filter=0 and check_filter=1, and verify zero duplicate unordered pairs! */
  for (int check_filter = 0; check_filter <= 1; check_filter++) {
    int total_pairs = 0;
    for (i = 80; i < N; i++) {
      void *got[N], *exp[N];
      int n_got = sj_bt_dbvt_collide_tv_sse2_r28(
          (const uint8_t *)root, (const uint8_t *)&proxies[i],
          (const uint8_t *)proxies[i].leaf,
          proxies[i].leaf->mins, proxies[i].leaf->maxs,
          prev_gid, check_filter, got, N);
      int n_exp = 0;
      assert(n_got >= 0);
      for (j = 0; j < N; j++) {
        const MockDbvtNode *a = proxies[i].leaf;
        const MockDbvtNode *b = proxies[j].leaf;
        if (i == j) continue;
        if (!(a->mins[0] <= b->maxs[0] && a->maxs[0] >= b->mins[0] &&
              a->mins[1] <= b->maxs[1] && a->maxs[1] >= b->mins[1] &&
              a->mins[2] <= b->maxs[2] && a->maxs[2] >= b->mins[2]))
          continue;
        if (proxies[j].uid > prev_gid && proxies[i].uid <= proxies[j].uid)
          continue;
        if (check_filter) {
          if ((((uint16_t)proxies[i].group & (uint16_t)proxies[j].mask) == 0u) ||
              (((uint16_t)proxies[j].group & (uint16_t)proxies[i].mask) == 0u))
            continue;
        }
        exp[n_exp++] = &proxies[j];
      }
      assert(n_got == n_exp);
      qsort(got, (size_t)n_got, sizeof(void *), ptr_cmp);
      qsort(exp, (size_t)n_exp, sizeof(void *), ptr_cmp);
      for (j = 0; j < n_got; j++)
        assert(got[j] == exp[j]);
      total_pairs += n_got;
    }
    assert(total_pairs > 50);
  }

  /* Verify NaN query AABB yields 0 overlaps (matches comiss jb semantics). */
  {
    float nan_v = NAN;
    float qmin[4] = { nan_v, 0.0f, 0.0f, 0.0f };
    float qmax[4] = { 10.0f, 10.0f, 10.0f, 0.0f };
    void *got[16];
    assert(sj_bt_dbvt_collide_tv_sse2_r28((const uint8_t *)root,
                                          (const uint8_t *)&proxies[80],
                                          (const uint8_t *)proxies[80].leaf,
                                          qmin, qmax, prev_gid, 0, got, 16) == 0);
  }

  /* Verify overflow when max_out is too small returns -1 (triggers caller grow/fallback). */
  {
    void *tiny[1];
    float big_min[4] = { -1e6f, -1e6f, -1e6f, 0.0f };
    float big_max[4] = {  1e6f,  1e6f,  1e6f, 0.0f };
    int r = sj_bt_dbvt_collide_tv_sse2_r28((const uint8_t *)root,
                                           (const uint8_t *)&proxies[159],
                                           (const uint8_t *)proxies[159].leaf,
                                           big_min, big_max, prev_gid, 0, tiny, 1);
    assert(r == -1);
  }

  printf("  [PASS] 71C-1 dbvt_collide_tv_sse2 (exact brute-force parity + dedup + filter + NaN + overflow)\n");
}

/* =========================================================================
** 71C-2: 128-color giant-island constraint solver colorer
** ========================================================================= */
static void test_71c2_color_constraints_128(void)
{
  /* Test 1: Star hub of degree 100 -> 64-color overflows 36, 128-color fits 100 with 0 overflow! */
  {
    enum { NB = 101, NC = 100 };
    uint8_t is_dyn[NB];
    int32_t ca[NC], cb[NC], c_ord[NC], cf0[NC], cf1[NC], f_ovf[1];
    SjBtColorPlan128 plan;
    int i, col;

    memset(is_dyn, 1, sizeof(is_dyn));
    for (i = 0; i < NC; i++) {
      ca[i] = 0;      /* dynamic hub */
      cb[i] = i + 1;
    }
    assert(sj_bt_color_constraints_128_r28(NB, is_dyn, NC, ca, cb, 0, NULL,
                                           c_ord, cf0, cf1, f_ovf, &plan) == 1);
    assert(plan.n_colors == 100);
    assert(plan.overflow_cnt == 0);
    assert(plan.color_off[100] == 100);

    /* Independent-set invariant: no dynamic body appears twice in any color bucket. */
    for (col = 0; col < plan.n_colors; col++) {
      uint8_t seen[NB];
      memset(seen, 0, sizeof(seen));
      for (i = plan.color_off[col]; i < plan.color_off[col + 1]; i++) {
        int32_t ci = c_ord[i];
        int32_t a = ca[ci], b = cb[ci];
        assert(!seen[a]); seen[a] = 1;
        assert(!seen[b]); seen[b] = 1;
      }
    }
  }

  /* Test 2: Star hub of degree 140 -> caps cleanly at 128 colors + 12 overflow,
     with friction rows properly partitioned between colored & overflow. */
  {
    enum { NB = 141, NC = 140, NF = 280 };
    uint8_t is_dyn[NB];
    int32_t ca[NC], cb[NC], c_ord[NC], cf0[NC], cf1[NC], f_ci[NF], f_ovf[NF];
    SjBtColorPlan128 plan;
    int i;

    memset(is_dyn, 1, sizeof(is_dyn));
    for (i = 0; i < NC; i++) {
      ca[i] = 0;
      cb[i] = i + 1;
      f_ci[2 * i] = i;
      f_ci[2 * i + 1] = i;
    }
    assert(sj_bt_color_constraints_128_r28(NB, is_dyn, NC, ca, cb, NF, f_ci,
                                           c_ord, cf0, cf1, f_ovf, &plan) == 1);
    assert(plan.n_colors == 128);
    assert(plan.overflow_cnt == 12);
    assert(plan.overflow_off == 128);
    assert(plan.fric_overflow_cnt == 24); /* 2 friction rows per 12 overflow contacts */
  }

  /* Test 3: Static ground body (is_dyn[0] == 0) shared by 100 dynamic bodies -> 1 color! */
  {
    enum { NB = 101, NC = 100 };
    uint8_t is_dyn[NB];
    int32_t ca[NC], cb[NC], c_ord[NC], cf0[NC], cf1[NC], f_ovf[1];
    SjBtColorPlan128 plan;
    int i;
    memset(is_dyn, 1, sizeof(is_dyn));
    is_dyn[0] = 0;
    for (i = 0; i < NC; i++) { ca[i] = 0; cb[i] = i + 1; }
    assert(sj_bt_color_constraints_128_r28(NB, is_dyn, NC, ca, cb, 0, NULL,
                                           c_ord, cf0, cf1, f_ovf, &plan) == 1);
    assert(plan.n_colors == 1);
    assert(plan.overflow_cnt == 0);
  }

  printf("  [PASS] 71C-2 color_constraints_128 (deg-100=0 ovf, deg-140=128+12, static ground=1 color)\n");
}

/* =========================================================================
** 71D: 64B cNetVar event-string slab + cached strlen
** ========================================================================= */
static void test_71d_nv_evstr_slab_and_cstr_len(void)
{
  SjSlabPool slab;
  uint8_t nv[0x40];
  int i;

  sj_slab_init(&slab, 64u, 256u);
  memset(nv, 0, sizeof(nv));
  *(uint8_t **)(nv + 0x10) = nv + 0x20;
  *(uint64_t *)(nv + 0x18) = 0ULL;
  nv[0x20] = 0u;

  /* Lengths <= 15 (SSO) and > 63 must return 0 (rejected cleanly). */
  assert(sj_nv_evstr_write_long_r28(nv, &slab, "short_15_chars!", 15u) == 0);
  assert(sj_nv_evstr_write_long_r28(nv, &slab,
         "0123456789012345678901234567890123456789012345678901234567890123", 64u) == 0);

  /* Length 16..63 succeeds, writes valid libstdc++ __cxx11::basic_string layout. */
  {
    const char *s16 = "0123456789abcdef";
    const char *s63 = "012345678901234567890123456789012345678901234567890123456789012";
    char *p;
    assert(sj_nv_evstr_write_long_r28(nv, &slab, s16, 16u) == 1);
    p = *(char **)(nv + 0x10);
    assert(p != (char *)(nv + 0x20));
    assert(*(uint64_t *)(nv + 0x18) == 16ULL);
    assert(*(uint64_t *)(nv + 0x20) == 63ULL); /* allocated capacity */
    assert(strcmp(p, s16) == 0);
    assert(sj_nv_evstr_free_if_slab_r28(nv, &slab) == 1);
    /* Must restore valid empty SSO state! */
    assert(*(uint8_t **)(nv + 0x10) == nv + 0x20);
    assert(*(uint64_t *)(nv + 0x18) == 0ULL);
    assert(nv[0x20] == 0u);
    /* Double-free on SSO returns 0 safely! */
    assert(sj_nv_evstr_free_if_slab_r28(nv, &slab) == 0);

    assert(sj_nv_evstr_write_long_r28(nv, &slab, s63, 63u) == 1);
    assert(strcmp(*(char **)(nv + 0x10), s63) == 0);
    assert(sj_nv_evstr_free_if_slab_r28(nv, &slab) == 1);
  }

  /* Heap-allocated pointer outside slab must NOT be freed by slab freer (returns 0). */
  {
    char *heap_s = (char *)malloc(32u);
    assert(heap_s != NULL);
    strcpy(heap_s, "heap_event_string_name");
    *(char **)(nv + 0x10) = heap_s;
    *(uint64_t *)(nv + 0x18) = strlen(heap_s);
    assert(sj_nv_evstr_free_if_slab_r28(nv, &slab) == 0);
    assert(*(char **)(nv + 0x10) == heap_s);
    free(heap_s);
    *(uint8_t **)(nv + 0x10) = nv + 0x20;
    *(uint64_t *)(nv + 0x18) = 0ULL;
  }

  /* 10,000-op alloc/verify/free stress across slab reuse. */
  for (i = 0; i < 10000; i++) {
    char buf[64];
    size_t len = (size_t)snprintf(buf, sizeof(buf), "animstate_dirty_event_%06d", i);
    assert(len > 15u && len <= 63u);
    assert(sj_nv_evstr_write_long_r28(nv, &slab, buf, len) == 1);
    assert(strcmp(*(const char **)(nv + 0x10), buf) == 0);
    assert(sj_nv_evstr_free_if_slab_r28(nv, &slab) == 1);
  }

  /* Cached strlen in SjCstrHashSlot */
  {
    static SjCstrHashSlot cache[SJ_CSTR_HASH_CACHE_SIZE];
    const char *e1 = "inventoryitem_dirty";
    const char *e2 = "a_very_long_event_name_that_exceeds_56_characters_to_test_uncached_fallback";
    memset(cache, 0, sizeof(cache));
    assert(sj_cstr_len_cached_r28(cache, e1) == strlen(e1));
    assert(sj_cstr_len_cached_r28(cache, e1) == strlen(e1)); /* cache hit */
    assert(sj_cstr_len_cached_r28(cache, e2) == strlen(e2)); /* >55B fallback */
    assert(sj_cstr_len_cached_r28(cache, "") == 0u);
    assert(sj_cstr_len_cached_r28(cache, NULL) == 0u);
  }

  /* Free slab chunks cleanly for LSan. */
  sj_slab_free_all(&slab);

  printf("  [PASS] 71D nv_evstr_slab (10,000-op stress + SSO restore + heap-safe + cstr_len_cached)\n");
}

/* =========================================================================
** 71E: RM3 PostSerialize clean skip, bit-exact SerializeTags, BitStream copy
** ========================================================================= */
static void ref_write_bit(uint8_t *buf, uint32_t *bp, int bit)
{
  uint32_t p = *bp;
  if ((p & 7u) == 0u) buf[p >> 3] = 0u;
  if (bit) buf[p >> 3] |= (uint8_t)(0x80u >> (p & 7u));
  *bp = p + 1u;
}

static void ref_write_bits_u8(uint8_t *buf, uint32_t *bp, uint8_t v, uint32_t n)
{
  uint32_t k;
  for (k = 0u; k < n; k++)
    ref_write_bit(buf, bp, (int)((v >> (n - 1u - k)) & 1u));
}

static void ref_write_u32(uint8_t *buf, uint32_t *bp, uint32_t v, int is_net_order)
{
  uint32_t w = is_net_order ? v : __builtin_bswap32(v);
  const uint8_t *sb = (const uint8_t *)&w;
  uint32_t b;
  for (b = 0u; b < 4u; b++)
    ref_write_bits_u8(buf, bp, sb[b], 8u);
}

static void test_71e_rm3_full_pipeline(void)
{
  /* 71E-1: Clean PostSerialize skip requires SJ_RM3_BS_CLEAN_SKIP_COOKIE
     in bs->readOffset; legacy cookie-less wrapper MUST return 0! */
  assert(sj_netcomp_postser_can_skip_clean_r28(2u, 0u, 0u, 0u) == 0);
  assert(sj_netcomp_postser_can_skip_clean_r28(1u, 0u, 0u, 0u) == 0);
  assert(sj_netcomp_postser_can_skip_clean_r28(0u, 0u, 0u, 0u) == 0);
  assert(sj_common_rm3_postser_can_skip_clean_cookie(
             2u, 0u, SJ_RM3_BS_CLEAN_SKIP_COOKIE, 0u, 0u) == 1);
  assert(sj_common_rm3_postser_can_skip_clean_cookie(
             2u, 0u, 0u, 0u, 0u) == 0); /* 0-bit Serialize (no cookie) -> MUST NOT skip! */
  assert(sj_common_rm3_postser_can_skip_clean_cookie(
             2u, 0u, 0xdeadbeefu, 0u, 0u) == 0);
  assert(sj_common_rm3_postser_can_skip_clean_cookie(
             1u, 0u, SJ_RM3_BS_CLEAN_SKIP_COOKIE, 0u, 0u) == 0); /* initial sync */
  assert(sj_common_rm3_postser_can_skip_clean_cookie(
             0u, 0u, SJ_RM3_BS_CLEAN_SKIP_COOKIE, 0u, 0u) == 0);
  assert(sj_common_rm3_postser_can_skip_clean_cookie(
             2u, 16u, SJ_RM3_BS_CLEAN_SKIP_COOKIE, 0u, 0u) == 0); /* wrote bits */
  assert(sj_common_rm3_postser_can_skip_clean_cookie(
             2u, 0u, SJ_RM3_BS_CLEAN_SKIP_COOKIE, 1u, 0u) == 0);  /* tag dirty */
  assert(sj_common_rm3_postser_can_skip_clean_cookie(
             2u, 0u, SJ_RM3_BS_CLEAN_SKIP_COOKIE, 0u, 1u) == 0);  /* nv dirty */

  /* 71E-3: Bit-exact SerializeTags verification across all branches, unaligned
     starting bit offsets (0..7), and both endianness modes (is_net_order 0/1). */
  for (int is_net = 0; is_net <= 1; is_net++) {
    for (uint32_t start_bp = 0u; start_bp < 8u; start_bp++) {
      uint8_t got[512], exp[512];
      uint32_t gbp, ebp;

      /* Case A: clean & !full_sync -> 3 zero bits, returns 0 */
      memset(got, 0, sizeof(got));
      memset(exp, 0, sizeof(exp));
      if (start_bp > 0u) {
        uint8_t prefix = (uint8_t)(0xaaU & (0xffu << (8u - start_bp)));
        got[0] = prefix;
        exp[0] = prefix;
      }
      gbp = start_bp; ebp = start_bp;
      ref_write_bit(exp, &ebp, 0); ref_write_bit(exp, &ebp, 0); ref_write_bit(exp, &ebp, 0);
      assert(sj_ent_serialize_tags_encode_r28(NULL, 0u, NULL, 0u, 0, 0u, 1u, 0u,
                                              is_net, got, sizeof(got)*8u, &gbp) == 0);
      assert(gbp == ebp);
      assert(memcmp(got, exp, (ebp + 7u) >> 3) == 0);

      /* Case B: full_sync=1 with 3 tags -> (1, 1, 6b=3, t0, t1, t2), returns 1 */
      {
        const uint32_t cur[3] = { 0x11223344u, 0x55667788u, 0xaabbccddu };
        memset(got, 0, sizeof(got));
        memset(exp, 0, sizeof(exp));
        gbp = start_bp; ebp = start_bp;
        ref_write_bit(exp, &ebp, 1); ref_write_bit(exp, &ebp, 1);
        ref_write_bits_u8(exp, &ebp, 3u, 6u);
        ref_write_u32(exp, &ebp, cur[0], is_net);
        ref_write_u32(exp, &ebp, cur[1], is_net);
        ref_write_u32(exp, &ebp, cur[2], is_net);
        assert(sj_ent_serialize_tags_encode_r28(cur, 3u, NULL, 0u, 0, 1u, 1u, 1u,
                                                is_net, got, sizeof(got)*8u, &gbp) == 1);
        assert(gbp == ebp);
        assert(memcmp(got, exp, (ebp + 7u) >> 3) == 0);
      }

      /* Case C: incremental diff (prev={10,20,30}, cur={10,25,30,40}, full_sync=0):
         Stock emits added-first (25, 40) then common (10, 30) with header (1,1,6b=4)! */
      {
        const uint32_t prev[3] = { 10u, 20u, 30u };
        const uint32_t cur[4]  = { 10u, 25u, 30u, 40u };
        memset(got, 0, sizeof(got));
        memset(exp, 0, sizeof(exp));
        gbp = start_bp; ebp = start_bp;
        ref_write_bit(exp, &ebp, 1); ref_write_bit(exp, &ebp, 1);
        ref_write_bits_u8(exp, &ebp, 4u, 6u);
        ref_write_u32(exp, &ebp, 25u, is_net);
        ref_write_u32(exp, &ebp, 40u, is_net);
        ref_write_u32(exp, &ebp, 10u, is_net);
        ref_write_u32(exp, &ebp, 30u, is_net);
        assert(sj_ent_serialize_tags_encode_r28(cur, 4u, prev, 3u, 1, 1u, 1u, 0u,
                                                is_net, got, sizeof(got)*8u, &gbp) == 1);
        assert(gbp == ebp);
        assert(memcmp(got, exp, (ebp + 7u) >> 3) == 0);
      }

      /* Case D: all tags removed (prev={10,20}, cur={}) -> (0, 1), returns 1 */
      {
        const uint32_t prev[2] = { 10u, 20u };
        memset(got, 0, sizeof(got));
        memset(exp, 0, sizeof(exp));
        gbp = start_bp; ebp = start_bp;
        ref_write_bit(exp, &ebp, 0); ref_write_bit(exp, &ebp, 1);
        assert(sj_ent_serialize_tags_encode_r28(NULL, 0u, prev, 2u, 1, 1u, 1u, 0u,
                                                is_net, got, sizeof(got)*8u, &gbp) == 1);
        assert(gbp == ebp);
        assert(memcmp(got, exp, (ebp + 7u) >> 3) == 0);
      }
    }
  }

  /* Case E: >63 tags triggers clean -1 fallback. */
  {
    uint32_t big[64], bp = 0u;
    uint8_t buf[512];
    memset(big, 0, sizeof(big));
    assert(sj_ent_serialize_tags_encode_r28(big, 64u, NULL, 0u, 0, 1u, 1u, 1u,
                                            0, buf, sizeof(buf)*8u, &bp) == -1);
  }

  /* 71E-4: Fast BitStream Reset+Copy (byte-aligned & non-multiple-of-8 tail masking) */
  {
    uint8_t src[8] = { 0xde, 0xad, 0xbe, 0xff, 0x00, 0x00, 0x00, 0x00 };
    uint8_t dst[8];
    uint32_t d_used = 0u, d_read = 0u, s_read = 0u;

    /* 27 bits = 3 full bytes + top 3 bits of byte 3 (0xff & 0xe0 = 0xe0). */
    memset(dst, 0x55, sizeof(dst));
    assert(sj_bs_fast_copy_reset_r28(dst, 64u, &d_used, &d_read, src, 27u, &s_read) == 1);
    assert(d_used == 27u);
    assert(s_read == 27u);
    assert(dst[0] == 0xde && dst[1] == 0xad && dst[2] == 0xbe && dst[3] == 0xe0);

    /* Non-zero dst_bits_used or non-zero src_read_off -> returns 0 (fallback). */
    assert(sj_bs_fast_copy_reset_r28(dst, 64u, &d_used, &d_read, src, 27u, &s_read) == 0);
    d_used = 0u;
    assert(sj_bs_fast_copy_reset_r28(dst, 64u, &d_used, &d_read, src, 27u, &s_read) == 0);
    s_read = 0u;
    /* Insufficient capacity -> returns 0 (fallback). */
    assert(sj_bs_fast_copy_reset_r28(dst, 16u, &d_used, &d_read, src, 27u, &s_read) == 0);
  }

  printf("  [PASS] 71E rm3_full_pipeline (PostSerialize skip + bit-exact SerializeTags + BS copy)\n");
}

/* =========================================================================
** 71A-Part2: Direct-Bridge Add*, CreateEntity, SetParent(ent), net_entity
** ========================================================================= */
static void test_71a2_spawn_direct_kernels(void)
{
  int dummy_ent = 1, dummy_p1 = 2, dummy_p2 = 3;

  /* 1. Entity:Add* pre-mutation check: ALL 6 conditions required (rehash -> 0!). */
  assert(sj_dir_addcomp_precheck_r28(1, 0, 1, 1, 1, 1) == 1);
  assert(sj_dir_addcomp_precheck_r28(0, 0, 1, 1, 1, 1) == 0); /* no Ents tab */
  assert(sj_dir_addcomp_precheck_r28(1, 1, 1, 1, 1, 1) == 0); /* Ents has MT */
  assert(sj_dir_addcomp_precheck_r28(1, 0, 0, 1, 1, 1) == 0); /* no inst tab */
  assert(sj_dir_addcomp_precheck_r28(1, 0, 1, 0, 1, 1) == 0); /* rehash needed -> bail pre-mutation! */
  assert(sj_dir_addcomp_precheck_r28(1, 0, 1, 1, 0, 1) == 0); /* no MT ref */
  assert(sj_dir_addcomp_precheck_r28(1, 0, 1, 1, 1, 0) == 0); /* factory/clist uncached */

  /* 2. Sim:CreateEntity pre-mutation check: guid range + can_setint_norehash. */
  assert(sj_dir_createent_precheck_r28(1, 0, 100001u, 1, 1, 1) == 1);
  assert(sj_dir_createent_precheck_r28(1, 0, (uint32_t)INT32_MAX, 1, 1, 1) == 1);
  assert(sj_dir_createent_precheck_r28(1, 0, (uint32_t)INT32_MAX + 1u, 1, 1, 1) == 0); /* > INT32_MAX */
  assert(sj_dir_createent_precheck_r28(1, 0, 100001u, 0, 1, 1) == 0); /* rehash needed -> bail pre-mutation! */
  assert(sj_dir_createent_precheck_r28(0, 0, 100001u, 1, 1, 1) == 0);
  assert(sj_dir_createent_precheck_r28(1, 1, 100001u, 1, 1, 1) == 0);
  assert(sj_dir_createent_precheck_r28(1, 0, 100001u, 1, 0, 1) == 0);
  assert(sj_dir_createent_precheck_r28(1, 0, 100001u, 1, 1, 0) == 0);

  /* 3. Entity:SetParent(parent_ent_or_nil) pre-flush soundness guard. */
  assert(sj_dir_setparent_decide_r28(NULL, NULL, &dummy_p1, 1u) == 0);          /* dead ent -> no-op */
  assert(sj_dir_setparent_decide_r28(&dummy_ent, &dummy_p1, &dummy_p1, 0u) == 0); /* identical parent -> no-op even post-flush */
  assert(sj_dir_setparent_decide_r28(&dummy_ent, NULL, NULL, 0u) == 0);         /* nil->nil no-op */
  assert(sj_dir_setparent_decide_r28(&dummy_ent, NULL, &dummy_p1, 1u) == 1);    /* pre-flush SetParent(ent) -> direct! */
  assert(sj_dir_setparent_decide_r28(&dummy_ent, &dummy_p1, NULL, 1u) == 1);    /* pre-flush SetParent(nil) -> direct! */
  assert(sj_dir_setparent_decide_r28(&dummy_ent, &dummy_p1, &dummy_p2, 0u) == -1); /* post-flush -> bail! */
  assert(sj_dir_setparent_decide_r28(&dummy_ent, NULL, &dummy_p1, 0u) == -1);   /* post-flush -> bail! */
  assert(sj_dir_setparent_decide_r28(&dummy_ent, NULL, &dummy_ent, 1u) == -1);  /* self-parent -> bail! */

  /* 4. net_entity:set(inst) NetID extraction (NULL/no-net -> UINT64_MAX, else net+0x28). */
  {
    uint8_t mock_ent[0x200];
    uint8_t mock_net[0x40];
    memset(mock_ent, 0, sizeof(mock_ent));
    memset(mock_net, 0, sizeof(mock_net));
    assert(sj_nv_entity_extract_netid_r28(NULL) == UINT64_MAX);
    assert(sj_nv_entity_extract_netid_r28(mock_ent) == UINT64_MAX); /* no cNetworkComponent */
    *(uint64_t *)(mock_net + 0x28) = 0x123456789abcdef0ULL;
    *(void **)(mock_ent + 0x1b8) = mock_net;
    assert(sj_nv_entity_extract_netid_r28(mock_ent) == 0x123456789abcdef0ULL);
  }

  printf("  [PASS] 71A-Part2 spawn_direct_kernels (Add* + CreateEntity + SetParent + net_entity)\n");
}

/* =========================================================================
** 71F: Variadic Physics:SetCollisionMask combiner + ABA lua_close check
** ========================================================================= */
static void test_71f_phys_mask_and_aba(void)
{
  uint32_t m1[1] = { 0x0004u };
  uint32_t m6[6] = { 0x0001u, 0x0002u, 0x0010u, 0x0040u, 0x0100u, 0x0400u };
  uint32_t before = sj_dst_opt_lua_close_reset_count();

  assert(sj_phys_pack_coll_mask_r28(NULL, 0) == 0);
  assert(sj_phys_pack_coll_mask_r28(m1, 1) == 0x0004);
  assert(sj_phys_pack_coll_mask_r28(m6, 6) == (int16_t)0x0553);

  sj_dst_opt_on_lua_close(NULL);
  assert(sj_dst_opt_lua_close_reset_count() == before + 1u);

  printf("  [PASS] 71F phys_pack_coll_mask + lua_close ABA reset\n");
}

/* =========================================================================
** RM3 Cookie & 11-Component End-to-End Hook Regression Tests:
**   1. Multi-tick ShardClient lifecycle (xiaoweigod auto-pause repro)
**   2. Same-tick dec==2 clean-skip + BitStream::Reset() mode-switch
**   3. Muted SoundEmitter (0-bit Serialize) & Transform+Follower rollback/clean
** ========================================================================= */
typedef struct SjLinUtRm3Env {
  uintptr_t pie_base;
  int (*orig_send_ser)(void *conn, void *lsr, void *sp,
                       uint64_t a4, int a5, void *rm3, uint64_t a7);
  int (*orig_nc_ser)(void *net, void *sp);
  void (*orig_nc_postser)(void *rep);
} SjLinUtRm3Env;

extern int sj_opt_ut_rm3_send_serialize(const SjLinUtRm3Env *env,
                                        void *conn, void *lsr, void *sp,
                                        uint64_t a4, int a5, void *rm3,
                                        uint64_t a7);
extern int sj_opt_ut_rm3_netcomp_serialize(const SjLinUtRm3Env *env,
                                           void *net_ptr, void *sp_ptr);
extern void sj_opt_ut_rm3_netcomp_postser(const SjLinUtRm3Env *env,
                                          void *rep_ptr);

static const SjLinUtRm3Env *g_lin_rm3_active_env = NULL;

typedef struct MockLinShardCliState {
  int pending_players;
  int merged_players;
  int player_wire_dirty;
  int ser_calls;
  int postser_calls;
} MockLinShardCliState;

static MockLinShardCliState g_mock_lin_sc;

typedef struct MockLinTrFollState {
  int tr_ser_calls;
  int tr_postser_calls;
  int foll_dirty;
  int foll_ser_bits;
} MockLinTrFollState;

static MockLinTrFollState g_mock_lin_tf;
static int g_mock_lin_snd_ser_calls = 0;

/* Exact mirror of Linux ShardClient::Serialize (0xf5b20..0xf5c68):
   - When +0x41 != 0, skips Merge() even if +0x40 != 0!
   - When +0x41 == 0 and +0x40 == 0 (quiet tick), mutates +0x41 = 1 and writes 0 bits.
   - When +0x41 == 0 and +0x40 != 0, runs Merge() (+0x40 = 0, +0x41 = 1, merges pending). */
static void mock_lin_shardcli_serialize(void *net_if, void *bs_ptr, uint8_t full_sync)
{
  uint8_t *sc = (uint8_t *)net_if;
  uint8_t *bs = (uint8_t *)bs_ptr;
  g_mock_lin_sc.ser_calls++;
  if (sc[0x41] == 0u) {
    if (sc[0x40] == 0u) {
      sc[0x41] = 1u;
      if (!full_sync)
        return; /* Quiet incremental tick: +0x41 mutated to 1, 0 bits emitted! */
    } else {
      /* Merge() (0xf51f0): consumes pending players into active map & sets +0x41=1 */
      sc[0x40] = 0u;
      sc[0x41] = 1u;
      if (g_mock_lin_sc.pending_players > 0) {
        g_mock_lin_sc.merged_players += g_mock_lin_sc.pending_players;
        g_mock_lin_sc.pending_players = 0;
        g_mock_lin_sc.player_wire_dirty = 1;
      }
    }
  }
  if (full_sync || g_mock_lin_sc.player_wire_dirty) {
    uint32_t bits = *(uint32_t *)(bs + 0x00);
    uint8_t *data = *(uint8_t **)(bs + 0x10);
    data[bits >> 3] = (uint8_t)g_mock_lin_sc.merged_players;
    *(uint32_t *)(bs + 0x00) = bits + 8u;
  }
}

/* Exact mirror of Linux ShardClient::PostSerialize (0xf5dd0..0xf5e2a):
   clears per-player wire dirty flags and executes `mov WORD PTR [+0x40], 0`. */
static void mock_lin_shardcli_postser(void *net_if)
{
  uint8_t *sc = (uint8_t *)net_if;
  g_mock_lin_sc.postser_calls++;
  g_mock_lin_sc.player_wire_dirty = 0;
  sc[0x40] = 0u;
  sc[0x41] = 0u;
}

/* Muted SoundEmitter::Serialize: emits 0 bits when muted & dirty == 0x01. */
static void mock_lin_sound_serialize(void *net_if, void *bs_ptr, uint8_t full_sync)
{
  uint8_t *snd = (uint8_t *)net_if;
  uint8_t *bs = (uint8_t *)bs_ptr;
  g_mock_lin_snd_ser_calls++;
  if (snd[SJ_SOUND_LIN_OFF_MUTED] != 0u && !full_sync)
    return; /* 0 bits written while dirty_rep_flags (+0x83) == 0x01! */
  *(uint32_t *)(bs + 0x00) += 8u;
}

/* Transform::Serialize with active Follower (mirrors 0x153300):
   - Masks dirty flags with 0xef9e when follower->target_ent != NULL.
   - If masked tr flags == 0 and follower is clean, rolls back BitStream (0 bits)!
   - If follower is dirty, emits follower payload bits. */
static void mock_lin_transform_serialize(void *net_if, void *bs_ptr, uint8_t full_sync)
{
  uint8_t *tr = (uint8_t *)net_if;
  uint8_t *bs = (uint8_t *)bs_ptr;
  uint32_t saved_bits = *(uint32_t *)(bs + 0x00);
  uint16_t flags = *(uint16_t *)(tr + SJ_TR_LIN_OFF_DIRTY_REP_FLAGS);
  const uint8_t *foll = *(const uint8_t **)(tr + SJ_TR_LIN_OFF_FOLLOWER_COMP);
  if (full_sync)
    flags |= *(uint16_t *)(tr + SJ_TR_LIN_OFF_PRIOR_REP_FLAGS);
  g_mock_lin_tf.tr_ser_calls++;
  if (foll != NULL && *(void *const *)(foll + SJ_FOLLOWER_LIN_OFF_TARGET_ENT) != NULL) {
    flags &= 0xef9eu;
    if (flags == 0u && !full_sync && !g_mock_lin_tf.foll_dirty) {
      /* SetWriteOffset(saved_bits) 0-bit rollback while tr->dirty == 0x0001! */
      *(uint32_t *)(bs + 0x00) = saved_bits;
      return;
    }
    if (full_sync || g_mock_lin_tf.foll_dirty) {
      *(uint32_t *)(bs + 0x00) = saved_bits + (uint32_t)g_mock_lin_tf.foll_ser_bits;
      return;
    }
  }
  if (flags != 0u)
    *(uint32_t *)(bs + 0x00) = saved_bits + 16u;
}

static void mock_lin_transform_postser(void *net_if)
{
  uint8_t *tr = (uint8_t *)net_if;
  uint16_t d = *(uint16_t *)(tr + SJ_TR_LIN_OFF_DIRTY_REP_FLAGS);
  g_mock_lin_tf.tr_postser_calls++;
  g_mock_lin_tf.foll_dirty = 0;
  *(uint16_t *)(tr + SJ_TR_LIN_OFF_PRIOR_REP_FLAGS) |= (uint16_t)(d & 0xef9fu);
  *(uint16_t *)(tr + SJ_TR_LIN_OFF_DIRTY_REP_FLAGS) = 0u;
}

static void mock_lin_anim_serialize(void *net_if, void *bs_ptr, uint8_t full_sync)
{
  uint8_t *as = (uint8_t *)net_if;
  uint8_t *bs = (uint8_t *)bs_ptr;
  uint32_t fl = *(uint32_t *)(as + SJ_ANIM_LIN_OFF_DIRTY_REP_FLAGS);
  if (full_sync)
    fl |= *(uint32_t *)(as + SJ_ANIM_LIN_OFF_PRIOR_REP_FLAGS);
  if (fl != 0u)
    *(uint32_t *)(bs + 0x00) += 16u;
}

/* Mock stock cNetworkComponent::Serialize fallback (0xe6000):
   handles mode-mismatch BitStream::Reset() (0xe6610) zeroing readOffset = 0,
   then re-enters sj_netcomp_serialize_hook with last_mode == 0! */
static int mock_lin_orig_nc_serialize(void *net_ptr, void *sp_ptr)
{
  uint8_t *net = (uint8_t *)net_ptr;
  uint8_t *sp = (uint8_t *)sp_ptr;
  uint8_t *bs = net + SJ_NETCOMP_LIN_OFF_BITSTREAM;
  int is_init = (*(uint64_t *)(sp + 0x150) == 0ULL) ? 1 : 0;
  uint32_t opp_mode = is_init ? 2u : 1u;
  uint32_t cur_mode = *(uint32_t *)(net + SJ_NETCOMP_LIN_OFF_LAST_SER_MODE);
  if (cur_mode == opp_mode) {
    /* Exact 0xe6610: last_mode = 0; BitStream::Reset() (bitsUsed=0, readOffset=0)! */
    *(uint32_t *)(net + SJ_NETCOMP_LIN_OFF_LAST_SER_MODE) = 0u;
    *(uint32_t *)(bs + 0x00) = 0u;
    *(uint32_t *)(bs + 0x08) = 0u;
    return sj_opt_ut_rm3_netcomp_serialize(g_lin_rm3_active_env, net_ptr, sp_ptr);
  }
  if (cur_mode != 0u)
    return (*(uint32_t *)(bs + 0x00) != 0u) ? 1 : 5;
  return sj_opt_ut_rm3_netcomp_serialize(g_lin_rm3_active_env, net_ptr, sp_ptr);
}

static int mock_lin_orig_send_serialize(void *conn, void *lsr, void *sp,
                                        uint64_t a4, int a5, void *rm3, uint64_t a7)
{
  uint8_t *rep = *(uint8_t **)lsr;
  uint8_t *net = rep - SJ_NETCOMP_LIN_OFF_REPLICA_SUBOBJ;
  (void)conn; (void)a4; (void)a5; (void)rm3; (void)a7;
  return sj_opt_ut_rm3_netcomp_serialize(g_lin_rm3_active_env, net, sp);
}

static void test_rm3_cookie_and_shardclient_regressions(void)
{
  const size_t pie_sz = 0x680000UL;
  uint8_t *pie = (uint8_t *)mmap(NULL, pie_sz,
                                 PROT_READ | PROT_WRITE | PROT_EXEC,
                                 MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  uintptr_t base;
  uint8_t mock_nm[0x320];
  uint8_t net[0x340], ent[0x240], bs_data[256], sp_inc[0x180], sp_init[0x180];
  uint8_t comp_tr[0x200], comp_foll[0x90], comp_shd[0x60], comp_snd[0x100], comp_as[0x120];
  uint8_t p88_vec[0x18];
  void *comps[3];
  void *lsr_slot = NULL;
  uint8_t *rep, *bs;
  SjLinUtRm3Env env;

  assert(pie != MAP_FAILED);
  base = (uintptr_t)pie;

  /* Place tiny valid x86-64 SysV stubs at stock C++ helper RVAs in our RWX mock PIE */
  pie[DST_OFF_BS_WRITE_BITS]      = 0xc3u; /* ret */
  pie[DST_OFF_ENT_SERIALIZE_FN]   = 0xc3u; /* ret */
  pie[DST_OFF_ENT_POST_SERIALIZE] = 0xc3u; /* ret */
  /* GetNetworkInterface_Self: mov rax, rdi; ret */
  pie[DST_OFF_COMP_GETNET_SELF + 0] = 0x48u;
  pie[DST_OFF_COMP_GETNET_SELF + 1] = 0x89u;
  pie[DST_OFF_COMP_GETNET_SELF + 2] = 0xf8u;
  pie[DST_OFF_COMP_GETNET_SELF + 3] = 0xc3u;
  /* GetNetworkInterface_Null & Uses32BitSize_False: xor eax, eax; ret */
  pie[DST_OFF_COMP_GETNET_NULL + 0]  = 0x31u;
  pie[DST_OFF_COMP_GETNET_NULL + 1]  = 0xc0u;
  pie[DST_OFF_COMP_GETNET_NULL + 2]  = 0xc3u;
  pie[DST_OFF_COMP_USES32_FALSE + 0] = 0x31u;
  pie[DST_OFF_COMP_USES32_FALSE + 1] = 0xc0u;
  pie[DST_OFF_COMP_USES32_FALSE + 2] = 0xc3u;

  memset(mock_nm, 0, sizeof(mock_nm));
  *(uint8_t **)(pie + DST_OFF_NM_GLOBAL_PTR) = mock_nm;
  pie[DST_OFF_BS_NETORDER_GUARD] = 1u;
  pie[DST_OFF_BS_NETORDER_FLAG]  = 1u;

  /* Populate component vtables (GetNetworkInterface @ +0x88, Uses32BitSize @ +0x98,
     Serialize @ +0xa0, PostSerialize @ +0xb0) */
  {
    void **vt_tr  = (void **)(pie + DST_OFF_VTBL_COMP_TRANSFORM);
    void **vt_shd = (void **)(pie + DST_OFF_VTBL_COMP_SHARDCLIENT);
    void **vt_snd = (void **)(pie + DST_OFF_VTBL_COMP_SOUNDEMITTER);
    void **vt_as  = (void **)(pie + DST_OFF_VTBL_COMP_ANIMSTATE);

    vt_tr[17]  = (void *)(base + DST_OFF_COMP_GETNET_SELF);
    vt_tr[19]  = (void *)(base + DST_OFF_COMP_USES32_FALSE);
    vt_tr[20]  = (void *)(uintptr_t)mock_lin_transform_serialize;
    vt_tr[22]  = (void *)(uintptr_t)mock_lin_transform_postser;

    vt_shd[17] = (void *)(base + DST_OFF_COMP_GETNET_SELF);
    vt_shd[19] = (void *)(base + DST_OFF_COMP_USES32_FALSE);
    vt_shd[20] = (void *)(uintptr_t)mock_lin_shardcli_serialize;
    vt_shd[22] = (void *)(uintptr_t)mock_lin_shardcli_postser;

    vt_snd[17] = (void *)(base + DST_OFF_COMP_GETNET_SELF);
    vt_snd[19] = (void *)(base + DST_OFF_COMP_USES32_FALSE);
    vt_snd[20] = (void *)(uintptr_t)mock_lin_sound_serialize;

    vt_as[17]  = (void *)(base + DST_OFF_COMP_GETNET_SELF);
    vt_as[19]  = (void *)(base + DST_OFF_COMP_USES32_FALSE);
    vt_as[20]  = (void *)(uintptr_t)mock_lin_anim_serialize;
  }

  memset(&env, 0, sizeof(env));
  env.pie_base = base;
  env.orig_send_ser = mock_lin_orig_send_serialize;
  env.orig_nc_ser = mock_lin_orig_nc_serialize;
  g_lin_rm3_active_env = &env;

  memset(sp_inc, 0, sizeof(sp_inc));
  *(uint64_t *)(sp_inc + 0x150) = 100ULL; /* incremental (whenLastSerialized != 0) */
  memset(sp_init, 0, sizeof(sp_init));
  *(uint64_t *)(sp_init + 0x150) = 0ULL;  /* initial fullSync */

  /* -----------------------------------------------------------------------
   * Regression 1: Multi-tick ShardClient lifecycle (xiaoweigod auto-pause bug)
   *   Tick 0: Player 1 joins (+0x40=1) -> Serialize merges -> PostSerialize resets +0x41=0
   *   Tick 1: Quiet tick (+0x40=0, +0x41=0) -> ShardClient::Serialize mutates +0x41=1
   *           and writes 0 bits -> PostSerialize MUST NOT skip, resetting +0x41=0!
   *   Tick 2: Player 2 joins (+0x40=1) -> Merge() runs cleanly & merges Player 2!
   * ----------------------------------------------------------------------- */
  memset(net, 0, sizeof(net));
  memset(ent, 0, sizeof(ent));
  memset(bs_data, 0, sizeof(bs_data));
  memset(comp_tr, 0, sizeof(comp_tr));
  memset(comp_shd, 0, sizeof(comp_shd));
  memset(&g_mock_lin_sc, 0, sizeof(g_mock_lin_sc));
  memset(&g_mock_lin_tf, 0, sizeof(g_mock_lin_tf));

  *(void **)comp_tr  = (void *)(pie + DST_OFF_VTBL_COMP_TRANSFORM);
  *(void **)comp_shd = (void *)(pie + DST_OFF_VTBL_COMP_SHARDCLIENT);
  comps[0] = comp_tr;
  comps[1] = comp_shd;
  *(void ***)(ent + SJ_ENT_LIN_OFF_COMPS_BEGIN) = &comps[0];
  *(void ***)(ent + SJ_ENT_LIN_OFF_COMPS_END)   = &comps[2];
  *(void **)(ent + SJ_ENT_LIN_OFF_NET_COMP)     = net;
  ent[SJ_ENT_LIN_OFF_NV_DIRTY_REARM]            = SJ_ENT_NV_REARM_CLEAN_VAL;

  rep = net + SJ_NETCOMP_LIN_OFF_REPLICA_SUBOBJ;
  bs  = net + SJ_NETCOMP_LIN_OFF_BITSTREAM;
  *(void **)rep = (void *)(pie + DST_OFF_NETCOMP_VTBL + 0x150UL);
  *(uint64_t *)(rep + 0x08) = 42ULL; /* valid NetworkID */
  *(void **)(net + SJ_NETCOMP_LIN_OFF_OWNER_ENT) = ent;
  *(uint32_t *)(bs + 0x04) = (uint32_t)(sizeof(bs_data) * 8u);
  *(uint8_t **)(bs + 0x10) = bs_data;
  lsr_slot = rep;

  /* Tick 0: Player 1 joins */
  g_mock_lin_sc.pending_players = 1;
  comp_shd[0x40] = 1u;
  assert(sj_opt_ut_rm3_send_serialize(&env, NULL, &lsr_slot, sp_init, 0, 0, NULL, 1) == 1);
  assert(g_mock_lin_sc.merged_players == 1);
  assert(comp_shd[0x41] == 1u);
  sj_opt_ut_rm3_netcomp_postser(&env, rep);
  assert(comp_shd[0x40] == 0u && comp_shd[0x41] == 0u);
  assert(ent[SJ_ENT_LIN_OFF_NV_DIRTY_REARM] == SJ_ENT_NV_REARM_CLEAN_VAL);

  /* Tick 1: Quiet incremental tick (+0x40 == 0, +0x41 == 0) -> 0 bits emitted, +0x41 set to 1 */
  assert(sj_opt_ut_rm3_send_serialize(&env, NULL, &lsr_slot, sp_inc, 0, 0, NULL, 2) == 5);
  assert(g_mock_lin_sc.ser_calls == 2);
  assert(comp_shd[0x41] == 1u); /* mutated by ShardClient::Serialize! */
  assert(*(uint32_t *)(net + SJ_NETCOMP_LIN_OFF_LAST_SER_MODE) == 2u);
  assert(*(uint32_t *)(bs + 0x00) == 0u);
  assert(*(uint32_t *)(bs + 0x08) == 0u); /* NO clean-skip cookie because Serialize ran! */
  sj_opt_ut_rm3_netcomp_postser(&env, rep);
  assert(g_mock_lin_sc.postser_calls == 2);
  assert(comp_shd[0x41] == 0u && comp_shd[0x40] == 0u); /* MUST be reset to 0! */

  /* Tick 2: Player 2 joins (+0x40 == 1) -> Merge() MUST run and merge Player 2! */
  g_mock_lin_sc.pending_players = 1;
  comp_shd[0x40] = 1u;
  assert(sj_opt_ut_rm3_send_serialize(&env, NULL, &lsr_slot, sp_inc, 0, 0, NULL, 3) == 1);
  assert(g_mock_lin_sc.merged_players == 2);
  assert(g_mock_lin_sc.pending_players == 0);
  sj_opt_ut_rm3_netcomp_postser(&env, rep);
  assert(comp_shd[0x41] == 0u && comp_shd[0x40] == 0u);

  /* Defense-in-depth: even if ShardClient starts a tick with +0x41 == 1 and +0x40 == 0,
     comp_is_clean_r20 returns 0 so dec==2 is NEVER taken and PostSerialize heals +0x41=0! */
  comp_shd[0x41] = 1u;
  comp_shd[0x40] = 0u;
  assert(sj_opt_ut_rm3_send_serialize(&env, NULL, &lsr_slot, sp_inc, 0, 0, NULL, 4) == 5);
  assert(*(uint32_t *)(bs + 0x08) == 0u);
  sj_opt_ut_rm3_netcomp_postser(&env, rep);
  assert(comp_shd[0x41] == 0u);

  /* -----------------------------------------------------------------------
   * Regression 2: Same-tick dec == 2 clean-skip followed by BitStream::Reset()
   *               mode-switch for a newly joined client -> full PostSerialize!
   * ----------------------------------------------------------------------- */
  memset(comp_as, 0, sizeof(comp_as));
  *(void **)comp_as = (void *)(pie + DST_OFF_VTBL_COMP_ANIMSTATE);
  *(uint32_t *)(comp_as + SJ_ANIM_LIN_OFF_PLAY_MODE) = 1u; /* playing -> PostSer sets bit 0x04 */
  comps[0] = comp_tr;
  comps[1] = comp_as;

  /* 2A: Pure all-clean tick across 2 incremental clients -> stamps COOKIE & O(1)-skips PostSer */
  *(uint32_t *)(comp_as + SJ_ANIM_LIN_OFF_PRIOR_REP_FLAGS) = 0u;
  assert(sj_opt_ut_rm3_send_serialize(&env, NULL, &lsr_slot, sp_inc, 0, 0, NULL, 5) == 1);
  assert(*(uint32_t *)(net + SJ_NETCOMP_LIN_OFF_LAST_SER_MODE) == 2u);
  assert(*(uint32_t *)(bs + 0x08) == SJ_RM3_BS_CLEAN_SKIP_COOKIE);
  /* 2nd incremental client hits dec == 1 and preserves COOKIE */
  assert(sj_opt_ut_rm3_send_serialize(&env, NULL, &lsr_slot, sp_inc, 0, 0, NULL, 5) == 1);
  assert(*(uint32_t *)(bs + 0x08) == SJ_RM3_BS_CLEAN_SKIP_COOKIE);
  sj_opt_ut_rm3_netcomp_postser(&env, rep);
  /* O(1) skipped component PostSerialize loop (AnimState prior_rep_flags untouched == 0),
     reset mode & cookie to 0, and preserved entity 0x02 NetVar re-arm! */
  assert(*(uint32_t *)(comp_as + SJ_ANIM_LIN_OFF_PRIOR_REP_FLAGS) == 0u);
  assert(*(uint32_t *)(net + SJ_NETCOMP_LIN_OFF_LAST_SER_MODE) == 0u);
  assert(*(uint32_t *)(bs + 0x08) == 0u);
  assert(ent[SJ_ENT_LIN_OFF_NV_DIRTY_REARM] == SJ_ENT_NV_REARM_CLEAN_VAL);

  /* 2B: Same-tick Client 1 dec==2 (stamps COOKIE) -> Client 2 newly joined (is_initial=1,
         BitStream::Reset zeroes readOffset=0) -> Client 3 incremental (mode-switches back
         to last_mode=2, 0 bits, readOffset=0) -> PostSerialize MUST run full loop! */
  assert(sj_opt_ut_rm3_send_serialize(&env, NULL, &lsr_slot, sp_inc, 0, 0, NULL, 6) == 1);
  assert(*(uint32_t *)(bs + 0x08) == SJ_RM3_BS_CLEAN_SKIP_COOKIE);
  /* Client 2: newly joined initial sync -> mode mismatch zeroes cookie! */
  assert(sj_opt_ut_rm3_send_serialize(&env, NULL, &lsr_slot, sp_init, 0, 0, NULL, 6) == 5);
  assert(*(uint32_t *)(net + SJ_NETCOMP_LIN_OFF_LAST_SER_MODE) == 1u);
  assert(*(uint32_t *)(bs + 0x08) == 0u);
  /* Client 3: incremental sync -> mode-switches back to last_mode == 2 with 0 bits & readOffset == 0 */
  assert(sj_opt_ut_rm3_send_serialize(&env, NULL, &lsr_slot, sp_inc, 0, 0, NULL, 6) == 5);
  assert(*(uint32_t *)(net + SJ_NETCOMP_LIN_OFF_LAST_SER_MODE) == 2u);
  assert(*(uint32_t *)(bs + 0x00) == 0u && *(uint32_t *)(bs + 0x08) == 0u);
  sj_opt_ut_rm3_netcomp_postser(&env, rep);
  /* Proof full component PostSerialize loop executed: AnimState prior_rep_flags got bit 0x04! */
  assert((*(uint32_t *)(comp_as + SJ_ANIM_LIN_OFF_PRIOR_REP_FLAGS) & 4u) == 4u);

  /* -----------------------------------------------------------------------
   * Regression 3A: Muted SoundEmitter (mMuted=1, dirty=0x01, 0 bits written)
   * ----------------------------------------------------------------------- */
  memset(comp_snd, 0, sizeof(comp_snd));
  memset(p88_vec, 0, sizeof(p88_vec));
  *(void **)comp_snd = (void *)(pie + DST_OFF_VTBL_COMP_SOUNDEMITTER);
  *(void **)(p88_vec + 0x00) = (void *)0x1000UL;
  *(void **)(p88_vec + 0x08) = (void *)0x1000UL; /* empty param_sounds */
  *(void **)(comp_snd + SJ_SOUND_LIN_OFF_PARAM_SOUNDS) = p88_vec;
  comp_snd[SJ_SOUND_LIN_OFF_MUTED] = 1u;
  comp_snd[SJ_SOUND_LIN_OFF_DIRTY_REP_FLAGS] = 0x01u;
  comps[0] = comp_snd;
  *(void ***)(ent + SJ_ENT_LIN_OFF_COMPS_END) = &comps[1];
  g_mock_lin_snd_ser_calls = 0;

  assert(sj_opt_ut_rm3_send_serialize(&env, NULL, &lsr_slot, sp_inc, 0, 0, NULL, 7) == 5);
  assert(g_mock_lin_snd_ser_calls == 1);
  assert(*(uint32_t *)(bs + 0x00) == 0u && *(uint32_t *)(bs + 0x08) == 0u);
  sj_opt_ut_rm3_netcomp_postser(&env, rep);
  /* PostSerialize MUST have cleared dirty_rep_flags so next tick clean-skips! */
  assert(comp_snd[SJ_SOUND_LIN_OFF_DIRTY_REP_FLAGS] == 0u);
  assert(sj_opt_ut_rm3_send_serialize(&env, NULL, &lsr_slot, sp_inc, 0, 0, NULL, 8) == 1);
  assert(g_mock_lin_snd_ser_calls == 1); /* dec == 2 clean-skipped on next tick! */
  assert(*(uint32_t *)(bs + 0x08) == SJ_RM3_BS_CLEAN_SKIP_COOKIE);
  sj_opt_ut_rm3_netcomp_postser(&env, rep);

  /* -----------------------------------------------------------------------
   * Regression 3B & 3C: Transform + Follower 0-bit rollback (tr->dirty=0x0001)
   *                     AND tr->dirty=0 with active Follower target
   * ----------------------------------------------------------------------- */
  memset(comp_tr, 0, sizeof(comp_tr));
  memset(comp_foll, 0, sizeof(comp_foll));
  *(void **)comp_tr = (void *)(pie + DST_OFF_VTBL_COMP_TRANSFORM);
  *(void **)(comp_tr + SJ_TR_LIN_OFF_FOLLOWER_COMP) = comp_foll;
  *(void **)(comp_foll + SJ_FOLLOWER_LIN_OFF_TARGET_ENT) = ent; /* active follower target */
  comps[0] = comp_tr;
  *(void ***)(ent + SJ_ENT_LIN_OFF_COMPS_END) = &comps[1];
  memset(&g_mock_lin_tf, 0, sizeof(g_mock_lin_tf));

  /* 3B: tr->dirty = 0x0001, follower clean -> 0-bit SetWriteOffset(0) rollback -> PostSer clears tr->dirty! */
  *(uint16_t *)(comp_tr + SJ_TR_LIN_OFF_DIRTY_REP_FLAGS) = 0x0001u;
  g_mock_lin_tf.foll_dirty = 0;
  assert(sj_opt_ut_rm3_send_serialize(&env, NULL, &lsr_slot, sp_inc, 0, 0, NULL, 9) == 5);
  assert(g_mock_lin_tf.tr_ser_calls == 1);
  assert(*(uint32_t *)(bs + 0x00) == 0u && *(uint32_t *)(bs + 0x08) == 0u);
  sj_opt_ut_rm3_netcomp_postser(&env, rep);
  assert(g_mock_lin_tf.tr_postser_calls == 1);
  assert(*(uint16_t *)(comp_tr + SJ_TR_LIN_OFF_DIRTY_REP_FLAGS) == 0u);

  /* 3C: tr->dirty = 0, follower target active & foll_dirty = 1 -> MUST NOT clean-skip! */
  g_mock_lin_tf.foll_dirty = 1;
  g_mock_lin_tf.foll_ser_bits = 24;
  assert(sj_netcomp_comp_is_clean_r20(comp_tr, base) == 0);
  assert(sj_opt_ut_rm3_send_serialize(&env, NULL, &lsr_slot, sp_inc, 0, 0, NULL, 10) == 1);
  assert(g_mock_lin_tf.tr_ser_calls == 2);
  sj_opt_ut_rm3_netcomp_postser(&env, rep);
  assert(g_mock_lin_tf.tr_postser_calls == 2 && g_mock_lin_tf.foll_dirty == 0);

  g_lin_rm3_active_env = NULL;
  munmap(pie, pie_sz);
  printf("  [PASS] RM3 cookie + ShardClient multi-tick + mode-switch + muted SoundEmitter + Transform/Follower\n");
}

int main(void)
{
  printf("Running StarveJIT Round 28B Linux Server Engine Opt unit tests...\n");
  test_71a2_spawn_direct_kernels();
  test_71b_server_sleep_pred_eval();
  test_71c1_dbvt_collide_tv_sse2();
  test_71c2_color_constraints_128();
  test_71d_nv_evstr_slab_and_cstr_len();
  test_71e_rm3_full_pipeline();
  test_71f_phys_mask_and_aba();
  test_rm3_cookie_and_shardclient_regressions();
  printf("ALL Round 28B unit tests PASSED!\n");
  return 0;
}
