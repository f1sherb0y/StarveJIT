/*
** StarveJIT Win64/Proton Client High-Refresh Pacing & Sub-Frame Animation
** Tweening Pure-C Kernels (host- & Win64-unit-testable, zero Win32 deps).
*/
#ifndef SJ_FPS_TWEEN_KERNELS_H
#define SJ_FPS_TWEEN_KERNELS_H

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* =========================================================================
** Phase 1: Target FPS Mode, Frame Interval & Adaptive Frame-Budget Kernels
** ========================================================================= */

#define SJ_FPS_MODE_AUTO      (-1)
#define SJ_FPS_MODE_UNCAPPED  0
#define SJ_FPS_MODE_STOCK     60
#define SJ_FPS_MIN_EXPLICIT   30
#define SJ_FPS_MAX_EXPLICIT   1000

#define SJ_TWEEN_MODE_OFF     0
#define SJ_TWEEN_MODE_ON      1
#define SJ_TWEEN_MODE_AUTO    2

static inline int sj_ascii_strieq(const char *a, const char *b)
{
  if (!a || !b)
    return 0;
  while (*a == ' ' || *a == '\t' || *a == '\r' || *a == '\n')
    a++;
  while (*a && *b) {
    unsigned char ca = (unsigned char)*a++;
    unsigned char cb = (unsigned char)*b++;
    if (ca >= 'A' && ca <= 'Z') ca = (unsigned char)(ca + ('a' - 'A'));
    if (cb >= 'A' && cb <= 'Z') cb = (unsigned char)(cb + ('a' - 'A'));
    if (ca != cb)
      return 0;
  }
  while (*a == ' ' || *a == '\t' || *a == '\r' || *a == '\n')
    a++;
  return (*a == '\0' && *b == '\0');
}

/* Only this plugin takes ownership of the native animation renderer.
   Its manifest id also covers copies installed outside the Workshop. */
static inline int sj_plugin_needs_anim_handoff(const char *plugin_id,
                                               const char *modname)
{
  return sj_ascii_strieq(plugin_id, "dst_animation_tween") ||
         sj_ascii_strieq(modname, "workshop-3844633071");
}

/* Parse target FPS mode string:
   - "auto" / "vsync" / "monitor" / "-1" -> SJ_FPS_MODE_AUTO (-1)
   - "uncapped" / "unlimited" / "max" / "0" -> SJ_FPS_MODE_UNCAPPED (0)
   - "default" / "stock" / "off" / "60" -> SJ_FPS_MODE_STOCK (60)
   - decimal integer in [30..1000] (values > 1000 clamp to 1000)
   Returns 1 on valid input, 0 on unrecognized/invalid input. */
static inline int sj_fps_parse_mode(const char *s, int *out_mode)
{
  int neg = 0;
  uint32_t acc = 0;
  int has_digit = 0;

  if (!s || !out_mode)
    return 0;
  while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n')
    s++;
  if (*s == '\0')
    return 0;

  if (sj_ascii_strieq(s, "auto") || sj_ascii_strieq(s, "vsync") ||
      sj_ascii_strieq(s, "monitor")) {
    *out_mode = SJ_FPS_MODE_AUTO;
    return 1;
  }
  if (sj_ascii_strieq(s, "uncapped") || sj_ascii_strieq(s, "unlimited") ||
      sj_ascii_strieq(s, "max")) {
    *out_mode = SJ_FPS_MODE_UNCAPPED;
    return 1;
  }
  if (sj_ascii_strieq(s, "default") || sj_ascii_strieq(s, "stock") ||
      sj_ascii_strieq(s, "off")) {
    *out_mode = SJ_FPS_MODE_STOCK;
    return 1;
  }

  if (*s == '-' || *s == '+') {
    neg = (*s == '-');
    s++;
  }
  while (*s >= '0' && *s <= '9') {
    uint32_t d = (uint32_t)(*s - '0');
    has_digit = 1;
    if (acc <= 10000U)
      acc = acc * 10U + d;
    s++;
  }
  if (!has_digit)
    return 0;
  while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n')
    s++;
  if (*s != '\0')
    return 0;

  if (neg) {
    if (acc == 0U) {
      *out_mode = SJ_FPS_MODE_UNCAPPED;
      return 1;
    }
    if (acc == 1U) {
      *out_mode = SJ_FPS_MODE_AUTO;
      return 1;
    }
    return 0;
  }
  if (acc == 0U) {
    *out_mode = SJ_FPS_MODE_UNCAPPED;
    return 1;
  }
  if (acc < (uint32_t)SJ_FPS_MIN_EXPLICIT)
    return 0;
  if (acc > (uint32_t)SJ_FPS_MAX_EXPLICIT)
    acc = (uint32_t)SJ_FPS_MAX_EXPLICIT;
  *out_mode = (int)acc;
  return 1;
}

/* Validate a floating-point Lua number for target FPS before narrowing to int:
   rejects NaN, +/-Inf, non-integral fractions, <-1, and 1..29; preserves -1 and
   0; clamps finite integral values > 1000 cleanly to 1000. */
static inline int sj_fps_parse_number(double d, int *out_mode)
{
  if (!out_mode || !isfinite(d) || floor(d) != d)
    return 0;
  if (d == -1.0) {
    *out_mode = SJ_FPS_MODE_AUTO;
    return 1;
  }
  if (d == 0.0) {
    *out_mode = SJ_FPS_MODE_UNCAPPED;
    return 1;
  }
  if (d < (double)SJ_FPS_MIN_EXPLICIT)
    return 0;
  if (d > (double)SJ_FPS_MAX_EXPLICIT) {
    *out_mode = SJ_FPS_MAX_EXPLICIT;
    return 1;
  }
  *out_mode = (int)d;
  return 1;
}

static inline int sj_fps_normalize_int_mode(int v, int *out_mode)
{
  if (!out_mode)
    return 0;
  if (v == SJ_FPS_MODE_AUTO || v == SJ_FPS_MODE_UNCAPPED) {
    *out_mode = v;
    return 1;
  }
  if (v < SJ_FPS_MIN_EXPLICIT)
    return 0;
  if (v > SJ_FPS_MAX_EXPLICIT)
    v = SJ_FPS_MAX_EXPLICIT;
  *out_mode = v;
  return 1;
}

static inline int sj_tween_parse_mode(const char *s, int *out_mode)
{
  if (!s || !out_mode)
    return 0;
  while (*s == ' ' || *s == '\t')
    s++;
  if (sj_ascii_strieq(s, "0") || sj_ascii_strieq(s, "off") ||
      sj_ascii_strieq(s, "false") || sj_ascii_strieq(s, "no")) {
    *out_mode = SJ_TWEEN_MODE_OFF;
    return 1;
  }
  if (sj_ascii_strieq(s, "1") || sj_ascii_strieq(s, "on") ||
      sj_ascii_strieq(s, "true") || sj_ascii_strieq(s, "yes")) {
    *out_mode = SJ_TWEEN_MODE_ON;
    return 1;
  }
  if (sj_ascii_strieq(s, "2") || sj_ascii_strieq(s, "auto") ||
      sj_ascii_strieq(s, "default")) {
    *out_mode = SJ_TWEEN_MODE_AUTO;
    return 1;
  }
  return 0;
}

static inline int sj_tween_parse_number(double d, int *out_mode)
{
  if (!out_mode || !isfinite(d) || floor(d) != d)
    return 0;
  if (d == 0.0) {
    *out_mode = SJ_TWEEN_MODE_OFF;
    return 1;
  }
  if (d == 1.0) {
    *out_mode = SJ_TWEEN_MODE_ON;
    return 1;
  }
  if (d == 2.0) {
    *out_mode = SJ_TWEEN_MODE_AUTO;
    return 1;
  }
  return 0;
}

