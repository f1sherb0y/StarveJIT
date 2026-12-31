/*
** StarveJIT Cross-Platform DST C++ Engine Optimizer Common Base (`dst/opt/common/`)
**
** Shared portable foundation for both Linux x86-64 SysV (`dst/opt/linux/`) and
** Win64 Unified Dual-Profile MSVC (`dst/opt/win64_engine/`), built strictly on
** `dst/opt/sj_dst_abi.h` + per-build `active_meta.inc` (`SJ_<CLASS>_OFF_*`).
**
** Contains:
**   1. `NOFPRCLOBBER` / `target("no-sse")` compiler attribute guards
**   2. Build-invariant Klei component TypeID / tag hashes & cross-ABI sub-offsets
**   3. `NOFPRCLOBBER`-safe `SjEntityProxy` & `SjComponentProxy` resolution
**   4. Shared pure-C math (SSE2 4x4 matrix multiply/transpose/TRS-inverse),
**      RGBA packing, tile/coordinate packing, fastmod & pacing helpers
*/

#ifndef SJ_OPT_COMMON_BASE_H
#define SJ_OPT_COMMON_BASE_H

#include <ctype.h>
#include <emmintrin.h>
#include <float.h>
#include <limits.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <xmmintrin.h>

#include "../sj_dst_abi.h"

/* =========================================================================
** 1. Compiler Attributes & `NOFPRCLOBBER` / `target("no-sse")` Boundary Macros
** ========================================================================= */

#if defined(__GNUC__) && !defined(_WIN32)
#define SJ_OPT_NO_SSE __attribute__((target("no-sse")))
#else
#define SJ_OPT_NO_SSE
#endif

#if defined(__GNUC__)
#define SJ_OPT_UNUSED_INLINE static inline __attribute__((unused))
#define SJ_OPT_ALWAYS_INLINE static inline __attribute__((always_inline))
#else
#define SJ_OPT_UNUSED_INLINE static inline
#define SJ_OPT_ALWAYS_INLINE static inline
#endif

/* =========================================================================
** 2. Build-Invariant Klei Component TypeIDs, Tag Hashes & Cross-ABI Sub-Offsets
** ========================================================================= */

#define SJ_DST_COMP_TYPEID_TRANSFORM    0x36e2166cu
#define SJ_DST_COMP_TYPEID_ANIMSTATE    0x1f59da00u
#define SJ_DST_COMP_TYPEID_NETWORK      0x64d5c3eeu
#define SJ_DST_COMP_TYPEID_SOUND        0xeea70effu
#define SJ_DST_COMP_TYPEID_PHYSICS      0xea2ffc07u
#define SJ_DST_COMP_TYPEID_FOLLOWER     0x3f8e281eu
#define SJ_DST_COMP_TYPEID_MINIMAP      0xdf465b08u
#define SJ_DST_COMP_TYPEID_LIGHT        0xb7134338u
#define SJ_DST_COMP_TYPEID_DYNSHADOW    0x56462bdfu
#define SJ_DST_COMP_TYPEID_NET6C28      0xb66c4a9bu
#define SJ_DST_COMP_TYPEID_NET7148      0x8a4ef7a6u
#define SJ_DST_COMP_TYPEID_NET7BF8      0x7eebc81du
#define SJ_DST_COMP_TYPEID_UITRANSFORM  0xd74dae38u
#define SJ_DST_COMP_TYPEID_PHYSWAKER    0x248c82c7u

#define SJ_DST_TAG_HASH_PLATFORM_WALK   0x383225a1u
#define SJ_DST_TAG_HASH_CLASSIFIED      0x132477c8u

/* Common cEntityComponent base (`comp->mEntity`, auto-extracted in meta.inc) */
#define SJ_COMP_AUX_OFF_OWNER_ENT       SJ_COMP_OFF_OWNER_ENT

/* cTransformComponent::mWorldPos & client interp queues (auto-extracted in meta.inc) */
#define SJ_TR_AUX_OFF_WORLD_POS_X       SJ_TR_OFF_WORLD_POS_X
#define SJ_TR_AUX_OFF_WORLD_POS_Y       SJ_TR_OFF_WORLD_POS_Y
#define SJ_TR_AUX_OFF_WORLD_POS_Z       SJ_TR_OFF_WORLD_POS_Z
#define SJ_TR_AUX_OFF_INTERP_Q0         SJ_TR_OFF_INTERP_Q0
#define SJ_TR_AUX_OFF_INTERP_Q1         SJ_TR_OFF_INTERP_Q1

