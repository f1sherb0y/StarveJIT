/*
** Host unit tests for Win64 DST Client Opt 7 (Bloom Occluder Culling),
** Opt 8 (GLES2 Uniform Value Cache, Hash-Slot Cache & fastanim_bones Trim),
** and Opt 9A (Bullet stepSimulation maxSubSteps cap).
*/

#define SJ_BULLET_ADJ_UNIT_TEST
#include "../../../dst/opt/sj_dst_opt_win64.c"

#include <assert.h>
#include <math.h>
#include <stdio.h>

static int approx_eq(float a, float b, float eps)
{
  float d = a - b;
  if (d < 0.0f) d = -d;
  return d <= eps;
}

static void test_opt7_bloom_cull(void)
{
  /* Row-major perspective PV looking down +Z:
     clip_x = x, clip_y = y, clip_z = z, clip_w = z.
     NDC = (x/z, y/z). */
  const float pv_persp[16] = {
    1.0f, 0.0f, 0.0f, 0.0f,
    0.0f, 1.0f, 0.0f, 0.0f,
    0.0f, 0.0f, 1.0f, 0.0f,
    0.0f, 0.0f, 1.0f, 0.0f
  };
  /* Orthographic PV: clip_w = 1.0, NDC = (x/10, y/10). */
  const float pv_ortho[16] = {
    0.1f, 0.0f, 0.0f, 0.0f,
    0.0f, 0.1f, 0.0f, 0.0f,
    0.0f, 0.0f, 0.1f, 0.0f,
    0.0f, 0.0f, 0.0f, 1.0f
  };
  SjBloomState st;
  SjBloomRect r;
  int i;

  /* 1. Reset state & Day (0 bloomers) */
  sj_bloom_reset(&st);
  assert(st.count == 0);
  assert(st.fullscreen == 0);
  assert(st.pv_valid == 0);
  assert(st.last_view_id == -1);

  /* 2. Perspective projection accuracy */
  assert(sj_bloom_project_aabb(pv_persp, -2.0f, -1.0f, 4.0f,
                                          2.0f,  3.0f, 8.0f, &r) == 1);
  /* minx = -2/4 = -0.5, maxx = 2/4 = 0.5, miny = -1/4 = -0.25, maxy = 3/4 = 0.75 */
  assert(approx_eq(r.minx, -0.5f, 1e-5f));
  assert(approx_eq(r.maxx,  0.5f, 1e-5f));
  assert(approx_eq(r.miny, -0.25f, 1e-5f));
  assert(approx_eq(r.maxy,  0.75f, 1e-5f));

  /* 3. Behind-camera corner (z <= 0.1) fails projection safely */
  assert(sj_bloom_project_aabb(pv_persp, -1.0f, -1.0f, 0.05f,
                                          1.0f,  1.0f, 5.0f, &r) == 0);
  assert(sj_bloom_project_aabb(pv_persp, -1.0f, -1.0f, -2.0f,
                                          1.0f,  1.0f, -1.0f, &r) == 0);

  /* 4. NaN corner fails projection safely */
  {
    float nan_v = 0.0f / 0.0f;
    assert(sj_bloom_project_aabb(pv_ortho, nan_v, 0.0f, 0.0f,
                                           1.0f,  1.0f, 1.0f, &r) == 0);
  }

  /* 5. Overlap tests with ortho projection */
  sj_bloom_add_world_aabb(&st, pv_ortho, 0.0f, 0.0f, 0.0f, 2.0f, 2.0f, 2.0f);
  assert(st.count == 1 && st.fullscreen == 0);

  /* Overlapping rect: [0.1, 0.1]..[0.5, 0.5] vs [0.0, 0.0]..[0.2, 0.2] */
  assert(sj_bloom_project_aabb(pv_ortho, 1.0f, 1.0f, 0.0f, 5.0f, 5.0f, 1.0f, &r) == 1);
  assert(sj_bloom_overlaps_any(&st, &r) == 1);

  /* Touching edge: [0.2, 0.2]..[0.4, 0.4] overlaps conservatively */
  assert(sj_bloom_project_aabb(pv_ortho, 2.0f, 2.0f, 0.0f, 4.0f, 4.0f, 1.0f, &r) == 1);
  assert(sj_bloom_overlaps_any(&st, &r) == 1);

  /* Disjoint in X */
  assert(sj_bloom_project_aabb(pv_ortho, 3.0f, 0.0f, 0.0f, 5.0f, 2.0f, 1.0f, &r) == 1);
  assert(sj_bloom_overlaps_any(&st, &r) == 0);

  /* Disjoint in Y */
  assert(sj_bloom_project_aabb(pv_ortho, 0.0f, -5.0f, 0.0f, 2.0f, -1.0f, 1.0f, &r) == 1);
  assert(sj_bloom_overlaps_any(&st, &r) == 0);

  /* 6. Bloomer behind camera promotes to fullscreen */
  sj_bloom_add_world_aabb(&st, pv_persp, -1.0f, -1.0f, -1.0f, 1.0f, 1.0f, 1.0f);
  assert(st.fullscreen == 1);

  /* 7. Overflow beyond SJ_BLOOM_MAX_RECTS (64) promotes to fullscreen */
  sj_bloom_reset(&st);
  for (i = 0; i < SJ_BLOOM_MAX_RECTS; i++) {
    sj_bloom_add_world_aabb(&st, pv_ortho, (float)i, 0.0f, 0.0f,
                            (float)i + 0.5f, 0.5f, 0.5f);
  }
  assert(st.count == SJ_BLOOM_MAX_RECTS && st.fullscreen == 0);
  sj_bloom_add_world_aabb(&st, pv_ortho, 100.0f, 0.0f, 0.0f, 101.0f, 1.0f, 1.0f);
  assert(st.fullscreen == 1);

  /* 8. Conservative rotation-invariant scale helper */
  {
    const float ident[16] = {
      1,0,0,10, 0,1,0,20, 0,0,1,30, 0,0,0,1
    };
    const float rot90_scale3[16] = {
      0,0,3,0, 0,3,0,0, -3,0,0,0, 0,0,0,1
    };
    const float tiny[16] = {
      0.2f,0,0,0, 0,0.2f,0,0, 0,0,0.2f,0, 0,0,0,1
    };
    /* A-17: Row-major nonuniform scale S=diag(4,1,1) * R_y(45 deg) with large
       translation in [3, 7, 11]. Row 0 = [4*c, 0, 4*s] has L1 norm 8*c = 5.65685,
       whereas buggy column sums only gave 5*c = 3.53553 (under-sizing AABB!). */
    const float c45 = 0.70710678f;
    const float nonunif_rot[16] = {
      4.0f * c45, 0.0f,  4.0f * c45, 1000.0f,
      0.0f,       1.0f,  0.0f,       2000.0f,
      -c45,       0.0f,  c45,        3000.0f,
      0.0f,       0.0f,  0.0f,       1.0f
    };
    const float with_nan[16] = {
      0.0f / 0.0f, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1
    };
    assert(approx_eq(sj_bloom_mat4_max_scale(ident), 1.0f, 1e-5f));
    assert(approx_eq(sj_bloom_mat4_max_scale(rot90_scale3), 3.0f, 1e-5f));
    assert(approx_eq(sj_bloom_mat4_max_scale(tiny), 1.0f, 1e-5f));
    assert(approx_eq(sj_bloom_mat4_max_scale(nonunif_rot), 8.0f * c45, 1e-4f));
    assert(approx_eq(sj_bloom_mat4_max_scale(with_nan), 1.0f, 1e-5f));
  }
}

