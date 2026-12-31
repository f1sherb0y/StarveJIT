/*
** Standalone ASan/UBSan unit tests for Track 19B (Round 19, Opts 62A-62D)
** Linux Server C++ engine precision optimizations in dst/sj_dst_opt_linux.c.
*/

#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STARVEJIT_OPT_UNIT_TEST 1
#include "sj_dst_opt_linux.h"
#include "builds/active_meta.inc"
#include "builds/active_linux_rvas.inc"

/* ------------------------------------------------------------------------- */
/* 1. Opt 62A: Bounded read-only __index metatable-chain decision kernel     */
/* ------------------------------------------------------------------------- */
static void test_pw_ro_chain_decide(void)
{
  int has_key, has_mt, idx_kind, depth;
  const int max_depth = 6;
  int total = 0;

  for (has_key = 0; has_key <= 1; has_key++) {
    for (has_mt = 0; has_mt <= 1; has_mt++) {
      for (idx_kind = 0; idx_kind <= 3; idx_kind++) {
        for (depth = 0; depth <= max_depth; depth++) {
          int got = sj_pw_ro_chain_decide_step(has_key, has_mt, idx_kind, depth, max_depth);
          int exp;
          if (has_key) {
            exp = 0;
          } else if (!has_mt) {
            exp = 1;
          } else if (idx_kind == 0) {
            exp = 1;
          } else if (depth + 1 >= max_depth) {
            exp = 0;
          } else if (idx_kind == 1) {
            exp = 2;
          } else if (idx_kind == 2) {
            exp = 3;
          } else {
            exp = 0;
          }
          assert(got == exp);
          total++;
        }
      }
    }
  }
  assert(total == 2 * 2 * 4 * 7);

  /* Concrete DST EntityScript pattern (the exact R18 bug fix!):
     Depth 0: inst -> has_key=0, has_mt=1 (EntityScript), idx_kind=1 (table) -> 2 (follow)
     Depth 1: EntityScript -> has_key=0, has_mt=1 ({__call=...}), idx_kind=0 (no __index!) -> 1 (SAFE!) */
  assert(sj_pw_ro_chain_decide_step(0, 1, 1, 0, 6) == 2);
  assert(sj_pw_ro_chain_decide_step(0, 1, 0, 1, 6) == 1);

  /* Class(props) property-setter component -> returns 3 (check "_" + advance to mt) */
  assert(sj_pw_ro_chain_decide_step(0, 1, 2, 0, 6) == 3);
  /* Custom mod __index function -> returns 0 (clean fallback) */
  assert(sj_pw_ro_chain_decide_step(0, 1, 3, 0, 6) == 0);
  /* Cycle hits depth cap (depth=5, max=6) -> returns 0 (clean fallback) */
  assert(sj_pw_ro_chain_decide_step(0, 1, 1, 5, 6) == 0);

  printf("  [PASS] test_pw_ro_chain_decide (%d truth-table cases)\n", total);
}