/* Compute target cGame::mTargetFrameInterval, EGL swap interval, and effective
   FPS for budget scaling.
   Returns 1 when StarveJIT actively overrides [cGame + 0x1d0], or 0 when stock
   engine frame pacing (60 FPS or Netbook 30 FPS) should remain in control. */
static inline int sj_fps_compute_pacing(int mode, int monitor_hz,
                                        int is_netbook, int is_minimized,
                                        float *out_interval_sec,
                                        int *out_swap_interval,
                                        float *out_effective_fps)
{
  float interval = 1.0f / 60.0f;
  /* Minimize affects the software cap only. Keep the foreground VSync
     policy so a temporary throttle cannot force a swap-chain reset. */
  int swap_iv = is_netbook || mode == SJ_FPS_MODE_STOCK || mode == SJ_FPS_MODE_AUTO;
  float eff_fps = 60.0f;
  int active = 0;

  if (is_netbook) {
    /* Respect Klei's explicit Netbook Mode (30 FPS + Sleep(1) limiter). */
    interval = 1.0f / 30.0f;
    eff_fps = 30.0f;
    active = 0;
  } else if (is_minimized) {
    /* Background power-save throttle while minimized to taskbar. */
    interval = 1.0f / 30.0f;
    eff_fps = 30.0f;
    active = 1;
  } else if (mode == SJ_FPS_MODE_STOCK) {
    interval = 1.0f / 60.0f;
    eff_fps = 60.0f;
    active = 0;
  } else if (mode == SJ_FPS_MODE_AUTO) {
    int hz = (monitor_hz >= 30 && monitor_hz <= SJ_FPS_MAX_EXPLICIT) ? monitor_hz : 60;
    /* Set software limiter slightly shorter than 1/hz so hardware VBlank paces
       cleanly without QPC double-limiter beat stutter, while preventing runaway
       GPU spin if the GPU driver externally forces VSync OFF. */
    interval = 1.0f / ((float)hz + 6.0f);
    eff_fps = (float)hz;
    active = 1;
  } else if (mode == SJ_FPS_MODE_UNCAPPED) {
    /* 1,000 FPS ceiling prevents float32 dt -> 0 underflow in camera/physics. */
    interval = 1.0f / 1000.0f;
    eff_fps = 240.0f;
    active = 1;
  } else {
    int fps = mode;
    if (fps < SJ_FPS_MIN_EXPLICIT) fps = 60;
    if (fps > SJ_FPS_MAX_EXPLICIT) fps = SJ_FPS_MAX_EXPLICIT;
    interval = 1.0f / (float)fps;
    eff_fps = (float)fps;
    active = 1;
  }

  if (out_interval_sec)  *out_interval_sec = interval;
  if (out_swap_interval) *out_swap_interval = swap_iv;
  if (out_effective_fps) *out_effective_fps = eff_fps;
  return active;
}

static inline double sj_fps_scaled_net_budget_ms(double base_budget_ms,
                                                 float effective_fps)
{
  double scaled;
  if (base_budget_ms <= 0.0 || effective_fps <= 60.5f)
    return base_budget_ms;
  scaled = base_budget_ms * (60.0 / (double)effective_fps);
  if (base_budget_ms >= 1.5 && scaled < 1.5)
    scaled = 1.5;
  return scaled;
}

static inline float sj_fps_gc_budget_scale(float effective_fps)
{
  float scale;
  if (effective_fps <= 60.5f)
    return 1.0f;
  scale = 60.0f / effective_fps;
  if (scale < 0.25f)
    scale = 0.25f;
  if (scale > 1.0f)
    scale = 1.0f;
  return scale;
}

static inline int sj_tween_is_active_for_mode(int tween_mode, float effective_fps)
{
  if (tween_mode == SJ_TWEEN_MODE_OFF)
    return 0;
  if (tween_mode == SJ_TWEEN_MODE_ON)
    return 1;
  return (effective_fps > 60.5f) ? 1 : 0;
}

/* =========================================================================
** Phase 2: IEEE-754 FP16 <-> FP32 & 2D Polar Basis Affine Tweening Kernels
** ========================================================================= */

#define SJ_TWEEN_MAX_ELEMENTS     512U
#define SJ_TWEEN_ELEMENT_STRIDE   48U
#define SJ_TWEEN_FRAME_STRIDE     40U
#define SJ_TWEEN_MAX_JUMP_UNITS   180.0f
#define SJ_TWEEN_CLOCK_SETS       4096U
#define SJ_TWEEN_CLOCK_WAYS       2U

/* Klei cAnimElement layout (0x30 = 48 bytes; verified in DrawAnimFrame & MeshMatrix):
   +0x00: cHashedString layer  (uint32_t hash @ +0x00)
   +0x10: cHashedString symbol (uint32_t hash @ +0x10)
   +0x20: uint32_t frame_num
   +0x24: uint16_t affine_fp16[6] (m00, m10, m01, m11, tx, ty) */
#ifdef SJ_WCREND_WIN_OFF_AELEM_LAYER_HASH
#define SJ_ANIM_ELEM_OFF_LAYER_HASH     SJ_WCREND_WIN_OFF_AELEM_LAYER_HASH
#define SJ_ANIM_ELEM_OFF_SYMBOL_HASH    SJ_WCREND_WIN_OFF_AELEM_SYMBOL_HASH
#define SJ_ANIM_ELEM_OFF_FRAME_NUM      SJ_WCREND_WIN_OFF_AELEM_FRAME_NUM
#define SJ_ANIM_ELEM_OFF_AFFINE_FP16    SJ_WCREND_WIN_OFF_AELEM_AFFINE_FP16
#else
#define SJ_ANIM_ELEM_OFF_LAYER_HASH     0x00u
#define SJ_ANIM_ELEM_OFF_SYMBOL_HASH    0x10u
#define SJ_ANIM_ELEM_OFF_FRAME_NUM      0x20u
#define SJ_ANIM_ELEM_OFF_AFFINE_FP16    0x24u
#endif
#define SJ_ANIM_FLOAT_FX_SYM_HASH       0x64c0fbafu

#define SJ_FP16_EXP_BIAS_SHIFTED        0x1c000U
#define SJ_FP32_TO_FP16_ROUND_BIAS      0x00000fffU

/* Matches DST's 0x140040d20 half-float unpacker (zero-flushes subnormals when
   exponent bits 0x7c00 == 0, and maps 0x7c00 exponent cleanly). */
static inline float sj_fp16_to_fp32(uint16_t h)
{
  uint32_t sign = ((uint32_t)h & 0x8000U) << 16;
  uint32_t exp  = (uint32_t)h & 0x7c00U;
  uint32_t bits;
  float out;

  if (exp == 0U) {
    bits = sign;
  } else if (exp == 0x7c00U) {
    /* Preserve +/-0 fallback rather than propagating NaN/Inf into matrices. */
    bits = sign;
  } else {
    bits = sign | (((uint32_t)h & 0x7fffU) + SJ_FP16_EXP_BIAS_SHIFTED) << 13;
  }
  memcpy(&out, &bits, sizeof(out));
  return out;
}

static inline uint16_t sj_fp32_to_fp16(float f)
{
  uint32_t x, sign, exp, mant;
  int32_t new_exp;

  memcpy(&x, &f, sizeof(x));
  sign = (x >> 16) & 0x8000U;
  exp  = (x >> 23) & 0xffU;
  mant = x & 0x7fffffU;

  if (exp == 0xffU)
    return (uint16_t)sign; /* Clamp NaN/Inf safely to signed zero */

  new_exp = (int32_t)exp - 127 + 15;
  if (new_exp <= 0)
    return (uint16_t)sign; /* Flush underflow/subnormals to zero (matches Klei) */
  if (new_exp >= 31)
    return (uint16_t)(sign | 0x7bffU); /* Clamp overflow to max finite FP16 */

  /* Round to nearest even */
  mant = mant + SJ_FP32_TO_FP16_ROUND_BIAS + ((mant >> 13) & 1U);
  if (mant & 0x00800000U) {
    mant = 0U;
    new_exp++;
    if (new_exp >= 31)
      return (uint16_t)(sign | 0x7bffU);
  }
  return (uint16_t)(sign | ((uint32_t)new_exp << 10) | (mant >> 13));
}