static void test_opt8_uniform_cache_and_bones(void)
{
  static SjUniformValCache vc;
  static SjUniformSlotCache sc;
  const char *shader_a = "shaderA";
  const char *shader_b = "shaderB";
  const char *defs_a   = "defsA";
  const char *defs_b   = "defsB";
  float v1[4] = { 1.0f, 0.5f, 0.25f, 1.0f };
  float v2[4] = { 1.0f, 0.5f, 0.25f, 0.5f };
  float m4[16] = {
    1,2,3,4, 5,6,7,8, 9,10,11,12, 13,14,15,16
  };
  float pos_zero = +0.0f;
  float neg_zero = -0.0f;
  uint32_t slot = 0;
  uint32_t i;

  memset(&vc, 0, sizeof(vc));
  memset(&sc, 0, sizeof(sc));

  /* 1. Basic miss -> hit -> change miss -> hit */
  assert(sj_uc_val_check_and_update(&vc, shader_a, defs_a, 10, 3, 4, v1, 16, 0) == 0);
  assert(sj_uc_val_check_and_update(&vc, shader_a, defs_a, 10, 3, 4, v1, 16, 0) == 1);
  assert(sj_uc_val_check_and_update(&vc, shader_a, defs_a, 10, 3, 4, v2, 16, 0) == 0);
  assert(sj_uc_val_check_and_update(&vc, shader_a, defs_a, 10, 3, 4, v2, 16, 0) == 1);

  /* 2. Program invalidation: different gl_prog with same gl_loc misses independently */
  assert(sj_uc_val_check_and_update(&vc, shader_b, defs_b, 11, 3, 4, v2, 16, 0) == 0);
  assert(sj_uc_val_check_and_update(&vc, shader_b, defs_b, 11, 3, 4, v2, 16, 0) == 1);
  /* Program 10 still cached! */
  assert(sj_uc_val_check_and_update(&vc, shader_a, defs_a, 10, 3, 4, v2, 16, 0) == 1);

  /* 3. Recycled gl_prog with different shader pointer invalidates in-place */
  assert(sj_uc_val_check_and_update(&vc, shader_b, defs_b, 10, 3, 4, v2, 16, 0) == 0);
  assert(sj_uc_val_check_and_update(&vc, shader_b, defs_b, 10, 3, 4, v2, 16, 0) == 1);
  /* Old shader_a on prog 10 must now miss! */
  assert(sj_uc_val_check_and_update(&vc, shader_a, defs_a, 10, 3, 4, v2, 16, 0) == 0);

  /* 4. force_upload (first apply of new/reloaded binding) always misses */
  assert(sj_uc_val_check_and_update(&vc, shader_a, defs_a, 10, 3, 4, v2, 16, 1) == 0);
  assert(sj_uc_val_check_and_update(&vc, shader_a, defs_a, 10, 3, 4, v2, 16, 0) == 1);

  /* 5. Bit-exact -0.0f vs +0.0f */
  assert(sj_uc_val_check_and_update(&vc, shader_a, defs_a, 10, 7, 1, &pos_zero, 4, 0) == 0);
  assert(sj_uc_val_check_and_update(&vc, shader_a, defs_a, 10, 7, 1, &pos_zero, 4, 0) == 1);
  assert(sj_uc_val_check_and_update(&vc, shader_a, defs_a, 10, 7, 1, &neg_zero, 4, 0) == 0);
  assert(sj_uc_val_check_and_update(&vc, shader_a, defs_a, 10, 7, 1, &neg_zero, 4, 0) == 1);

  /* 6. 64-byte mat4 cached; >64B or invalid prog/loc never cached */
  assert(sj_uc_val_check_and_update(&vc, shader_a, defs_a, 10, 9, 20, m4, 64, 0) == 0);
  assert(sj_uc_val_check_and_update(&vc, shader_a, defs_a, 10, 9, 20, m4, 64, 0) == 1);
  assert(sj_uc_val_check_and_update(&vc, shader_a, defs_a, 0,  9, 20, m4, 64, 0) == 0);
  assert(sj_uc_val_check_and_update(&vc, shader_a, defs_a, 10, -1, 20, m4, 64, 0) == 0);
  assert(sj_uc_val_check_and_update(&vc, shader_a, defs_a, 10, 9, 4, m4, 80, 0) == 0);

  /* 7. Hash-slot cache insert, hit, table growth, and table invalidation */
  sj_uc_slot_validate_table(&sc, (const void *)0x1000, 128);
  for (i = 0; i < 64; i++) {
    uint32_t h = 0x9e3779b9U * (i + 1U);
    assert(sj_uc_slot_lookup(&sc, h, 128, &slot) == 0);
    sj_uc_slot_insert(&sc, h, i);
  }
  /* Growth preserves cache */
  sj_uc_slot_validate_table(&sc, (const void *)0x1000, 200);
  for (i = 0; i < 64; i++) {
    uint32_t h = 0x9e3779b9U * (i + 1U);
    assert(sj_uc_slot_lookup(&sc, h, 200, &slot) == 1);
    assert(slot == i);
  }
  /* Out-of-bounds slot_idx is rejected */
  assert(sj_uc_slot_lookup(&sc, 0x9e3779b9U * 64U, 10, &slot) == 0);
  /* Table shrink invalidates */
  sj_uc_slot_validate_table(&sc, (const void *)0x1000, 50);
  assert(sj_uc_slot_lookup(&sc, 0x9e3779b9U, 50, &slot) == 0);
  /* Table pointer change invalidates */
  sj_uc_slot_insert(&sc, 0x12345678U, 5);
  assert(sj_uc_slot_lookup(&sc, 0x12345678U, 50, &slot) == 1 && slot == 5);
  sj_uc_slot_validate_table(&sc, (const void *)0x2000, 50);
  assert(sj_uc_slot_lookup(&sc, 0x12345678U, 50, &slot) == 0);

  /* 8. fastanim_bones active count clamping */
  assert(sj_fastanim_bone_vec4_count_from_n(0) == 2);
  assert(sj_fastanim_bone_vec4_count_from_n(1) == 2);
  assert(sj_fastanim_bone_vec4_count_from_n(5) == 10);
  assert(sj_fastanim_bone_vec4_count_from_n(31) == 62);
  assert(sj_fastanim_bone_vec4_count_from_n(32) == 64);
  assert(sj_fastanim_bone_vec4_count_from_n(128) == 64);
  assert(sj_fastanim_trim_count(64, 0) == 64);
  assert(sj_fastanim_trim_count(64, 2) == 2);
  assert(sj_fastanim_trim_count(64, 14) == 14);
  assert(sj_fastanim_trim_count(64, 64) == 64);
  assert(sj_fastanim_trim_count(4, 10) == 4);
}

static void test_opt9a_bt_substeps(void)
{
  float lt = 0.05f;
  float fixed60 = 1.0f / 60.0f;

  /* Client 60Hz world: maxSubSteps=10 -> clamped to 1, local_time clamped to fixed60 */
  assert(sj_bt_clamp_step_params(10, fixed60, 1, &lt) == 1);
  assert(approx_eq(lt, fixed60, 1e-6f));

  /* local_time already below fixed60 stays unchanged */
  lt = 0.005f;
  assert(sj_bt_clamp_step_params(4, fixed60, 1, &lt) == 1);
  assert(approx_eq(lt, 0.005f, 1e-6f));

  /* Custom cap = 2: preserves 1.5*fixed60 and clamps excessive lt to 2*fixed60 */
  lt = 1.5f * fixed60;
  assert(sj_bt_clamp_step_params(10, fixed60, 2, &lt) == 2);
  assert(approx_eq(lt, 1.5f * fixed60, 1e-6f));
  lt = 0.1f;
  assert(sj_bt_clamp_step_params(10, fixed60, 2, &lt) == 2);
  assert(approx_eq(lt, 2.0f * fixed60, 1e-6f));

  /* Effective cap on client: default uncapped (0), explicit override respected */
  assert(sj_bt_effective_substep_cap(1, 0, 1) == 0);
  assert(sj_bt_effective_substep_cap(1, 0, 0) == 0);
  assert(sj_bt_effective_substep_cap(1, 1, 1) == 1);
  assert(sj_bt_effective_substep_cap(2, 1, 1) == 2);
  assert(sj_bt_effective_substep_cap(0, 1, 1) == 0);

  /* A-11: Aligned with sj_srv_bt_clamp_step_params (no >=4 or <0.02s gate). */
  lt = 0.1f;
  assert(sj_bt_clamp_step_params(3, fixed60, 1, &lt) == 1);
  assert(approx_eq(lt, fixed60, 1e-6f));
  lt = 0.1f;
  assert(sj_bt_clamp_step_params(10, 1.0f / 30.0f, 1, &lt) == 1);
  assert(approx_eq(lt, 1.0f / 30.0f, 1e-6f));
  lt = 0.1f;
  assert(sj_bt_clamp_step_params(10, 0.0f, 1, &lt) == 1);
  assert(approx_eq(lt, 0.1f, 1e-6f));

  /* Resolve policy (mirrors sj_srv_bt_resolve_step_params):
     - Client default (cap_explicit=0): uncapped.
     - Client explicit override: clamped to cap.
     - Server 60Hz default (cap_explicit=0): floored to eff_cap >= 2.
     - Server 30Hz default (cap_explicit=0): clamped to cap (1).
     - Server explicit override (cap_explicit=1): clamped to exact cap (1). */
  lt = 0.1f;
  assert(sj_bt_resolve_step_params(1, 4, fixed60, 1, 0, &lt) == 4);
  assert(approx_eq(lt, 0.1f, 1e-6f));
  assert(sj_bt_resolve_step_params(1, 4, fixed60, 1, 1, &lt) == 1);
  assert(approx_eq(lt, fixed60, 1e-6f));
  lt = 0.1f;
  assert(sj_bt_resolve_step_params(0, 4, fixed60, 1, 0, &lt) == 2);
  assert(approx_eq(lt, 2.0f * fixed60, 1e-6f));
  lt = 0.1f;
  assert(sj_bt_resolve_step_params(0, 4, 1.0f / 30.0f, 1, 0, &lt) == 1);
  assert(approx_eq(lt, 1.0f / 30.0f, 1e-6f));
  lt = 0.1f;
  assert(sj_bt_resolve_step_params(0, 4, fixed60, 1, 1, &lt) == 1);
  assert(approx_eq(lt, fixed60, 1e-6f));

  /* Disabled (cap=0) left untouched */
  lt = 0.1f;
  assert(sj_bt_clamp_step_params(10, fixed60, 0, &lt) == 10);
  assert(approx_eq(lt, 0.1f, 1e-6f));
}

static void make_test_elem(uint8_t *el, uint32_t layer_hash, uint32_t sym_hash,
                           uint32_t sym_frame,
                           float m00, float m10, float m01, float m11,
                           float tx, float ty)
{
  float a[6];
  memset(el, 0, SJ_TWEEN_ELEMENT_STRIDE);
  *(uint32_t *)(el + 0x00) = layer_hash;
  *(uint32_t *)(el + 0x10) = sym_hash;
  *(uint32_t *)(el + 0x20) = sym_frame;
  a[0] = m00; a[1] = m10; a[2] = m01; a[3] = m11; a[4] = tx; a[5] = ty;
  sj_anim_element_encode_affine(el, a);
}