/* ------------------------------------------------------------------------- */
/* 2. Opt 62B-1 & 62B-3: Ambient luminance + GCstr-keyed tag-hash cache      */
/* ------------------------------------------------------------------------- */
static void test_ambient_lum_and_str_cache(void)
{
  /* 62B-1: Ambient luminance exact match to 0x19c6a0 */
  assert(sj_sim_ambient_lum_f32(0, 0, 0) == 0.0f);
  assert(fabsf(sj_sim_ambient_lum_f32(255, 0, 0) - 1.0f) < 1e-6f);
  assert(fabsf(sj_sim_ambient_lum_f32(0, 255, 0) - 1.0f) < 1e-6f);
  assert(fabsf(sj_sim_ambient_lum_f32(0, 0, 255) - 1.0f) < 1e-6f);
  assert(fabsf(sj_sim_ambient_lum_f32(255, 255, 255) - sqrtf(3.0f)) < 1e-5f);
  {
    uint8_t r = 180, g = 140, b = 95;
    float exp = sqrtf((180.0f / 255.0f) * (180.0f / 255.0f) +
                      (140.0f / 255.0f) * (140.0f / 255.0f) +
                      (95.0f  / 255.0f) * (95.0f  / 255.0f));
    assert(fabsf(sj_sim_ambient_lum_f32(r, g, b) - exp) < 1e-6f);
  }

  /* 62B-3: GCstr-keyed tag-hash cache */
  {
    SjFeStrHashSlot *cache = (SjFeStrHashSlot *)calloc(SJ_FE_STR_HASH_CACHE_SIZE,
                                                       sizeof(SjFeStrHashSlot));
    int s1 = 1, s2 = 2;
    char slab_buf[64];
    uint32_t out = 0;

    assert(cache != NULL);
    /* NULL safety */
    assert(sj_fe_str_hash_lookup(NULL, &s1, 1u, 2u, "ab", &out) == 0);
    assert(sj_fe_str_hash_lookup(cache, NULL, 1u, 2u, "ab", &out) == 0);
    assert(sj_fe_str_hash_lookup(cache, &s1, 1u, 2u, NULL, &out) == 0);
    assert(sj_fe_str_hash_lookup(cache, &s1, 1u, 2u, "ab", NULL) == 0);

    /* Miss on empty */
    assert(sj_fe_str_hash_lookup(cache, &s1, 0x1111u, 7u, "hostile", &out) == 0);

    /* Store & exact hit */
    memcpy(slab_buf, "hostile", 8u);
    sj_fe_str_hash_store(cache, &s1, 0x1111u, 7u, slab_buf, 0xdeadbeefu);
    assert(sj_fe_str_hash_lookup(cache, &s1, 0x1111u, 7u, slab_buf, &out) == 1);
    assert(out == 0xdeadbeefu);

    /* GC-reuse safety: same ptr with different lua_hash or len MUST miss! */
    assert(sj_fe_str_hash_lookup(cache, &s1, 0x2222u, 7u, slab_buf, &out) == 0);
    assert(sj_fe_str_hash_lookup(cache, &s1, 0x1111u, 8u, "hostile!", &out) == 0);
    assert(sj_fe_str_hash_lookup(cache, &s2, 0x1111u, 7u, slab_buf, &out) == 0);

    /* GC slab reuse + 32-bit Lua hash collision: SAME str_ptr + SAME lua_hash +
       SAME len=7 with mutated in-place bytes MUST miss! */
    memcpy(slab_buf, "monster", 8u);
    out = 0u;
    assert(sj_fe_str_hash_lookup(cache, &s1, 0x1111u, 7u, slab_buf, &out) == 0);

    /* Over-max length (> 44B) safely bypasses cache without out-of-bounds read/write */
    memset(slab_buf, 'x', 50u);
    slab_buf[50] = '\0';
    sj_fe_str_hash_store(cache, &s2, 0x3333u, 50u, slab_buf, 0x12345678u);
    assert(sj_fe_str_hash_lookup(cache, &s2, 0x3333u, 50u, slab_buf, &out) == 0);

    /* Update same pointer after GC reuse */
    sj_fe_str_hash_store(cache, &s1, 0x2222u, 4u, "epic", 0xcafebabeu);
    assert(sj_fe_str_hash_lookup(cache, &s1, 0x2222u, 4u, "epic", &out) == 1);
    assert(out == 0xcafebabeu);
    assert(sj_fe_str_hash_lookup(cache, &s1, 0x1111u, 7u, "hostile", &out) == 0);

    free(cache);
  }

  printf("  [PASS] test_ambient_lum_and_str_cache\n");
}