static inline void sj_anim_element_decode_affine(const uint8_t *el, float out[6])
{
  const uint16_t *h = (const uint16_t *)(el + SJ_ANIM_ELEM_OFF_AFFINE_FP16);
  out[0] = sj_fp16_to_fp32(h[0]); /* m00 (col 0 x) */
  out[1] = sj_fp16_to_fp32(h[1]); /* m10 (col 0 y) */
  out[2] = sj_fp16_to_fp32(h[2]); /* m01 (col 1 x) */
  out[3] = sj_fp16_to_fp32(h[3]); /* m11 (col 1 y) */
  out[4] = sj_fp16_to_fp32(h[4]); /* tx */
  out[5] = sj_fp16_to_fp32(h[5]); /* ty */
}

static inline void sj_anim_element_encode_affine(uint8_t *el, const float in[6])
{
  uint16_t *h = (uint16_t *)(el + SJ_ANIM_ELEM_OFF_AFFINE_FP16);
  h[0] = sj_fp32_to_fp16(in[0]);
  h[1] = sj_fp32_to_fp16(in[1]);
  h[2] = sj_fp32_to_fp16(in[2]);
  h[3] = sj_fp32_to_fp16(in[3]);
  h[4] = sj_fp32_to_fp16(in[4]);
  h[5] = sj_fp32_to_fp16(in[5]);
}

/* Artifact-free 2D polar basis affine interpolation:
   a[0..1] = X basis vector u = (m00, m10)
   a[2..3] = Y basis vector v = (m01, m11)
   a[4..5] = translation (tx, ty)
   - Preserves limb/weapon lengths across fast rotational swings (zero chord
     shrinkage), supports squash/stretch, shear, and mirrored (det < 0) bones.
   - Snaps cleanly on mirror sign-flips (det0 * det1 <= 0) or >180-unit cuts.
   - Joint-Socket Rule when `same_sym_frame == 0` (sprite pose swap, e.g.
     hand-2 -> hand-5): always interpolates socket translation (tx, ty) so
     hands/heads stay attached to moving wrists/necks, while preserving M0 if
     the swapped sprite's baked atlas angle differs by > ~30 degrees. */
static inline void sj_tween_interp_affine2d(float out[6],
                                            const float a0[6],
                                            const float a1[6],
                                            float alpha,
                                            int same_sym_frame)
{
  float dx, dy, dist2;
  float det0, det1;
  float lu0, lu1, lv0, lv1;
  float cos_u, cos_v, min_cos, min_ratio, max_ratio, ru, rv;

  if (alpha <= 1e-4f) {
    memcpy(out, a0, 6 * sizeof(float));
    return;
  }
  if (alpha >= 0.9999f && same_sym_frame) {
    memcpy(out, a1, 6 * sizeof(float));
    return;
  }

  dx = a1[4] - a0[4];
  dy = a1[5] - a0[5];
  dist2 = dx * dx + dy * dy;
  if (!(dist2 <= (SJ_TWEEN_MAX_JUMP_UNITS * SJ_TWEEN_MAX_JUMP_UNITS))) {
    /* Non-contiguous cut / teleport or NaN: hold authored frame cleanly. */
    memcpy(out, a0, 6 * sizeof(float));
    return;
  }

  det0 = a0[0] * a0[3] - a0[1] * a0[2];
  det1 = a1[0] * a1[3] - a1[1] * a1[2];
  if (!(det0 * det1 > 1e-6f)) {
    /* Mirror flip (det sign inversion) or degenerate zero-scale bone. */
    if (!same_sym_frame && (det0 != 0.0f || det1 != 0.0f)) {
      /* Swapped sprite frame is mirrored in atlas: keep M0, tween socket pos. */
      out[0] = a0[0]; out[1] = a0[1];
      out[2] = a0[2]; out[3] = a0[3];
      out[4] = a0[4] + alpha * dx;
      out[5] = a0[5] + alpha * dy;
      return;
    }
    memcpy(out, a0, 6 * sizeof(float));
    return;
  }

  lu0 = sqrtf(a0[0] * a0[0] + a0[1] * a0[1]);
  lu1 = sqrtf(a1[0] * a1[0] + a1[1] * a1[1]);
  lv0 = sqrtf(a0[2] * a0[2] + a0[3] * a0[3]);
  lv1 = sqrtf(a1[2] * a1[2] + a1[3] * a1[3]);
  if (lu0 < 1e-4f || lu1 < 1e-4f || lv0 < 1e-4f || lv1 < 1e-4f) {
    memcpy(out, a0, 6 * sizeof(float));
    return;
  }

  cos_u = (a0[0] * a1[0] + a0[1] * a1[1]) / (lu0 * lu1);
  cos_v = (a0[2] * a1[2] + a0[3] * a1[3]) / (lv0 * lv1);
  ru = lu1 / lu0;
  rv = lv1 / lv0;

  if (same_sym_frame) {
    min_cos   = 0.258819f; /* cos(75 deg) */
    min_ratio = 0.35f;
    max_ratio = 2.85f;
  } else {
    min_cos   = 0.866025f; /* cos(30 deg) */
    min_ratio = 0.70f;
    max_ratio = 1.42f;
  }

  out[4] = a0[4] + alpha * dx;
  out[5] = a0[5] + alpha * dy;

  if (cos_u < min_cos || cos_v < min_cos ||
      ru < min_ratio || ru > max_ratio ||
      rv < min_ratio || rv > max_ratio) {
    if (!same_sym_frame) {
      /* Swapped sprite has a different baked orientation: keep M0, tween pos. */
      out[0] = a0[0]; out[1] = a0[1];
      out[2] = a0[2]; out[3] = a0[3];
    } else {
      /* Hard >75-deg 1-frame snap: hold whole element until next keyframe. */
      out[0] = a0[0]; out[1] = a0[1];
      out[2] = a0[2]; out[3] = a0[3];
      out[4] = a0[4]; out[5] = a0[5];
    }
    return;
  }

  /* Polar chord interpolation + exact interpolated basis length restoration. */
  {
    float ux = a0[0] + alpha * (a1[0] - a0[0]);
    float uy = a0[1] + alpha * (a1[1] - a0[1]);
    float vx = a0[2] + alpha * (a1[2] - a0[2]);
    float vy = a0[3] + alpha * (a1[3] - a0[3]);
    float ul = sqrtf(ux * ux + uy * uy);
    float vl = sqrtf(vx * vx + vy * vy);
    float su = (ul > 1e-6f) ? ((lu0 + alpha * (lu1 - lu0)) / ul) : 1.0f;
    float sv = (vl > 1e-6f) ? ((lv0 + alpha * (lv1 - lv0)) / vl) : 1.0f;
    out[0] = ux * su;
    out[1] = uy * su;
    out[2] = vx * sv;
    out[3] = vy * sv;
  }
}

static inline uint32_t sj_tween_hash_u32(uint32_t x)
{
  x ^= x >> 16;
  x *= 0x7feb352dU;
  x ^= x >> 15;
  x *= 0x846ca68bU;
  x ^= x >> 16;
  return x;
}