static void test_opt9_fps_modes_and_pacing(void)
{
  int mode = 0;
  float interval = 0.0f, eff_fps = 0.0f;
  int swap_iv = -1;

  /* Mode string parser */
  assert(sj_fps_parse_mode("auto", &mode) == 1 && mode == SJ_FPS_MODE_AUTO);
  assert(sj_fps_parse_mode(" VSYNC ", &mode) == 1 && mode == SJ_FPS_MODE_AUTO);
  assert(sj_fps_parse_mode("monitor", &mode) == 1 && mode == SJ_FPS_MODE_AUTO);
  assert(sj_fps_parse_mode("-1", &mode) == 1 && mode == SJ_FPS_MODE_AUTO);
  assert(sj_fps_parse_mode("uncapped", &mode) == 1 && mode == SJ_FPS_MODE_UNCAPPED);
  assert(sj_fps_parse_mode("UNLIMITED", &mode) == 1 && mode == SJ_FPS_MODE_UNCAPPED);
  assert(sj_fps_parse_mode("0", &mode) == 1 && mode == SJ_FPS_MODE_UNCAPPED);
  assert(sj_fps_parse_mode("default", &mode) == 1 && mode == SJ_FPS_MODE_STOCK);
  assert(sj_fps_parse_mode("60", &mode) == 1 && mode == 60);
  assert(sj_fps_parse_mode("144", &mode) == 1 && mode == 144);
  assert(sj_fps_parse_mode("240", &mode) == 1 && mode == 240);
  assert(sj_fps_parse_mode("2500", &mode) == 1 && mode == SJ_FPS_MAX_EXPLICIT);
  assert(sj_fps_parse_mode("4294967296", &mode) == 1 && mode == SJ_FPS_MAX_EXPLICIT);
  assert(sj_fps_parse_mode("30", &mode) == 1 && mode == 30);
  assert(sj_fps_parse_mode("29", &mode) == 0);
  assert(sj_fps_parse_mode("-2", &mode) == 0);
  assert(sj_fps_parse_mode("-4294967296", &mode) == 0);
  assert(sj_fps_parse_mode("", &mode) == 0);
  assert(sj_fps_parse_mode("144fps", &mode) == 0);

  /* Shared Lua/float FPS & tween number validators (reject fractional, NaN, Inf) */
  assert(sj_fps_parse_number(144.0, &mode) == 1 && mode == 144);
  assert(sj_fps_parse_number(30.0, &mode) == 1 && mode == 30);
  assert(sj_fps_parse_number(-1.0, &mode) == 1 && mode == SJ_FPS_MODE_AUTO);
  assert(sj_fps_parse_number(0.0, &mode) == 1 && mode == SJ_FPS_MODE_UNCAPPED);
  assert(sj_fps_parse_number(-0.0, &mode) == 1 && mode == SJ_FPS_MODE_UNCAPPED);
  assert(sj_fps_parse_number(1001.0, &mode) == 1 && mode == SJ_FPS_MAX_EXPLICIT);
  assert(sj_fps_parse_number(4294967296.0, &mode) == 1 && mode == SJ_FPS_MAX_EXPLICIT);
  assert(sj_fps_parse_number(4294967440.0, &mode) == 1 && mode == SJ_FPS_MAX_EXPLICIT);
  assert(sj_fps_parse_number(144.5, &mode) == 0);
  assert(sj_fps_parse_number(0.9, &mode) == 0);
  assert(sj_fps_parse_number(-0.9, &mode) == 0);
  assert(sj_fps_parse_number(29.0, &mode) == 0);
  assert(sj_fps_parse_number(-2.0, &mode) == 0);
  assert(sj_fps_parse_number(0.0 / 0.0, &mode) == 0);
  assert(sj_fps_parse_number(1.0 / 0.0, &mode) == 0);
  assert(sj_fps_parse_number(-1.0 / 0.0, &mode) == 0);

  /* Tween mode parser */
  assert(sj_tween_parse_mode("off", &mode) == 1 && mode == SJ_TWEEN_MODE_OFF);
  assert(sj_tween_parse_mode("0", &mode) == 1 && mode == SJ_TWEEN_MODE_OFF);
  assert(sj_tween_parse_mode("on", &mode) == 1 && mode == SJ_TWEEN_MODE_ON);
  assert(sj_tween_parse_mode("TRUE", &mode) == 1 && mode == SJ_TWEEN_MODE_ON);
  assert(sj_tween_parse_mode("auto", &mode) == 1 && mode == SJ_TWEEN_MODE_AUTO);
  assert(sj_tween_parse_mode("bogus", &mode) == 0);
  assert(sj_tween_parse_number(0.0, &mode) == 1 && mode == SJ_TWEEN_MODE_OFF);
  assert(sj_tween_parse_number(1.0, &mode) == 1 && mode == SJ_TWEEN_MODE_ON);
  assert(sj_tween_parse_number(2.0, &mode) == 1 && mode == SJ_TWEEN_MODE_AUTO);
  assert(sj_tween_parse_number(1.8, &mode) == 0);
  assert(sj_tween_parse_number(4294967297.0, &mode) == 0);
  assert(sj_tween_parse_number(-1.0, &mode) == 0);
  assert(sj_tween_parse_number(0.0 / 0.0, &mode) == 0);

  /* Scoped animation plugin classifier */
  assert(sj_plugin_needs_anim_handoff("bbgoat.dst_fastloading", "workshop-3833494568") == 0);
  assert(sj_plugin_needs_anim_handoff("dst_ime_compat", "workshop-3809326873") == 0);
  assert(sj_plugin_needs_anim_handoff("fmod_limit", "workshop-3850992122") == 0);
  assert(sj_plugin_needs_anim_handoff("ordinary inventory mod", "fixture") == 0);
  assert(sj_plugin_needs_anim_handoff("dst_animation_tween", "workshop-3844633071") == 1);
  assert(sj_plugin_needs_anim_handoff("custom.plugin", "workshop-3844633071") == 1);
  assert(sj_plugin_needs_anim_handoff("dst_animation_tween", "local-mod") == 1);
  assert(sj_plugin_needs_anim_handoff("inventory.animation_labels", "tooltips") == 0);
  assert(sj_plugin_needs_anim_handoff("inventory.labels", "animation-icons") == 0);
  assert(sj_plugin_needs_anim_handoff("dst_animation_tween.debug", "workshop-38446330710") == 0);

  /* Pacing: stock 60 */
  assert(sj_fps_compute_pacing(60, 144, 0, 0, &interval, &swap_iv, &eff_fps) == 0);
  assert(approx_eq(interval, 1.0f / 60.0f, 1e-6f) && swap_iv == 1 && approx_eq(eff_fps, 60.0f, 1e-5f));

  /* Pacing: auto VSync on 144 Hz monitor */
  assert(sj_fps_compute_pacing(SJ_FPS_MODE_AUTO, 144, 0, 0, &interval, &swap_iv, &eff_fps) == 1);
  assert(approx_eq(interval, 1.0f / 150.0f, 1e-6f) && swap_iv == 1 && approx_eq(eff_fps, 144.0f, 1e-5f));

  /* Pacing: explicit 120 FPS & 240 FPS */
  assert(sj_fps_compute_pacing(120, 60, 0, 0, &interval, &swap_iv, &eff_fps) == 1);
  assert(approx_eq(interval, 1.0f / 120.0f, 1e-6f) && swap_iv == 0 && approx_eq(eff_fps, 120.0f, 1e-5f));
  assert(sj_fps_compute_pacing(240, 240, 0, 0, &interval, &swap_iv, &eff_fps) == 1);
  assert(approx_eq(interval, 1.0f / 240.0f, 1e-6f) && swap_iv == 0 && approx_eq(eff_fps, 240.0f, 1e-5f));

  /* Pacing: uncapped (1,000 FPS ceiling) */
  assert(sj_fps_compute_pacing(SJ_FPS_MODE_UNCAPPED, 144, 0, 0, &interval, &swap_iv, &eff_fps) == 1);
  assert(approx_eq(interval, 1.0f / 1000.0f, 1e-6f) && swap_iv == 0 && approx_eq(eff_fps, 240.0f, 1e-5f));

  /* Netbook Mode overrides high FPS cleanly; minimized throttles to 30 FPS */
  assert(sj_fps_compute_pacing(144, 144, 1, 0, &interval, &swap_iv, &eff_fps) == 0);
  assert(approx_eq(interval, 1.0f / 30.0f, 1e-6f) && swap_iv == 1 && approx_eq(eff_fps, 30.0f, 1e-5f));
  assert(sj_fps_compute_pacing(144, 144, 0, 1, &interval, &swap_iv, &eff_fps) == 1);
  assert(approx_eq(interval, 1.0f / 30.0f, 1e-6f) && swap_iv == 0 && approx_eq(eff_fps, 30.0f, 1e-5f));
  assert(sj_fps_compute_pacing(60, 144, 0, 1, &interval, &swap_iv, &eff_fps) == 1);
  assert(approx_eq(interval, 1.0f / 30.0f, 1e-6f) && swap_iv == 1 && approx_eq(eff_fps, 30.0f, 1e-5f));

  /* Adaptive NetPace & GC frame budgets */
  assert(approx_eq((float)sj_fps_scaled_net_budget_ms(5.0, 60.0f), 5.0f, 1e-5f));
  assert(approx_eq((float)sj_fps_scaled_net_budget_ms(5.0, 120.0f), 2.5f, 1e-5f));
  assert(approx_eq((float)sj_fps_scaled_net_budget_ms(5.0, 144.0f), 5.0f * (60.0f / 144.0f), 1e-4f));
  assert(approx_eq((float)sj_fps_scaled_net_budget_ms(5.0, 360.0f), 1.5f, 1e-5f));
  assert(approx_eq((float)sj_fps_scaled_net_budget_ms(0.0, 240.0f), 0.0f, 1e-5f));

  assert(approx_eq(sj_fps_gc_budget_scale(60.0f), 1.0f, 1e-5f));
  assert(approx_eq(sj_fps_gc_budget_scale(120.0f), 0.5f, 1e-5f));
  assert(approx_eq(sj_fps_gc_budget_scale(360.0f), 0.25f, 1e-5f));

  /* Auto follows the effective budget, including minimized and Netbook limits. */
  assert(!sj_tween_is_active_for_mode(SJ_TWEEN_MODE_AUTO, 30.f));
  assert(!sj_tween_is_active_for_mode(SJ_TWEEN_MODE_AUTO, 60.f));
  assert(sj_tween_is_active_for_mode(SJ_TWEEN_MODE_AUTO, 144.f));
  assert(sj_tween_is_active_for_mode(SJ_TWEEN_MODE_ON, 30.f));
  assert(!sj_tween_is_active_for_mode(SJ_TWEEN_MODE_OFF, 240.f));
}