/* cEntity auxiliary spatial/minimap node pointer checked by UpdateEntityPosition */
#define SJ_ENT_AUX_OFF_SPATIAL_NODE     SJ_ENT_OFF_SPATIAL_NODE

/* RakNet::BitStream layout (identical across Linux SysV & Win64 MSVC) */
#define SJ_RAK_BS_OFF_BITS_USED         0x000u
#define SJ_RAK_BS_OFF_BITS_ALLOC        0x004u
#define SJ_RAK_BS_OFF_READ_OFF          0x008u
#define SJ_RAK_BS_OFF_DATA              0x010u

/* cNetVar dirty-flag bits (identical across Linux SysV & Win64 MSVC) */
#define SJ_NV_FLAG_EVENT_PENDING        0x01u
#define SJ_NV_FLAG_WIRE_DIRTY           0x02u
#define SJ_NV_FLAG_LOCAL_SET            0x04u
#define SJ_NV_FLAG_NONDEFAULT           0x08u

/* cAnimManager Build/Bank/AnimDef sorted vector entry layouts */
#define SJ_ANIM_BUILD_ENTRY_BYTES       24u
#define SJ_ANIM_BUILD_OFF_PTR           SJ_ANIMMGR_OFF_BUILD_PTR
#define SJ_ANIM_BANK_ENTRY_BYTES        SJ_ABI_PICK(40u, 48u)
#define SJ_ANIM_BANK_OFF_ANIMS_BEGIN    SJ_ANIMMGR_OFF_BANK_ANIMS_BEGIN
#define SJ_ANIM_BANK_OFF_ANIMS_END      SJ_ANIMMGR_OFF_BANK_ANIMS_END
#define SJ_ANIM_DEF_ENTRY_BYTES         80u
#define SJ_ANIM_DEF_OFF_DATA            SJ_ANIMMGR_OFF_ANIM_DEF_DATA

/* Bullet btTransform (64B), btBroadphaseProxy, btDbvtNode & btRigidBody sub-fields */
#define SJ_BT_TR_OFF_ROW0               0x000u
#define SJ_BT_TR_OFF_ROW1               0x010u
#define SJ_BT_TR_OFF_ROW2               0x020u
#define SJ_BT_TR_OFF_ORIGIN             0x030u
#define SJ_BT_TR_BASIS_BYTES            48u
#define SJ_BT_VEC3_STRIDE               16u

#define SJ_BT_PROXY_AUX_OFF_UID         0x018u

#define SJ_BT_DBVT_NODE_OFF_VOL_MIN     0x000u
#define SJ_BT_DBVT_NODE_OFF_VOL_MAX     0x010u
#define SJ_BT_DBVT_NODE_OFF_CHILD0      0x028u
#define SJ_BT_DBVT_NODE_OFF_CHILD1      0x030u

#define SJ_BT_BODY_AUX_OFF_DEACT_REV         SJ_ABI_PICK(0x120u, 0x128u)
#define SJ_BT_BODY_AUX_OFF_INV_INERTIA_WORLD SJ_ABI_PICK(0x124u, 0x130u)
#define SJ_BT_BODY_AUX_OFF_INV_INERTIA_LOCAL SJ_ABI_PICK(0x1a8u, 0x1c0u)

/* Cross-ABI virtual table slot indices (Itanium 2-dtor-slot vs MSVC 1-dtor-slot) */
#define SJ_COMP_VSLOT_POST_UPDATE       SJ_ABI_PICK(5u, 4u)
#define SJ_COMP_VSLOT_GET_TYPE_ID       SJ_ABI_PICK(7u, 6u)
#define SJ_COMP_VSLOT_GET_NET_IF        SJ_ABI_PICK(17u, 16u)
#define SJ_NETIF_VSLOT_USES_U32_SIZE    SJ_ABI_PICK(19u, 18u)
#define SJ_NETIF_VSLOT_SERIALIZE        SJ_ABI_PICK(20u, 19u)
#define SJ_NETIF_VSLOT_POST_SERIALIZE   SJ_ABI_PICK(22u, 21u)
#define SJ_BT_PCACHE_VSLOT_ADD_PAIR     SJ_ABI_PICK(2u, 1u)