/* Match and interpolate all elements of `els0` (count `n0`) toward `els1`
   (count `n1`) per (symbol_hash, layer_hash) group using stack-only 128-bucket
   FIFO hash chains (expected O(n0 + n1) across distinct symbol/layer hashes):
     - Unique (sym, lay) group (cnt0 == 1 && cnt1 == 1): pair directly, using
       same_sym_frame = (frm0 == frm1).
     - Equal-cardinality duplicate (sym, lay) group (cnt0 == cnt1 > 1):
       * If the symbol_frame_num multisets match 1-to-1, match exact
         (sym, lay, frm) in FIFO draw order (same_sym_frame = 1).
       * Otherwise (e.g. pond ripples in marsh_tile, flames in fire_over,
         fireflies where per-element frm advances by +1 each frame), NEVER let
         exact-frm matching steal elements across different sprites; pair the
         whole group in FIFO draw order with same_sym_frame = (frm0 == frm1).
     - Unequal-cardinality group (cnt0 != cnt1): retire the entire group static
       (hold authored els0) so spawns/despawns never cross-match neighbors. */
static inline void sj_tween_interpolate_elements(float (*out_affine)[6],
                                                 const uint8_t *els0, uint32_t n0,
                                                 const uint8_t *els1, uint32_t n1,
                                                 float alpha)
{
  enum { BKT_MASK = 127, BKT_COUNT = 128 };
  uint16_t head0_sl[BKT_COUNT];
  uint16_t tail0_sl[BKT_COUNT];
  uint16_t next0_sl[SJ_TWEEN_MAX_ELEMENTS];
  uint16_t head1_sl[BKT_COUNT];
  uint16_t tail1_sl[BKT_COUNT];
  uint16_t next1_sl[SJ_TWEEN_MAX_ELEMENTS];
  uint8_t  done0[SJ_TWEEN_MAX_ELEMENTS];
  uint8_t  used1[SJ_TWEEN_MAX_ELEMENTS];
  uint32_t i;

  if (!out_affine || !els0 || n0 == 0 || n0 > SJ_TWEEN_MAX_ELEMENTS)
    return;

  if (!els1 || n1 == 0 || alpha <= 1e-4f) {
    for (i = 0; i < n0; i++)
      sj_anim_element_decode_affine(els0 + (size_t)i * SJ_TWEEN_ELEMENT_STRIDE,
                                    out_affine[i]);
    return;
  }
  if (n1 > SJ_TWEEN_MAX_ELEMENTS)
    n1 = SJ_TWEEN_MAX_ELEMENTS;

  memset(head0_sl, 0xff, sizeof(head0_sl));
  memset(head1_sl, 0xff, sizeof(head1_sl));
  memset(done0, 0, n0);
  memset(used1, 0, n1);

  /* Build FIFO chains over els0 and els1 keyed by (sym, lay). */
  for (i = 0; i < n0; i++) {
    const uint8_t *e0 = els0 + (size_t)i * SJ_TWEEN_ELEMENT_STRIDE;
    uint32_t lay = *(const uint32_t *)(e0 + SJ_ANIM_ELEM_OFF_LAYER_HASH);
    uint32_t sym = *(const uint32_t *)(e0 + SJ_ANIM_ELEM_OFF_SYMBOL_HASH);
    uint32_t b_sl = sj_tween_hash_u32(sym ^ (lay * 0x9e3779b1U)) & BKT_MASK;
    next0_sl[i] = 0xffffU;
    if (head0_sl[b_sl] == 0xffffU)
      head0_sl[b_sl] = (uint16_t)i;
    else
      next0_sl[tail0_sl[b_sl]] = (uint16_t)i;
    tail0_sl[b_sl] = (uint16_t)i;
  }

  for (i = 0; i < n1; i++) {
    const uint8_t *e1 = els1 + (size_t)i * SJ_TWEEN_ELEMENT_STRIDE;
    uint32_t lay = *(const uint32_t *)(e1 + SJ_ANIM_ELEM_OFF_LAYER_HASH);
    uint32_t sym = *(const uint32_t *)(e1 + SJ_ANIM_ELEM_OFF_SYMBOL_HASH);
    uint32_t b_sl = sj_tween_hash_u32(sym ^ (lay * 0x9e3779b1U)) & BKT_MASK;
    next1_sl[i] = 0xffffU;
    if (head1_sl[b_sl] == 0xffffU)
      head1_sl[b_sl] = (uint16_t)i;
    else
      next1_sl[tail1_sl[b_sl]] = (uint16_t)i;
    tail1_sl[b_sl] = (uint16_t)i;
  }

  for (i = 0; i < n0; i++) {
    const uint8_t *e0;
    uint32_t lay, sym, b_sl;
    uint32_t cnt0 = 0, cnt1 = 0;
    uint16_t c0, c1;

    if (done0[i])
      continue;

    e0   = els0 + (size_t)i * SJ_TWEEN_ELEMENT_STRIDE;
    lay  = *(const uint32_t *)(e0 + SJ_ANIM_ELEM_OFF_LAYER_HASH);
    sym  = *(const uint32_t *)(e0 + SJ_ANIM_ELEM_OFF_SYMBOL_HASH);
    b_sl = sj_tween_hash_u32(sym ^ (lay * 0x9e3779b1U)) & BKT_MASK;

    for (c0 = (uint16_t)i; c0 != 0xffffU; c0 = next0_sl[c0]) {
      const uint8_t *ek = els0 + (size_t)c0 * SJ_TWEEN_ELEMENT_STRIDE;
      if (*(const uint32_t *)(ek + SJ_ANIM_ELEM_OFF_SYMBOL_HASH) == sym &&
          *(const uint32_t *)(ek + SJ_ANIM_ELEM_OFF_LAYER_HASH) == lay)
        cnt0++;
    }
    for (c1 = head1_sl[b_sl]; c1 != 0xffffU; c1 = next1_sl[c1]) {
      const uint8_t *ek = els1 + (size_t)c1 * SJ_TWEEN_ELEMENT_STRIDE;
      if (*(const uint32_t *)(ek + SJ_ANIM_ELEM_OFF_SYMBOL_HASH) == sym &&
          *(const uint32_t *)(ek + SJ_ANIM_ELEM_OFF_LAYER_HASH) == lay)
        cnt1++;
    }

    if (cnt0 != cnt1 || cnt0 == 0) {
      /* Unequal cardinality: hold entire (sym, lay) group static. */
      for (c0 = (uint16_t)i; c0 != 0xffffU; c0 = next0_sl[c0]) {
        const uint8_t *ek = els0 + (size_t)c0 * SJ_TWEEN_ELEMENT_STRIDE;
        if (*(const uint32_t *)(ek + SJ_ANIM_ELEM_OFF_SYMBOL_HASH) == sym &&
            *(const uint32_t *)(ek + SJ_ANIM_ELEM_OFF_LAYER_HASH) == lay) {
          done0[c0] = 1;
          sj_anim_element_decode_affine(ek, out_affine[c0]);
        }
      }
      continue;
    }

    if (cnt0 > 1U) {
      /* Check if symbol_frame_num multisets match 1-to-1 within this group. */
      uint32_t exact_matches = 0;
      uint16_t saved_used1[SJ_TWEEN_MAX_ELEMENTS];
      uint32_t saved_count = 0;

      for (c0 = (uint16_t)i; c0 != 0xffffU; c0 = next0_sl[c0]) {
        const uint8_t *ek0 = els0 + (size_t)c0 * SJ_TWEEN_ELEMENT_STRIDE;
        uint32_t frm0;
        if (*(const uint32_t *)(ek0 + SJ_ANIM_ELEM_OFF_SYMBOL_HASH) != sym ||
            *(const uint32_t *)(ek0 + SJ_ANIM_ELEM_OFF_LAYER_HASH) != lay)
          continue;
        frm0 = *(const uint32_t *)(ek0 + SJ_ANIM_ELEM_OFF_FRAME_NUM);
        for (c1 = head1_sl[b_sl]; c1 != 0xffffU; c1 = next1_sl[c1]) {
          if (!used1[c1]) {
            const uint8_t *ek1 = els1 + (size_t)c1 * SJ_TWEEN_ELEMENT_STRIDE;
            if (*(const uint32_t *)(ek1 + SJ_ANIM_ELEM_OFF_SYMBOL_HASH) == sym &&
                *(const uint32_t *)(ek1 + SJ_ANIM_ELEM_OFF_LAYER_HASH) == lay &&
                *(const uint32_t *)(ek1 + SJ_ANIM_ELEM_OFF_FRAME_NUM) == frm0) {
              used1[c1] = 1;
              saved_used1[saved_count++] = c1;
              exact_matches++;
              break;
            }
          }
        }
      }

      /* Release temporary flags so either exact or draw-order commit can run. */
      for (c1 = 0; c1 < saved_count; c1++)
        used1[saved_used1[c1]] = 0;

      if (exact_matches == cnt0) {
        /* 1-to-1 frm multiset match: commit exact (sym, lay, frm) FIFO pairing. */
        for (c0 = (uint16_t)i; c0 != 0xffffU; c0 = next0_sl[c0]) {
          const uint8_t *ek0 = els0 + (size_t)c0 * SJ_TWEEN_ELEMENT_STRIDE;
          uint32_t frm0;
          if (*(const uint32_t *)(ek0 + SJ_ANIM_ELEM_OFF_SYMBOL_HASH) != sym ||
              *(const uint32_t *)(ek0 + SJ_ANIM_ELEM_OFF_LAYER_HASH) != lay)
            continue;
          frm0 = *(const uint32_t *)(ek0 + SJ_ANIM_ELEM_OFF_FRAME_NUM);
          for (c1 = head1_sl[b_sl]; c1 != 0xffffU; c1 = next1_sl[c1]) {
            if (!used1[c1]) {
              const uint8_t *ek1 = els1 + (size_t)c1 * SJ_TWEEN_ELEMENT_STRIDE;
              if (*(const uint32_t *)(ek1 + SJ_ANIM_ELEM_OFF_SYMBOL_HASH) == sym &&
                  *(const uint32_t *)(ek1 + SJ_ANIM_ELEM_OFF_LAYER_HASH) == lay &&
                  *(const uint32_t *)(ek1 + SJ_ANIM_ELEM_OFF_FRAME_NUM) == frm0) {
                float a0[6], a1[6];
                used1[c1] = 1;
                done0[c0] = 1;
                sj_anim_element_decode_affine(ek0, a0);
                sj_anim_element_decode_affine(ek1, a1);
                sj_tween_interp_affine2d(out_affine[c0], a0, a1, alpha, 1);
                break;
              }
            }
          }
        }
        continue;
      }
    }

    /* Unique group (cnt0 == cnt1 == 1) or duplicate group with changing frm
       multisets (marsh_tile ripples, fire_over flames, fireflies): pair whole
       group in FIFO draw order without cross-matching identical frm values. */
    c1 = head1_sl[b_sl];
    for (c0 = (uint16_t)i; c0 != 0xffffU; c0 = next0_sl[c0]) {
      const uint8_t *ek0 = els0 + (size_t)c0 * SJ_TWEEN_ELEMENT_STRIDE;
      if (*(const uint32_t *)(ek0 + SJ_ANIM_ELEM_OFF_SYMBOL_HASH) != sym ||
          *(const uint32_t *)(ek0 + SJ_ANIM_ELEM_OFF_LAYER_HASH) != lay)
        continue;
      while (c1 != 0xffffU) {
        const uint8_t *ek1 = els1 + (size_t)c1 * SJ_TWEEN_ELEMENT_STRIDE;
        if (*(const uint32_t *)(ek1 + SJ_ANIM_ELEM_OFF_SYMBOL_HASH) == sym &&
            *(const uint32_t *)(ek1 + SJ_ANIM_ELEM_OFF_LAYER_HASH) == lay)
          break;
        c1 = next1_sl[c1];
      }
      if (c1 != 0xffffU) {
        float a0[6], a1[6];
        const uint8_t *ek1 = els1 + (size_t)c1 * SJ_TWEEN_ELEMENT_STRIDE;
        int same_frm = (*(const uint32_t *)(ek0 + SJ_ANIM_ELEM_OFF_FRAME_NUM) ==
                        *(const uint32_t *)(ek1 + SJ_ANIM_ELEM_OFF_FRAME_NUM));
        used1[c1] = 1;
        done0[c0] = 1;
        c1 = next1_sl[c1];
        sj_anim_element_decode_affine(ek0, a0);
        sj_anim_element_decode_affine(ek1, a1);
        sj_tween_interp_affine2d(out_affine[c0], a0, a1, alpha, same_frm);
      }
    }
  }
}