static void test_opt10_fp16_and_polar_affine_tween(void)
{
  const float pi = 3.1415926535f;
  float a0[6], a1[6], out[6];
  uint8_t els0[3 * SJ_TWEEN_ELEMENT_STRIDE];
  uint8_t els1[3 * SJ_TWEEN_ELEMENT_STRIDE];
  float batch[3][6];

  /* 1. FP16 <-> FP32 parity */
  assert(sj_fp16_to_fp32(sj_fp32_to_fp16(0.0f)) == 0.0f);
  assert(approx_eq(sj_fp16_to_fp32(sj_fp32_to_fp16(1.0f)), 1.0f, 1e-6f));
  assert(approx_eq(sj_fp16_to_fp32(sj_fp32_to_fp16(-170.25f)), -170.25f, 1e-3f));
  /* Subnormal / NaN clamp safely without propagating NaNs */
  assert(sj_fp16_to_fp32(0x0001U) == 0.0f);
  assert(sj_fp16_to_fp32(sj_fp32_to_fp16(0.0f / 0.0f)) == 0.0f);

  /* 2. 60-degree weapon swing at alpha=0.5: must preserve exact 1.0 basis length
        at 30 degrees (naive linear matrix lerp shrinks by cos(30)=0.866!). */
  a0[0] = 1.0f; a0[1] = 0.0f;
  a0[2] = 0.0f; a0[3] = 1.0f;
  a0[4] = 10.0f; a0[5] = -50.0f;

  a1[0] = cosf(pi / 3.0f);  a1[1] = sinf(pi / 3.0f);
  a1[2] = -sinf(pi / 3.0f); a1[3] = cosf(pi / 3.0f);
  a1[4] = 30.0f;            a1[5] = -70.0f;

  sj_tween_interp_affine2d(out, a0, a1, 0.5f, 1);
  assert(approx_eq(out[0], cosf(pi / 6.0f), 1e-4f));
  assert(approx_eq(out[1], sinf(pi / 6.0f), 1e-4f));
  assert(approx_eq(out[2], -sinf(pi / 6.0f), 1e-4f));
  assert(approx_eq(out[3], cosf(pi / 6.0f), 1e-4f));
  assert(approx_eq(sqrtf(out[0] * out[0] + out[1] * out[1]), 1.0f, 1e-5f));
  assert(approx_eq(out[4], 20.0f, 1e-5f));
  assert(approx_eq(out[5], -60.0f, 1e-5f));

  /* 3. Mirrored bone (det < 0 on both frames) interpolates smoothly */
  a0[0] = -1.0f; a0[1] = 0.0f; a0[2] = 0.0f; a0[3] = 1.0f; a0[4] = 0.0f; a0[5] = 0.0f;
  a1[0] = -1.2f; a1[1] = 0.0f; a1[2] = 0.0f; a1[3] = 0.8f; a1[4] = 8.0f; a1[5] = 4.0f;
  sj_tween_interp_affine2d(out, a0, a1, 0.5f, 1);
  assert(approx_eq(out[0], -1.1f, 1e-5f) && approx_eq(out[3], 0.9f, 1e-5f));
  assert(approx_eq(out[4], 4.0f, 1e-5f) && approx_eq(out[5], 2.0f, 1e-5f));

  /* 4. Mirror flip (det0 > 0 -> det1 < 0): snaps cleanly without collapsing through 0 */
  a0[0] = 1.0f;  a0[1] = 0.0f; a0[2] = 0.0f; a0[3] = 1.0f; a0[4] = 5.0f;  a0[5] = 6.0f;
  a1[0] = -1.0f; a1[1] = 0.0f; a1[2] = 0.0f; a1[3] = 1.0f; a1[4] = 15.0f; a1[5] = 16.0f;
  sj_tween_interp_affine2d(out, a0, a1, 0.5f, 1);
  assert(approx_eq(out[0], 1.0f, 1e-5f) && approx_eq(out[4], 5.0f, 1e-5f));

  /* 5. >180-unit teleport cut: snaps cleanly to authored frame */
  a0[0] = 1.0f; a0[1] = 0.0f; a0[2] = 0.0f; a0[3] = 1.0f; a0[4] = 0.0f;   a0[5] = 0.0f;
  a1[0] = 1.0f; a1[1] = 0.0f; a1[2] = 0.0f; a1[3] = 1.0f; a1[4] = 250.0f; a1[5] = 0.0f;
  sj_tween_interp_affine2d(out, a0, a1, 0.5f, 1);
  assert(approx_eq(out[4], 0.0f, 1e-5f));

  /* 6. Joint-Socket Rule on sprite-frame swap (e.g. Wilson hand-2 -> hand-5
        with 170-deg baked atlas rotation): socket (tx, ty) interpolates smoothly
        so hand stays attached to moving wrist, while M0 orientation is held! */
  a0[0] = 1.0f; a0[1] = 0.0f; a0[2] = 0.0f; a0[3] = 1.0f;
  a0[4] = 10.0f; a0[5] = -20.0f;
  a1[0] = cosf(170.0f * pi / 180.0f);  a1[1] = sinf(170.0f * pi / 180.0f);
  a1[2] = -sinf(170.0f * pi / 180.0f); a1[3] = cosf(170.0f * pi / 180.0f);
  a1[4] = 20.0f; a1[5] = -30.0f;
  sj_tween_interp_affine2d(out, a0, a1, 0.5f, 0);
  assert(approx_eq(out[0], 1.0f, 1e-5f) && approx_eq(out[1], 0.0f, 1e-5f));
  assert(approx_eq(out[4], 15.0f, 1e-5f) && approx_eq(out[5], -25.0f, 1e-5f));

  /* 7. O(N) two-pass element matching:
        - Elements 0 & 1 share identical (layer=10, sym=100, frm=0) -> FIFO match!
        - Element 2 swaps sym_frame 2 -> 5 on (layer=20, sym=200) -> Pass 2 socket match! */
  make_test_elem(els0 + 0 * 48, 10U, 100U, 0U, 1, 0, 0, 1, 0.0f,  10.0f);
  make_test_elem(els0 + 1 * 48, 10U, 100U, 0U, 1, 0, 0, 1, 50.0f, 10.0f);
  make_test_elem(els0 + 2 * 48, 20U, 200U, 2U, 1, 0, 0, 1, 10.0f, -40.0f);

  make_test_elem(els1 + 0 * 48, 10U, 100U, 0U, 1, 0, 0, 1, 8.0f,  14.0f);
  make_test_elem(els1 + 1 * 48, 10U, 100U, 0U, 1, 0, 0, 1, 58.0f, 18.0f);
  make_test_elem(els1 + 2 * 48, 20U, 200U, 5U, -1, 0, 0, -1, 18.0f, -48.0f);

  sj_tween_interpolate_elements(batch, els0, 3U, els1, 3U, 0.5f);
  assert(approx_eq(batch[0][4], 4.0f,  1e-2f) && approx_eq(batch[0][5], 12.0f, 1e-2f));
  assert(approx_eq(batch[1][4], 54.0f, 1e-2f) && approx_eq(batch[1][5], 14.0f, 1e-2f));
  assert(approx_eq(batch[2][0], 1.0f,  1e-2f) && approx_eq(batch[2][4], 14.0f, 1e-2f) &&
         approx_eq(batch[2][5], -44.0f, 1e-2f));
}