/* =========================================================================
** 3. `NOFPRCLOBBER`-Safe `SjEntityProxy` & `SjComponentProxy` Resolution
** ========================================================================= */

/* Macro forms guarantee zero-XMM inlining inside both normal and
   `__attribute__((target("no-sse")))` Direct-Bridge leaves. */
#define SJ_COMMON_RESOLVE_ENTITY_PROXY(proxy_ptr, ent_out) do { \
  SjEntityProxy *_p = (SjEntityProxy *)(proxy_ptr); \
  uint8_t *_ent = (uint8_t *)_p->ent; \
  const uint8_t *_sim = (const uint8_t *)_p->sim; \
  if (_sim) { \
    uint32_t _step = SJ_ABI_RD(uint32_t, _sim, SJ_SIM_OFF_SIM_STEP); \
    if (_step > _p->sim_step) { \
      if (_ent && SJ_ABI_RD(uint32_t, _ent, SJ_ENT_OFF_GUID) == _p->guid) { \
        _p->sim_step = _step; \
      } else { \
        _p->ent = NULL; \
        _p->sim_step = SJ_ABI_RD(uint32_t, _sim, SJ_SIM_OFF_SIM_STEP); \
        _ent = NULL; \
      } \
    } \
  } \
  (ent_out) = _ent; \
} while (0)