/* =========================================================================
** Phase 2: Render-Thread Per-Drawable Sub-Frame Phase Tracker
** ========================================================================= */

typedef struct SjTweenPlayback {
  float rate;
  int pending_pose; /* A pause reached the renderer before its pose packet. */
} SjTweenPlayback;

typedef struct SjTweenClockEntry {
  uintptr_t key;
  uintptr_t anim_def;
  float     last_raw;
  float     since_step;
  float     cached_alpha;
  uint32_t  last_frame_id;
  uint16_t  play_mode;
  uint16_t  advancing;
  uint32_t  last_curr_idx;
} SjTweenClockEntry;

typedef struct SjTweenClockTable {
  SjTweenClockEntry sets[SJ_TWEEN_CLOCK_SETS][SJ_TWEEN_CLOCK_WAYS];
} SjTweenClockTable;

static inline uint32_t sj_tween_key_set(uintptr_t key)
{
  uint64_t x = (uint64_t)key;
  x ^= x >> 33;
  x *= 0xff51afd7ed558ccdULL;
  x ^= x >> 33;
  return (uint32_t)x & (SJ_TWEEN_CLOCK_SETS - 1U);
}

static inline uint64_t sj_tween_child_signature(uintptr_t child_anim_def,
                                                uintptr_t child_build,
                                                uint16_t frame_range_u16,
                                                const float *off3)
{
  uint64_t h = ((uint64_t)child_anim_def >> 3)
             ^ (((uint64_t)child_build >> 3) * 0x9e3779b97f4a7c15ULL)
             ^ ((uint64_t)frame_range_u16 * 0xbf58476d1ce4e5b9ULL);
  if (off3) {
    /* Quantize attachment offset to 0.25-unit grid so distinct attachment
       points never alias while tiny FP jitter stays stable. */
    float ox = (off3[0] >= -32768.0f && off3[0] <= 32768.0f) ? off3[0] : 0.0f;
    float oy = (off3[1] >= -32768.0f && off3[1] <= 32768.0f) ? off3[1] : 0.0f;
    float oz = (off3[2] >= -32768.0f && off3[2] <= 32768.0f) ? off3[2] : 0.0f;
    uint32_t qx = (uint32_t)(int32_t)(ox >= 0.0f ? (ox * 4.0f + 0.5f) : (ox * 4.0f - 0.5f));
    uint32_t qy = (uint32_t)(int32_t)(oy >= 0.0f ? (oy * 4.0f + 0.5f) : (oy * 4.0f - 0.5f));
    uint32_t qz = (uint32_t)(int32_t)(oz >= 0.0f ? (oz * 4.0f + 0.5f) : (oz * 4.0f - 0.5f));
    uint64_t ohash = ((uint64_t)(qx & 0xfffffU))
                   | ((uint64_t)(qy & 0xfffffU) << 20)
                   | ((uint64_t)(qz & 0xfffffU) << 40);
    h ^= ohash * 0x94d049bb133111ebULL;
  }
  h ^= h >> 30;
  h *= 0xbf58476d1ce4e5b9ULL;
  h ^= h >> 27;
  return h ? h : 1ULL;
}