static void test_opt10_tween_clock_table(void)
{
  const SjTweenPlayback playing = { 1.f, 0 }, paused = { 0.f, 0 };
  static SjTweenClockTable tbl;
  uint32_t next_idx = 0;
  float alpha = 0.0f, alpha_bloom = 0.0f;
  const uintptr_t key = 0x10002000UL;
  const uintptr_t def = 0x30004000UL;
  const float dt120 = 1.0f / 120.0f;

  memset(&tbl, 0, sizeof(tbl));

  /* 1. 30 Hz world animation rendered at 120 FPS (4 render frames per sim tick) */
  assert(sj_tween_clock_step(&tbl, key, def, 4U, 30.0f, 1U, 0.0f, 0U, 1U, dt120, playing,
                             &next_idx, &alpha) == 0);
  /* Before first sim tick advance, static pose holds steady (alpha=0) */
  assert(sj_tween_clock_step(&tbl, key, def, 4U, 30.0f, 1U, 0.0f, 0U, 2U, dt120, playing,
                             &next_idx, &alpha) == 0);

  /* Sim tick 1 advances raw_time to 1/30s (frame 1) on render frame 5:
     right on the 30 Hz tick boundary, alpha == 0 (exact authored keyframe!),
     and even though only 1/120s elapsed before this first step, rate seeds cleanly at 1.0x! */
  assert(sj_tween_clock_step(&tbl, key, def, 4U, 30.0f, 1U, 1.0f / 30.0f, 1U, 5U, dt120, playing,
                             &next_idx, &alpha) == 0);
  assert(approx_eq(alpha, 0.0f, 1e-5f));
  /* Intermediate 120 Hz frames 6, 7, 8 smoothly ramp alpha (0.25, 0.50, 0.75) toward frame 2 */
  assert(sj_tween_clock_step(&tbl, key, def, 4U, 30.0f, 1U, 1.0f / 30.0f, 1U, 6U, dt120, playing,
                             &next_idx, &alpha_bloom) == 1);
  assert(next_idx == 2U && approx_eq(alpha_bloom, 0.25f, 1e-3f));

  /* Multi-pass deduplication: Color pass on the SAME render_frame_id=6 gets
     bit-identical (next_idx, alpha) as the Bloom pass! */
  assert(sj_tween_clock_step(&tbl, key, def, 4U, 30.0f, 1U, 1.0f / 30.0f, 1U, 6U, dt120, playing,
                             &next_idx, &alpha) == 1);
  assert(next_idx == 2U && alpha == alpha_bloom);

  assert(sj_tween_clock_step(&tbl, key, def, 4U, 30.0f, 1U, 1.0f / 30.0f, 1U, 7U, dt120, playing,
                             &next_idx, &alpha) == 1);
  assert(approx_eq(alpha, 0.50f, 1e-3f));

  /* PLAY_LOOP wrap-around on last frame (curr_frame_idx=3 -> next_idx=0):
     6 frames elapsed since frame 7 (2*dt120 + 6*dt120 = 8/120 = 2/30s == delta_raw),
     so rate stays 1.0x -> exact keyframe on tick frame 13 (alpha=0), then 0.25 on sub-frame 14! */
  assert(sj_tween_clock_step(&tbl, key, def, 4U, 30.0f, 1U, 3.0f / 30.0f, 3U, 13U, 6.0f * dt120, playing,
                             &next_idx, &alpha) == 0);
  assert(sj_tween_clock_step(&tbl, key, def, 4U, 30.0f, 1U, 3.0f / 30.0f, 3U, 14U, dt120, playing,
                             &next_idx, &alpha) == 1);
  assert(next_idx == 0U && approx_eq(alpha, 0.25f, 1e-3f));

  /* Pausing on an authored keyframe immediately holds it, including the
     last frame of a loop. Repeated passes must see the same pose. */
  for (uint32_t f = 15; f < 115; f++) {
    assert(!sj_tween_clock_step(&tbl, key, def, 4, 30, 1, 3.0f / 30, 3,
                                f, dt120, paused, &next_idx, &alpha));
    assert(next_idx == 3 && alpha == 0);
  }
  assert(!sj_tween_clock_step(&tbl, key, def, 4, 30, 1, 0, 0, 115, dt120, playing, &next_idx, &alpha));
  assert(sj_tween_clock_step(&tbl, key, def, 4, 30, 1, 0, 0, 116, dt120, playing, &next_idx, &alpha));
  assert(next_idx == 1 && approx_eq(alpha, .25f, 1e-4f));

  /* Same drawable, different clip, paused at zero and then at a fractional time. */
  for (uint32_t f = 117; f < 137; f++) {
    float raw = f < 127 ? 0 : .137f;
    int active = sj_tween_clock_step(&tbl, key, def + 1, 66, 30, 1, raw,
                                     f < 127 ? 0 : 4, f, dt120, paused, &next_idx, &alpha);
    assert(active == (f >= 127));
    assert(approx_eq(alpha, f < 127 ? 0 : .11f, 1e-4f));
  }

  /* Even on a clip change, a non-finite rate cannot produce a NaN
     interpolation matrix or move a fractional pose. */
  for (uint32_t i = 0; i < 4; ++i) {
    assert(sj_tween_clock_step(&tbl, key, def + 2, 16, 30, 1, .137f, 4,
                               137 + i, dt120, (SjTweenPlayback){ i < 2 ? INFINITY : NAN, 0 },
                               &next_idx, &alpha));
    assert(next_idx == 5 && approx_eq(alpha, .11f, 1e-4f));
  }

  /* PLAY_ONCE (play_mode=0) holds final frame (curr_frame_idx == num_frames-1) */
  assert(sj_tween_clock_step(&tbl, key + 8U, def, 4U, 30.0f, 0U, 3.0f / 30.0f, 3U, 200U, dt120, playing,
                             &next_idx, &alpha) == 0);

  /* PLAY_PERCENT (play_mode=2): SetPercent(0.5) across 4 frames -> pos=1.5 -> 1->2, alpha=0.5 */
  assert(sj_tween_clock_step(&tbl, key + 16U, def, 4U, 30.0f, 2U, 0.5f, 1U, 201U, dt120, playing,
                             &next_idx, &alpha) == 1);
  assert(next_idx == 2U && approx_eq(alpha, 0.5f, 1e-4f));
}