#define SJ_COMMON_RESOLVE_COMP_PROXY(proxy_ptr, comp_out) do { \
  SjComponentProxy *_p = (SjComponentProxy *)(proxy_ptr); \
  uint8_t *_comp = (uint8_t *)_p->comp; \
  if (_comp) { \
    const uint8_t *_sim = (const uint8_t *)_p->sim; \
    if (_sim) { \
      uint32_t _step = SJ_ABI_RD(uint32_t, _sim, SJ_SIM_OFF_SIM_STEP); \
      if (_step > _p->sim_step) { \
        const uint8_t *_owner = SJ_ABI_RD(const uint8_t *, _comp, SJ_COMP_AUX_OFF_OWNER_ENT); \
        if (_owner && SJ_ABI_RD(uint32_t, _owner, SJ_ENT_OFF_GUID) == _p->guid) { \
          _p->sim_step = _step; \
        } else { \
          _comp = NULL; \
        } \
      } \
    } \
  } \
  (comp_out) = _comp; \
} while (0)

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE uint8_t *sj_common_resolve_entity_proxy(void *proxy)
{
  uint8_t *ent;
  SJ_COMMON_RESOLVE_ENTITY_PROXY(proxy, ent);
  return ent;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE uint8_t *sj_common_resolve_comp_proxy(void *proxy)
{
  uint8_t *comp;
  SJ_COMMON_RESOLVE_COMP_PROXY(proxy, comp);
  return comp;
}

/* =========================================================================
** 4. Shared Pure-C Math, Color, Tile, Fastmod & Frame-Pacing Kernels
** ========================================================================= */

/* Row-major 4x4 SSE2 matrix multiply: out[i][j] = sum_k a[i][k] * b[k][j].
   Safe for out == a, out == b, out == a == b, and 4-byte-aligned callers. */
SJ_OPT_UNUSED_INLINE float *sj_common_mat4_mul_sse2(float *out,
                                                    const float *a,
                                                    const float *b)
{
  __m128 b0 = _mm_loadu_ps(b + 0);
  __m128 b1 = _mm_loadu_ps(b + 4);
  __m128 b2 = _mm_loadu_ps(b + 8);
  __m128 b3 = _mm_loadu_ps(b + 12);

  __m128 a0 = _mm_loadu_ps(a + 0);
  __m128 a1 = _mm_loadu_ps(a + 4);
  __m128 a2 = _mm_loadu_ps(a + 8);
  __m128 a3 = _mm_loadu_ps(a + 12);

  __m128 r0 = _mm_add_ps(
      _mm_add_ps(
          _mm_add_ps(_mm_mul_ps(_mm_shuffle_ps(a0, a0, _MM_SHUFFLE(0, 0, 0, 0)), b0),
                     _mm_mul_ps(_mm_shuffle_ps(a0, a0, _MM_SHUFFLE(1, 1, 1, 1)), b1)),
          _mm_mul_ps(_mm_shuffle_ps(a0, a0, _MM_SHUFFLE(2, 2, 2, 2)), b2)),
      _mm_mul_ps(_mm_shuffle_ps(a0, a0, _MM_SHUFFLE(3, 3, 3, 3)), b3));

  __m128 r1 = _mm_add_ps(
      _mm_add_ps(
          _mm_add_ps(_mm_mul_ps(_mm_shuffle_ps(a1, a1, _MM_SHUFFLE(0, 0, 0, 0)), b0),
                     _mm_mul_ps(_mm_shuffle_ps(a1, a1, _MM_SHUFFLE(1, 1, 1, 1)), b1)),
          _mm_mul_ps(_mm_shuffle_ps(a1, a1, _MM_SHUFFLE(2, 2, 2, 2)), b2)),
      _mm_mul_ps(_mm_shuffle_ps(a1, a1, _MM_SHUFFLE(3, 3, 3, 3)), b3));

  __m128 r2 = _mm_add_ps(
      _mm_add_ps(
          _mm_add_ps(_mm_mul_ps(_mm_shuffle_ps(a2, a2, _MM_SHUFFLE(0, 0, 0, 0)), b0),
                     _mm_mul_ps(_mm_shuffle_ps(a2, a2, _MM_SHUFFLE(1, 1, 1, 1)), b1)),
          _mm_mul_ps(_mm_shuffle_ps(a2, a2, _MM_SHUFFLE(2, 2, 2, 2)), b2)),
      _mm_mul_ps(_mm_shuffle_ps(a2, a2, _MM_SHUFFLE(3, 3, 3, 3)), b3));

  __m128 r3 = _mm_add_ps(
      _mm_add_ps(
          _mm_add_ps(_mm_mul_ps(_mm_shuffle_ps(a3, a3, _MM_SHUFFLE(0, 0, 0, 0)), b0),
                     _mm_mul_ps(_mm_shuffle_ps(a3, a3, _MM_SHUFFLE(1, 1, 1, 1)), b1)),
          _mm_mul_ps(_mm_shuffle_ps(a3, a3, _MM_SHUFFLE(2, 2, 2, 2)), b2)),
      _mm_mul_ps(_mm_shuffle_ps(a3, a3, _MM_SHUFFLE(3, 3, 3, 3)), b3));

  _mm_storeu_ps(out + 0, r0);
  _mm_storeu_ps(out + 4, r1);
  _mm_storeu_ps(out + 8, r2);
  _mm_storeu_ps(out + 12, r3);
  return out;
}

/* Row-major 4x4 SSE2 matrix transpose (safe for out == m). */
SJ_OPT_UNUSED_INLINE float *sj_common_mat4_transpose_sse2(float *out,
                                                          const float *m)
{
  __m128 r0 = _mm_loadu_ps(m + 0);
  __m128 r1 = _mm_loadu_ps(m + 4);
  __m128 r2 = _mm_loadu_ps(m + 8);
  __m128 r3 = _mm_loadu_ps(m + 12);
  _MM_TRANSPOSE4_PS(r0, r1, r2, r3);
  _mm_storeu_ps(out + 0, r0);
  _mm_storeu_ps(out + 4, r1);
  _mm_storeu_ps(out + 8, r2);
  _mm_storeu_ps(out + 12, r3);
  return out;
}

SJ_OPT_UNUSED_INLINE __m128 sj_common_m2_mul(__m128 a, __m128 b)
{
  return _mm_add_ps(
      _mm_mul_ps(a, _mm_shuffle_ps(b, b, _MM_SHUFFLE(3, 0, 3, 0))),
      _mm_mul_ps(_mm_shuffle_ps(a, a, _MM_SHUFFLE(2, 3, 0, 1)),
                 _mm_shuffle_ps(b, b, _MM_SHUFFLE(1, 2, 1, 2))));
}

SJ_OPT_UNUSED_INLINE __m128 sj_common_m2_adj_mul(__m128 a, __m128 b)
{
  return _mm_sub_ps(
      _mm_mul_ps(_mm_shuffle_ps(a, a, _MM_SHUFFLE(0, 0, 3, 3)), b),
      _mm_mul_ps(_mm_shuffle_ps(a, a, _MM_SHUFFLE(2, 2, 1, 1)),
                 _mm_shuffle_ps(b, b, _MM_SHUFFLE(1, 0, 3, 2))));
}

SJ_OPT_UNUSED_INLINE __m128 sj_common_m2_mul_adj(__m128 a, __m128 b)
{
  return _mm_sub_ps(
      _mm_mul_ps(a, _mm_shuffle_ps(b, b, _MM_SHUFFLE(0, 3, 0, 3))),
      _mm_mul_ps(_mm_shuffle_ps(a, a, _MM_SHUFFLE(2, 3, 0, 1)),
                 _mm_shuffle_ps(b, b, _MM_SHUFFLE(1, 2, 1, 2))));
}

/* Opt 22: Aliasing-safe SSE2 2x2-block Cramer's rule inverse for row-major 4x4
   matrix matching Klei's cMatrix4::Inverse (falls back to identity if det == 0
   or non-finite). */
SJ_OPT_UNUSED_INLINE float *sj_common_mat4_inv(float *out, const float *in)
{
  __m128 r0 = _mm_loadu_ps(in + 0);
  __m128 r1 = _mm_loadu_ps(in + 4);
  __m128 r2 = _mm_loadu_ps(in + 8);
  __m128 r3 = _mm_loadu_ps(in + 12);

  __m128 A = _mm_shuffle_ps(r0, r1, _MM_SHUFFLE(1, 0, 1, 0));
  __m128 B = _mm_shuffle_ps(r0, r1, _MM_SHUFFLE(3, 2, 3, 2));
  __m128 C = _mm_shuffle_ps(r2, r3, _MM_SHUFFLE(1, 0, 1, 0));
  __m128 D = _mm_shuffle_ps(r2, r3, _MM_SHUFFLE(3, 2, 3, 2));

  __m128 detSub = _mm_sub_ps(
      _mm_mul_ps(_mm_shuffle_ps(r0, r2, _MM_SHUFFLE(2, 0, 2, 0)),
                 _mm_shuffle_ps(r1, r3, _MM_SHUFFLE(3, 1, 3, 1))),
      _mm_mul_ps(_mm_shuffle_ps(r0, r2, _MM_SHUFFLE(3, 1, 3, 1)),
                 _mm_shuffle_ps(r1, r3, _MM_SHUFFLE(2, 0, 2, 0))));
  __m128 detA = _mm_shuffle_ps(detSub, detSub, _MM_SHUFFLE(0, 0, 0, 0));
  __m128 detB = _mm_shuffle_ps(detSub, detSub, _MM_SHUFFLE(1, 1, 1, 1));
  __m128 detC = _mm_shuffle_ps(detSub, detSub, _MM_SHUFFLE(2, 2, 2, 2));
  __m128 detD = _mm_shuffle_ps(detSub, detSub, _MM_SHUFFLE(3, 3, 3, 3));

  __m128 D_C = sj_common_m2_adj_mul(D, C);
  __m128 A_B = sj_common_m2_adj_mul(A, B);

  __m128 X_ = _mm_sub_ps(_mm_mul_ps(detD, A), sj_common_m2_mul(B, D_C));
  __m128 W_ = _mm_sub_ps(_mm_mul_ps(detA, D), sj_common_m2_mul(C, A_B));

  __m128 tr_prod = _mm_mul_ps(A_B, _mm_shuffle_ps(D_C, D_C, _MM_SHUFFLE(3, 1, 2, 0)));
  __m128 tr_sum = _mm_add_ps(tr_prod, _mm_shuffle_ps(tr_prod, tr_prod, _MM_SHUFFLE(1, 0, 3, 2)));
  tr_sum = _mm_add_ss(tr_sum, _mm_shuffle_ps(tr_sum, tr_sum, _MM_SHUFFLE(1, 1, 1, 1)));
  __m128 detM_v = _mm_sub_ss(_mm_add_ss(_mm_mul_ss(detA, detD), _mm_mul_ss(detB, detC)), tr_sum);
  float det = _mm_cvtss_f32(detM_v);

  if (det == 0.0f || !(det == det)) {
    static const float k_ident[16] = {
      1.0f, 0.0f, 0.0f, 0.0f,
      0.0f, 1.0f, 0.0f, 0.0f,
      0.0f, 0.0f, 1.0f, 0.0f,
      0.0f, 0.0f, 0.0f, 1.0f
    };
    memcpy(out, k_ident, sizeof(k_ident));
    return out;
  }

  {
    __m128 Y_ = _mm_sub_ps(_mm_mul_ps(detB, C), sj_common_m2_mul_adj(D, A_B));
    __m128 Z_ = _mm_sub_ps(_mm_mul_ps(detC, B), sj_common_m2_mul_adj(A, D_C));
    float inv_det = 1.0f / det;
    __m128 inv_pm = _mm_set_ps(inv_det, -inv_det, -inv_det, inv_det);

    __m128 iA = _mm_mul_ps(_mm_shuffle_ps(X_, X_, _MM_SHUFFLE(0, 2, 1, 3)), inv_pm);
    __m128 iB = _mm_mul_ps(_mm_shuffle_ps(Y_, Y_, _MM_SHUFFLE(0, 2, 1, 3)), inv_pm);
    __m128 iC = _mm_mul_ps(_mm_shuffle_ps(Z_, Z_, _MM_SHUFFLE(0, 2, 1, 3)), inv_pm);
    __m128 iD = _mm_mul_ps(_mm_shuffle_ps(W_, W_, _MM_SHUFFLE(0, 2, 1, 3)), inv_pm);

    _mm_storeu_ps(out + 0,  _mm_shuffle_ps(iA, iB, _MM_SHUFFLE(1, 0, 1, 0)));
    _mm_storeu_ps(out + 4,  _mm_shuffle_ps(iA, iB, _MM_SHUFFLE(3, 2, 3, 2)));
    _mm_storeu_ps(out + 8,  _mm_shuffle_ps(iC, iD, _MM_SHUFFLE(1, 0, 1, 0)));
    _mm_storeu_ps(out + 12, _mm_shuffle_ps(iC, iD, _MM_SHUFFLE(3, 2, 3, 2)));
  }
  return out;
}

SJ_OPT_UNUSED_INLINE float *sj_common_mat4_inv_sse2(float *out, const float *in)
{
  return sj_common_mat4_inv(out, in);
}

/* Opt 22: Fused cTransformComponent::UpdateMatrices local TRS + inverse builder. */
SJ_OPT_UNUSED_INLINE void sj_common_transform_compute_trs_inv(const float pos[3],
                                                              const float scale[3],
                                                              float rot_rad,
                                                              float out_local[16],
                                                              float out_inv[16])
{
  float tx = pos[0], ty = pos[1], tz = pos[2];
  float sx = scale[0], sy = scale[1], sz = scale[2];
  float degrees = rot_rad / 0.017453292519943295f;
  float rad = (degrees * 3.141592653589793f) / 180.0f;
  float s = sinf(rad);
  float c = cosf(rad);

  out_local[0]  = sx * c;   out_local[1]  = 0.0f; out_local[2]  = sx * s;  out_local[3]  = tx;
  out_local[4]  = 0.0f;     out_local[5]  = sy;   out_local[6]  = 0.0f;    out_local[7]  = ty;
  out_local[8]  = -sz * s;  out_local[9]  = 0.0f; out_local[10] = sz * c;  out_local[11] = tz;
  out_local[12] = 0.0f;     out_local[13] = 0.0f; out_local[14] = 0.0f;    out_local[15] = 1.0f;

  sj_common_mat4_inv(out_inv, out_local);
}

/* Multi-return Direct-Bridge double[2] packers & Sim:GetRealTime ms scaling */
SJ_OPT_UNUSED_INLINE void sj_common_map_tile_coords_pack(float rx, float rz,
                                                         double out[2])
{
  out[0] = (double)rx;
  out[1] = (double)rz;
}

SJ_OPT_UNUSED_INLINE void sj_common_map_tile_xy_pack(int32_t tx, int32_t ty,
                                                     double out[2])
{
  out[0] = (double)tx;
  out[1] = (double)ty;
}

SJ_OPT_UNUSED_INLINE void sj_common_map_size_pack(uint32_t w, uint32_t h,
                                                  double out[2])
{
  out[0] = (double)w;
  out[1] = (double)h;
}

SJ_OPT_UNUSED_INLINE void sj_common_pf_tile_index_pack(int32_t tx, int32_t tz,
                                                       double out[2])
{
  out[0] = (double)tx;
  out[1] = (double)tz;
}

SJ_OPT_UNUSED_INLINE double sj_common_sim_realtime_ms(int64_t ticks)
{
#ifdef _WIN32
  float secs = (float)ticks / 1000.0f;
#else
  float secs = (float)ticks / 1000000.0f;
#endif
  int32_t whole = (int32_t)secs;
  return (double)(whole * 1000);
}

SJ_OPT_UNUSED_INLINE float sj_common_sim_ambient_lum_f32(uint8_t r,
                                                         uint8_t g,
                                                         uint8_t b)
{
  const float k = 0.003921568859368563f; /* 1.0f / 255.0f */
  return ((float)r * k + (float)g * k + (float)b * k) * 0.3333333432674408f;
}

SJ_OPT_UNUSED_INLINE uint8_t sj_common_clamp_col_u8_f32(float v)
{
  float t = v * 255.0f + 0.5f;
  if (!(255.0f > t)) return 0xffu; /* covers t >= 255.0f and NaN */
  if (t > 0.0f) return (uint8_t)(int32_t)t;
  return 0u;
}

SJ_OPT_UNUSED_INLINE uint8_t sj_common_clamp_col_u8(double d)
{
  return sj_common_clamp_col_u8_f32((float)d);
}

SJ_OPT_UNUSED_INLINE uint8_t sj_common_color_f64_to_u8(double d)
{
  return sj_common_clamp_col_u8_f32((float)d);
}

SJ_OPT_UNUSED_INLINE uint32_t sj_common_pack_rgba_f32(float r, float g,
                                                      float b, float a)
{
  uint32_t cr = (uint32_t)sj_common_clamp_col_u8_f32(r);
  uint32_t cg = (uint32_t)sj_common_clamp_col_u8_f32(g);
  uint32_t cb = (uint32_t)sj_common_clamp_col_u8_f32(b);
  uint32_t ca = (uint32_t)sj_common_clamp_col_u8_f32(a);
  return cr | (cg << 8) | (cb << 16) | (ca << 24);
}

SJ_OPT_UNUSED_INLINE uint32_t sj_common_pack_rgba_f4(double r, double g,
                                                     double b, double a)
{
  return sj_common_pack_rgba_f32((float)r, (float)g, (float)b, (float)a);
}

SJ_OPT_UNUSED_INLINE uint32_t sj_common_pack_rgba_f64(double r, double g,
                                                      double b, double a)
{
  return sj_common_pack_rgba_f32((float)r, (float)g, (float)b, (float)a);
}

/* Lemire 64-bit reciprocal multiplier for exact u32 fastmod (d > 0). */
SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE uint64_t sj_common_fastmod_u32_compute_inv(uint32_t d)
{
  if (d == 0u)
    return 0ULL;
  return (UINT64_MAX / (uint64_t)d) + 1ULL;
}

/* Opt 28 / Opt 74: Idle frame-slack MCode/JIT arena prefault pacing predicate. */
SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_idle_prefault_should_run(int enabled,
                                                            uint64_t frame_elapsed_ns,
                                                            uint32_t frames_since_refill,
                                                            int init_done,
                                                            uint64_t max_frame_ns,
                                                            uint32_t cadence_frames)
{
  if (!enabled)
    return 0;
  if (frame_elapsed_ns >= max_frame_ns)
    return 0;
  if (!init_done)
    return 1;
  return (frames_since_refill >= cadence_frames) ? 1 : 0;
}

/* Opt 75D-2: Klei tracked-malloc fast-bypass predicate (safe iff tracking off). */
SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_klei_malloc_can_fast(uint8_t track_flag)
{
  return (track_flag == 0u) ? 1 : 0;
}

#endif /* SJ_OPT_COMMON_BASE_H */