static inline uintptr_t sj_tween_child_key(uintptr_t parent_key,
                                           uint32_t same_sig_ordinal,
                                           uint64_t child_sig)
{
  uint64_t h = (uint64_t)parent_key
             ^ ((uint64_t)(same_sig_ordinal + 1U) * 0x9e3779b97f4a7c15ULL)
             ^ child_sig;
  h ^= h >> 30;
  h *= 0x94d049bb133111ebULL;
  h ^= h >> 31;
  return (uintptr_t)(h ? h : 1ULL);
}

/* Compute (next_frame_idx, alpha in [0, 1)) for a drawable on `render_frame_id`.
   Returns 1 when sub-frame interpolation is active (`alpha > 1e-3f` and
   `next_frame_idx != curr_frame_idx`), or 0 when static / discrete. */
static inline int sj_tween_clock_step(SjTweenClockTable *tbl,
                                      uintptr_t key,
                                      uintptr_t anim_def,
                                      uint32_t num_frames,
                                      float anim_fps,
                                      uint32_t play_mode,
                                      float raw_time,
                                      uint32_t curr_frame_idx,
                                      uint32_t render_frame_id,
                                      float render_dt,
                                      SjTweenPlayback playback,
                                      uint32_t *out_next_idx,
                                      float *out_alpha)
{
  uint32_t set_idx;
  SjTweenClockEntry *way0, *way1, *e = NULL;
  uint32_t next_idx = curr_frame_idx;
  float alpha = 0.0f;

  if (out_next_idx) *out_next_idx = curr_frame_idx;
  if (out_alpha)    *out_alpha = 0.0f;

  if (!tbl || key == 0 || anim_def == 0 || num_frames <= 1U ||
      curr_frame_idx >= num_frames || play_mode > 2U ||
      !(raw_time >= -0.001f && raw_time < 1e7f))
    return 0;

  /* Mode 2: AnimState:SetPercent(pct) — direct [0..1] fractional position. */
  if (play_mode == 2U) {
    float pct = raw_time;
    float pos;
    uint32_t idx0;
    if (!(pct >= 0.0f)) pct = 0.0f;
    if (pct > 1.0f) pct = 1.0f;
    pos = (float)(num_frames - 1U) * pct;
    idx0 = (uint32_t)pos;
    if (idx0 >= num_frames - 1U)
      return 0;
    if (idx0 != curr_frame_idx)
      return 0;
    next_idx = idx0 + 1U;
    alpha = pos - (float)idx0;
    if (alpha <= 1e-3f)
      return 0;
    if (alpha > 0.995f) alpha = 0.995f;
    if (out_next_idx) *out_next_idx = next_idx;
    if (out_alpha)    *out_alpha = alpha;
    return 1;
  }

  if (!(anim_fps > 0.1f && anim_fps <= 240.0f))
    return 0;

  if (play_mode == 1U) {
    next_idx = (curr_frame_idx + 1U) % num_frames;
  } else {
    if (curr_frame_idx + 1U >= num_frames)
      return 0; /* Final frame of non-looping animation: hold steady. */
    next_idx = curr_frame_idx + 1U;
  }

  set_idx = sj_tween_key_set(key);
  way0 = &tbl->sets[set_idx][0];
  way1 = &tbl->sets[set_idx][1];
  e = way0->key == key ? way0 : way1->key == key ? way1 : NULL;

  /* All passes of the same submitted pose use one result, even if simulation
     has since paused or changed speed. */
  if (e && e->last_frame_id == render_frame_id && e->anim_def == anim_def &&
      e->play_mode == play_mode) {
    alpha = e->cached_alpha;
  } else {
    float pos = raw_time * anim_fps;
    float fraction = pos - (float)(uint32_t)((raw_time + 0.001f) * anim_fps);
    int forward = 0;
    if (fraction < 1e-3f) fraction = 0.0f;

    if (!e) {
      /* Wait for movement before predicting a newly visible static prop. */
      e = way0->last_frame_id <= way1->last_frame_id ? way0 : way1;
      e->key = key;
      e->advancing = 0;
      e->since_step = 0;
    } else if (!(playback.rate > 0.f) || !isfinite(playback.rate)) {
      /* A queued copy of the old pose may still be in flight. Hold its
         last displayed blend, then use the first new pose exactly. */
      if (playback.pending_pose && e->anim_def == anim_def && e->play_mode == play_mode &&
          e->last_raw == raw_time && render_frame_id - e->last_frame_id == 1U)
        fraction = e->cached_alpha;
      e->advancing = 0;
      e->since_step = 0;
    } else if (e->anim_def != anim_def || e->play_mode != play_mode) {
      e->advancing = (uint32_t)(render_frame_id - e->last_frame_id) <= 2;
      e->since_step = 0;
    } else {
      uint32_t gap = render_frame_id - e->last_frame_id;
      float dt = render_dt > 0.0f ? (render_dt > .1f ? .1f : render_dt) : 0.0f;
      float delta = raw_time - e->last_raw;
      if (delta == 0.0f) {
        if (gap > 2) e->advancing = 0;
        if (e->advancing) {
          e->since_step += dt;
          forward = 1;
        }
      } else {
        /* DST retains one complete cycle when it reduces its looping clock.
           Both t=duration -> 0 and t=2*duration -> duration lose one cycle.
           Judge continuity using the elapsed animation time in either case. */
        float elapsed = e->since_step + (float)gap * dt;
        if (delta < 0.0f && play_mode == 1U)
          delta += (float)num_frames / anim_fps;
        /* Allow one 30 Hz simulation step even on a partial first tick.
           A longer draw gap can span several steps. Do not infer speed from
           the number of presentations that happened to observe a tick. */
        float budget = elapsed < 1.f/30.f ? 1.f/30.f : elapsed;
        float limit = budget * playback.rate * 1.5f;
        if (gap <= 2 && elapsed > .120f)
          limit = playback.rate * (1.5f/30.f);
        forward = delta > 0.f && delta <= limit &&
                  (gap <= 2 || (elapsed <= 2.f &&
                   (elapsed <= .120f || delta >= .20f * elapsed * playback.rate)));
        e->advancing = forward;
        e->since_step = 0;
      }
    }

    alpha = fraction;
    if (e->advancing) {
      float sub = e->since_step < 1.f/30.f ? e->since_step : 1.f/30.f;
      alpha += sub * playback.rate * anim_fps;
      /* A slightly late tick may still belong to the same slow-motion frame. */
      if (forward && curr_frame_idx == e->last_curr_idx && alpha < e->cached_alpha)
        alpha = e->cached_alpha;
    }
    if (alpha > .995f) alpha = .995f;
    e->anim_def = anim_def;
    e->play_mode = (uint16_t)play_mode;
    e->last_frame_id = render_frame_id;
    e->last_curr_idx = curr_frame_idx;
    e->last_raw = raw_time;
    e->cached_alpha = alpha;
  }

  if (alpha <= 1e-3f) return 0;
  if (out_next_idx) *out_next_idx = next_idx;
  if (out_alpha) *out_alpha = alpha;
  return 1;
}

/* =========================================================================
** Phase 3: 1%-Low Frame-Spike Kernels (JIT Budget, Sim Catch-Up & FMOD)
** ========================================================================= */

#define SJ_JIT_BUDGET_HIGH_FPS_US  750U  /* >= 180 FPS (<= 5.56 ms frame) */
#define SJ_JIT_BUDGET_MID_FPS_US   1200U /* >= 100 FPS (<= 10.0 ms frame) */
#define SJ_JIT_BUDGET_BASE_FPS_US  2000U /* <  100 FPS (e.g. 60 FPS) */
#define SJ_JIT_BUDGET_MAX_US       60000000U

