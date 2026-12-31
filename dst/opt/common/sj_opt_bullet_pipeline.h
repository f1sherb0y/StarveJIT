/*
** StarveJIT Cross-Platform Bullet Step, Dbvt Broadphase & Multi-Thread Island/Coloring Kernels
** (`dst/opt/common/sj_opt_bullet_pipeline.h`)
**
** Cross-ABI Bullet rigid-body step, `btUnionFind` counting sort, `btDbvt` SSE2
** AABB overlap & `collideTV`, in-place filter update, translate-only Transform
** sync, `UpdateEntityPosition` fast path, LPT island partitioning, manifold
** counting sort & 128-color giant-island constraint coloring.
*/

#ifndef SJ_OPT_BULLET_PIPELINE_H
#define SJ_OPT_BULLET_PIPELINE_H

#include "sj_opt_common_base.h"
#include "sj_opt_tagset_spatial.h"

/* =========================================================================
** 3. Cross-ABI Bullet Physics Step, Narrowphase/Dbvt & Broadphase Kernels
** ========================================================================= */

#ifdef _WIN32
#ifndef STARVEJIT_WIN64_SRV_UNIT_TEST
#define SJ_SRV_BT_DAMP_CACHE_SIZE 8u
typedef struct SjSrvBtDampCacheSlot {
  uint32_t damp_bits;
  uint32_t dt_bits;
  float    factor;
  uint32_t valid;
} SjSrvBtDampCacheSlot;
typedef struct SjSrvBtDampCache {
  SjSrvBtDampCacheSlot slots[SJ_SRV_BT_DAMP_CACHE_SIZE];
} SjSrvBtDampCache;
typedef struct SjSrvBtUfElem {
  int32_t m_id;
  int32_t m_sz;
} SjSrvBtUfElem;
#endif
typedef SjSrvBtDampCache SjCommonBtDampCache;
typedef SjSrvBtUfElem    SjCommonBtUfElem;
#else
#ifndef STARVEJIT_OPT_UNIT_TEST
#define SJ_BT_DAMP_CACHE_SIZE 8u
typedef struct SjBtDampCacheSlot {
  uint32_t damp_bits;
  uint32_t dt_bits;
  float    factor;
  uint32_t valid;
} SjBtDampCacheSlot;
typedef struct SjBtDampCache {
  SjBtDampCacheSlot slots[SJ_BT_DAMP_CACHE_SIZE];
} SjBtDampCache;
typedef struct SjBtUfElem {
  int32_t m_id;
  int32_t m_sz;
} SjBtUfElem;
#endif
typedef SjBtDampCache SjCommonBtDampCache;
typedef SjBtUfElem    SjCommonBtUfElem;
#endif