static void test_opt10_adversarial_edge_cases(void)
{
  const SjTweenPlayback playing = { 1.f, 0 }, paused = { 0.f, 0 };
  static SjTweenClockTable tbl;
  uint32_t next_idx = 0;
  float alpha = 0.0f;
  const float dt120 = 1.0f / 120.0f;
  const float dt165 = 1.0f / 165.0f;

  memset(&tbl, 0, sizeof(tbl));

  /* 1. Off-screen frustum-cull gap on active entity:
        Leaving view for 40 frames (delta_raw = 0.20s < 0.25s while render_frame_id
        jumps 10 -> 50) re-baselines cleanly on re-entry (holding frame 7 without
        spiking rate to 4.0x or drifting if paused), then resumes 1.0x interpolation
        as soon as the next 30 Hz sim tick arrives at frame 54! */
  {
    const uintptr_t k = 0x55001100UL, d = 0x77001100UL;
    sj_tween_clock_step(&tbl, k, d, 12U, 30.0f, 1U, 0.0f, 0U, 5U, dt120, playing, &next_idx, &alpha);
    sj_tween_clock_step(&tbl, k, d, 12U, 30.0f, 1U, 1.0f / 30.0f, 1U, 9U, 4.0f * dt120, playing, &next_idx, &alpha);
    sj_tween_clock_step(&tbl, k, d, 12U, 30.0f, 1U, 1.0f / 30.0f, 1U, 10U, dt120, playing, &next_idx, &alpha);
    /* Off-screen for frames 11..49 (40 frames = 0.333s, +6 anim frames = 0.200s):
       plausible 0.6x off-screen run seeds cleanly at 1.0x (never 4.0x!) */
    assert(sj_tween_clock_step(&tbl, k, d, 12U, 30.0f, 1U, 7.0f / 30.0f, 7U, 50U, dt120, playing,
                               &next_idx, &alpha) == 0);
    assert(sj_tween_clock_step(&tbl, k, d, 12U, 30.0f, 1U, 7.0f / 30.0f, 7U, 51U, dt120, playing,
                               &next_idx, &alpha) == 1);
    assert(next_idx == 8U && approx_eq(alpha, 0.25f, 1e-3f));
  }

  /* 2. Static prop off-screen cull gap: never stepped (raw_time stays 0.0f) ->
        must remain inactive (alpha=0) so AnimMeshCache VBOs continue hitting! */
  {
    const uintptr_t k = 0x55002200UL, d = 0x77002200UL;
    assert(sj_tween_clock_step(&tbl, k, d, 6U, 30.0f, 1U, 0.0f, 0U, 1U, dt120, playing, &next_idx, &alpha) == 0);
    assert(sj_tween_clock_step(&tbl, k, d, 6U, 30.0f, 1U, 0.0f, 0U, 80U, dt120, playing, &next_idx, &alpha) == 0);
    assert(sj_tween_clock_step(&tbl, k, d, 6U, 30.0f, 1U, 0.0f, 0U, 81U, dt120, playing, &next_idx, &alpha) == 0);
    assert(alpha == 0.0f);
  }

  /* 3. First-observation loop wrap (enters view on last frame 5, first tick wraps 5 -> 0):
        must immediately tween frame 0 -> 1 without stalling! */
  {
    const uintptr_t k = 0x55003300UL, d = 0x77003300UL;
    assert(sj_tween_clock_step(&tbl, k, d, 6U, 30.0f, 1U, 5.0f / 30.0f, 5U, 10U, dt120, playing,
                               &next_idx, &alpha) == 0);
    assert(sj_tween_clock_step(&tbl, k, d, 6U, 30.0f, 1U, 0.0f, 0U, 12U, dt120, playing,
                               &next_idx, &alpha) == 0);
    assert(sj_tween_clock_step(&tbl, k, d, 6U, 30.0f, 1U, 0.0f, 0U, 13U, dt120, playing,
                               &next_idx, &alpha) == 1);
    assert(next_idx == 1U && approx_eq(alpha, 0.25f, 1e-3f));
  }

  /* DST keeps a second cycle of raw time. The clock can roll 32/30
     back to 17/30 while the displayed 16-frame clip advances 0 -> 1.
     Compare every intermediate draw, including two-frame advances. */
  for (uint32_t step = 1; step <= 2; ++step) {
    const uint32_t n = 16;
    const uintptr_t k = 0x55004000UL + step;
    for (uint32_t i = 0; i < 24; ++i) {
      uint32_t pos = (step == 1 ? 30 : 28) + (i / 4) * step;
      float raw = (float)(pos > 32 ? pos - n : pos) / 30;
      sj_tween_clock_step(&tbl, k, 3, n, 30, 1, raw, pos % n, i + 1,
                          dt120, (SjTweenPlayback){ (float)step, 0 }, &next_idx, &alpha);
      if (i >= 4) {
        float expect = fminf(.995f, (float)((i % 4) * step) / 4);
        assert(approx_eq(alpha, expect, 1e-4f));
      }
    }
  }

  /* A seek can occur on the next high-refresh draw or exactly one tick
     later. Also test the off-screen case and a reset near the loop end. */
  {
    static const struct { uint32_t from, to, skipped; } cases[] = {
      {1, 12, 0}, {1, 6, 0}, {1, 3, 0}, {12, 0, 0}, {18, 0, 0}, {1, 12, 4},
    };
    for (size_t ci = 0; ci < sizeof(cases) / sizeof(cases[0]); ++ci) {
      for (uint32_t delay = 1; delay <= 4; delay += 3) {
        const uintptr_t k = 0x55004400UL + ci * 16 + delay;
        uint32_t i, from = cases[ci].from, to = cases[ci].to;
        for (i = 1; i < 5 + delay; ++i) {
          uint32_t idx = i < 5 ? from - 1 : from;
          sj_tween_clock_step(&tbl, k, 2, 20, 30, 1, idx / 30.f, idx, i,
                              dt120, playing, &next_idx, &alpha);
        }
        for (i = 0; i < 6; ++i) {
          assert(!sj_tween_clock_step(&tbl, k, 2, 20, 30, 1, to / 30.f, to,
                                      5 + delay + cases[ci].skipped + i,
                                      dt120, playing, &next_idx, &alpha));
          assert(next_idx == to && alpha == 0);
        }
      }
    }
  }

  /* A partial first tick after a clip change used to estimate 0.8x for a
     0.4x animation and overshoot the second tick (0.992 -> 0.800). */
  {
    const uintptr_t k = 0x55005500UL;
    sj_tween_clock_step(&tbl, k, 1, 66, 30, 1, .137f, 4, 1, dt120, paused, &next_idx, &alpha);
    for (uint32_t i = 0; i < 10; ++i) {
      float sample = i < 2 ? 0 : (i < 6 ? .4f : .8f);
      sj_tween_clock_step(&tbl, k, 2, 16, 30, 1, sample / 30, 0, 2 + i,
                          dt120, (SjTweenPlayback){ .4f, 0 }, &next_idx, &alpha);
      float expected = i < 2 ? i * .1f : fminf(.995f, .2f + i * .1f);
      assert(approx_eq(alpha, expected, 1e-4f));
    }
    for (uint32_t i = 12; i < 30; ++i) {
      sj_tween_clock_step(&tbl, k, 2, 16, 30, 1, .8f / 30, 0, i,
                          dt120, paused, &next_idx, &alpha);
      assert(approx_eq(alpha, .8f, 1e-4f));
    }
  }

  /* 6. UIAnim high-refresh (165 Hz) fractional raw_time continuity right across
        DST's (raw_time + 0.001f) * 30.0f integer frame switch points */
  {
    const uintptr_t k = 0x55006600UL, d = 0x77006600UL;
    float prev_pos = -1.0f;
    uint32_t rf;
    for (rf = 1U; rf <= 50U; rf++) {
      float raw = (float)(rf - 1U) * dt165;
      uint32_t cidx = (uint32_t)((raw + 0.001f) * 30.0f) % 16U;
      float pos;
      sj_tween_clock_step(&tbl, k, d, 16U, 30.0f, 1U, raw, cidx, rf, dt165, playing,
                          &next_idx, &alpha);
      pos = (float)cidx + alpha;
      assert(pos >= prev_pos - 0.035f);
      prev_pos = pos;
    }
  }

  /* A server pause reaches the client while the previous 0.4x draw is
     still queued. Do not rewind it from 15.4 to 15.2 for one draw. */
  {
    const uintptr_t k = 0x55006700UL;
    const SjTweenPlayback slow = { .4f, 0 }, pending = { 0.f, 1 };
    sj_tween_clock_step(&tbl, k, 3, 55, 30, 1, 14.8f/30, 14, 1,
                        dt120, slow, &next_idx, &alpha);
    for (uint32_t i = 2; i <= 5; ++i) {
      sj_tween_clock_step(&tbl, k, 3, 55, 30, 1, 15.2f/30, 15, i,
                          dt120, i == 5 ? pending : slow, &next_idx, &alpha);
      assert(approx_eq(alpha, i == 2 ? .2f : i == 3 ? .3f : .4f, 1e-4f));
    }
    for (uint32_t i = 6; i < 10; ++i) {
      sj_tween_clock_step(&tbl, k, 3, 55, 30, 1, 15.6f/30, 15, i,
                          dt120, paused, &next_idx, &alpha);
      assert(approx_eq(alpha, .6f, 1e-4f));
    }
  }

  /* 7. Ambiguous 2-vs-1 Pass-2 element cardinality & malformed clock inputs */
  {
    uint8_t e0[2 * SJ_TWEEN_ELEMENT_STRIDE];
    uint8_t e1[1 * SJ_TWEEN_ELEMENT_STRIDE];
    float out_aff[2][6];
    float nan_v = 0.0f / 0.0f;

    make_test_elem(e0 + 0 * 48, 5U, 50U, 1U, 1, 0, 0, 1, 10.0f, 20.0f);
    make_test_elem(e0 + 1 * 48, 5U, 50U, 2U, 1, 0, 0, 1, 30.0f, 40.0f);
    make_test_elem(e1 + 0 * 48, 5U, 50U, 9U, 1, 0, 0, 1, 90.0f, 90.0f);
    /* rem0=2 != rem1=1 -> neither element warps toward e1[0]! */
    sj_tween_interpolate_elements(out_aff, e0, 2U, e1, 1U, 0.5f);
    assert(approx_eq(out_aff[0][4], 10.0f, 1e-3f));
    assert(approx_eq(out_aff[1][4], 30.0f, 1e-3f));

    /* Regression (marsh_tile / fire_over): duplicate (sym, lay) group where
       each element advances frm by +1. Exact-frm matching MUST NOT cross-match
       e0[0](frm=8) with e1[1](frm=8) or shift the group in draw order. */
    {
      uint8_t r0[2 * SJ_TWEEN_ELEMENT_STRIDE];
      uint8_t r1[2 * SJ_TWEEN_ELEMENT_STRIDE];
      float rout[2][6];
      make_test_elem(r0 + 0 * 48, 0x6f19a9a4U, 0x1c0b21a8U, 8U, 1, 0, 0, 1, -5.5f, 27.9f);
      make_test_elem(r0 + 1 * 48, 0x6f19a9a4U, 0x1c0b21a8U, 7U, 1, 0, 0, 1, -113.8f, -112.5f);
      make_test_elem(r1 + 0 * 48, 0x6f19a9a4U, 0x1c0b21a8U, 9U, 1, 0, 0, 1, -5.5f, 27.9f);
      make_test_elem(r1 + 1 * 48, 0x6f19a9a4U, 0x1c0b21a8U, 8U, 1, 0, 0, 1, -113.8f, -112.5f);
      sj_tween_interpolate_elements(rout, r0, 2U, r1, 2U, 0.5f);
      assert(approx_eq(rout[0][4], -5.5f, 0.5f));
      assert(approx_eq(rout[0][5], 27.9f, 0.5f));
      assert(approx_eq(rout[1][4], -113.8f, 0.5f));
      assert(approx_eq(rout[1][5], -112.5f, 0.5f));
    }

    /* Regression (fireflies): unequal-cardinality duplicate (sym, lay) group
       where a sprite despawns and another shares frm=1 with a different sprite.
       The entire group MUST hold static rather than teleporting across screen. */
    {
      uint8_t f0[3 * SJ_TWEEN_ELEMENT_STRIDE];
      uint8_t f1[2 * SJ_TWEEN_ELEMENT_STRIDE];
      float fout[3][6];
      make_test_elem(f0 + 0 * 48, 0x19df60e3U, 0x3a67dc7dU, 0U, 1, 0, 0, 1, 104.0f, -250.0f);
      make_test_elem(f0 + 1 * 48, 0x19df60e3U, 0x3a67dc7dU, 1U, 1, 0, 0, 1, -26.0f, -330.0f);
      make_test_elem(f0 + 2 * 48, 0x19df60e3U, 0x3a67dc7dU, 2U, 1, 0, 0, 1, 50.0f, -290.0f);
      make_test_elem(f1 + 0 * 48, 0x19df60e3U, 0x3a67dc7dU, 1U, 1, 0, 0, 1, 106.0f, -257.0f);
      make_test_elem(f1 + 1 * 48, 0x19df60e3U, 0x3a67dc7dU, 2U, 1, 0, 0, 1, -28.0f, -336.0f);
      sj_tween_interpolate_elements(fout, f0, 3U, f1, 2U, 0.5f);
      assert(approx_eq(fout[0][4], 104.0f, 0.5f));
      assert(approx_eq(fout[1][4], -26.0f, 0.5f));
      assert(approx_eq(fout[2][4], 50.0f, 0.5f));
    }

    /* Equal-cardinality duplicate (sym, lay) group with identical frm multiset
       reordered in draw order preserves exact (sym, lay, frm) identity. */
    {
      uint8_t s0[2 * SJ_TWEEN_ELEMENT_STRIDE];
      uint8_t s1[2 * SJ_TWEEN_ELEMENT_STRIDE];
      float sout[2][6];
      make_test_elem(s0 + 0 * 48, 7U, 70U, 3U, 1, 0, 0, 1, 10.0f, 0.0f);
      make_test_elem(s0 + 1 * 48, 7U, 70U, 5U, 1, 0, 0, 1, 60.0f, 0.0f);
      make_test_elem(s1 + 0 * 48, 7U, 70U, 5U, 1, 0, 0, 1, 64.0f, 0.0f);
      make_test_elem(s1 + 1 * 48, 7U, 70U, 3U, 1, 0, 0, 1, 14.0f, 0.0f);
      sj_tween_interpolate_elements(sout, s0, 2U, s1, 2U, 0.5f);
      assert(approx_eq(sout[0][4], 12.0f, 0.5f));
      assert(approx_eq(sout[1][4], 62.0f, 0.5f));
    }

    assert(sj_tween_clock_step(&tbl, 0x9999UL, 0x8888UL, 4U, 30.0f, 1U, nan_v,
                               0U, 1U, dt120, playing, &next_idx, &alpha) == 0);
    assert(sj_tween_clock_step(&tbl, 0x9999UL, 0x8888UL, 4U, 30.0f, 1U, -0.5f,
                               0U, 2U, dt120, playing, &next_idx, &alpha) == 0);
    assert(sj_tween_clock_step(&tbl, 0x9999UL, 0x8888UL, 1U, 30.0f, 1U, 0.0f,
                               0U, 3U, dt120, playing, &next_idx, &alpha) == 0);
  }

  /* 8. Full 56-combination (rate x speed) monotonicity sweep + 512-element
        full sprite-swap Pass-2 FIFO & unequal-count matching check */
  {
    static const int k_rates[] = { 60, 75, 90, 120, 144, 165, 240, 1000 };
    static const float k_speeds[] = { 0.1f, 0.4f, 0.5f, 0.75f, 1.0f, 1.5f, 2.0f };
    size_t ri, si;
    for (ri = 0; ri < sizeof(k_rates) / sizeof(k_rates[0]); ri++) {
      for (si = 0; si < sizeof(k_speeds) / sizeof(k_speeds[0]); si++) {
        int rate = k_rates[ri];
        float speed = k_speeds[si];
        float pre = 0.0f;
        int i;
        memset(&tbl, 0, sizeof(tbl));
        for (i = 0; i < rate * 4; i++) {
          int tick = (i * 30) / rate;
          float raw = (float)tick * speed / 30.0f;
          uint32_t kidx = (uint32_t)((raw + 0.001f) * 30.0f);
          float pos;
          sj_tween_clock_step(&tbl, 1UL, 1UL, 500U, 30.0f, 1U, raw, kidx,
                              (uint32_t)(i + 1), 1.0f / (float)rate, (SjTweenPlayback){ speed, 0 },
                              &next_idx, &alpha);
          pos = (float)kidx + alpha;
          assert(pos >= pre - 1e-4f);
          pre = pos;
        }
      }
    }

    {
      static uint8_t big0[SJ_TWEEN_MAX_ELEMENTS * SJ_TWEEN_ELEMENT_STRIDE];
      static uint8_t big1[SJ_TWEEN_MAX_ELEMENTS * SJ_TWEEN_ELEMENT_STRIDE];
      static float big_out[SJ_TWEEN_MAX_ELEMENTS][6];
      uint32_t idx;
      for (idx = 0; idx < SJ_TWEEN_MAX_ELEMENTS; idx++) {
        /* Pairwise duplicate (lay, sym) groups for first 64 elements to verify
           multi-member FIFO Pass-2 matching, and distinct layers for 64..511. */
        uint32_t grp = (idx < 64U) ? (idx / 2U) : idx;
        make_test_elem(big0 + idx * 48U, grp, grp + 1000U, 1U + (idx & 1U),
                       1, 0, 0, 1, (float)idx, 10.0f);
        make_test_elem(big1 + idx * 48U, grp, grp + 1000U, 9U + (idx & 1U),
                       1, 0, 0, 1, (float)idx + 20.0f, 30.0f);
      }
      sj_tween_interpolate_elements(big_out, big0, SJ_TWEEN_MAX_ELEMENTS,
                                    big1, SJ_TWEEN_MAX_ELEMENTS, 0.5f);
      for (idx = 0; idx < SJ_TWEEN_MAX_ELEMENTS; idx++) {
        assert(approx_eq(big_out[idx][4], (float)idx + 10.0f, 0.25f));
        assert(approx_eq(big_out[idx][5], 20.0f, 0.25f));
      }
    }
  }
}