/* Parse STARVEJIT_DST_JIT_FRAME_BUDGET_US environment override:
   - non-negative decimal integer in microseconds (0 = unlimited, >60s clamps)
   - "off" / "unlimited" / "disable" -> 0
   Returns 1 on valid override, 0 on empty/invalid string. */
static inline int sj_fps_parse_jit_budget_env(const char *s, uint32_t *out_us)
{
  uint64_t acc = 0;
  int has_digit = 0;

  if (!s || !out_us)
    return 0;
  while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n')
    s++;
  if (*s == '\0')
    return 0;
  if (sj_ascii_strieq(s, "off") || sj_ascii_strieq(s, "unlimited") ||
      sj_ascii_strieq(s, "disable") || sj_ascii_strieq(s, "disabled")) {
    *out_us = 0U;
    return 1;
  }
  if (*s == '+')
    s++;
  while (*s >= '0' && *s <= '9') {
    has_digit = 1;
    if (acc <= (uint64_t)SJ_JIT_BUDGET_MAX_US)
      acc = acc * 10ULL + (uint64_t)(*s - '0');
    s++;
  }
  if (!has_digit)
    return 0;
  while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n')
    s++;
  if (*s != '\0')
    return 0;
  if (acc > (uint64_t)SJ_JIT_BUDGET_MAX_US)
    acc = (uint64_t)SJ_JIT_BUDGET_MAX_US;
  *out_us = (uint32_t)acc;
  return 1;
}

/* Compute per-frame client JIT compile budget in microseconds:
   - During loading / worldgen (!in_gameplay): always 0 (unlimited for fastest
     boot & world load).
   - During active client gameplay (in_gameplay != 0):
     * explicit env override if provided; otherwise
     * effective_fps >= 180 -> 750 us
     * effective_fps >= 100 -> 1200 us
     * effective_fps <  100 -> 2000 us */
static inline uint32_t sj_fps_compute_jit_frame_budget_us(int in_gameplay,
                                                          float effective_fps,
                                                          int has_env_override,
                                                          uint32_t env_override_us)
{
  if (!in_gameplay)
    return 0U;
  if (has_env_override)
    return (env_override_us > SJ_JIT_BUDGET_MAX_US)
             ? SJ_JIT_BUDGET_MAX_US : env_override_us;
  if (effective_fps >= 180.0f)
    return SJ_JIT_BUDGET_HIGH_FPS_US;
  if (effective_fps >= 100.0f)
    return SJ_JIT_BUDGET_MID_FPS_US;
  return SJ_JIT_BUDGET_BASE_FPS_US;
}

/* cSimulation::Update 4-tick catch-up spiral smoother:
   Klei's cSimulation::Update clamps dt to 4/30s (133.33 ms) and drains up to
   4 full 30 Hz ticks back-to-back in ONE render frame, turning a single 40 ms
   hitch into a 120-160 ms freeze. At >= 60 FPS in active gameplay, pace
   catch-up to at most 1 30 Hz simulation tick per render frame while holding
   excess simulation time (<= 0.100s, preserving Klei's 133.33 ms ceiling and
   exact 30.0 Hz simulation time conservation across subsequent frames). */
#define SJ_SIM_CATCHUP_TICK_SEC       (1.0f / 30.0f)
#define SJ_SIM_CATCHUP_MAX_DT_SEC     (4.0f / 30.0f)
#define SJ_SIM_CATCHUP_HOLD_BASE_SEC  0.0340f
#define SJ_SIM_CATCHUP_MAX_EXCESS_SEC 0.1000f
#define SJ_SIM_CATCHUP_ONE_TICK_CEIL  0.0660f

typedef struct SjSimCatchupState {
  uintptr_t sim_key;
  float     carry_dt;
  int       was_in_gameplay;
} SjSimCatchupState;

typedef struct SjSimCatchupPlan {
  float dt_for_update;
  float held_fixed_acc;
  float held_static_acc;
  int   active;
} SjSimCatchupPlan;

static inline void sj_sim_catchup_reset(SjSimCatchupState *st)
{
  if (!st)
    return;
  st->sim_key = 0;
  st->carry_dt = 0.0f;
  st->was_in_gameplay = 0;
}

static inline SjSimCatchupPlan sj_sim_catchup_pace_begin(SjSimCatchupState *st,
                                                         uintptr_t sim_key,
                                                         float dt,
                                                         float *io_fixed_acc,
                                                         float *io_static_acc,
                                                         float time_scale,
                                                         int enabled,
                                                         int in_gameplay,
                                                         int is_paused_or_step,
                                                         int is_shutting_down,
                                                         float effective_fps)
{
  SjSimCatchupPlan plan;
  float fixed_acc, static_acc, eff_acc;
  float dt_clamped, dt_total, max_scaled, max_dt_frame;

  plan.dt_for_update = dt;
  plan.held_fixed_acc = 0.0f;
  plan.held_static_acc = 0.0f;
  plan.active = 0;

  if (!st || !io_fixed_acc || !io_static_acc)
    return plan;

  if (st->sim_key != sim_key) {
    st->sim_key = sim_key;
    st->carry_dt = 0.0f;
    st->was_in_gameplay = 0;
  }

  if (!enabled || !in_gameplay || is_shutting_down) {
    st->carry_dt = 0.0f;
    st->was_in_gameplay = in_gameplay ? 1 : 0;
    return plan;
  }

  /* Let the very first post-load frame pass straight through so Klei's native
     [g_netmgr + 0x1938] 1-tick post-load clamp discards the loading dt spike. */
  if (!st->was_in_gameplay) {
    st->was_in_gameplay = 1;
    st->carry_dt = 0.0f;
    return plan;
  }

  if (is_paused_or_step || !(dt >= 0.0f && dt < 60.0f)) {
    st->carry_dt = 0.0f;
    return plan;
  }

  /* Below 60 FPS (e.g. 30 FPS Netbook Mode or minimized) or fast-forward
     c_speedmult > 1x: flush any carried dt within Klei's 4-tick cap and let
     multi-tick stepping run natively. */
  if (effective_fps < 59.5f || !(time_scale > 0.05f && time_scale <= 1.05f)) {
    if (st->carry_dt > 0.0f) {
      float combined = dt + st->carry_dt;
      if (combined > SJ_SIM_CATCHUP_MAX_DT_SEC)
        combined = SJ_SIM_CATCHUP_MAX_DT_SEC;
      plan.dt_for_update = combined;
      st->carry_dt = 0.0f;
    }
    return plan;
  }

  fixed_acc  = *io_fixed_acc;
  static_acc = *io_static_acc;
  if (!(fixed_acc >= 0.0f && fixed_acc < 10.0f) ||
      !(static_acc >= 0.0f && static_acc < 10.0f)) {
    st->carry_dt = 0.0f;
    return plan;
  }

  plan.active = 1;

  /* 1. If [sim + 0x238] or [sim + 0x23c] already holds > 1 tick on entry,
        temporarily hold back excess (clamped to <= 0.100s) during Update. */
  if (fixed_acc > SJ_SIM_CATCHUP_HOLD_BASE_SEC) {
    float excess = fixed_acc - SJ_SIM_CATCHUP_HOLD_BASE_SEC;
    if (excess > SJ_SIM_CATCHUP_MAX_EXCESS_SEC)
      excess = SJ_SIM_CATCHUP_MAX_EXCESS_SEC;
    plan.held_fixed_acc = excess;
    fixed_acc = SJ_SIM_CATCHUP_HOLD_BASE_SEC;
    *io_fixed_acc = fixed_acc;
  }
  if (static_acc > SJ_SIM_CATCHUP_HOLD_BASE_SEC) {
    float excess = static_acc - SJ_SIM_CATCHUP_HOLD_BASE_SEC;
    if (excess > SJ_SIM_CATCHUP_MAX_EXCESS_SEC)
      excess = SJ_SIM_CATCHUP_MAX_EXCESS_SEC;
    plan.held_static_acc = excess;
    static_acc = SJ_SIM_CATCHUP_HOLD_BASE_SEC;
    *io_static_acc = static_acc;
  }

  /* 2. Combine incoming frame dt (clamped to Klei's 4/30s cap) with carried dt,
        capping total unexecuted lag (held_acc + carry + dt) at 4/30s. */
  dt_clamped = (dt > SJ_SIM_CATCHUP_MAX_DT_SEC) ? SJ_SIM_CATCHUP_MAX_DT_SEC : dt;
  dt_total = dt_clamped + st->carry_dt;
  {
    float held_max = (plan.held_fixed_acc > plan.held_static_acc)
                       ? plan.held_fixed_acc : plan.held_static_acc;
    float max_dt_total = SJ_SIM_CATCHUP_MAX_DT_SEC - (held_max / time_scale);
    if (max_dt_total < 0.0f)
      max_dt_total = 0.0f;
    if (dt_total > max_dt_total)
      dt_total = max_dt_total;
  }

  /* 3. Cap dt_for_update so max(fixed_acc, static_acc) + time_scale * dt_frame
        stays strictly below 2 ticks (<= 0.0660s < 2/30s) AND scaled step stays
        <= 0.0340s (1 tick), guaranteeing at most 1 30 Hz simulation tick in
        this render frame. */
  eff_acc = (fixed_acc > static_acc) ? fixed_acc : static_acc;
  max_scaled = SJ_SIM_CATCHUP_ONE_TICK_CEIL - eff_acc;
  if (max_scaled < 0.0f)
    max_scaled = 0.0f;
  if (max_scaled > SJ_SIM_CATCHUP_HOLD_BASE_SEC)
    max_scaled = SJ_SIM_CATCHUP_HOLD_BASE_SEC;
  max_dt_frame = max_scaled / time_scale;

  if (dt_total > max_dt_frame) {
    float rem = dt_total - max_dt_frame;
    if (rem > SJ_SIM_CATCHUP_MAX_EXCESS_SEC)
      rem = SJ_SIM_CATCHUP_MAX_EXCESS_SEC;
    plan.dt_for_update = max_dt_frame;
    st->carry_dt = rem;
  } else {
    plan.dt_for_update = dt_total;
    st->carry_dt = 0.0f;
  }

  return plan;
}