/* ------------------------------------------------------------------------- */
/* 3. Opt 62C: ComponentList no-op skip & server Transform WallUpdate skip   */
/* ------------------------------------------------------------------------- */
static void test_em_update_and_wallupdate_r19(void)
{
  void *noop_fn = (void *)0x10006e970ULL;
  void *real_fn = (void *)0x1000b8080ULL;
  void *vtbl_noop[8];
  void *vtbl_real[8];
  void *comp_n1[2], *comp_n2[2], *comp_r1[2];
  void *list[3];

  memset(vtbl_noop, 0, sizeof(vtbl_noop));
  memset(vtbl_real, 0, sizeof(vtbl_real));
  vtbl_noop[0x10 / sizeof(void *)] = noop_fn;
  vtbl_noop[0x18 / sizeof(void *)] = noop_fn;
  vtbl_noop[0x30 / sizeof(void *)] = noop_fn;
  vtbl_real[0x10 / sizeof(void *)] = real_fn;
  vtbl_real[0x18 / sizeof(void *)] = real_fn;
  vtbl_real[0x30 / sizeof(void *)] = real_fn;

  comp_n1[0] = vtbl_noop;
  comp_n2[0] = vtbl_noop;
  comp_r1[0] = vtbl_real;

  /* Empty / NULL */
  assert(sj_em_complist_is_noop_vfn(NULL, NULL, 0x18u, noop_fn) == 1);
  assert(sj_em_complist_is_noop_vfn(list, list, 0x18u, noop_fn) == 1);

  /* Single noop vs single real */
  list[0] = comp_n1;
  assert(sj_em_complist_is_noop_vfn(list, list + 1, 0x10u, noop_fn) == 1);
  assert(sj_em_complist_is_noop_vfn(list, list + 1, 0x18u, noop_fn) == 1);
  assert(sj_em_complist_is_noop_vfn(list, list + 1, 0x30u, noop_fn) == 1);
  assert(sj_em_complist_is_noop_vfn(list, list + 1, 0x18u, NULL) == 0);

  list[0] = comp_r1;
  assert(sj_em_complist_is_noop_vfn(list, list + 1, 0x18u, noop_fn) == 0);

  /* Multi-element: all noop -> 1; heterogeneous tail -> 0 (fails safe!) */
  list[0] = comp_n1; list[1] = comp_n2;
  assert(sj_em_complist_is_noop_vfn(list, list + 2, 0x18u, noop_fn) == 1);
  list[0] = comp_n1; list[1] = comp_n2; list[2] = comp_r1;
  assert(sj_em_complist_is_noop_vfn(list, list + 3, 0x18u, noop_fn) == 0);

  /* Server Transform::WallUpdate NULL-queue skip */
  {
    uint8_t tr[0x200];
    int dummy = 42;
    memset(tr, 0, sizeof(tr));
    assert(sj_transform_wall_update_is_noop(NULL) == 1);
    assert(sj_transform_wall_update_is_noop(tr) == 1);
    *(void **)(tr + 0x1a8) = &dummy;
    assert(sj_transform_wall_update_is_noop(tr) == 0);
    *(void **)(tr + 0x1a8) = NULL;
    *(void **)(tr + 0x1a0) = &dummy;
    assert(sj_transform_wall_update_is_noop(tr) == 0);
    *(void **)(tr + 0x1a8) = &dummy;
    assert(sj_transform_wall_update_is_noop(tr) == 0);
  }

  printf("  [PASS] test_em_update_and_wallupdate_r19\n");
}