#define SJ_COMMON_BT_DAMP_CACHE_SIZE 8u

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE uint32_t sj_common_bt_uid_hash(int32_t uid)
{
  uint32_t x = (uint32_t)uid;
  x ^= x >> 16;
  x *= 0x7feb352du;
  x ^= x >> 15;
  x *= 0x846ca68bu;
  x ^= x >> 16;
  return x;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE uint32_t sj_common_bt_ptr_hash_mask(uintptr_t ptr,
                                                         uint32_t mask)
{
  uint64_t h = (uint64_t)(ptr >> 4);
  h ^= h >> 33;
  h *= 0xff51afd7ed558ccdULL;
  h ^= h >> 33;
  return (uint32_t)h & mask;
}

SJ_OPT_UNUSED_INLINE int sj_common_bt_clamp_step_params(int max_substeps,
                                                        float fixed_dt,
                                                        int cap_substeps,
                                                        float *local_time)
{
  if (cap_substeps > 0 && max_substeps > cap_substeps) {
    max_substeps = cap_substeps;
    if (local_time && fixed_dt > 0.0f) {
      float max_accum = (float)cap_substeps * fixed_dt;
      if (*local_time > max_accum)
        *local_time = max_accum;
    }
  }
  return max_substeps;
}

SJ_OPT_UNUSED_INLINE float
sj_common_bt_damping_factor_cached(SjCommonBtDampCache *c, float damp, float dt)
{
  uint32_t db = 0u, tb = 0u, idx;
  float factor;
  if (damp == 0.0f && isfinite(dt))
    return 1.0f;
  memcpy(&db, &damp, sizeof(db));
  memcpy(&tb, &dt, sizeof(tb));
  if (c) {
    idx = (db ^ (tb * 2654435761u)) & (SJ_COMMON_BT_DAMP_CACHE_SIZE - 1u);
    if (c->slots[idx].valid &&
        c->slots[idx].damp_bits == db &&
        c->slots[idx].dt_bits == tb) {
      return c->slots[idx].factor;
    }
    factor = powf(1.0f - damp, dt);
    c->slots[idx].damp_bits = db;
    c->slots[idx].dt_bits   = tb;
    c->slots[idx].factor    = factor;
    c->slots[idx].valid     = 1u;
    return factor;
  }
  return powf(1.0f - damp, dt);
}

/* Opt 67B-4: O(N) path-compression + sorted check + counting sort for btUnionFind. */
SJ_OPT_UNUSED_INLINE int
sj_common_bt_uf_sort_islands_kernel(SjCommonBtUfElem *elems, int n,
                                    int32_t *counts, SjCommonBtUfElem *tmp)
{
  int i, sorted = 1, prev = 0;
  int32_t acc;

  if (!elems || n <= 0)
    return 1;
  for (i = 0; i < n; i++) {
    int32_t x = i;
    int32_t p = elems[x].m_id;
    int steps = 0;
    if (p < 0 || p >= n)
      return 0;
    while (p != x) {
      int32_t gp = elems[p].m_id;
      if (gp < 0 || gp >= n || ++steps > n)
        return 0;
      elems[x].m_id = gp;
      x = gp;
      p = elems[x].m_id;
      if (p < 0 || p >= n)
        return 0;
    }
    elems[i].m_id = x;
    if (i > 0 && x < prev)
      sorted = 0;
    prev = x;
  }
  if (sorted || n <= 1)
    return 1;
  if (!counts || !tmp)
    return 0;

  memset(counts, 0, (size_t)n * sizeof(int32_t));
  for (i = 0; i < n; i++)
    counts[elems[i].m_id]++;

  acc = 0;
  for (i = 0; i < n; i++) {
    int32_t c = counts[i];
    counts[i] = acc;
    acc += c;
  }

  for (i = 0; i < n; i++) {
    int32_t dst = counts[elems[i].m_id]++;
    tmp[dst] = elems[i];
  }
  memcpy(elems, tmp, (size_t)n * sizeof(SjCommonBtUfElem));
  return 1;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE void sj_common_bt_set_act_state_inline(uint8_t *body,
                                                            int32_t new_state)
{
  int32_t cur = SJ_ABI_RD(int32_t, body, SJ_BT_BODY_OFF_ACTIVATION_STATE);
  if ((uint32_t)(cur - 4) > 1u)
    SJ_ABI_WR(int32_t, body, SJ_BT_BODY_OFF_ACTIVATION_STATE, new_state);
}

SJ_OPT_UNUSED_INLINE void
sj_common_bt_update_activation_body(uint8_t *body, float dt,
                                    uint8_t disable_deact, float deact_time)
{
  int32_t state = SJ_ABI_RD(int32_t, body, SJ_BT_BODY_OFF_ACTIVATION_STATE);

  if (((uint32_t)(state - 2) & ~2u) != 0u) {
    const float *lin = SJ_ABI_CPTR(float, body, SJ_BT_BODY_OFF_LINEAR_VELOCITY);
    float lt = SJ_ABI_RD(float, body, SJ_BT_BODY_OFF_LIN_SLEEP_THRESH);
    float lv2 = lin[0] * lin[0] + lin[1] * lin[1] + lin[2] * lin[2];
    if (lt * lt > lv2) {
      const float *ang = SJ_ABI_CPTR(float, body, SJ_BT_BODY_OFF_ANGULAR_VELOCITY);
      float at = SJ_ABI_RD(float, body, SJ_BT_BODY_OFF_ANG_SLEEP_THRESH);
      float av2 = ang[0] * ang[0] + ang[1] * ang[1] + ang[2] * ang[2];
      if (at * at > av2) {
        *SJ_ABI_PTR(float, body, SJ_BT_BODY_OFF_DEACTIVATION_TIME) += dt;
      } else {
        SJ_ABI_WR(float, body, SJ_BT_BODY_OFF_DEACTIVATION_TIME, 0.0f);
        sj_common_bt_set_act_state_inline(body, 0);
        state = SJ_ABI_RD(int32_t, body, SJ_BT_BODY_OFF_ACTIVATION_STATE);
      }
    } else {
      SJ_ABI_WR(float, body, SJ_BT_BODY_OFF_DEACTIVATION_TIME, 0.0f);
      sj_common_bt_set_act_state_inline(body, 0);
      state = SJ_ABI_RD(int32_t, body, SJ_BT_BODY_OFF_ACTIVATION_STATE);
    }
  }

  if (state == 4)
    return;

  if (!disable_deact && !(deact_time == 0.0f)) {
    if ((uint32_t)(state - 2) <= 1u ||
        SJ_ABI_RD(float, body, SJ_BT_BODY_OFF_DEACTIVATION_TIME) > deact_time) {
      if ((SJ_ABI_RD(uint32_t, body, SJ_BT_BODY_OFF_COLLISION_FLAGS) & 3u) != 0u) {
        sj_common_bt_set_act_state_inline(body, 2);
      } else if (state == 1) {
        sj_common_bt_set_act_state_inline(body, 3);
      } else if (SJ_ABI_RD(int32_t, body, SJ_BT_BODY_OFF_ACTIVATION_STATE) == 2) {
        *SJ_ABI_PTR(int32_t, body, SJ_BT_BODY_AUX_OFF_DEACT_REV) += 2;
        memset(SJ_ABI_PTR(uint8_t, body, SJ_BT_BODY_OFF_LINEAR_VELOCITY), 0,
               2u * (size_t)SJ_BT_VEC3_STRIDE);
      }
      return;
    }
  }
  sj_common_bt_set_act_state_inline(body, 1);
}

SJ_OPT_UNUSED_INLINE int
sj_common_bt_predict_integrated_zero_angvel(const uint8_t *body, float dt,
                                            uint8_t *out_tr)
{
  const float *ang, *lin, *r0, *r1, *r2, *orig;
  const uint8_t *wtr;
  float *or0, *or1, *or2, *oorig;
  uint32_t ax, ay, az;
  float b00, b01, b02, b10, b11, b12, b20, b21, b22;
  float ox, oy, oz, vx, vy, vz;
  uint32_t zero_u32 = 0u;

  if (!body || !out_tr)
    return 0;
  ang = SJ_ABI_CPTR(float, body, SJ_BT_BODY_OFF_ANGULAR_VELOCITY);
  memcpy(&ax, &ang[0], 4u);
  memcpy(&ay, &ang[1], 4u);
  memcpy(&az, &ang[2], 4u);
  if (((ax | ay | az) & 0x7fffffffu) != 0u)
    return 0;

  wtr  = SJ_ABI_CPTR(uint8_t, body, SJ_BT_BODY_OFF_WORLD_TRANSFORM);
  r0   = SJ_ABI_CPTR(float, wtr, SJ_BT_TR_OFF_ROW0);
  r1   = SJ_ABI_CPTR(float, wtr, SJ_BT_TR_OFF_ROW1);
  r2   = SJ_ABI_CPTR(float, wtr, SJ_BT_TR_OFF_ROW2);
  orig = SJ_ABI_CPTR(float, wtr, SJ_BT_TR_OFF_ORIGIN);
  lin  = SJ_ABI_CPTR(float, body, SJ_BT_BODY_OFF_LINEAR_VELOCITY);

  b00 = r0[0]; b01 = r0[1]; b02 = r0[2];
  b10 = r1[0]; b11 = r1[1]; b12 = r1[2];
  b20 = r2[0]; b21 = r2[1]; b22 = r2[2];
  ox = orig[0]; oy = orig[1]; oz = orig[2];
  vx = lin[0];  vy = lin[1];  vz = lin[2];

  or0   = SJ_ABI_PTR(float, out_tr, SJ_BT_TR_OFF_ROW0);
  or1   = SJ_ABI_PTR(float, out_tr, SJ_BT_TR_OFF_ROW1);
  or2   = SJ_ABI_PTR(float, out_tr, SJ_BT_TR_OFF_ROW2);
  oorig = SJ_ABI_PTR(float, out_tr, SJ_BT_TR_OFF_ORIGIN);

  or0[0] = b00; or0[1] = b01; or0[2] = b02; memcpy(&or0[3], &zero_u32, 4u);
  or1[0] = b10; or1[1] = b11; or1[2] = b12; memcpy(&or1[3], &zero_u32, 4u);
  or2[0] = b20; or2[1] = b21; or2[2] = b22; memcpy(&or2[3], &zero_u32, 4u);
  oorig[0] = ox + vx * dt;
  oorig[1] = oy + vy * dt;
  oorig[2] = oz + vz * dt;
  memcpy(&oorig[3], &zero_u32, 4u);
  return 1;
}

SJ_OPT_UNUSED_INLINE int
sj_common_bt_integrate_body_zero_angvel(uint8_t *body, float dt, int use_ccd)
{
  uint32_t wx, wy, wz, zero_u32 = 0u;
  float nx, ny, nz;
  uint8_t *wtr, *iwtr;
  float *worig, *iworig;
  const float *lin, *ang;

  if ((SJ_ABI_RD(uint32_t, body, SJ_BT_BODY_OFF_COLLISION_FLAGS) & 3u) != 0u)
    return 0;
  if (use_ccd) {
    float ccd = SJ_ABI_RD(float, body, SJ_BT_BODY_OFF_CCD_MOTION_THRESHOLD);
    if ((ccd * ccd) != 0.0f)
      return 0;
  }

  ang = SJ_ABI_CPTR(float, body, SJ_BT_BODY_OFF_ANGULAR_VELOCITY);
  memcpy(&wx, &ang[0], 4u);
  memcpy(&wy, &ang[1], 4u);
  memcpy(&wz, &ang[2], 4u);
  if (((wx | wy | wz) & 0x7fffffffu) != 0u)
    return 0;

  wtr    = SJ_ABI_PTR(uint8_t, body, SJ_BT_BODY_OFF_WORLD_TRANSFORM);
  iwtr   = SJ_ABI_PTR(uint8_t, body, SJ_BT_BODY_OFF_INTERP_WORLD_TRANSFORM);
  worig  = SJ_ABI_PTR(float, wtr, SJ_BT_TR_OFF_ORIGIN);
  iworig = SJ_ABI_PTR(float, iwtr, SJ_BT_TR_OFF_ORIGIN);
  lin    = SJ_ABI_CPTR(float, body, SJ_BT_BODY_OFF_LINEAR_VELOCITY);

  nx = worig[0] + lin[0] * dt;
  ny = worig[1] + lin[1] * dt;
  nz = worig[2] + lin[2] * dt;

  memcpy(iwtr, wtr, (size_t)SJ_BT_TR_BASIS_BYTES);
  iworig[0] = nx;
  iworig[1] = ny;
  iworig[2] = nz;
  memcpy(&iworig[3], &zero_u32, 4u);
  memcpy(SJ_ABI_PTR(uint8_t, body, SJ_BT_BODY_OFF_INTERP_LIN_VEL), lin,
         (size_t)SJ_BT_VEC3_STRIDE);
  memcpy(SJ_ABI_PTR(uint8_t, body, SJ_BT_BODY_OFF_INTERP_ANG_VEL), ang,
         (size_t)SJ_BT_VEC3_STRIDE);
  worig[0] = nx;
  worig[1] = ny;
  worig[2] = nz;
  memcpy(&worig[3], &zero_u32, 4u);
  return 1;
}

SJ_OPT_UNUSED_INLINE int sj_common_bt_update_inertia_tensor_fast(uint8_t *body)
{
  const uint8_t *wtr = SJ_ABI_CPTR(uint8_t, body, SJ_BT_BODY_OFF_WORLD_TRANSFORM);
  const float *r0 = SJ_ABI_CPTR(float, wtr, SJ_BT_TR_OFF_ROW0);
  const float *r1 = SJ_ABI_CPTR(float, wtr, SJ_BT_TR_OFF_ROW1);
  const float *r2 = SJ_ABI_CPTR(float, wtr, SJ_BT_TR_OFF_ROW2);
  const float *inv_loc;
  float *itw;
  uint32_t b00, b01, b02, b10, b11, b12, b20, b21, b22;
  float ix, iy, iz;

  memcpy(&b00, &r0[0], 4u); memcpy(&b01, &r0[1], 4u); memcpy(&b02, &r0[2], 4u);
  memcpy(&b10, &r1[0], 4u); memcpy(&b11, &r1[1], 4u); memcpy(&b12, &r1[2], 4u);
  memcpy(&b20, &r2[0], 4u); memcpy(&b21, &r2[1], 4u); memcpy(&b22, &r2[2], 4u);

  if (b00 != 0x3f800000u || b11 != 0x3f800000u || b22 != 0x3f800000u)
    return 0;
  if (((b01 | b02 | b10 | b12 | b20 | b21) & 0x7fffffffu) != 0u)
    return 0;

  inv_loc = SJ_ABI_CPTR(float, body, SJ_BT_BODY_AUX_OFF_INV_INERTIA_LOCAL);
  ix = inv_loc[0];
  iy = inv_loc[1];
  iz = inv_loc[2];
  if (!(fabsf(ix) <= FLT_MAX && fabsf(iy) <= FLT_MAX && fabsf(iz) <= FLT_MAX))
    return 0;

  itw = SJ_ABI_PTR(float, body, SJ_BT_BODY_AUX_OFF_INV_INERTIA_WORLD);
  memset(itw, 0, (size_t)SJ_BT_TR_BASIS_BYTES);
  itw[0]  = ix;
  itw[5]  = iy;
  itw[10] = iz;
  return 1;
}

SJ_OPT_UNUSED_INLINE int
sj_common_bt_predict_unconstrained_body(uint8_t *body, float dt,
                                        SjCommonBtDampCache *dc)
{
  const float *ang;
  float lin_damp, ang_damp;

  if (!body || !dc)
    return 0;
  if (SJ_ABI_RD(uint8_t, body, SJ_BT_BODY_OFF_ADDITIONAL_DAMPING) != 0u)
    return 0;
  if (!(dt >= 0.0f && dt < 1e30f))
    return 0;
  ang = SJ_ABI_CPTR(float, body, SJ_BT_BODY_OFF_ANGULAR_VELOCITY);
  if (ang[0] != 0.0f || ang[1] != 0.0f || ang[2] != 0.0f)
    return 0;

  lin_damp = SJ_ABI_RD(float, body, SJ_BT_BODY_OFF_LINEAR_DAMPING);
  ang_damp = SJ_ABI_RD(float, body, SJ_BT_BODY_OFF_ANGULAR_DAMPING);
  if (!(lin_damp >= 0.0f && lin_damp <= 1.0f) ||
      !(ang_damp >= 0.0f && ang_damp <= 1.0f))
    return 0;

  if (lin_damp != 0.0f) {
    float f = sj_common_bt_damping_factor_cached(dc, lin_damp, dt);
    float *lin = SJ_ABI_PTR(float, body, SJ_BT_BODY_OFF_LINEAR_VELOCITY);
    lin[0] *= f;
    lin[1] *= f;
    lin[2] *= f;
  }
  return sj_common_bt_predict_integrated_zero_angvel(
      body, dt, SJ_ABI_PTR(uint8_t, body, SJ_BT_BODY_OFF_INTERP_WORLD_TRANSFORM));
}

SJ_OPT_UNUSED_INLINE uint32_t sj_common_phys_setshape_fix_flags(uint32_t cur_flags,
                                                                float mass)
{
  if (mass == 0.0f)
    return cur_flags | 1u;
  return cur_flags & ~1u;
}

SJ_OPT_UNUSED_INLINE void
sj_common_bt_compound_calc_inertia(const float local_aabb_min[3],
                                   const float local_aabb_max[3],
                                   float margin, float mass,
                                   float out_inertia[3])
{
  float hx = (local_aabb_max[0] - local_aabb_min[0]) * 0.5f + margin;
  float hy = (local_aabb_max[1] - local_aabb_min[1]) * 0.5f + margin;
  float hz = (local_aabb_max[2] - local_aabb_min[2]) * 0.5f + margin;
  float cx = (local_aabb_max[0] + local_aabb_min[0]) * 0.5f;
  float cy = (local_aabb_max[1] + local_aabb_min[1]) * 0.5f;
  float cz = (local_aabb_max[2] + local_aabb_min[2]) * 0.5f;
  float ax_min = cx - hx, ax_max = cx + hx;
  float ay_min = cy - hy, ay_max = cy + hy;
  float az_min = cz - hz, az_max = cz + hz;
  float lx = (ax_max - ax_min) * 0.5f;
  float ly = (ay_max - ay_min) * 0.5f;
  float lz = (az_max - az_min) * 0.5f;
  float m12 = mass / 12.0f;
  float lx2, ly2, lz2;

  lx = lx + lx;
  ly = ly + ly;
  lz = lz + lz;
  lx2 = lx * lx;
  ly2 = ly * ly;
  lz2 = lz * lz;
  out_inertia[0] = m12 * (ly2 + lz2);
  out_inertia[1] = m12 * (lx2 + lz2);
  out_inertia[2] = m12 * (lx2 + ly2);
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int16_t sj_common_phys_pack_coll_mask(const uint32_t *masks,
                                                           int count)
{
  uint32_t acc = 0u;
  int i;
  if (!masks || count <= 0)
    return 0;
  for (i = 0; i < count; i++)
    acc |= masks[i];
  return (int16_t)(uint16_t)acc;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_phys_mask_pair_matches(int16_t g0, int16_t m0,
                                                          int16_t g1, int16_t m1)
{
  return ((((uint16_t)g0 & (uint16_t)m1) != 0u) &&
          (((uint16_t)g1 & (uint16_t)m0) != 0u)) ? 1 : 0;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_phys_mask_inplace_plan(int16_t old_grp,
                                                          int16_t old_msk,
                                                          int16_t new_grp,
                                                          int16_t new_msk,
                                                          int *out_bits_cleared,
                                                          int *out_bits_added)
{
  uint16_t og = (uint16_t)old_grp, om = (uint16_t)old_msk;
  uint16_t ng = (uint16_t)new_grp, nm = (uint16_t)new_msk;
  int cleared = (((og & (uint16_t)~ng) != 0u) || ((om & (uint16_t)~nm) != 0u)) ? 1 : 0;
  int added   = (((ng & (uint16_t)~og) != 0u) || ((nm & (uint16_t)~om) != 0u)) ? 1 : 0;
  if (out_bits_cleared) *out_bits_cleared = cleared;
  if (out_bits_added)   *out_bits_added = added;
  return (cleared || added) ? 1 : 0;
}

SJ_OPT_UNUSED_INLINE int sj_common_bt_dbvt_aabb_overlap_sse2(const float a_min[4],
                                                             const float a_max[4],
                                                             const float b_min[4],
                                                             const float b_max[4])
{
  __m128 amin = _mm_loadu_ps(a_min);
  __m128 amax = _mm_loadu_ps(a_max);
  __m128 bmin = _mm_loadu_ps(b_min);
  __m128 bmax = _mm_loadu_ps(b_max);
  __m128 sep = _mm_or_ps(_mm_cmpnge_ps(amax, bmin),
                         _mm_cmpnge_ps(bmax, amin));
  return ((_mm_movemask_ps(sep) & 0x7) == 0) ? 1 : 0;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int32_t sj_common_bt_dbvt_next_idx(int32_t idx, int32_t cnt)
{
  if (cnt <= 0)
    return 0;
  idx++;
  return (idx >= cnt) ? 0 : idx;
}

SJ_OPT_UNUSED_INLINE int
sj_common_bt_dbvt_collide_tv_sse2(const uint8_t *root,
                                  const uint8_t *self_proxy,
                                  const uint8_t *self_leaf,
                                  const float q_min[4],
                                  const float q_max[4],
                                  int32_t prev_gid,
                                  int check_filter,
                                  void **out_other_proxies,
                                  int max_out)
{
  const uint8_t *stack[256];
  int sp = 0, n_out = 0;
  uint16_t s_grp, s_msk;
  int32_t self_uid;
  __m128 qmin, qmax;

  if (!root || !self_proxy || !q_min || !q_max)
    return 0;
  if (max_out > 0 && !out_other_proxies)
    return -1;

  s_grp = SJ_ABI_RD(uint16_t, self_proxy, SJ_BT_PROXY_OFF_COLLISION_FILTER_GROUP);
  s_msk = SJ_ABI_RD(uint16_t, self_proxy, SJ_BT_PROXY_OFF_COLLISION_FILTER_MASK);
  self_uid = SJ_ABI_RD(int32_t, self_proxy, SJ_BT_PROXY_AUX_OFF_UID);
  qmin = _mm_loadu_ps(q_min);
  qmax = _mm_loadu_ps(q_max);

  stack[sp++] = root;
  while (sp > 0) {
    const uint8_t *nd = stack[--sp];
    __m128 nmin = _mm_loadu_ps(SJ_ABI_CPTR(float, nd, SJ_BT_DBVT_NODE_OFF_VOL_MIN));
    __m128 nmax = _mm_loadu_ps(SJ_ABI_CPTR(float, nd, SJ_BT_DBVT_NODE_OFF_VOL_MAX));
    __m128 sep = _mm_or_ps(_mm_cmpnge_ps(qmax, nmin),
                           _mm_cmpnge_ps(nmax, qmin));
    if ((_mm_movemask_ps(sep) & 0x7) != 0)
      continue;

    if (sj_abi_rd_ptr(nd, SJ_BT_DBVT_NODE_OFF_CHILD1) != NULL) {
      if (sp + 2 > 256)
        return -1;
      stack[sp++] = (const uint8_t *)sj_abi_rd_ptr(nd, SJ_BT_DBVT_NODE_OFF_CHILD0);
      stack[sp++] = (const uint8_t *)sj_abi_rd_ptr(nd, SJ_BT_DBVT_NODE_OFF_CHILD1);
    } else if (nd != self_leaf) {
      uint8_t *other = (uint8_t *)sj_abi_rd_ptr(nd, SJ_BT_DBVT_NODE_OFF_CHILD0);
      if (!other || other == self_proxy)
        continue;
      {
        int32_t other_uid = SJ_ABI_RD(int32_t, other, SJ_BT_PROXY_AUX_OFF_UID);
        if (other_uid > prev_gid && self_uid <= other_uid)
          continue;
      }
      if (check_filter) {
        uint16_t o_grp = SJ_ABI_RD(uint16_t, other, SJ_BT_PROXY_OFF_COLLISION_FILTER_GROUP);
        uint16_t o_msk = SJ_ABI_RD(uint16_t, other, SJ_BT_PROXY_OFF_COLLISION_FILTER_MASK);
        if ((s_grp & o_msk) == 0u || (o_grp & s_msk) == 0u)
          continue;
      }
      if (n_out >= max_out)
        return -1;
      out_other_proxies[n_out++] = other;
    }
  }
  return n_out;
}

SJ_OPT_UNUSED_INLINE int
sj_common_bt_transform_translate_only(uint8_t *tr, const float pos[3],
                                      float out_old_wpos[3])
{
  float px, py, pz, ix, iy, iz;
  float *lmat, *imat, *wmat, *iwmat;
  uint16_t flags;

  if (!tr || !pos || !out_old_wpos)
    return 0;
  px = pos[0];
  py = pos[1];
  pz = pos[2];
  if (!(fabsf(px) <= FLT_MAX && fabsf(py) <= FLT_MAX && fabsf(pz) <= FLT_MAX))
    return 0;

  lmat  = SJ_ABI_PTR(float, tr, SJ_TR_OFF_LOCAL_MAT);
  imat  = SJ_ABI_PTR(float, tr, SJ_TR_OFF_LOCAL_INV_MAT);
  wmat  = SJ_ABI_PTR(float, tr, SJ_TR_OFF_WORLD_MAT);
  iwmat = SJ_ABI_PTR(float, tr, SJ_TR_OFF_WORLD_INV_MAT);

  if (lmat[12] != 0.0f || lmat[13] != 0.0f || lmat[14] != 0.0f || lmat[15] != 1.0f ||
      imat[12] != 0.0f || imat[13] != 0.0f || imat[14] != 0.0f || imat[15] != 1.0f)
    return 0;

  flags = SJ_ABI_RD(uint16_t, tr, SJ_TR_OFF_DIRTY_REP_FLAGS);
  if (px != SJ_ABI_RD(float, tr, SJ_TR_OFF_LOCAL_POS_X)) flags |= 0x02u;
  if (py != SJ_ABI_RD(float, tr, SJ_TR_OFF_LOCAL_POS_Y)) flags |= 0x04u;
  if (pz != SJ_ABI_RD(float, tr, SJ_TR_OFF_LOCAL_POS_Z)) flags |= 0x08u;
  if ((flags & 0x0eu) != 0u) flags |= 0x01u;
  SJ_ABI_WR(uint16_t, tr, SJ_TR_OFF_DIRTY_REP_FLAGS, flags);

  out_old_wpos[0] = SJ_ABI_RD(float, tr, SJ_TR_AUX_OFF_WORLD_POS_X);
  out_old_wpos[1] = SJ_ABI_RD(float, tr, SJ_TR_AUX_OFF_WORLD_POS_Y);
  out_old_wpos[2] = SJ_ABI_RD(float, tr, SJ_TR_AUX_OFF_WORLD_POS_Z);

  SJ_ABI_WR(float, tr, SJ_TR_OFF_LOCAL_POS_X, px);
  SJ_ABI_WR(float, tr, SJ_TR_OFF_LOCAL_POS_Y, py);
  SJ_ABI_WR(float, tr, SJ_TR_OFF_LOCAL_POS_Z, pz);
  SJ_ABI_WR(float, tr, SJ_TR_AUX_OFF_WORLD_POS_X, px);
  SJ_ABI_WR(float, tr, SJ_TR_AUX_OFF_WORLD_POS_Y, py);
  SJ_ABI_WR(float, tr, SJ_TR_AUX_OFF_WORLD_POS_Z, pz);

  lmat[3]  = px;
  lmat[7]  = py;
  lmat[11] = pz;
  memcpy(wmat, lmat, 16u * sizeof(float));

  ix = -(imat[0] * px + imat[1] * py + imat[2]  * pz);
  iy = -(imat[4] * px + imat[5] * py + imat[6]  * pz);
  iz = -(imat[8] * px + imat[9] * py + imat[10] * pz);
  imat[3]  = ix;
  imat[7]  = iy;
  imat[11] = iz;
  memcpy(iwmat, imat, 16u * sizeof(float));
  return 1;
}

SJ_OPT_UNUSED_INLINE int sj_common_ent_children_all_classified(const uint8_t *ent)
{
  void *const *cbeg;
  void *const *cend;
  void *const *it;
  if (!ent)
    return 0;
  cbeg = (void *const *)sj_abi_rd_ptr(ent, SJ_ENT_OFF_CHILDREN_BEGIN);
  cend = (void *const *)sj_abi_rd_ptr(ent, SJ_ENT_OFF_CHILDREN_END);
  if (cbeg == cend)
    return 1;
  if (!cbeg || cend < cbeg)
    return 0;
  for (it = cbeg; it < cend; it++) {
    const uint8_t *ch = (const uint8_t *)(*it);
    const SjDstTagSet *ts;
    if (!ch || SJ_ABI_RD(uint8_t, ch, SJ_ENT_OFF_RETIRED) != 0u)
      return 0;
    if (sj_abi_rd_ptr(ch, SJ_ENT_OFF_TRANSFORM_COMP) != NULL)
      return 0;
    if (sj_abi_rd_ptr(ch, SJ_ENT_OFF_CHILDREN_BEGIN) !=
        sj_abi_rd_ptr(ch, SJ_ENT_OFF_CHILDREN_END))
      return 0;
    if (sj_abi_rd_ptr(ch, SJ_ENT_OFF_PLATFORM_CHILDREN_BEGIN) !=
        sj_abi_rd_ptr(ch, SJ_ENT_OFF_PLATFORM_CHILDREN_END))
      return 0;
    if (sj_abi_rd_ptr(ch, SJ_ENT_AUX_OFF_SPATIAL_NODE) != NULL)
      return 0;
    ts = SJ_ABI_CPTR(SjDstTagSet, ch, SJ_ENT_OFF_TAGSET);
    if (ts->count > 0u) {
      if (!ts->data ||
          sj_common_tagset_bsearch_u32(ts->data, ts->count, SJ_DST_TAG_HASH_PLATFORM_WALK))
        return 0;
    }
  }
  return 1;
}

SJ_OPT_UNUSED_INLINE int
sj_common_em_update_pos_can_fast(const uint8_t *ent,
                                 uint8_t em_wake_enabled,
                                 float dx, float dy, float dz,
                                 int allow_classified_children)
{
  const SjDstTagSet *ts;
  if (!ent)
    return 0;
  if (sj_abi_rd_ptr(ent, SJ_ENT_OFF_PLATFORM_CHILDREN_BEGIN) !=
      sj_abi_rd_ptr(ent, SJ_ENT_OFF_PLATFORM_CHILDREN_END))
    return 0;
  if (sj_abi_rd_ptr(ent, SJ_ENT_OFF_CHILDREN_BEGIN) !=
      sj_abi_rd_ptr(ent, SJ_ENT_OFF_CHILDREN_END)) {
    if (!allow_classified_children || !sj_common_ent_children_all_classified(ent))
      return 0;
  }
  if (sj_abi_rd_ptr(ent, SJ_ENT_AUX_OFF_SPATIAL_NODE) != NULL &&
      SJ_ABI_RD(uint8_t, ent, SJ_ENT_OFF_SLEEPING) == 0u)
    return 0;
  if (em_wake_enabled != 0u) {
    float dist_sq = dx * dx + dy * dy + dz * dz;
    if (!(dist_sq <= 1.0f))
      return 0;
  }
#if SJ_DST_CONTRACT_EM_DEFERRED_POS_SLEEP
  else {
    float dist_sq = dx * dx + dy * dy + dz * dz;
    if (!(dist_sq <= 16000000000.0f))
      return 0;
  }
#endif
  ts = SJ_ABI_CPTR(SjDstTagSet, ent, SJ_ENT_OFF_TAGSET);
  if (ts->count > 0u) {
    if (!ts->data ||
        sj_common_tagset_bsearch_u32(ts->data, ts->count, SJ_DST_TAG_HASH_PLATFORM_WALK))
      return 0;
  }
  return 1;
}

/* =========================================================================
** 4. Portable Multi-Thread Bullet Island LPT & 128-Color Constraint Solver
** ========================================================================= */

#if defined(_WIN32) || !defined(STARVEJIT_OPT_UNIT_TEST)
#define SJ_BT_SOLVER_MAX_COLORS_128 128u

typedef struct SjBtColorPlan128 {
  int32_t n_colors;
  int32_t color_off[SJ_BT_SOLVER_MAX_COLORS_128 + 1u];
  int32_t overflow_off;
  int32_t overflow_cnt;
  int32_t fric_overflow_cnt;
} SjBtColorPlan128;
#endif

#define SJ_COMMON_BT_POOL_MAX_THREADS 8
#define SJ_BT_SBODY_BYTES             0x0f8u
#define SJ_BT_SBODY_OFF_DLIN          0x040u
#define SJ_BT_SBODY_OFF_DANG          0x050u
#define SJ_BT_SBODY_OFF_PUSH          0x090u
#define SJ_BT_SBODY_OFF_TURN          0x0a0u
#define SJ_BT_SCONSTR_BYTES           0x0a0u
#define SJ_BT_SCONSTR_OFF_FRIC_IDX    0x094u

typedef struct SjCommonIslandRank {
  int man_cnt;
  int orig_idx;
} SjCommonIslandRank;

typedef struct SjCommonBtColorMask128 {
  uint64_t lo;
  uint64_t hi;
} SjCommonBtColorMask128;

SJ_OPT_UNUSED_INLINE void
sj_common_bt_merge_worker_deltas_ex(uint8_t *main_bodies,
                                    const uint8_t *const *worker_bodies,
                                    int nw, int32_t n_bodies,
                                    size_t body_stride)
{
  int w;
  int32_t i;
  if (!main_bodies || !worker_bodies || nw <= 0 || n_bodies <= 0 || body_stride == 0u)
    return;
  for (w = 0; w < nw; w++) {
    const uint8_t *wb = worker_bodies[w];
    if (!wb) continue;
    for (i = 0; i < n_bodies; i++) {
      uint8_t *dst = main_bodies + (size_t)i * body_stride;
      const uint8_t *src = wb + (size_t)i * body_stride;
      float *dl = SJ_ABI_PTR(float, dst, SJ_BT_SBODY_OFF_DLIN);
      const float *sl = SJ_ABI_CPTR(float, src, SJ_BT_SBODY_OFF_DLIN);
      float *da = SJ_ABI_PTR(float, dst, SJ_BT_SBODY_OFF_DANG);
      const float *sa = SJ_ABI_CPTR(float, src, SJ_BT_SBODY_OFF_DANG);
      float *dp = SJ_ABI_PTR(float, dst, SJ_BT_SBODY_OFF_PUSH);
      const float *sp = SJ_ABI_CPTR(float, src, SJ_BT_SBODY_OFF_PUSH);
      float *dt = SJ_ABI_PTR(float, dst, SJ_BT_SBODY_OFF_TURN);
      const float *st = SJ_ABI_CPTR(float, src, SJ_BT_SBODY_OFF_TURN);
      dl[0] += sl[0]; dl[1] += sl[1]; dl[2] += sl[2];
      da[0] += sa[0]; da[1] += sa[1]; da[2] += sa[2];
      dp[0] += sp[0]; dp[1] += sp[1]; dp[2] += sp[2];
      dt[0] += st[0]; dt[1] += st[1]; dt[2] += st[2];
    }
  }
}

SJ_OPT_UNUSED_INLINE void
sj_common_bt_merge_worker_deltas(uint8_t *main_bodies,
                                 const uint8_t *const *worker_bodies,
                                 int nw, int32_t n_bodies)
{
  sj_common_bt_merge_worker_deltas_ex(main_bodies, worker_bodies, nw, n_bodies,
                                      (size_t)SJ_BT_SBODY_BYTES);
}

SJ_OPT_UNUSED_INLINE void
sj_common_bt_merge_worker_frics_ex(uint8_t *dst_frics,
                                   const uint8_t *src_frics,
                                   int32_t n_frics,
                                   int32_t contact_base_off,
                                   size_t constr_stride,
                                   size_t fric_idx_off)
{
  int32_t i;
  if (!dst_frics || !src_frics || n_frics <= 0 || constr_stride == 0u)
    return;
  memcpy(dst_frics, src_frics, (size_t)n_frics * constr_stride);
  if (contact_base_off != 0) {
    for (i = 0; i < n_frics; i++) {
      uint8_t *fc = dst_frics + (size_t)i * constr_stride;
      int32_t *fi = SJ_ABI_PTR(int32_t, fc, fric_idx_off);
      if (*fi >= 0)
        *fi += contact_base_off;
    }
  }
}

SJ_OPT_UNUSED_INLINE void
sj_common_bt_merge_worker_frics(uint8_t *dst_frics,
                                const uint8_t *src_frics,
                                int32_t n_frics,
                                int32_t contact_base_off)
{
  sj_common_bt_merge_worker_frics_ex(dst_frics, src_frics, n_frics, contact_base_off,
                                     (size_t)SJ_BT_SCONSTR_BYTES,
                                     (size_t)SJ_BT_SCONSTR_OFF_FRIC_IDX);
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_bt_dispatch_choose_mode(int pair_count,
                                                           int any_awake,
                                                           int mt_min_pairs)
{
  int par_thresh = (mt_min_pairs > 256) ? mt_min_pairs : 256;
  if (pair_count <= 0)
    return 0;
  if (pair_count < par_thresh)
    return any_awake ? 1 : 0;
  return any_awake ? 2 : 0;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int
sj_common_bt_mark_constraint_islands(const int32_t *constraint_island_ids,
                                     int n_cons,
                                     const int32_t *island_ids,
                                     uint8_t *has_kin_flags,
                                     size_t n_islands)
{
  int newly_marked = 0;
  int c;
  size_t i;
  if (!constraint_island_ids || n_cons <= 0 || !island_ids || !has_kin_flags || n_islands == 0u)
    return 0;
  for (i = 0u; i < n_islands; i++) {
    int32_t iid;
    if (has_kin_flags[i] != 0u)
      continue;
    iid = island_ids[i];
    for (c = 0; c < n_cons; c++) {
      if (constraint_island_ids[c] == iid) {
        has_kin_flags[i] = 1u;
        newly_marked++;
        break;
      }
    }
  }
  return newly_marked;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_bt_should_parallel_islands(int n_par,
                                                              int total_par_mans)
{
  return (n_par >= 2 && total_par_mans >= 24) ? 1 : 0;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int
sj_common_bt_should_parallel_giant_island_v2(int man_cnt, int has_kinematic,
                                             int num_threads, int total_par_mans)
{
  if (has_kinematic || num_threads < 2)
    return 0;
  if (man_cnt < 512)
    return 0;
  return (man_cnt * 2 > total_par_mans) ? 1 : 0;
}

static inline int sj_common_island_rank_cmp(const void *a, const void *b)
{
  const SjCommonIslandRank *ra = (const SjCommonIslandRank *)a;
  const SjCommonIslandRank *rb = (const SjCommonIslandRank *)b;
  if (rb->man_cnt != ra->man_cnt)
    return (rb->man_cnt > ra->man_cnt) ? 1 : -1;
  return (ra->orig_idx > rb->orig_idx) - (ra->orig_idx < rb->orig_idx);
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE void
sj_common_bt_partition_islands_lpt(const int *man_counts, int n_islands,
                                   int n_workers, int *out_worker_of_island)
{
  SjCommonIslandRank stk[256];
  SjCommonIslandRank *ranks = stk;
  int loads[SJ_COMMON_BT_POOL_MAX_THREADS];
  int i, w;

  if (n_islands <= 0)
    return;
  if (n_workers < 1) n_workers = 1;
  if (n_workers > SJ_COMMON_BT_POOL_MAX_THREADS)
    n_workers = SJ_COMMON_BT_POOL_MAX_THREADS;

  if (n_islands > 256) {
    ranks = (SjCommonIslandRank *)malloc((size_t)n_islands * sizeof(SjCommonIslandRank));
    if (!ranks) {
      for (i = 0; i < n_islands; i++)
        out_worker_of_island[i] = i % n_workers;
      return;
    }
  }
  for (i = 0; i < n_islands; i++) {
    ranks[i].man_cnt  = man_counts[i];
    ranks[i].orig_idx = i;
  }
  if (n_islands > 1)
    qsort(ranks, (size_t)n_islands, sizeof(SjCommonIslandRank), sj_common_island_rank_cmp);

  for (w = 0; w < n_workers; w++)
    loads[w] = 0;

  for (i = 0; i < n_islands; i++) {
    int best_w = 0;
    for (w = 1; w < n_workers; w++) {
      if (loads[w] < loads[best_w])
        best_w = w;
    }
    out_worker_of_island[ranks[i].orig_idx] = best_w;
    loads[best_w] += (ranks[i].man_cnt > 0 ? ranks[i].man_cnt : 1);
  }

  if (ranks != stk)
    free(ranks);
}

SJ_OPT_UNUSED_INLINE int
sj_common_bt_counting_sort_manifolds(void **mans, int n,
                                     const int32_t *ids,
                                     void **tmp, uint32_t *counts,
                                     size_t counts_cap)
{
  int32_t mn, mx;
  size_t range, r;
  uint32_t sum;
  int i;

  if (!mans || !ids || !tmp || !counts || n <= 1)
    return 1;
  mn = ids[0];
  mx = ids[0];
  for (i = 1; i < n; i++) {
    int32_t v = ids[i];
    if (v < mn) mn = v;
    if (v > mx) mx = v;
  }
  if (mn == mx)
    return 1;
  if (mx < mn)
    return 0;
  range = (size_t)((int64_t)mx - (int64_t)mn + 1);
  if (range > counts_cap)
    return 0;

  memset(counts, 0, range * sizeof(uint32_t));
  for (i = 0; i < n; i++)
    counts[(size_t)((int64_t)ids[i] - (int64_t)mn)]++;

  sum = 0u;
  for (r = 0u; r < range; r++) {
    uint32_t c = counts[r];
    counts[r] = sum;
    sum += c;
  }

  for (i = 0; i < n; i++) {
    size_t b = (size_t)((int64_t)ids[i] - (int64_t)mn);
    tmp[counts[b]++] = mans[i];
  }
  memcpy(mans, tmp, (size_t)n * sizeof(void *));
  return 1;
}

SJ_OPT_UNUSED_INLINE int
sj_common_bt_color_constraints_128_min(int32_t n_bodies,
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
  SjCommonBtColorMask128 stack_masks[512];
  uint8_t                stack_ccol[2048];
  SjCommonBtColorMask128 *used_masks = stack_masks;
  uint8_t                *c_color = stack_ccol;
  int heap_masks = 0, heap_ccol = 0;
  int32_t c_counts[SJ_BT_SOLVER_MAX_COLORS_128 + 1u];
  int32_t c_cursor[SJ_BT_SOLVER_MAX_COLORS_128 + 1u];
  int32_t n_colors = 0;
  int32_t fric_ovf_cnt = 0;
  int32_t i, c, off;

  if (!body_is_dyn || !c_body_a || !c_body_b || !out_contact_order || !out_plan ||
      n_bodies <= 0 || n_contacts <= 0 || n_frics < 0)
    return 0;
  if (n_frics > 0 && (!f_contact_idx || !out_c_fric0 || !out_c_fric1 || !out_fric_overflow))
    return 0;

  if ((size_t)n_bodies > 512u) {
    used_masks = (SjCommonBtColorMask128 *)calloc((size_t)n_bodies, sizeof(SjCommonBtColorMask128));
    if (!used_masks) return 0;
    heap_masks = 1;
  } else {
    memset(used_masks, 0, (size_t)n_bodies * sizeof(SjCommonBtColorMask128));
  }

  if ((size_t)n_contacts > 2048u) {
    c_color = (uint8_t *)malloc((size_t)n_contacts * sizeof(uint8_t));
    if (!c_color) {
      if (heap_masks) free(used_masks);
      return 0;
    }
    heap_ccol = 1;
  }

  memset(c_counts, 0, sizeof(c_counts));
  for (i = 0; i < n_contacts; i++) {
    int32_t a = c_body_a[i];
    int32_t b = c_body_b[i];
    int da = (a >= 0 && a < n_bodies && body_is_dyn[a] != 0u);
    int db = (b >= 0 && b < n_bodies && body_is_dyn[b] != 0u);
    uint64_t ulo = 0ULL, uhi = 0ULL;
    uint64_t avail_lo, avail_hi;
    int32_t col;

    if (da) { ulo |= used_masks[a].lo; uhi |= used_masks[a].hi; }
    if (db) { ulo |= used_masks[b].lo; uhi |= used_masks[b].hi; }
    avail_lo = ~ulo;
    avail_hi = ~uhi;

    if (avail_lo != 0ULL) {
      col = (int32_t)__builtin_ctzll(avail_lo);
      {
        uint64_t bit = 1ULL << (unsigned)col;
        if (da) used_masks[a].lo |= bit;
        if (db) used_masks[b].lo |= bit;
      }
      if (col + 1 > n_colors) n_colors = col + 1;
    } else if (avail_hi != 0ULL) {
      int32_t hbit = (int32_t)__builtin_ctzll(avail_hi);
      col = 64 + hbit;
      {
        uint64_t bit = 1ULL << (unsigned)hbit;
        if (da) used_masks[a].hi |= bit;
        if (db) used_masks[b].hi |= bit;
      }
      if (col + 1 > n_colors) n_colors = col + 1;
    } else {
      col = (int32_t)SJ_BT_SOLVER_MAX_COLORS_128;
    }
    c_color[i] = (uint8_t)col;
    c_counts[col]++;
    if (out_c_fric0) out_c_fric0[i] = -1;
    if (out_c_fric1) out_c_fric1[i] = -1;
  }

  if (min_color_cnt > 1 && n_colors > 0) {
    uint8_t remap[SJ_BT_SOLVER_MAX_COLORS_128 + 1u];
    int32_t new_counts[SJ_BT_SOLVER_MAX_COLORS_128 + 1u];
    int32_t kept = 0;
    int any_demoted = 0;
    memset(new_counts, 0, sizeof(new_counts));
    for (c = 0; c < n_colors; c++) {
      if (c_counts[c] >= min_color_cnt) {
        remap[c] = (uint8_t)kept;
        new_counts[kept] = c_counts[c];
        kept++;
      } else {
        remap[c] = (uint8_t)SJ_BT_SOLVER_MAX_COLORS_128;
        new_counts[SJ_BT_SOLVER_MAX_COLORS_128] += c_counts[c];
        if (c_counts[c] > 0) any_demoted = 1;
      }
    }
    remap[SJ_BT_SOLVER_MAX_COLORS_128] = (uint8_t)SJ_BT_SOLVER_MAX_COLORS_128;
    new_counts[SJ_BT_SOLVER_MAX_COLORS_128] += c_counts[SJ_BT_SOLVER_MAX_COLORS_128];
    if (any_demoted) {
      for (i = 0; i < n_contacts; i++)
        c_color[i] = remap[c_color[i]];
      memcpy(c_counts, new_counts, sizeof(c_counts));
      n_colors = kept;
    }
  }

  for (i = 0; i < n_frics; i++) {
    int32_t ci = f_contact_idx[i];
    if (ci >= 0 && ci < n_contacts && c_color[ci] < SJ_BT_SOLVER_MAX_COLORS_128) {
      if (out_c_fric0[ci] < 0)
        out_c_fric0[ci] = i;
      else if (out_c_fric1[ci] < 0)
        out_c_fric1[ci] = i;
      else
        out_fric_overflow[fric_ovf_cnt++] = i;
    } else {
      out_fric_overflow[fric_ovf_cnt++] = i;
    }
  }

  memset(out_plan, 0, sizeof(*out_plan));
  out_plan->n_colors = n_colors;
  off = 0;
  for (c = 0; c < n_colors; c++) {
    out_plan->color_off[c] = off;
    c_cursor[c] = off;
    off += c_counts[c];
  }
  out_plan->color_off[n_colors] = off;
  out_plan->overflow_off = off;
  out_plan->overflow_cnt = c_counts[SJ_BT_SOLVER_MAX_COLORS_128];
  out_plan->fric_overflow_cnt = fric_ovf_cnt;
  c_cursor[SJ_BT_SOLVER_MAX_COLORS_128] = off;

  for (i = 0; i < n_contacts; i++) {
    uint8_t col = c_color[i];
    out_contact_order[c_cursor[col]++] = i;
  }

  if (heap_masks) free(used_masks);
  if (heap_ccol) free(c_color);
  return 1;
}

/* =========================================================================
** 5. Portable btHashedOverlappingPairCache Hash, Lock-Free Probe &
**    Single-Pass Deterministic Bulk Tombstone Compaction (Linux GCC & Win64 MSVC)
**
** Verified identical ABI offsets across Linux GCC and Win64 MSVC:
**   - btBroadphasePair (0x20 = 32B): pProxy0 @ +0x00, pProxy1 @ +0x08,
**     m_algorithm @ +0x10, m_internalInfo1 @ +0x18 (stored with uid(p0) <= uid(p1))
**   - btBroadphaseProxy::m_uniqueId @ +0x18 (int32_t)
**   - btHashedOverlappingPairCache:
**       m_overlappingPairArray: m_size @ +0x0c, m_capacity @ +0x10, m_data @ +0x18
**       m_overlapFilterCallback @ +0x28
**       m_hashTable:            m_size @ +0x3c, m_capacity @ +0x40, m_data @ +0x48
**       m_next:                 m_size @ +0x5c, m_capacity @ +0x60, m_data @ +0x68
**       m_ghostPairCallback     @ +0x78
** ========================================================================= */

#define SJ_COMMON_BT_BULK_PAIR_THRESH      64
#define SJ_COMMON_BT_PROXY_OFF_UID         0x18u
#define SJ_COMMON_BT_PC_OFF_PAIR_SIZE      0x0cu
#define SJ_COMMON_BT_PC_OFF_PAIR_CAP       0x10u
#define SJ_COMMON_BT_PC_OFF_PAIR_DATA      0x18u
#define SJ_COMMON_BT_PC_OFF_FILTER_CB      0x28u
#define SJ_COMMON_BT_PC_OFF_HT_SIZE        0x3cu
#define SJ_COMMON_BT_PC_OFF_HT_DATA        0x48u
#define SJ_COMMON_BT_PC_OFF_NEXT_SIZE      0x5cu
#define SJ_COMMON_BT_PC_OFF_NEXT_DATA      0x68u
#define SJ_COMMON_BT_PC_OFF_GHOST_CB       0x78u

typedef struct SjCommonBtPair {
  void *p0;
  void *p1;
  void *algo;
  void *info1;
} SjCommonBtPair;

SJ_OPT_NO_SSE
static inline int32_t sj_common_asr32(int32_t v, int shift)
{
  return (v < 0) ? ~(~v >> shift) : (v >> shift);
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE uint32_t sj_common_bt_pair_hash(int32_t id0, int32_t id1)
{
  int32_t lo = (id0 <= id1) ? id0 : id1;
  int32_t hi = (id0 <= id1) ? id1 : id0;
  uint32_t k = ((uint32_t)hi << 16) | (uint32_t)lo;
  int32_t key;
  k = k + ~(k << 15);
  key = (int32_t)k;
  k = (uint32_t)(key ^ sj_common_asr32(key, 10));
  k = k + (k << 3);
  key = (int32_t)k;
  k = (uint32_t)(key ^ sj_common_asr32(key, 6));
  k = k + ~(k << 11);
  key = (int32_t)k;
  return (uint32_t)(key ^ sj_common_asr32(key, 16));
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int
sj_common_bt_paircache_tables_ready(const void *pairCache)
{
  const uint8_t *pc = (const uint8_t *)pairCache;
  int32_t sz, cap, ht_sz, nxt_sz;
  if (!pc)
    return 0;
  if (sj_abi_rd_ptr(pc, SJ_COMMON_BT_PC_OFF_GHOST_CB) != NULL)
    return 0;
  sz = SJ_ABI_RD(int32_t, pc, SJ_COMMON_BT_PC_OFF_PAIR_SIZE);
  cap = SJ_ABI_RD(int32_t, pc, SJ_COMMON_BT_PC_OFF_PAIR_CAP);
  ht_sz = SJ_ABI_RD(int32_t, pc, SJ_COMMON_BT_PC_OFF_HT_SIZE);
  nxt_sz = SJ_ABI_RD(int32_t, pc, SJ_COMMON_BT_PC_OFF_NEXT_SIZE);
  if (sz <= 0 || cap <= 0 || (cap & (cap - 1)) != 0)
    return 0;
  if (ht_sz < cap || nxt_sz < cap || sz > cap)
    return 0;
  if (!sj_abi_rd_ptr(pc, SJ_COMMON_BT_PC_OFF_PAIR_DATA) ||
      !sj_abi_rd_ptr(pc, SJ_COMMON_BT_PC_OFF_HT_DATA) ||
      !sj_abi_rd_ptr(pc, SJ_COMMON_BT_PC_OFF_NEXT_DATA))
    return 0;
  return 1;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int
sj_common_bt_paircache_contains(const void *pairCache,
                                const void *p0, const void *p1)
{
  const uint8_t *pc = (const uint8_t *)pairCache;
  int32_t id0, id1, lo, hi, cap, ht_size, bucket, idx;
  const int32_t *ht_data, *next_data;
  const SjCommonBtPair *pairs;
  const void *pa, *pb;

  if (!pc || !p0 || !p1)
    return 0;
  cap = SJ_ABI_RD(int32_t, pc, SJ_COMMON_BT_PC_OFF_PAIR_CAP);
  ht_size = SJ_ABI_RD(int32_t, pc, SJ_COMMON_BT_PC_OFF_HT_SIZE);
  if (cap <= 0 || ht_size <= 0 || (cap & (cap - 1)) != 0)
    return 0;
  id0 = SJ_ABI_RD(int32_t, p0, SJ_COMMON_BT_PROXY_OFF_UID);
  id1 = SJ_ABI_RD(int32_t, p1, SJ_COMMON_BT_PROXY_OFF_UID);
  if (id0 <= id1) {
    lo = id0; hi = id1; pa = p0; pb = p1;
  } else {
    lo = id1; hi = id0; pa = p1; pb = p0;
  }
  (void)pa; (void)pb;
  bucket = (int32_t)(sj_common_bt_pair_hash(lo, hi) & (uint32_t)(cap - 1));
  if (bucket < 0 || bucket >= ht_size)
    return 0;
  ht_data = (const int32_t *)sj_abi_rd_ptr(pc, SJ_COMMON_BT_PC_OFF_HT_DATA);
  next_data = (const int32_t *)sj_abi_rd_ptr(pc, SJ_COMMON_BT_PC_OFF_NEXT_DATA);
  pairs = (const SjCommonBtPair *)sj_abi_rd_ptr(pc, SJ_COMMON_BT_PC_OFF_PAIR_DATA);
  if (!ht_data || !next_data || !pairs)
    return 0;
  idx = ht_data[bucket];
  while (idx != -1) {
    const SjCommonBtPair *pr = &pairs[idx];
    if (pr->p0 && pr->p1 &&
        SJ_ABI_RD(int32_t, pr->p0, SJ_COMMON_BT_PROXY_OFF_UID) == lo &&
        SJ_ABI_RD(int32_t, pr->p1, SJ_COMMON_BT_PROXY_OFF_UID) == hi)
      return 1;
    idx = next_data[idx];
  }
  return 0;
}

/* Single-pass O(P) compaction of tombstoned pairs (p0 == NULL) + O(P_rem) linear
   hashTable & m_next rebuild matching btHashedOverlappingPairCache::growTables().
   Returns new m_overlappingPairArray.m_size. */
SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int32_t
sj_common_bt_paircache_compact_and_rehash(void *pairCache)
{
  uint8_t *pc = (uint8_t *)pairCache;
  SjCommonBtPair *pairs;
  int32_t *ht_data, *next_data;
  int32_t old_sz, cap, ht_sz, nxt_sz, dst = 0, i;
  uint32_t mask;

  if (!pc)
    return 0;
  old_sz = SJ_ABI_RD(int32_t, pc, SJ_COMMON_BT_PC_OFF_PAIR_SIZE);
  cap = SJ_ABI_RD(int32_t, pc, SJ_COMMON_BT_PC_OFF_PAIR_CAP);
  ht_sz = SJ_ABI_RD(int32_t, pc, SJ_COMMON_BT_PC_OFF_HT_SIZE);
  nxt_sz = SJ_ABI_RD(int32_t, pc, SJ_COMMON_BT_PC_OFF_NEXT_SIZE);
  pairs = (SjCommonBtPair *)sj_abi_rd_ptr(pc, SJ_COMMON_BT_PC_OFF_PAIR_DATA);
  ht_data = (int32_t *)sj_abi_rd_ptr(pc, SJ_COMMON_BT_PC_OFF_HT_DATA);
  next_data = (int32_t *)sj_abi_rd_ptr(pc, SJ_COMMON_BT_PC_OFF_NEXT_DATA);

  if (old_sz <= 0 || !pairs)
    return old_sz;

  for (i = 0; i < old_sz; i++) {
    if (pairs[i].p0 != NULL && pairs[i].p1 != NULL) {
      if (dst != i)
        pairs[dst] = pairs[i];
      dst++;
    }
  }
  /* Zero vacated tail slots so stale proxy pointers never linger past m_size. */
  if (dst < old_sz)
    __builtin_memset(&pairs[dst], 0, (size_t)(old_sz - dst) * sizeof(SjCommonBtPair));

  SJ_ABI_WR(int32_t, pc, SJ_COMMON_BT_PC_OFF_PAIR_SIZE, dst);

  if (ht_data && ht_sz > 0)
    __builtin_memset(ht_data, 0xff, (size_t)ht_sz * sizeof(int32_t));
  if (next_data && nxt_sz > 0)
    __builtin_memset(next_data, 0xff, (size_t)nxt_sz * sizeof(int32_t));

  if (dst > 0 && ht_data && next_data && cap > 0 &&
      (cap & (cap - 1)) == 0 && ht_sz >= cap && nxt_sz >= dst) {
    mask = (uint32_t)(cap - 1);
    for (i = 0; i < dst; i++) {
      int32_t id0 = SJ_ABI_RD(int32_t, pairs[i].p0, SJ_COMMON_BT_PROXY_OFF_UID);
      int32_t id1 = SJ_ABI_RD(int32_t, pairs[i].p1, SJ_COMMON_BT_PROXY_OFF_UID);
      uint32_t b = sj_common_bt_pair_hash(id0, id1) & mask;
      next_data[i] = ht_data[b];
      ht_data[b] = i;
    }
  }
  return dst;
}

/* =========================================================================
** 6. Portable Analytical Capsule/Sphere Narrowphase Math & Parallel Manifold Init
** ========================================================================= */

SJ_OPT_UNUSED_INLINE void
sj_common_bt_compose_center_yaxis(const float *pTr, const float *cTr,
                                  float out_center[3], float out_yaxis[3])
{
  float cx = cTr[12], cy = cTr[13], cz = cTr[14];
  float ux = cTr[1],  uy = cTr[5],  uz = cTr[9];
  out_center[0] = pTr[0]*cx + pTr[1]*cy + pTr[2]*cz  + pTr[12];
  out_center[1] = pTr[4]*cx + pTr[5]*cy + pTr[6]*cz  + pTr[13];
  out_center[2] = pTr[8]*cx + pTr[9]*cy + pTr[10]*cz + pTr[14];
  out_yaxis[0]  = pTr[0]*ux + pTr[1]*uy + pTr[2]*uz;
  out_yaxis[1]  = pTr[4]*ux + pTr[5]*uy + pTr[6]*uz;
  out_yaxis[2]  = pTr[8]*ux + pTr[9]*uy + pTr[10]*uz;
}

SJ_OPT_UNUSED_INLINE void
sj_common_bt_capsule_capsule_contact(const float c0[3], const float u0[3],
                                     float h0, float r0,
                                     const float c1[3], const float u1[3],
                                     float h1, float r1,
                                     float normalOnB[3], float pointOnB[3],
                                     float *out_depth)
{
  float p0[3], p1[3];
  if (h0 == 0.0f && h1 == 0.0f) {
    p0[0] = c0[0]; p0[1] = c0[1]; p0[2] = c0[2];
    p1[0] = c1[0]; p1[1] = c1[1]; p1[2] = c1[2];
  } else if (h0 == 0.0f) {
    float rx = c0[0] - c1[0], ry = c0[1] - c1[1], rz = c0[2] - c1[2];
    float t = rx*u1[0] + ry*u1[1] + rz*u1[2];
    if (t < -h1) t = -h1;
    else if (t > h1) t = h1;
    p0[0] = c0[0]; p0[1] = c0[1]; p0[2] = c0[2];
    p1[0] = c1[0] + t * u1[0];
    p1[1] = c1[1] + t * u1[1];
    p1[2] = c1[2] + t * u1[2];
  } else if (h1 == 0.0f) {
    float rx = c1[0] - c0[0], ry = c1[1] - c0[1], rz = c1[2] - c0[2];
    float s = rx*u0[0] + ry*u0[1] + rz*u0[2];
    if (s < -h0) s = -h0;
    else if (s > h0) s = h0;
    p0[0] = c0[0] + s * u0[0];
    p0[1] = c0[1] + s * u0[1];
    p0[2] = c0[2] + s * u0[2];
    p1[0] = c1[0]; p1[1] = c1[1]; p1[2] = c1[2];
  } else {
    float rx = c0[0] - c1[0], ry = c0[1] - c1[1], rz = c0[2] - c1[2];
    float b = u0[0]*u1[0] + u0[1]*u1[1] + u0[2]*u1[2];
    float c = u0[0]*rx + u0[1]*ry + u0[2]*rz;
    float f = u1[0]*rx + u1[1]*ry + u1[2]*rz;
    float denom = 1.0f - b * b;
    float s, t;
    if (denom <= 1e-6f) {
      s = 0.0f;
      t = f;
    } else {
      s = (b * f - c) / denom;
      if (s < -h0) s = -h0;
      else if (s > h0) s = h0;
      t = b * s + f;
    }
    if (t < -h1) {
      t = -h1;
      s = -b * h1 - c;
      if (s < -h0) s = -h0;
      else if (s > h0) s = h0;
    } else if (t > h1) {
      t = h1;
      s = b * h1 - c;
      if (s < -h0) s = -h0;
      else if (s > h0) s = h0;
    }
    p0[0] = c0[0] + s * u0[0];
    p0[1] = c0[1] + s * u0[1];
    p0[2] = c0[2] + s * u0[2];
    p1[0] = c1[0] + t * u1[0];
    p1[1] = c1[1] + t * u1[1];
    p1[2] = c1[2] + t * u1[2];
  }
  {
    float dx = p0[0] - p1[0], dy = p0[1] - p1[1], dz = p0[2] - p1[2];
    float dist = sqrtf(dx*dx + dy*dy + dz*dz);
    float nx = 1.0f, ny = 0.0f, nz = 0.0f;
    if (dist > 1e-6f) {
      float inv = 1.0f / dist;
      nx = dx * inv; ny = dy * inv; nz = dz * inv;
    }
    normalOnB[0] = nx; normalOnB[1] = ny; normalOnB[2] = nz;
    pointOnB[0] = p1[0] + nx * r1;
    pointOnB[1] = p1[1] + ny * r1;
    pointOnB[2] = p1[2] + nz * r1;
    *out_depth = dist - (r0 + r1);
  }
}

SJ_OPT_UNUSED_INLINE void
sj_common_bt_capsule_plane_contact(const float c[3], const float u[3],
                                   float h, float r,
                                   const float planeN[3], float planeD,
                                   int is_swapped,
                                   float normalOnB[3], float pointOnB[3],
                                   float *out_depth)
{
  float pe[3], signed_dist;
  if (h > 0.0f) {
    float un = u[0]*planeN[0] + u[1]*planeN[1] + u[2]*planeN[2];
    float sign = (un >= 0.0f) ? -h : h;
    pe[0] = c[0] + sign * u[0];
    pe[1] = c[1] + sign * u[1];
    pe[2] = c[2] + sign * u[2];
  } else {
    pe[0] = c[0]; pe[1] = c[1]; pe[2] = c[2];
  }
  signed_dist = (pe[0]*planeN[0] + pe[1]*planeN[1] + pe[2]*planeN[2]) - planeD;
  *out_depth = signed_dist - r;
  if (!is_swapped) {
    normalOnB[0] = planeN[0]; normalOnB[1] = planeN[1]; normalOnB[2] = planeN[2];
    pointOnB[0] = pe[0] - signed_dist * planeN[0];
    pointOnB[1] = pe[1] - signed_dist * planeN[1];
    pointOnB[2] = pe[2] - signed_dist * planeN[2];
  } else {
    normalOnB[0] = -planeN[0]; normalOnB[1] = -planeN[1]; normalOnB[2] = -planeN[2];
    pointOnB[0] = pe[0] - r * planeN[0];
    pointOnB[1] = pe[1] - r * planeN[1];
    pointOnB[2] = pe[2] - r * planeN[2];
  }
}

/* Pop raw btPersistentManifold block from btPoolAllocator (disp + 0x70) or fallback
   btAlignedAlloc without writing cold manifold cache lines on the main thread. */
SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE void *
sj_common_bt_pop_raw_manifold(uint8_t *disp, size_t man_bytes,
                              void *(*aligned_alloc_fn)(size_t, int))
{
  /* btPoolAllocator layout (identical on Linux GCC & Win64 MSVC):
     +0x00 int m_elemSize, +0x04 int m_maxElements, +0x08 int m_freeCount,
     +0x10 void *m_firstFree, +0x18 uint8_t *m_pool */
  uint8_t *pool = (uint8_t *)sj_abi_rd_ptr(disp, 0x70u);
  if (pool) {
    int32_t free_cnt = SJ_ABI_RD(int32_t, pool, 0x08u);
    if (free_cnt > 0) {
      void *first = sj_abi_rd_ptr(pool, 0x10u);
      if (first) {
        sj_abi_wr_ptr(pool, 0x10u, *(void **)first);
        SJ_ABI_WR(int32_t, pool, 0x08u, free_cnt - 1);
        return first;
      }
    }
  }
  if ((SJ_ABI_RD(int32_t, disp, 0x08u) & 0x04) != 0 || !aligned_alloc_fn)
    return NULL; /* CD_DISABLE_CONTACTPOOL_DYNAMIC_ALLOCATION */
  return aligned_alloc_fn(man_bytes, 16);
}

/* Worker-thread initialization of a newly popped btPersistentManifold block
   matching 0x392b76 (Linux GCC: pt_off=0x08, body0_off=0x308) and
   0x140399920 (Win64 MSVC: pt_off=0x10, body0_off=0x310) bit-for-bit! */
SJ_OPT_UNUSED_INLINE void
sj_common_bt_init_persistent_manifold(void *man_ptr,
                                      const void *body0, const void *body1,
                                      float breaking_thresh,
                                      float processing_thresh,
                                      int32_t index1a,
                                      size_t pt_base_off,
                                      size_t body0_off)
{
  uint8_t *m = (uint8_t *)man_ptr;
  int p;
  SJ_ABI_WR(int32_t, m, 0x00u, 0x401); /* BT_PERSISTENT_MANIFOLD_TYPE */
  for (p = 0; p < 4; p++) {
    uint8_t *pt = m + pt_base_off + (size_t)p * 0xc0u;
    __builtin_memset(pt + 0x70u, 0, 0x2cu);
  }
  sj_abi_wr_ptr(m, body0_off + 0x00u, (void *)(uintptr_t)body0);
  sj_abi_wr_ptr(m, body0_off + 0x08u, (void *)(uintptr_t)body1);
  SJ_ABI_WR(int32_t, m, body0_off + 0x10u, 0); /* m_cachedPoints */
  SJ_ABI_WR(float,   m, body0_off + 0x14u, breaking_thresh);
  SJ_ABI_WR(float,   m, body0_off + 0x18u, processing_thresh);
  SJ_ABI_WR(int32_t, m, body0_off + 0x1cu, 0); /* m_companionIdA */
  SJ_ABI_WR(int32_t, m, body0_off + 0x20u, 0); /* m_companionIdB */
  SJ_ABI_WR(int32_t, m, body0_off + 0x24u, index1a);
}

#endif /* SJ_OPT_BULLET_PIPELINE_H */