static void test_adaptive_jit_frame_budget_kernels(void)
{
  uint32_t us = 999U;

  /* Env parser */
  assert(sj_fps_parse_jit_budget_env("0", &us) == 1 && us == 0U);
  assert(sj_fps_parse_jit_budget_env("750", &us) == 1 && us == 750U);
  assert(sj_fps_parse_jit_budget_env(" 1500 ", &us) == 1 && us == 1500U);
  assert(sj_fps_parse_jit_budget_env("+2500", &us) == 1 && us == 2500U);
  assert(sj_fps_parse_jit_budget_env("OFF", &us) == 1 && us == 0U);
  assert(sj_fps_parse_jit_budget_env("unlimited", &us) == 1 && us == 0U);
  assert(sj_fps_parse_jit_budget_env("disable", &us) == 1 && us == 0U);
  assert(sj_fps_parse_jit_budget_env("999999999", &us) == 1 && us == SJ_JIT_BUDGET_MAX_US);
  assert(sj_fps_parse_jit_budget_env("", &us) == 0);
  assert(sj_fps_parse_jit_budget_env("-1", &us) == 0);
  assert(sj_fps_parse_jit_budget_env("1200us", &us) == 0);
  assert(sj_fps_parse_jit_budget_env("bogus", &us) == 0);

  /* Loading screens / worldgen (!in_gameplay): ALWAYS 0 (unlimited) */
  assert(sj_fps_compute_jit_frame_budget_us(0, 60.0f, 0, 0U) == 0U);
  assert(sj_fps_compute_jit_frame_budget_us(0, 144.0f, 0, 0U) == 0U);
  assert(sj_fps_compute_jit_frame_budget_us(0, 240.0f, 0, 0U) == 0U);
  assert(sj_fps_compute_jit_frame_budget_us(0, 240.0f, 1, 1500U) == 0U);

  /* Active gameplay tiers */
  assert(sj_fps_compute_jit_frame_budget_us(1, 30.0f, 0, 0U) == 2000U);
  assert(sj_fps_compute_jit_frame_budget_us(1, 60.0f, 0, 0U) == 2000U);
  assert(sj_fps_compute_jit_frame_budget_us(1, 99.9f, 0, 0U) == 2000U);
  assert(sj_fps_compute_jit_frame_budget_us(1, 100.0f, 0, 0U) == 1200U);
  assert(sj_fps_compute_jit_frame_budget_us(1, 120.0f, 0, 0U) == 1200U);
  assert(sj_fps_compute_jit_frame_budget_us(1, 144.0f, 0, 0U) == 1200U);
  assert(sj_fps_compute_jit_frame_budget_us(1, 179.9f, 0, 0U) == 1200U);
  assert(sj_fps_compute_jit_frame_budget_us(1, 180.0f, 0, 0U) == 750U);
  assert(sj_fps_compute_jit_frame_budget_us(1, 240.0f, 0, 0U) == 750U);
  assert(sj_fps_compute_jit_frame_budget_us(1, 1000.0f, 0, 0U) == 750U);

  /* Explicit env override during active gameplay */
  assert(sj_fps_compute_jit_frame_budget_us(1, 240.0f, 1, 1600U) == 1600U);
  assert(sj_fps_compute_jit_frame_budget_us(1, 144.0f, 1, 0U) == 0U);
}

static int sim_step_klei_reference(float *fixed_acc, float *static_acc,
                                   float dt, float time_scale)
{
  const float tick = 1.0f / 30.0f;
  const float max_dt = 4.0f / 30.0f;
  float clamped = (dt > max_dt) ? max_dt : (dt < 0.0f ? 0.0f : dt);
  float scaled = clamped * time_scale;
  int ticks = 0;

  *static_acc += scaled;
  while (*static_acc > tick)
    *static_acc -= tick;

  *fixed_acc += scaled;
  while (*fixed_acc > tick) {
    *fixed_acc -= tick;
    ticks++;
  }
  return ticks;
}