/* ------------------------------------------------------------------------- */
/* 4. Opt 62D: RM3 SendSerializeIfChanged clean-entity & decision kernels    */
/* ------------------------------------------------------------------------- */
static void test_rm3_send_serialize_r19(void)
{
  /* Construct a synthetic PIE arena large enough to hold component vtables
     at exact active-build RVAs relative to pie_base! */
  const size_t arena_sz = 0x540000u;
  uint8_t *arena = (uint8_t *)calloc(1, arena_sz);
  uintptr_t pie = (uintptr_t)arena;
  void *getnet_null = (void *)(pie + DST_OFF_COMP_ASNET_NULL1);
  void *getnet_self = (void *)(pie + DST_OFF_COMP_ASNET_THIS);

  assert(arena != NULL);

  /* Populate vtbl[0x88] for non-networked, 8 known networked, and 1 unknown networked */
  *(void **)(arena + 0x514000UL + 0x88UL)                      = getnet_null; /* Non-networked comp */
  *(void **)(arena + DST_OFF_VTBL_COMP_TRANSFORM + 0x88UL)     = getnet_self; /* Transform */
  *(void **)(arena + DST_OFF_VTBL_COMP_ANIMSTATE + 0x88UL)     = getnet_self; /* AnimState */
  *(void **)(arena + DST_OFF_VTBL_COMP_PHYSICS + 0x88UL)       = getnet_self; /* Physics */
  *(void **)(arena + DST_OFF_VTBL_COMP_MINIMAP + 0x88UL)       = getnet_self; /* MiniMapEntity */
  *(void **)(arena + DST_OFF_VTBL_COMP_LIGHT + 0x88UL)         = getnet_self; /* Light */
  *(void **)(arena + DST_OFF_VTBL_COMP_NET7148 + 0x88UL)       = getnet_self; /* Net7148 */
  *(void **)(arena + DST_OFF_VTBL_COMP_NET7BF8 + 0x88UL)       = getnet_self; /* Net7BF8 */
  *(void **)(arena + DST_OFF_VTBL_COMP_NET6C28 + 0x88UL)       = getnet_self; /* Net6C28 */
  *(void **)(arena + DST_OFF_VTBL_COMP_SOUNDEMITTER + 0x88UL)  = getnet_self; /* Unknown networked comp */

  /* Test per-component cleanliness checks */
  {
    uint8_t comp[0x200];
    uint8_t p30_buf[0x80];
    int dummy = 1;

    /* Non-networked component -> ALWAYS clean */
    memset(comp, 0xff, sizeof(comp));
    *(void **)comp = (void *)(pie + 0x514000UL);
    assert(sj_netcomp_comp_is_clean_r19(comp, pie) == 1);

    /* Transform (+0x1ba u16 + +0x30 parent override) */
    memset(comp, 0, sizeof(comp));
    *(void **)comp = (void *)(pie + DST_OFF_VTBL_COMP_TRANSFORM);
    assert(sj_netcomp_comp_is_clean_r19(comp, pie) == 1);
    *(uint16_t *)(comp + 0x1ba) = 1u;
    assert(sj_netcomp_comp_is_clean_r19(comp, pie) == 0);
    *(uint16_t *)(comp + 0x1ba) = 0u;
    memset(p30_buf, 0, sizeof(p30_buf));
    *(void **)(comp + 0x30) = p30_buf;
    assert(sj_netcomp_comp_is_clean_r19(comp, pie) == 1); /* p30+0x50 == NULL -> clean */
    *(void **)(p30_buf + 0x50) = &dummy;
    assert(sj_netcomp_comp_is_clean_r19(comp, pie) == 0); /* p30+0x50 != NULL -> fallback */

    /* AnimState (+0xa0 u32) */
    memset(comp, 0, sizeof(comp));
    *(void **)comp = (void *)(pie + DST_OFF_VTBL_COMP_ANIMSTATE);
    assert(sj_netcomp_comp_is_clean_r19(comp, pie) == 1);
    *(uint32_t *)(comp + 0xa0) = 0x10u;
    assert(sj_netcomp_comp_is_clean_r19(comp, pie) == 0);

    /* Physics (dirty_rep_flags u16) */
    memset(comp, 0, sizeof(comp));
    *(void **)comp = (void *)(pie + DST_OFF_VTBL_COMP_PHYSICS);
    assert(sj_netcomp_comp_is_clean_r19(comp, pie) == 1);
    *(uint16_t *)(comp + SJ_PHYS_LIN_OFF_DIRTY_REP_FLAGS) = 0x04u;
    assert(sj_netcomp_comp_is_clean_r19(comp, pie) == 0);

    /* MiniMapEntity (+0x3a u8) */
    memset(comp, 0, sizeof(comp));
    *(void **)comp = (void *)(pie + DST_OFF_VTBL_COMP_MINIMAP);
    assert(sj_netcomp_comp_is_clean_r19(comp, pie) == 1);
    comp[0x3a] = 1u;
    assert(sj_netcomp_comp_is_clean_r19(comp, pie) == 0);

    /* Light (+0x38 u8) */
    memset(comp, 0, sizeof(comp));
    *(void **)comp = (void *)(pie + DST_OFF_VTBL_COMP_LIGHT);
    assert(sj_netcomp_comp_is_clean_r19(comp, pie) == 1);
    comp[0x38] = 2u;
    assert(sj_netcomp_comp_is_clean_r19(comp, pie) == 0);

    /* Net7148 (+0x4d u8) */
    memset(comp, 0, sizeof(comp));
    *(void **)comp = (void *)(pie + DST_OFF_VTBL_COMP_NET7148);
    assert(sj_netcomp_comp_is_clean_r19(comp, pie) == 1);
    comp[0x4d] = 1u;
    assert(sj_netcomp_comp_is_clean_r19(comp, pie) == 0);

    /* Net7BF8 (+0x20 & 0x02) */
    memset(comp, 0, sizeof(comp));
    *(void **)comp = (void *)(pie + DST_OFF_VTBL_COMP_NET7BF8);
    comp[0x20] = 0x04u; /* bit 2 (initial-only) does NOT trigger incremental! */
    assert(sj_netcomp_comp_is_clean_r19(comp, pie) == 1);
    comp[0x20] = 0x02u;
    assert(sj_netcomp_comp_is_clean_r19(comp, pie) == 0);

    /* Net6C28 (+0x158 u8) */
    memset(comp, 0, sizeof(comp));
    *(void **)comp = (void *)(pie + DST_OFF_VTBL_COMP_NET6C28);
    assert(sj_netcomp_comp_is_clean_r19(comp, pie) == 1);
    comp[0x158] = 1u;
    assert(sj_netcomp_comp_is_clean_r19(comp, pie) == 0);

    /* Unknown networked component -> ALWAYS returns 0 (safe stock fallback!) */
    memset(comp, 0, sizeof(comp));
    *(void **)comp = (void *)(pie + DST_OFF_VTBL_COMP_SOUNDEMITTER);
    assert(sj_netcomp_comp_is_clean_r19(comp, pie) == 0);
  }

  /* Entity-level clean check */
  {
    uint8_t ent[0x200], c_tr[0x200], c_anim[0x200], c_nonet[0x40];
    void *comps[3] = { c_tr, c_anim, c_nonet };
    memset(ent, 0, sizeof(ent));
    memset(c_tr, 0, sizeof(c_tr));
    memset(c_anim, 0, sizeof(c_anim));
    memset(c_nonet, 0, sizeof(c_nonet));
    *(void **)c_tr    = (void *)(pie + DST_OFF_VTBL_COMP_TRANSFORM);
    *(void **)c_anim  = (void *)(pie + DST_OFF_VTBL_COMP_ANIMSTATE);
    *(void **)c_nonet = (void *)(pie + 0x514000UL);
    *(void ***)(ent + 0xd0) = comps;
    *(void ***)(ent + 0xd8) = comps + 3;

    assert(sj_netcomp_entity_is_clean_r19(ent, pie) == 1);
    ent[0x1a9] = 0x01u; /* bit 0 only -> still clean (matches Opt 10) */
    assert(sj_netcomp_entity_is_clean_r19(ent, pie) == 1);
    ent[0x1a9] = 0x02u; /* NetVar dirty -> NOT clean */
    assert(sj_netcomp_entity_is_clean_r19(ent, pie) == 0);
    ent[0x1a9] = 0x00u;
    ent[0x168] = 0x01u; /* Tags dirty -> NOT clean */
    assert(sj_netcomp_entity_is_clean_r19(ent, pie) == 0);
    ent[0x168] = 0x00u;
    *(uint32_t *)(c_anim + 0xa0) = 1u; /* 1 dirty component -> NOT clean */
    assert(sj_netcomp_entity_is_clean_r19(ent, pie) == 0);
  }

  /* Exhaustive decision truth table for sj_rm3_send_serialize_decide */
  {
    int v, nid, fs, ini, sd, inv, cln;
    uint32_t modes[3] = { 0u, 1u, 2u };
    uint32_t bits[2]  = { 0u, 16u };
    int mi, bi, count = 0;
    for (v = 0; v <= 1; v++)
      for (nid = 0; nid <= 1; nid++)
        for (fs = 0; fs <= 1; fs++)
          for (ini = 0; ini <= 1; ini++)
            for (sd = 0; sd <= 1; sd++)
              for (inv = 0; inv <= 1; inv++)
                for (mi = 0; mi < 3; mi++)
                  for (bi = 0; bi < 2; bi++)
                    for (cln = 0; cln <= 1; cln++) {
                      int got = sj_rm3_send_serialize_decide(
                          v, nid, fs, ini, sd, inv, modes[mi], bits[bi], cln);
                      int exp = 0;
                      if (v && nid && !fs && !ini && !sd && !inv) {
                        if (modes[mi] == 2u && bits[bi] == 0u)
                          exp = 1;
                        else if (modes[mi] == 0u && bits[bi] == 0u && cln)
                          exp = 2;
                      }
                      assert(got == exp);
                      count++;
                    }
    assert(count == 768);
    printf("  [PASS] test_rm3_send_serialize_r19 (%d truth-table cases + 10 comp vtables)\n", count);
  }

  free(arena);
}

int main(void)
{
  printf("Running StarveJIT DST Linux Server Round 19 (Opts 62A-62D) ASan/UBSan tests...\n");
  test_pw_ro_chain_decide();
  test_ambient_lum_and_str_cache();
  test_em_update_and_wallupdate_r19();
  test_rm3_send_serialize_r19();
  printf("ALL ROUND 19 TESTS PASSED!\n");
  return 0;
}