static inline void sj_sim_catchup_pace_end(SjSimCatchupState *st,
                                           const SjSimCatchupPlan *plan,
                                           float *io_fixed_acc,
                                           float *io_static_acc,
                                           int is_shutting_down)
{
  if (!plan || !plan->active)
    return;
  if (is_shutting_down) {
    if (st)
      st->carry_dt = 0.0f;
    return;
  }
  if (io_fixed_acc && plan->held_fixed_acc > 0.0f) {
    float v = *io_fixed_acc + plan->held_fixed_acc;
    if (v > SJ_SIM_CATCHUP_MAX_DT_SEC)
      v = SJ_SIM_CATCHUP_MAX_DT_SEC;
    *io_fixed_acc = v;
  }
  if (io_static_acc && plan->held_static_acc > 0.0f) {
    float v = *io_static_acc + plan->held_static_acc;
    if (v > SJ_SIM_CATCHUP_MAX_DT_SEC)
      v = SJ_SIM_CATCHUP_MAX_DT_SEC;
    *io_static_acc = v;
  }
}

/* Same-Tick Co-Located Unnamed FMOD One-Shot Voice Coalescer:
   32-slot per-frame table keyed by (sound_hash, quant_x_1m, quant_z_1m,
   frame_epoch). Allows up to K = 4 identical unnamed one-shot FMOD voices per
   1m x 1m cell per frame and coalesces redundant voice creations (e.g. 125
   stacked tree_rock chop/fell/mine events -> 4 voices played, 121 elided). */
#define SJ_FMOD_COALESCE_SLOTS      32U
#define SJ_FMOD_COALESCE_MAX_VOICES 4U
#define SJ_FMOD_COALESCE_PROBES     4U

typedef struct SjFmodCoalesceSlot {
  uint64_t sound_hash;
  int32_t  qx;
  int32_t  qz;
  uint32_t epoch;
  uint32_t count;
} SjFmodCoalesceSlot;

typedef struct SjFmodCoalesceTable {
  SjFmodCoalesceSlot slots[SJ_FMOD_COALESCE_SLOTS];
} SjFmodCoalesceTable;

static inline void sj_fmod_coalesce_reset(SjFmodCoalesceTable *tbl)
{
  if (tbl)
    memset(tbl, 0, sizeof(*tbl));
}

static inline uint64_t sj_fmod_hash_path(const char *path)
{
  uint64_t h = 14695981039346656037ULL;
  size_t i;
  if (!path || path[0] == '\0')
    return 0ULL;
  for (i = 0; i < 256U && path[i] != '\0'; i++) {
    unsigned char c = (unsigned char)path[i];
    if (c >= 'A' && c <= 'Z')
      c = (unsigned char)(c + ('a' - 'A'));
    if (c == '\\')
      c = '/';
    h ^= (uint64_t)c;
    h *= 1099511628211ULL;
  }
  return h ? h : 1ULL;
}

static inline int sj_fmod_quantize_1m(float x, float z,
                                      int32_t *out_qx, int32_t *out_qz)
{
  if (!out_qx || !out_qz)
    return 0;
  if (!(x >= -65536.0f && x <= 65536.0f &&
        z >= -65536.0f && z <= 65536.0f))
    return 0;
  *out_qx = (int32_t)floorf(x);
  *out_qz = (int32_t)floorf(z);
  return 1;
}

/* Returns 1 if this unnamed one-shot FMOD voice should be elided (>= K=4
   identical voices already started in the same 1m x 1m cell during
   `frame_epoch`), or 0 if it should be played. */
static inline int sj_fmod_coalesce_should_skip(SjFmodCoalesceTable *tbl,
                                               uint64_t sound_hash,
                                               int32_t qx,
                                               int32_t qz,
                                               uint32_t frame_epoch)
{
  uint64_t mix;
  uint32_t base, p;
  SjFmodCoalesceSlot *free_slot = NULL;

  if (!tbl || sound_hash == 0ULL || frame_epoch == 0U)
    return 0;

  mix = sound_hash
      ^ ((uint64_t)(uint32_t)qx * 0x9e3779b97f4a7c15ULL)
      ^ ((uint64_t)(uint32_t)qz * 0xbf58476d1ce4e5b9ULL);
  mix ^= mix >> 30;
  mix *= 0x94d049bb133111ebULL;
  mix ^= mix >> 31;
  base = (uint32_t)mix & (SJ_FMOD_COALESCE_SLOTS - 1U);

  for (p = 0; p < SJ_FMOD_COALESCE_PROBES; p++) {
    SjFmodCoalesceSlot *s = &tbl->slots[(base + p) & (SJ_FMOD_COALESCE_SLOTS - 1U)];
    if (s->epoch == frame_epoch) {
      if (s->sound_hash == sound_hash && s->qx == qx && s->qz == qz) {
        if (s->count >= SJ_FMOD_COALESCE_MAX_VOICES)
          return 1;
        s->count++;
        return 0;
      }
    } else if (!free_slot) {
      free_slot = s;
    }
  }

  if (free_slot) {
    free_slot->sound_hash = sound_hash;
    free_slot->qx = qx;
    free_slot->qz = qz;
    free_slot->epoch = frame_epoch;
    free_slot->count = 1U;
  }
  /* If all 4 probe slots are occupied by other active sounds in this frame,
     fail open (play sound) without evicting saturated active slots. */
  return 0;
}

#endif /* SJ_FPS_TWEEN_KERNELS_H */