static void test_sim_catchup_pacer_kernels(void)
{
  SjSimCatchupState st;
  SjSimCatchupPlan plan;
  float acc_f = 0.0f, acc_s = 0.0f;
  float ref_f = 0.0f, ref_s = 0.0f;
  int paced_total = 0, ref_total = 0;
  int f;

  sj_sim_catchup_reset(&st);

  /* 1. First post-load frame (in_gameplay 0 -> 1) passes straight through */
  plan = sj_sim_catchup_pace_begin(&st, 0x1000UL, 0.120f, &acc_f, &acc_s,
                                   1.0f, 1, 1, 0, 0, 120.0f);
  assert(plan.active == 0 && approx_eq(plan.dt_for_update, 0.120f, 1e-6f));
  assert(st.carry_dt == 0.0f && st.was_in_gameplay == 1);

  /* 2. 100 ms hitch at 120 FPS after 3 smooth frames (acc = 0.025s):
        Stock Klei runs 3 ticks back-to-back in ONE render frame;
        Pacer runs AT MOST 1 tick per render frame (1, 1, 1, 1) with exact
        30 Hz simulation time conservation! */
  acc_f = acc_s = 0.025f;
  ref_f = ref_s = 0.025f;
  for (f = 0; f < 6; f++) {
    float dt = (f == 0) ? 0.100f : (1.0f / 120.0f);
    int ticks_paced, ticks_ref;

    ticks_ref = sim_step_klei_reference(&ref_f, &ref_s, dt, 1.0f);
    if (f == 0)
      assert(ticks_ref == 3); /* Stock 3-tick single-frame spike */
    ref_total += ticks_ref;

    plan = sj_sim_catchup_pace_begin(&st, 0x1000UL, dt, &acc_f, &acc_s,
                                     1.0f, 1, 1, 0, 0, 120.0f);
    ticks_paced = sim_step_klei_reference(&acc_f, &acc_s, plan.dt_for_update, 1.0f);
    sj_sim_catchup_pace_end(&st, &plan, &acc_f, &acc_s, 0);
    assert(ticks_paced <= 1); /* NEVER > 1 tick in a single render frame! */
    paced_total += ticks_paced;
  }
  assert(st.carry_dt == 0.0f);
  assert(paced_total == ref_total);
  assert(approx_eq(acc_f, ref_f, 1e-5f));
  assert(approx_eq(acc_s, ref_s, 1e-5f));

  /* 3. Pre-existing [sim + 0x238] accumulator spike (0.125s already in acc):
        holds excess (<= 0.100s), runs 1 tick on frame 1, restores excess, and
        drains smoothly at 1 tick/frame across subsequent frames! */
  acc_f = acc_s = 0.125f;
  paced_total = 0;
  for (f = 0; f < 6; f++) {
    int ticks_paced;
    plan = sj_sim_catchup_pace_begin(&st, 0x1000UL, 1.0f / 240.0f, &acc_f, &acc_s,
                                     1.0f, 1, 1, 0, 0, 240.0f);
    if (f == 0)
      assert(plan.held_fixed_acc > 0.08f);
    ticks_paced = sim_step_klei_reference(&acc_f, &acc_s, plan.dt_for_update, 1.0f);
    sj_sim_catchup_pace_end(&st, &plan, &acc_f, &acc_s, 0);
    assert(ticks_paced <= 1);
    paced_total += ticks_paced;
  }
  assert(paced_total == 4);
  assert(st.carry_dt == 0.0f);
  assert(approx_eq(acc_f, 0.125f + 6.0f / 240.0f - 4.0f / 30.0f, 1e-5f));

  /* 4. Massive 500 ms freeze clamps total lag at Klei's 4/30s (133.33 ms) cap */
  acc_f = acc_s = 0.0f;
  paced_total = 0;
  for (f = 0; f < 6; f++) {
    float dt = (f == 0) ? 0.500f : (1.0f / 240.0f);
    int ticks_paced;
    plan = sj_sim_catchup_pace_begin(&st, 0x1000UL, dt, &acc_f, &acc_s,
                                     1.0f, 1, 1, 0, 0, 240.0f);
    ticks_paced = sim_step_klei_reference(&acc_f, &acc_s, plan.dt_for_update, 1.0f);
    sj_sim_catchup_pace_end(&st, &plan, &acc_f, &acc_s, 0);
    assert(ticks_paced <= 1);
    paced_total += ticks_paced;
  }
  assert(paced_total == 4);
  assert(st.carry_dt == 0.0f);

  /* 5. Pause & c_speedmult (time_scale=2.0) bypass 1-tick cap cleanly */
  plan = sj_sim_catchup_pace_begin(&st, 0x1000UL, 0.080f, &acc_f, &acc_s,
                                   2.0f, 1, 1, 0, 0, 144.0f);
  assert(plan.active == 0 && approx_eq(plan.dt_for_update, 0.080f, 1e-6f));
}

static void test_fmod_oneshot_coalescer_kernels(void)
{
  SjFmodCoalesceTable tbl;
  uint64_t h_rock = sj_fmod_hash_path("dontstarve/wilson/rock_break");
  uint64_t h_rock_case = sj_fmod_hash_path("DontStarve\\wilson\\rock_break");
  uint64_t h_tree = sj_fmod_hash_path("dontstarve/forest/treeCrumble");
  int32_t qx = 0, qz = 0;
  int i, played = 0, skipped = 0;

  sj_fmod_coalesce_reset(&tbl);
  assert(h_rock != 0ULL && h_rock == h_rock_case && h_rock != h_tree);

  /* Uniform 1m x 1m floor quantization around origin */
  assert(sj_fmod_quantize_1m(-0.2f, 0.2f, &qx, &qz) == 1 && qx == -1 && qz == 0);
  assert(sj_fmod_quantize_1m(0.2f, -0.2f, &qx, &qz) == 1 && qx == 0 && qz == -1);
  assert(sj_fmod_quantize_1m(0.0f / 0.0f, 0.0f, &qx, &qz) == 0);

  /* 125 stacked tree_rock events in 1m cell (10, -21) on frame_epoch=100:
     exact K=4 voices played, 121 elided! */
  assert(sj_fmod_quantize_1m(10.25f, -20.75f, &qx, &qz) == 1 && qx == 10 && qz == -21);
  for (i = 0; i < 125; i++) {
    if (sj_fmod_coalesce_should_skip(&tbl, h_rock, qx, qz, 100U))
      skipped++;
    else
      played++;
  }
  assert(played == 4 && skipped == 121);

  /* Different sound in the SAME cell on the SAME frame gets its own K=4 budget */
  played = 0;
  for (i = 0; i < 10; i++) {
    if (!sj_fmod_coalesce_should_skip(&tbl, h_tree, qx, qz, 100U))
      played++;
  }
  assert(played == 4);

  /* Same sound in neighboring >1m cell (11, -21) on SAME frame plays K=4 */
  played = 0;
  for (i = 0; i < 10; i++) {
    if (!sj_fmod_coalesce_should_skip(&tbl, h_rock, qx + 1, qz, 100U))
      played++;
  }
  assert(played == 4);

  /* Next frame (epoch=101): original cell (10, -21) resets cleanly and plays K=4 */
  played = 0;
  for (i = 0; i < 10; i++) {
    if (!sj_fmod_coalesce_should_skip(&tbl, h_rock, qx, qz, 101U))
      played++;
  }
  assert(played == 4);

  /* Uncapped long mod sound paths (>256B): two 300-byte paths sharing a 280-byte
     prefix and differing at byte 280 MUST hash distinctly and keep independent
     voice budgets! */
  {
    char long_a[301];
    char long_b[301];
    char long_a_case[301];
    uint64_t ha, hb, ha_case;

    for (i = 0; i < 300; i++) {
      char c = (i % 35 == 0) ? '/' : (char)('a' + (i % 26));
      long_a[i] = c;
      long_b[i] = c;
      long_a_case[i] = (c == '/') ? '\\' : (char)(c - ('a' - 'A'));
    }
    long_a[280] = 'x';
    long_b[280] = 'y';
    long_a_case[280] = 'X';
    long_a[300] = '\0';
    long_b[300] = '\0';
    long_a_case[300] = '\0';

    ha = sj_fmod_hash_path(long_a);
    hb = sj_fmod_hash_path(long_b);
    ha_case = sj_fmod_hash_path(long_a_case);
    assert(ha != 0ULL && hb != 0ULL);
    assert(ha != hb);
    assert(ha == ha_case);

    played = 0;
    for (i = 0; i < 10; i++) {
      if (!sj_fmod_coalesce_should_skip(&tbl, ha, qx, qz, 102U))
        played++;
    }
    assert(played == 4);

    played = 0;
    for (i = 0; i < 10; i++) {
      if (!sj_fmod_coalesce_should_skip(&tbl, hb, qx, qz, 102U))
        played++;
    }
    assert(played == 4);
  }
}

int main(void)
{
  test_opt7_bloom_cull();
  test_opt8_uniform_cache_and_bones();
  test_opt9a_bt_substeps();
  test_opt9_fps_modes_and_pacing();
  test_opt10_fp16_and_polar_affine_tween();
  test_opt10_tween_clock_table();
  test_opt10_adversarial_edge_cases();
  test_adaptive_jit_frame_budget_kernels();
  test_sim_catchup_pacer_kernels();
  test_fmod_oneshot_coalescer_kernels();
  printf("test_dst_opt_win64_r12: ALL PASSED\n");
  return 0;
}
