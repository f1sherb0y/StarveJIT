#ifndef SJ_BULLET_ADJ_UNIT_TEST

/* Shared profile data for the animation and renderbuffer paths (Noctice, PR #3). */
static int sj_check_render_group(const SjRenderCheck *checks, size_t count)
{
  size_t i;
  for (i = 0; i < count; ++i) {
    const SjRenderCheck *c = &checks[i];
    if (!sj_opt_verify_bytes(c->rva, c->sig, sizeof(c->sig), c->name))
      return 0;
  }
  return 1;
}
#define SJ_CHECK_RENDER_GROUP(a) sj_check_render_group((a), sizeof(a) / sizeof(*(a)))

/* The resource manager owns the primary depth/stencil attachments. Direct
** GL deletes treat manager indices as names and can destroy a new buffer
** after a resize. Keep both manager releases and both invalidations. */
static int sj_install_renderbuffer_release(void)
{
  const char *name = "RenderbufferRelease";
  const SjWin64ClientRvas *C = g_cli_rvas;
  uint8_t *site = (uint8_t *)(g_opt_exe_base + C->renderbuffer_primary_release);
  const size_t len = sizeof(sj_sig_renderbuffer_primary_release);
  DWORD old_prot, ignored;
  int ok;

  if (!sj_opt_verify_bytes(C->renderbuffer_primary_release,
                           sj_sig_renderbuffer_primary_release, len, name) ||
      !sj_opt_verify_vtable_slot(C->renderbuffer_vtable, 2, C->renderbuffer_retire, name) ||
      !SJ_CHECK_RENDER_GROUP(sj_renderbuffer_checks))
    return 0;

  /* Both calls are on one page. Install together before rendering starts. */
  if (!VirtualProtect(site, len, PAGE_EXECUTE_READWRITE, &old_prot)) {
    if (g_opt_log) g_opt_log("EngineOpt skip %s: VirtualProtect failed (err=%lu)",
                             name, (unsigned long)GetLastError());
    return 0;
  }
  memset(site + 18, 0x90, 5);
  memset(site + 69, 0x90, 5);
  ok = FlushInstructionCache(GetCurrentProcess(), site, len);
  if (!ok) {
    memcpy(site, sj_sig_renderbuffer_primary_release, len);
    FlushInstructionCache(GetCurrentProcess(), site, len);
  }
  if (!VirtualProtect(site, len, old_prot, &ignored) && g_opt_log)
    g_opt_log("EngineOpt %s: restoring protection failed (err=%lu)",
              name, (unsigned long)GetLastError());
  return ok;
}

/* =========================================================================
** Local SSE2 Matrix4x4::Multiply Helper (used by Opt 7 Bloom Occluder Culling;
** engine-wide Matrix4x4 detours are owned by sj_dst_opt_win64_engine_init).
** ========================================================================= */

static float *sj_mat4_mul_win64(float *out, const float *a, const float *b)
{
  /* Row-major 4x4 multiply: out[i][j] = sum_k a[i][k] * b[k][j].
     Unaligned SSE2 loads/stores with all 4 output rows computed before
     writing so out == a, out == b, and out == a == b are 100% safe. */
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
          _mm_add_ps(_mm_mul_ps(_mm_shuffle_ps(a0, a0, _MM_SHUFFLE(0,0,0,0)), b0),
                     _mm_mul_ps(_mm_shuffle_ps(a0, a0, _MM_SHUFFLE(1,1,1,1)), b1)),
          _mm_mul_ps(_mm_shuffle_ps(a0, a0, _MM_SHUFFLE(2,2,2,2)), b2)),
      _mm_mul_ps(_mm_shuffle_ps(a0, a0, _MM_SHUFFLE(3,3,3,3)), b3));

  __m128 r1 = _mm_add_ps(
      _mm_add_ps(
          _mm_add_ps(_mm_mul_ps(_mm_shuffle_ps(a1, a1, _MM_SHUFFLE(0,0,0,0)), b0),
                     _mm_mul_ps(_mm_shuffle_ps(a1, a1, _MM_SHUFFLE(1,1,1,1)), b1)),
          _mm_mul_ps(_mm_shuffle_ps(a1, a1, _MM_SHUFFLE(2,2,2,2)), b2)),
      _mm_mul_ps(_mm_shuffle_ps(a1, a1, _MM_SHUFFLE(3,3,3,3)), b3));

  __m128 r2 = _mm_add_ps(
      _mm_add_ps(
          _mm_add_ps(_mm_mul_ps(_mm_shuffle_ps(a2, a2, _MM_SHUFFLE(0,0,0,0)), b0),
                     _mm_mul_ps(_mm_shuffle_ps(a2, a2, _MM_SHUFFLE(1,1,1,1)), b1)),
          _mm_mul_ps(_mm_shuffle_ps(a2, a2, _MM_SHUFFLE(2,2,2,2)), b2)),
      _mm_mul_ps(_mm_shuffle_ps(a2, a2, _MM_SHUFFLE(3,3,3,3)), b3));

  __m128 r3 = _mm_add_ps(
      _mm_add_ps(
          _mm_add_ps(_mm_mul_ps(_mm_shuffle_ps(a3, a3, _MM_SHUFFLE(0,0,0,0)), b0),
                     _mm_mul_ps(_mm_shuffle_ps(a3, a3, _MM_SHUFFLE(1,1,1,1)), b1)),
          _mm_mul_ps(_mm_shuffle_ps(a3, a3, _MM_SHUFFLE(2,2,2,2)), b2)),
      _mm_mul_ps(_mm_shuffle_ps(a3, a3, _MM_SHUFFLE(3,3,3,3)), b3));

  _mm_storeu_ps(out + 0, r0);
  _mm_storeu_ps(out + 4, r1);
  _mm_storeu_ps(out + 8, r2);
  _mm_storeu_ps(out + 12, r3);
  return out;
}

/* =========================================================================
** Client Opt 3 Session Callback (invoked from Unified Engine UpdateGC hook)
**   - Tracks live (cSimulation*, lua_State*) for Opt 3 pacing (decoupled from
**     STARVEJIT_DST_JIT_FRAME_BUDGET).
** ========================================================================= */

static void sj_fps_on_sim_update_gc(void *sim, lua_State *L);
static void sj_playback_on_sim(const uint8_t *sim);

static void sj_client_on_sim_update_gc(void *sim, lua_State *L)
{
  sj_pace_reset_frame_budget();
  if (!sim)
    return;
  sj_playback_on_sim(L ? (const uint8_t *)sim : NULL);
  if (L) {
    g_pace_sim = sim;
    g_pace_sim_L = L;
    sj_fps_on_sim_update_gc(sim, L);
    if (g_opt3_ready && g_pace_join_complete && sj_is_pure_client() &&
        !sj_client_has_local_player()) {
      sj_pace_reset_join_state();
    }
  } else if (g_pace_sim == sim) {
    sj_pace_clear_sim_ref();
  }
}

/* =========================================================================
** Opt 7: 100%-Bit-Identical Bloom Occluder Culling
** ========================================================================= */

typedef void           (*set_render_target_fn)(void *renderer, int32_t rt_handle, int32_t clear_mode);
typedef const float   *(*get_matrix_fn)(void *renderer, int32_t idx);
typedef uint8_t        (*does_anim_bloom_fn)(void *anim_data);
typedef void           (*drawable_render_fn)(void *self, void *renderer, void *a3,
                                             void *a4, void *a5, uintptr_t a6);

static set_render_target_fn g_orig_set_render_target = NULL;
static get_matrix_fn        g_get_matrix = NULL;
static does_anim_bloom_fn   g_does_anim_bloom = NULL;
static drawable_render_fn   g_orig_anim_render = NULL;
static drawable_render_fn   g_orig_vfx_render = NULL;
static drawable_render_fn   g_orig_image_render = NULL;

static SjBloomState g_bloom;

/* Lazily compute PV = P * V for the current camera/view on the renderer's
   matrix stack (SJ_WCLI_WIN_OFF_RENDERER_MATRIX_DEPTH = 0x870,
   SJ_WCLI_WIN_OFF_RENDERER_MATRIX_VIEWS = 0x874). Never calls GetMatrix when
   depth == 0 (avoids engine assert inside SetRenderTarget). */
static int sj_bloom_ensure_pv(void *renderer)
{
  const uint8_t *r = (const uint8_t *)renderer;
  uint32_t depth;
  int32_t view_id;
  const float *P;
  const float *V;

  if (!r || !g_get_matrix) {
    g_bloom.fullscreen = 1;
    return 0;
  }
  depth = SJ_ABI_RD(uint32_t, r, SJ_WCLI_WIN_OFF_RENDERER_MATRIX_DEPTH);
  if (depth == 0 || depth > 32U) {
    g_bloom.fullscreen = 1;
    return 0;
  }
  view_id = SJ_ABI_RD(int32_t, r,
                      SJ_WCLI_WIN_OFF_RENDERER_MATRIX_VIEWS + (size_t)(depth - 1U) * sizeof(int32_t));
  if (g_bloom.pv_valid && g_bloom.last_view_id == view_id)
    return 1;

  P = g_get_matrix(renderer, 1);
  V = g_get_matrix(renderer, 0);
  if (!P || !V) {
    g_bloom.fullscreen = 1;
    return 0;
  }
  sj_mat4_mul_win64(g_bloom.pv, P, V);
  g_bloom.last_view_id = view_id;
  g_bloom.pv_valid = 1;
  return 1;
}

static void sj_set_render_target_hook(void *renderer, int32_t rt_handle, int32_t clear_mode)
{
  if (renderer && SJ_ABI_RD(uint32_t, renderer, SJ_WCLI_WIN_OFF_RENDERER_RENDER_PASS) == 1U)
    sj_bloom_reset(&g_bloom);
  g_orig_set_render_target(renderer, rt_handle, clear_mode);
}

static void sj_anim_render_bloom_hook(void *self, void *renderer, void *a3,
                                      void *a4, void *a5, uintptr_t a6)
{
  if (renderer && self &&
      SJ_ABI_RD(uint32_t, renderer, SJ_WCLI_WIN_OFF_RENDERER_RENDER_PASS) == 1U) {
    const uint8_t *d = (const uint8_t *)self;
    int is_bloomer =
      (SJ_ABI_RD(float, d, SJ_WCLI_RANIM_OFF_BLOOM_INTENSITY) != 0.0f) ||
      (SJ_ABI_RD(uint8_t, d, SJ_WCLI_RANIM_OFF_HAS_BLOOM_FLAG) != 0) ||
      (SJ_ABI_RD(int32_t, d, SJ_WCLI_RANIM_OFF_BLOOM_HANDLE) != -1) ||
      (SJ_ABI_RD(uint64_t, d, SJ_WCLI_RANIM_OFF_BLOOM_SYMS) != 0 && g_does_anim_bloom(self) != 0);

    if (is_bloomer) {
      if (!g_bloom.fullscreen && sj_bloom_ensure_pv(renderer)) {
        const float *m = SJ_ABI_CPTR(float, d, SJ_WCLI_RANIM_OFF_WORLD_MAT);
        float he = 8.0f * sj_bloom_mat4_max_scale(m);
        float cx = m[3], cy = m[7], cz = m[11];
        sj_bloom_add_world_aabb(&g_bloom, g_bloom.pv,
                                cx - he, cy - he, cz - he,
                                cx + he, cy + he, cz + he);
      }
    } else if (SJ_ABI_RD(uint8_t, d, SJ_WCLI_RANIM_OFF_DEPTH_WRITE) == 0) {
      if (g_bloom.count == 0 && !g_bloom.fullscreen)
        return;
      if (!g_bloom.fullscreen && sj_bloom_ensure_pv(renderer)) {
        const float *m = SJ_ABI_CPTR(float, d, SJ_WCLI_RANIM_OFF_WORLD_MAT);
        float he = 6.0f * sj_bloom_mat4_max_scale(m);
        float cx = m[3], cy = m[7], cz = m[11];
        SjBloomRect rect;
        if (sj_bloom_project_aabb(g_bloom.pv,
                                  cx - he, cy - he, cz - he,
                                  cx + he, cy + he, cz + he, &rect)) {
          if (!sj_bloom_overlaps_any(&g_bloom, &rect))
            return;
        }
      }
    }
  }
  g_orig_anim_render(self, renderer, a3, a4, a5, a6);
}

static void sj_vfx_render_bloom_hook(void *self, void *renderer, void *a3,
                                     void *a4, void *a5, uintptr_t a6)
{
  if (renderer && self && !g_bloom.fullscreen &&
      SJ_ABI_RD(uint32_t, renderer, SJ_WCLI_WIN_OFF_RENDERER_RENDER_PASS) == 1U) {
    const uint8_t *d = (const uint8_t *)self;
    const uint8_t *vfx_def = SJ_ABI_RD(const uint8_t *, d, SJ_WCLI_VFX_OFF_DEF_PTR);
    uint32_t num = SJ_ABI_RD(uint32_t, d, SJ_WCLI_VFX_OFF_PARTICLE_COUNT);

    if (vfx_def && SJ_ABI_RD(uint8_t, vfx_def, SJ_WCLI_VFXDEF_OFF_BLOOM) != 0 && num != 0) {
      /* Verified at 0x1400b4a64 / 0x1400b4c72: [self+0x80] is AoS float[3*num]
         particle positions; vfx_def[0x41] selects emitter-local space ([self+0x18]). */
      const float *pos = SJ_ABI_RD(const float *, d, SJ_WCLI_VFX_OFF_POSITIONS_PTR);
      if (!pos || num > 4096U || !sj_bloom_ensure_pv(renderer)) {
        g_bloom.fullscreen = 1;
      } else {
        float minx = pos[0], maxx = pos[0];
        float miny = pos[1], maxy = pos[1];
        float minz = pos[2], maxz = pos[2];
        uint32_t i;
        float pv_local[16];
        const float *pv_use = g_bloom.pv;

        for (i = 1; i < num; i++) {
          float px = pos[i * 3U + 0U];
          float py = pos[i * 3U + 1U];
          float pz = pos[i * 3U + 2U];
          if (px < minx) minx = px;
          if (px > maxx) maxx = px;
          if (py < miny) miny = py;
          if (py > maxy) maxy = py;
          if (pz < minz) minz = pz;
          if (pz > maxz) maxz = pz;
        }
        if (SJ_ABI_RD(uint8_t, vfx_def, SJ_WCLI_VFXDEF_OFF_LOCAL_SPACE) != 0) {
          sj_mat4_mul_win64(pv_local, g_bloom.pv, SJ_ABI_CPTR(float, d, SJ_WCLI_VFX_OFF_WORLD_MAT));
          pv_use = pv_local;
        }
        sj_bloom_add_world_aabb(&g_bloom, pv_use,
                                minx - 2.5f, miny - 2.5f, minz - 2.5f,
                                maxx + 2.5f, maxy + 2.5f, maxz + 2.5f);
      }
    }
  }
  g_orig_vfx_render(self, renderer, a3, a4, a5, a6);
}

static void sj_image_render_bloom_hook(void *self, void *renderer, void *a3,
                                       void *a4, void *a5, uintptr_t a6)
{
  if (renderer && self && !g_bloom.fullscreen &&
      SJ_ABI_RD(uint32_t, renderer, SJ_WCLI_WIN_OFF_RENDERER_RENDER_PASS) == 1U) {
    const uint8_t *img_def = SJ_ABI_RD(const uint8_t *, self, SJ_WCLI_IMGDRAW_OFF_DEF_PTR);
    if (img_def && SJ_ABI_RD(uint8_t, img_def, SJ_WCLI_IMGDEF_OFF_BLOOM) != 0)
      g_bloom.fullscreen = 1;
  }
  g_orig_image_render(self, renderer, a3, a4, a5, a6);
}

static int sj_install_opt7_bloom_cull(void)
{
  static const uint8_t sig_set_rt[16] = {
    0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x6c,
    0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x48
  };
  static const uint8_t sig_get_mat[16] = {
    0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83,
    0xec, 0x20, 0x83, 0xb9, 0x70, 0x08, 0x00, 0x00
  };
  static const uint8_t sig_bloom_sym[16] = {
    0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x6c,
    0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x57
  };
  const SjWin64ClientRvas *C = g_cli_rvas;
  uintptr_t o_rt = 0, o_anim = 0, o_vfx = 0, o_img = 0;

  if (!sj_opt_verify_bytes(C->set_render_target, sig_set_rt, sizeof(sig_set_rt), "SetRenderTarget") ||
      !sj_opt_verify_bytes(C->get_matrix, sig_get_mat, sizeof(sig_get_mat), "GetMatrix") ||
      !sj_opt_verify_bytes(C->does_anim_bloom, sig_bloom_sym, sizeof(sig_bloom_sym), "DoesAnimHaveAnyBloomingSymbol") ||
      !sj_opt_verify_vtable_slot(C->vtbl_render_anim, 0, C->render_anim_fn, "cRenderAnimData::Render") ||
      !sj_opt_verify_vtable_slot(C->vtbl_vfx_effect, 0, C->vfx_effect_fn, "cVFXEffect::Render") ||
      !sj_opt_verify_vtable_slot(C->vtbl_image_drawable, 0, C->image_drawable_fn, "cImageDrawable::Render")) {
    return 0;
  }

  sj_bloom_reset(&g_bloom);
  g_get_matrix      = (get_matrix_fn)(g_opt_exe_base + C->get_matrix);
  g_does_anim_bloom = (does_anim_bloom_fn)(g_opt_exe_base + C->does_anim_bloom);

  if (!sj_opt_install_detour(C->set_render_target, sig_set_rt, sizeof(sig_set_rt), 5,
                             (uintptr_t)sj_set_render_target_hook, &o_rt,
                             "SetRenderTarget")) {
    return 0;
  }
  g_orig_set_render_target = (set_render_target_fn)o_rt;

  if (!sj_opt_patch_vtable_slot(C->vtbl_vfx_effect, 0, C->vfx_effect_fn,
                                (uintptr_t)sj_vfx_render_bloom_hook, &o_vfx,
                                "cVFXEffect::Render")) {
    return 0;
  }
  g_orig_vfx_render = (drawable_render_fn)o_vfx;

  if (!sj_opt_patch_vtable_slot(C->vtbl_image_drawable, 0, C->image_drawable_fn,
                                (uintptr_t)sj_image_render_bloom_hook, &o_img,
                                "cImageDrawable::Render")) {
    return 0;
  }
  g_orig_image_render = (drawable_render_fn)o_img;

  if (!sj_opt_patch_vtable_slot(C->vtbl_render_anim, 0, C->render_anim_fn,
                                (uintptr_t)sj_anim_render_bloom_hook, &o_anim,
                                "cRenderAnimData::Render")) {
    return 0;
  }
  g_orig_anim_render = (drawable_render_fn)o_anim;

  return 1;
}

/* =========================================================================
** Opt 8: GLES2 Uniform Value Cache + Hash-Slot Cache + fastanim_bones Trim
** ========================================================================= */

typedef void (*gl_use_program_fn)(uint32_t program);
typedef void (*gl_uniform1f_fn)(int32_t location, float v0);
typedef void (*gl_uniform_fv_fn)(int32_t location, int32_t count, const float *value);
typedef void (*gl_uniform_mat_fv_fn)(int32_t location, int32_t count,
                                     uint8_t transpose, const float *value);

typedef void (*apply_uniform_list_fn)(void *stage, void *defs_vec,
                                      void *utable, void *render_state);
typedef void (*apply_uniforms_fn)(void *shader, void *utable, void *render_state);

typedef void (*draw_anim_frame_fn)(
  void *a1, const uint8_t *frame, uintptr_t a3, uintptr_t a4,
  uintptr_t a5,  uintptr_t a6,  uintptr_t a7,  uintptr_t a8,
  uintptr_t a9,  uintptr_t a10, uintptr_t a11, uintptr_t a12,
  uintptr_t a13, uintptr_t a14, uintptr_t a15, uintptr_t a16,
  uintptr_t a17, uintptr_t a18, uintptr_t a19, uintptr_t a20,
  uintptr_t a21, uintptr_t a22, uintptr_t a23, uintptr_t a24,
  uintptr_t a25, uintptr_t a26);

static gl_use_program_fn    *g_iat_glUseProgram = NULL;
static gl_uniform1f_fn      *g_iat_glUniform1f = NULL;
static gl_uniform_fv_fn     *g_iat_glUniform1fv = NULL;
static gl_uniform_fv_fn     *g_iat_glUniform2fv = NULL;
static gl_uniform_fv_fn     *g_iat_glUniform3fv = NULL;
static gl_uniform_fv_fn     *g_iat_glUniform4fv = NULL;
static gl_uniform_mat_fv_fn *g_iat_glUniformMatrix2fv = NULL;
static gl_uniform_mat_fv_fn *g_iat_glUniformMatrix3fv = NULL;
static gl_uniform_mat_fv_fn *g_iat_glUniformMatrix4fv = NULL;

static apply_uniform_list_fn g_orig_apply_uniform_list = NULL;
static apply_uniforms_fn     g_orig_apply_uniforms = NULL;
static draw_anim_frame_fn    g_orig_draw_anim_frame = NULL;

static SjUniformValCache  g_uc_val_cache;
static SjUniformSlotCache g_uc_slot_cache;
static DWORD              g_fastanim_tls_idx = TLS_OUT_OF_INDEXES;

static inline int sj_get_fastanim_bone_count(void)
{
  if (g_fastanim_tls_idx == TLS_OUT_OF_INDEXES)
    return 0;
  return (int)(intptr_t)TlsGetValue(g_fastanim_tls_idx);
}

static inline void sj_set_fastanim_bone_count(int count)
{
  if (g_fastanim_tls_idx != TLS_OUT_OF_INDEXES)
    TlsSetValue(g_fastanim_tls_idx, (LPVOID)(intptr_t)count);
}

#include "sj_anim_mesh_win64.h"
#include "sj_fps_tween_win64.h"
#undef SJ_CHECK_RENDER_GROUP

/* The normal DrawAnimFrame callers ignore RAX. Only the verified child
   loop consumes it, as the extra byte distance past the current child. */
static uintptr_t sj_draw_anim_frame_hook(
  void *a1, const uint8_t *frame, uintptr_t a3, uintptr_t a4,
  uintptr_t a5,  uintptr_t a6,  uintptr_t a7,  uintptr_t a8,
  uintptr_t a9,  uintptr_t a10, uintptr_t a11, uintptr_t a12,
  uintptr_t a13, uintptr_t a14, uintptr_t a15, uintptr_t a16,
  uintptr_t a17, uintptr_t a18, uintptr_t a19, uintptr_t a20,
  uintptr_t a21, uintptr_t a22, uintptr_t a23, uintptr_t a24,
  uintptr_t a25, uintptr_t a26)
{
  int prev = sj_get_fastanim_bone_count();
  int next = 0;
  SjTweenScope *tw_scope = NULL;
  int tw_active = 0;
  const uint8_t *frame_call = frame;
  uintptr_t a26_call = a26;

  /* Only the outer frame owns an AnimState. Recursive frames inherit
     the parent's float guard, and supply attachment transform + offset. */
  int scope = 0;
  SjMeshFamily family = {(const void *)a7, 0, 0}, *saved = g_mesh_family;
  if (!a26 && saved && saved->skip) {
    if (a5 == saved->next + SJ_WCLI_CANIM_OFF_HIDDEN_LAYERS) {
      --saved->skip;
      saved->next += SJ_MESH_CHILD_BYTES;
      return 0;
    }
    saved->skip = 0;
  }
  if (g_mesh_enabled && a26) sj_mesh_maintain(a1);
  if (g_mesh_enabled && g_mesh_skip_transparent && (uint32_t)a22 == 2 &&
      (uint32_t)a21 == 6 && a26 && !a13 && !a14 && !a24 &&
      !(uint8_t)a18 && !(uint8_t)a19 && !(uint8_t)a20 &&
      sj_mesh_empty_colour_pass(a1, (const float *)a3, (void *)a16,
                                (const void *)a6, (const void *)a7)) {
    ++g_mesh.skipped_colour_passes;
    return 0;
  }

  tw_scope = sj_tween_push_scope(frame, a5, a8, a13, a14, a15, a25, a26);
  tw_active = (tw_scope && tw_scope->active);

  int pass = SJ_MESH_NORMAL;
  if (!tw_active && g_mesh_enabled && g_mesh_set_stencil && (uint32_t)a22 == 2 && a26 && !(uint8_t)a18 &&
      frame && sj_mesh_fade_frame(sj_mesh_u32(frame, SJ_WCLI_AFRAME_OFF_ELEM_COUNT))) {
    if ((uint32_t)a21 == 7 && g_mesh_stencil) pass = SJ_MESH_STENCIL;
    if ((uint32_t)a21 == 6 && g_mesh_composite) pass = SJ_MESH_COMPOSITE;
  }
  if (!tw_active && g_mesh_enabled && !a24 && !(uint8_t)a19 && !(uint8_t)a20 &&
      ((uint32_t)a22 == 1 || pass != SJ_MESH_NORMAL) && a5 && a1 &&
      ((a26 && !a13 && !a14 && !sj_mesh_u32((const void *)(a5 - SJ_WCLI_RANIM_OFF_FLOAT_GUARD_REL), 0)) ||
       (!a26 && g_mesh_children && g_mesh_depth && g_mesh_depth < 8 &&
        a13 && a14 && a15 && (uint32_t)a25 == UINT32_MAX))) {
    SjMeshArgs args = { a11, a12, a13, a14, a15, a18, a21, a25, a26, pass };
    if (pass == SJ_MESH_NORMAL) { ++g_mesh_depth; scope = 1; }
    uint32_t consumed = sj_mesh_draw(a1, frame, (const void *)a3, (const uint32_t *)a4,
                                    (const uint8_t *)a5, (const void *)a6, (const void *)a7,
                                    (void *)a8, (void **)a9, (const void *)a10, (void *)a16,
                                    (uint8_t)a17, (uint32_t *)a23, &args);
    if (consumed) {
      if (scope) --g_mesh_depth;
      if (tw_scope) sj_tween_pop_scope();
      return (consumed-1)*SJ_MESH_CHILD_BYTES;
    }
  }

  if (tw_active && a24 != 0 && !g_orig_apply_uniforms) {
    /* UniformCache disabled: pass FP16-encoded scratch AnimFrame preserving
       exact (frame - a26) offset so FastAnim still interpolates cleanly. */
    frame_call = sj_tween_prepare_scratch_fastanim(tw_scope, frame, a26, &a26_call);
  }

  if (frame_call) {
    uint32_t n = SJ_ABI_RD(uint32_t, frame_call, SJ_WCLI_AFRAME_OFF_ELEM_COUNT);
    next = sj_fastanim_bone_vec4_count_from_n(n);
  }
  sj_set_fastanim_bone_count(next);
  g_mesh_family = scope && a7 && g_mesh_children ? &family : NULL;
  g_orig_draw_anim_frame(a1, frame_call, a3, a4,
                         a5, a6, a7, a8, a9, a10, a11, a12,
                         a13, a14, a15, a16, a17, a18, a19, a20,
                         a21, a22, a23, a24, a25, a26_call);
  g_mesh_family = saved;
  sj_set_fastanim_bone_count(prev);
  if (scope) --g_mesh_depth;
  if (tw_scope) sj_tween_pop_scope();
  return 0;
}

/* The child loop has two identical reloads of the parent element (RSI).
   Use the second reload for both a successful draw and a missing frame.
   The original loop still adds one child and tests the vector end. Neither
   the vector nor any child object is edited. Only the recursive call uses
   this private return value, so call the hook directly at this site. */
static uint8_t g_draw_redirect[5];
static uint8_t g_child_step[] = {
    0x48,0xb8,0,0,0,0,0,0,0,0, /* mov rax, sj_draw_anim_frame_hook */
    0xff,0xd0,                   /* call rax */
    0x48,0x01,0xc3              /* add rbx, rax */
};

static int sj_install_child_advance(void)
{
  uintptr_t target = (uintptr_t)sj_draw_anim_frame_hook;
  uint8_t *site = (uint8_t *)(g_opt_exe_base + g_cli_rvas->mesh_child_loop);
  DWORD old_prot;
  if (!sj_opt_verify_bytes(g_cli_rvas->mesh_child_loop, sj_sig_mesh_child_loop, sizeof(sj_sig_mesh_child_loop),
                           "Child animation loop")) return 0;
  memcpy(g_child_step+2, &target, sizeof(target));
  if (!VirtualProtect(site, sizeof(g_child_step), PAGE_EXECUTE_READWRITE, &old_prot)) return 0;
  memcpy(site, g_child_step, sizeof(g_child_step));
  FlushInstructionCache(GetCurrentProcess(), site, sizeof(g_child_step));
  VirtualProtect(site, sizeof(g_child_step), old_prot, &old_prot);
  return 1;
}

static void sj_apply_uniform_list_opt(const void *shader, uint32_t gl_prog,
                                      uint8_t *stage, uint8_t *defs_vec,
                                      uint8_t *utable, void *render_state)
{
  const uint32_t *idx_it  = SJ_ABI_RD(const uint32_t *, stage, SJ_WCLI_STAGE_OFF_IDX_BEGIN);
  const uint32_t *idx_end = SJ_ABI_RD(const uint32_t *, stage, SJ_WCLI_STAGE_OFF_IDX_END);
  const uint8_t *defs_base;
  uint32_t num_buckets;
  const uint8_t *const *buckets;
  uint8_t *stacks_begin;
  uint8_t *stacks_end;
  uint32_t num_slots;

  if (idx_it == idx_end)
    return;

  defs_base    = (const uint8_t *)((const SjMsvcProxyVec *)defs_vec)->begin;
  num_buckets  = SJ_ABI_RD(uint32_t, utable, SJ_WCLI_WIN_OFF_UNIFORM_NUM_BUCKETS);
  buckets      = SJ_ABI_RD(const uint8_t *const *, utable, SJ_WCLI_WIN_OFF_UNIFORM_BUCKETS);
  stacks_begin = *SJ_ABI_PTR(uint8_t *const, utable, SJ_WCLI_WIN_OFF_UNIFORM_STACKS_BEGIN);
  stacks_end   = *SJ_ABI_PTR(uint8_t *const, utable, SJ_WCLI_UTABLE_OFF_STACKS_END);

  if (!defs_base || num_buckets == 0 || !buckets ||
      !stacks_begin || stacks_end < stacks_begin) {
    g_orig_apply_uniform_list(stage, defs_vec, utable, render_state);
    return;
  }

  num_slots = (uint32_t)((size_t)(stacks_end - stacks_begin) / SJ_WCLI_USTACK_STRIDE);
  sj_uc_slot_validate_table(&g_uc_slot_cache, utable, num_slots);

  for (; idx_it != idx_end; idx_it++) {
    uint32_t u_idx = *idx_it;
    const uint8_t *def = defs_base + (size_t)u_idx * SJ_WCLI_UDEF_STRIDE;
    uint8_t *b_begin = *SJ_ABI_PTR(uint8_t *const, def, SJ_WCLI_UDEF_OFF_BINDS_BEGIN);
    uint8_t *b_end   = *SJ_ABI_PTR(uint8_t *const, def, SJ_WCLI_UDEF_OFF_BINDS_END);
    int32_t type = SJ_ABI_RD(int32_t, def, SJ_WCLI_UDEF_OFF_TYPE);
    uint8_t *b;

    if (b_end <= b_begin)
      continue;

    for (b = b_begin; b < b_end; b += SJ_WCLI_UBIND_STRIDE) {
      uint32_t hash = SJ_ABI_RD(uint32_t, b, SJ_WCLI_UBIND_OFF_HASH);
      uint32_t slot_idx = 0;
      const uint8_t *st;
      uint32_t depth;
      const uint8_t *top;
      uint32_t ver, prev_ver;
      const float *data;
      int32_t gl_loc;
      int force_upload;
      int32_t count;
      size_t byte_size;

      if (!sj_uc_slot_lookup(&g_uc_slot_cache, hash, num_slots, &slot_idx)) {
        uint32_t bkt = hash % num_buckets;
        const uint8_t *node = buckets[bkt];
        const uint8_t *end_sentinel = buckets[num_buckets];

        while (node != NULL) {
          if (SJ_ABI_RD(uint32_t, node, SJ_WCLI_UNODE_OFF_HASH) == hash)
            break;
          node = SJ_ABI_RD(const uint8_t *, node, SJ_WCLI_UNODE_OFF_NEXT);
        }
        if (node == NULL || node == end_sentinel) {
          g_orig_apply_uniform_list(stage, defs_vec, utable, render_state);
          return;
        }
        slot_idx = SJ_ABI_RD(uint32_t, node, SJ_WCLI_UNODE_OFF_SLOT_IDX);
        if (slot_idx >= num_slots) {
          g_orig_apply_uniform_list(stage, defs_vec, utable, render_state);
          return;
        }
        sj_uc_slot_insert(&g_uc_slot_cache, hash, slot_idx);
      }

      st = stacks_begin + (size_t)slot_idx * SJ_WCLI_USTACK_STRIDE;
      depth = SJ_ABI_RD(uint32_t, st, SJ_WCLI_USTACK_OFF_DEPTH);
      if (depth == 0) {
        g_orig_apply_uniform_list(stage, defs_vec, utable, render_state);
        return;
      }

      top = SJ_ABI_CPTR(uint8_t, st, SJ_WCLI_USTACK_OFF_ENTRIES + ((size_t)(depth - 1U) << 4));
      ver = SJ_ABI_RD(uint32_t, top, SJ_WCLI_UTOP_OFF_VER);
      prev_ver = SJ_ABI_RD(uint32_t, b, SJ_WCLI_UBIND_OFF_VER);
      if (prev_ver == ver)
        continue;

      SJ_ABI_WR(uint32_t, b, SJ_WCLI_UBIND_OFF_VER, ver);
      data = SJ_ABI_RD(const float *, top, SJ_WCLI_UTOP_OFF_DATA_PTR);
      gl_loc = SJ_ABI_RD(int32_t, b, SJ_WCLI_UBIND_OFF_GL_LOC);
      force_upload = (prev_ver == 0U || prev_ver == 0xffffffffU);

      switch (type) {
      case 0:
      case 1:
        if (!sj_uc_val_check_and_update(&g_uc_val_cache, shader, defs_base,
                                        gl_prog, gl_loc, (uint16_t)type,
                                        data, 4U, force_upload)) {
          (*g_iat_glUniform1f)(gl_loc, data[0]);
        }
        break;

      case 2: {
        intptr_t diff = SJ_ABI_RD(const uint8_t *, def, SJ_WCLI_UDEF_OFF_ELEMS_END) -
                        SJ_ABI_RD(const uint8_t *, def, SJ_WCLI_UDEF_OFF_ELEMS_BEGIN);
        count = (int32_t)(diff / 24);
        if (count < 1) count = 1;
        byte_size = (size_t)count * 8U;
        if (byte_size > 64U ||
            !sj_uc_val_check_and_update(&g_uc_val_cache, shader, defs_base,
                                        gl_prog, gl_loc, (uint16_t)type,
                                        data, byte_size, force_upload)) {
          (*g_iat_glUniform2fv)(gl_loc, count, data);
        }
        break;
      }

      case 3: {
        intptr_t diff = SJ_ABI_RD(const uint8_t *, def, SJ_WCLI_UDEF_OFF_ELEMS_END) -
                        SJ_ABI_RD(const uint8_t *, def, SJ_WCLI_UDEF_OFF_ELEMS_BEGIN);
        count = (int32_t)(diff / 24);
        if (count < 1) count = 1;
        byte_size = (size_t)count * 12U;
        if (byte_size > 64U ||
            !sj_uc_val_check_and_update(&g_uc_val_cache, shader, defs_base,
                                        gl_prog, gl_loc, (uint16_t)type,
                                        data, byte_size, force_upload)) {
          (*g_iat_glUniform3fv)(gl_loc, count, data);
        }
        break;
      }

      case 4: {
        intptr_t diff = SJ_ABI_RD(const uint8_t *, def, SJ_WCLI_UDEF_OFF_ELEMS_END) -
                        SJ_ABI_RD(const uint8_t *, def, SJ_WCLI_UDEF_OFF_ELEMS_BEGIN);
        count = (int32_t)(diff / 24);
        if (count < 1) count = 1;
        if (hash == SJ_FASTANIM_BONES_HASH) {
          int32_t trimmed = sj_fastanim_trim_count(count, sj_get_fastanim_bone_count());
          const float *bones_data = sj_tween_override_fastanim_bones(data, trimmed);
          (*g_iat_glUniform4fv)(gl_loc, trimmed, bones_data);
        } else {
          byte_size = (size_t)count * 16U;
          if (byte_size > 64U ||
              !sj_uc_val_check_and_update(&g_uc_val_cache, shader, defs_base,
                                          gl_prog, gl_loc, (uint16_t)type,
                                          data, byte_size, force_upload)) {
            (*g_iat_glUniform4fv)(gl_loc, count, data);
          }
        }
        break;
      }

      case 5:
        if (!sj_uc_val_check_and_update(&g_uc_val_cache, shader, defs_base,
                                        gl_prog, gl_loc, (uint16_t)type,
                                        data, 4U, force_upload)) {
          (*g_iat_glUniform1fv)(gl_loc, 1, data);
        }
        break;

      case 6:
        if (!sj_uc_val_check_and_update(&g_uc_val_cache, shader, defs_base,
                                        gl_prog, gl_loc, (uint16_t)type,
                                        data, 16U, force_upload)) {
          (*g_iat_glUniform2fv)(gl_loc, 2, data);
        }
        break;

      case 7:
        if (!sj_uc_val_check_and_update(&g_uc_val_cache, shader, defs_base,
                                        gl_prog, gl_loc, (uint16_t)type,
                                        data, 36U, force_upload)) {
          (*g_iat_glUniform3fv)(gl_loc, 3, data);
        }
        break;

      case 8:
        if (!sj_uc_val_check_and_update(&g_uc_val_cache, shader, defs_base,
                                        gl_prog, gl_loc, (uint16_t)type,
                                        data, 64U, force_upload)) {
          (*g_iat_glUniform4fv)(gl_loc, 4, data);
        }
        break;

      case 10:
        if (!sj_uc_val_check_and_update(&g_uc_val_cache, shader, defs_base,
                                        gl_prog, gl_loc, (uint16_t)type,
                                        data, 16U, force_upload)) {
          (*g_iat_glUniformMatrix2fv)(gl_loc, 1, 1, data);
        }
        break;

      case 15:
        if (!sj_uc_val_check_and_update(&g_uc_val_cache, shader, defs_base,
                                        gl_prog, gl_loc, (uint16_t)type,
                                        data, 36U, force_upload)) {
          (*g_iat_glUniformMatrix3fv)(gl_loc, 1, 1, data);
        }
        break;

      case 20:
        if (!sj_uc_val_check_and_update(&g_uc_val_cache, shader, defs_base,
                                        gl_prog, gl_loc, (uint16_t)type,
                                        data, 64U, force_upload)) {
          (*g_iat_glUniformMatrix4fv)(gl_loc, 1, 0, data);
        }
        break;

      default:
        /* Restore version so original ApplyUniformList handles error path. */
        SJ_ABI_WR(uint32_t, b, SJ_WCLI_UBIND_OFF_VER, prev_ver);
        g_orig_apply_uniform_list(stage, defs_vec, utable, render_state);
        return;
      }
    }
  }
}

static void sj_apply_uniforms_hook(void *shader, void *utable, void *render_state)
{
  uint8_t *s = (uint8_t *)shader;
  uint8_t *rs = (uint8_t *)render_state;
  uint32_t gl_prog;

  if (!s || !utable || !rs) {
    g_orig_apply_uniforms(shader, utable, render_state);
    return;
  }

  gl_prog = SJ_ABI_RD(uint32_t, s, SJ_WCLI_WIN_OFF_SHADER_GL_PROGRAM);
  if (SJ_ABI_RD(uint32_t, rs, SJ_WCLI_RSTATE_OFF_APPLIED_PROG) !=
      SJ_ABI_RD(uint32_t, rs, SJ_WCLI_RSTATE_OFF_DESIRED_PROG)) {
    (*g_iat_glUseProgram)(gl_prog);
    SJ_ABI_WR(uint32_t, rs, SJ_WCLI_RSTATE_OFF_APPLIED_PROG,
              SJ_ABI_RD(uint32_t, rs, SJ_WCLI_RSTATE_OFF_DESIRED_PROG));
  }

  sj_apply_uniform_list_opt(shader, gl_prog,
                            SJ_ABI_PTR(uint8_t, s, SJ_WCLI_WIN_OFF_SHADER_VS_STAGE),
                            SJ_ABI_PTR(uint8_t, s, SJ_WCLI_WIN_OFF_SHADER_UNIFORM_DEFS),
                            (uint8_t *)utable, render_state);
  sj_apply_uniform_list_opt(shader, gl_prog,
                            SJ_ABI_PTR(uint8_t, s, SJ_WCLI_WIN_OFF_SHADER_PS_STAGE),
                            SJ_ABI_PTR(uint8_t, s, SJ_WCLI_WIN_OFF_SHADER_UNIFORM_DEFS),
                            (uint8_t *)utable, render_state);
}

static int sj_install_opt8_uniform_cache(void)
{
  static const uint8_t sig_apply_uniforms[16] = {
    0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x6c,
    0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x57
  };
  static const uint8_t sig_apply_list[16] = {
    0x48, 0x8b, 0xc4, 0x4c, 0x89, 0x40, 0x18, 0x48,
    0x89, 0x50, 0x10, 0x53, 0x57, 0x48, 0x81, 0xec
  };
  const SjWin64ClientRvas *C = g_cli_rvas;
  uintptr_t o_apply = 0, o_apply2 = 0;

  if (!sj_opt_verify_bytes(C->shader_apply_uniforms, sig_apply_uniforms, sizeof(sig_apply_uniforms), "cShader::ApplyUniforms") ||
      !sj_opt_verify_bytes(C->shader_apply_list, sig_apply_list, sizeof(sig_apply_list), "cShader::ApplyUniformList") ||
      !sj_opt_verify_vtable_slot(C->vtbl_shader_1, 0, C->shader_apply_uniforms, "cShader::ApplyUniforms_vt1")) {
    return 0;
  }

  g_iat_glUniform1f        = (gl_uniform1f_fn *)(g_opt_exe_base + C->iat_glUniform1f);
  g_iat_glUniform2fv       = (gl_uniform_fv_fn *)(g_opt_exe_base + C->iat_glUniform2fv);
  g_iat_glUniform3fv       = (gl_uniform_fv_fn *)(g_opt_exe_base + C->iat_glUniform3fv);
  g_iat_glUniform4fv       = (gl_uniform_fv_fn *)(g_opt_exe_base + C->iat_glUniform4fv);
  g_iat_glUniformMatrix2fv = (gl_uniform_mat_fv_fn *)(g_opt_exe_base + C->iat_glUniformMatrix2fv);
  g_iat_glUniformMatrix3fv = (gl_uniform_mat_fv_fn *)(g_opt_exe_base + C->iat_glUniformMatrix3fv);
  g_iat_glUniformMatrix4fv = (gl_uniform_mat_fv_fn *)(g_opt_exe_base + C->iat_glUniformMatrix4fv);
  g_iat_glUniform1fv       = (gl_uniform_fv_fn *)(g_opt_exe_base + C->iat_glUniform1fv);
  g_iat_glUseProgram       = (gl_use_program_fn *)(g_opt_exe_base + C->iat_glUseProgram);

  if (!*g_iat_glUniform1f || !*g_iat_glUniform2fv || !*g_iat_glUniform3fv ||
      !*g_iat_glUniform4fv || !*g_iat_glUniformMatrix2fv || !*g_iat_glUniformMatrix3fv ||
      !*g_iat_glUniformMatrix4fv || !*g_iat_glUniform1fv || !*g_iat_glUseProgram) {
    if (g_opt_log)
      g_opt_log("EngineOpt skip UniformCache: unresolved GLESv2 IAT slot");
    return 0;
  }

  memset(&g_uc_val_cache, 0, sizeof(g_uc_val_cache));
  memset(&g_uc_slot_cache, 0, sizeof(g_uc_slot_cache));
  g_orig_apply_uniform_list = (apply_uniform_list_fn)(g_opt_exe_base + C->shader_apply_list);

  if (!sj_opt_patch_vtable_slot(C->vtbl_shader_1, 0, C->shader_apply_uniforms,
                                (uintptr_t)sj_apply_uniforms_hook, &o_apply,
                                "cShader::ApplyUniforms_vt1")) {
    return 0;
  }
  g_orig_apply_uniforms = (apply_uniforms_fn)o_apply;

  /* Patch derived shader vtable sharing cShader::ApplyUniforms. */
  if (sj_opt_verify_vtable_slot(C->vtbl_shader_2, 0, C->shader_apply_uniforms, "cShader::ApplyUniforms_vt2")) {
    sj_opt_patch_vtable_slot(C->vtbl_shader_2, 0, C->shader_apply_uniforms,
                             (uintptr_t)sj_apply_uniforms_hook, &o_apply2,
                             "cShader::ApplyUniforms_vt2");
  }

  return 1;
}

/* Opt 8B, AnimMeshCache, and AnimTween share one DrawAnimFrame detour.
   Install AnimMeshCache BEFORE AnimTween so sj_mesh_checks[] verifies the
   pristine mesh_matrix prologue before AnimTween detours it. */
static int sj_install_draw_anim(int trim, int mesh, int want_tween)
{
  uintptr_t orig = 0;
  int tween = 0;
  const uintptr_t draw = g_cli_rvas->draw_anim_frame;
  if (!sj_opt_verify_bytes(draw, sj_sig_draw_anim_frame, sizeof(sj_sig_draw_anim_frame), "DrawAnimFrame"))
    return 0;
  if (mesh) mesh = sj_mesh_install();
  if (want_tween)
    tween = g_tween_installed ? 1 : sj_install_opt10_anim_tween();
  if (trim && g_fastanim_tls_idx == TLS_OUT_OF_INDEXES)
    g_fastanim_tls_idx = TlsAlloc();
  if (!mesh && !tween && g_fastanim_tls_idx == TLS_OUT_OF_INDEXES) return 0;
  if (!sj_opt_install_detour(draw, sj_sig_draw_anim_frame, sizeof(sj_sig_draw_anim_frame),
                             sizeof(g_draw_redirect),
                             (uintptr_t)sj_draw_anim_frame_hook, &orig, "DrawAnimFrame")) {
    if (trim && g_fastanim_tls_idx != TLS_OUT_OF_INDEXES) TlsFree(g_fastanim_tls_idx);
    g_fastanim_tls_idx = TLS_OUT_OF_INDEXES;
    return 0;
  }
  g_orig_draw_anim_frame = (draw_anim_frame_fn)orig;
  memcpy(g_draw_redirect, (const void *)(g_opt_exe_base + draw), sizeof(g_draw_redirect));
  g_mesh_enabled = mesh;
  if (tween) {
    g_tween_draw_hooked = 1;
    if (mesh && g_orig_mesh_matrix &&
        g_mesh_api.matrix == (void *)(g_opt_exe_base + g_cli_rvas->mesh_matrix)) {
      g_mesh_api.matrix = (void (*)(void *, const uint8_t *, void *, void *, const void *))g_orig_mesh_matrix;
    }
  }
  if (mesh && g_mesh_siblings && !sj_opt_env_is_disabled("STARVEJIT_DST_ANIM_CHILD_ADVANCE")) {
    g_mesh_child_advance = sj_install_child_advance();
    if (g_opt_log)
      g_opt_log("AnimMeshCache child_advance=%s", g_mesh_child_advance ? "ON" : "SKIP");
  }
  return trim && (g_fastanim_tls_idx != TLS_OUT_OF_INDEXES);
}

/* =========================================================================
** Public Entrypoints (Client-Only Hooks: Opt 3, Opt 7, Opt 8, Opt 9, Opt 10)
** ========================================================================= */

#ifdef STARVEJIT_WIN64_CLI_UNIT_TEST
static const void *g_sj_test_handoff_fail_site = NULL;
#endif

static BOOL sj_handoff_virtual_protect(void *addr, size_t len, DWORD new_prot, DWORD *old_prot)
{
#ifdef STARVEJIT_WIN64_CLI_UNIT_TEST
  if (g_sj_test_handoff_fail_site != NULL && addr == g_sj_test_handoff_fail_site) {
    SetLastError(ERROR_ACCESS_DENIED);
    return FALSE;
  }
#endif
  return VirtualProtect(addr, len, new_prot, old_prot);
}

int sj_dst_opt_win64_yield_draw_anim_frame(void)
{
  typedef struct SjHandoffSite {
    uint8_t       *addr;
    const uint8_t *expected;
    const uint8_t *orig_bytes;
    size_t         len;
    const char    *name;
    DWORD          old_prot;
  } SjHandoffSite;

  SjHandoffSite sites[3];
  size_t nsites = 0, i;
  int has_draw, has_child, has_matrix;

  if (!g_opt_exe_base || !g_cli_rvas)
    return 0;

  has_draw   = (g_orig_draw_anim_frame != NULL && g_draw_redirect[0] != 0);
  has_child  = (has_draw && g_mesh_child_advance != 0);
  has_matrix = (g_orig_mesh_matrix != NULL && g_matrix_redirect[0] != 0);

  if (!has_draw && !has_child && !has_matrix)
    return InterlockedCompareExchange(&g_tween_yielded, 0, 0) ? 1 : 0;

  if (has_draw) {
    sites[nsites].addr       = (uint8_t *)(g_opt_exe_base + g_cli_rvas->draw_anim_frame);
    sites[nsites].expected   = g_draw_redirect;
    sites[nsites].orig_bytes = sj_sig_draw_anim_frame;
    sites[nsites].len        = sizeof(g_draw_redirect);
    sites[nsites].name       = "DrawAnimFrame";
    sites[nsites].old_prot   = 0;
    nsites++;
  }
  if (has_child) {
    sites[nsites].addr       = (uint8_t *)(g_opt_exe_base + g_cli_rvas->mesh_child_loop);
    sites[nsites].expected   = g_child_step;
    sites[nsites].orig_bytes = sj_sig_mesh_child_loop;
    sites[nsites].len        = sizeof(g_child_step);
    sites[nsites].name       = "ChildAnimLoop";
    sites[nsites].old_prot   = 0;
    nsites++;
  }
  if (has_matrix) {
    sites[nsites].addr       = (uint8_t *)(g_opt_exe_base + g_cli_rvas->mesh_matrix);
    sites[nsites].expected   = g_matrix_redirect;
    sites[nsites].orig_bytes = sj_anim_tween_checks[SJ_CHECK_ANIM_TWEEN_MESH_MATRIX].sig;
    sites[nsites].len        = sizeof(g_matrix_redirect);
    sites[nsites].name       = "MeshMatrix";
    sites[nsites].old_prot   = 0;
    nsites++;
  }

  /* Phase 1: validate our redirect bytes on every owned site before changing
     any page protection or instruction byte. */
  for (i = 0; i < nsites; i++) {
    if (memcmp(sites[i].addr, sites[i].expected, sites[i].len) != 0) {
      if (g_opt_log)
        g_opt_log("Renderer handoff refused: %s prologue modified externally", sites[i].name);
      return 0;
    }
  }

  /* Phase 2: open RWX access on every owned site first; roll back in reverse
     order (safe even when two sites share one 4 KB page) if any step fails. */
  for (i = 0; i < nsites; i++) {
    if (!sj_handoff_virtual_protect(sites[i].addr, sites[i].len,
                                    PAGE_EXECUTE_READWRITE, &sites[i].old_prot)) {
      if (g_opt_log)
        g_opt_log("%s handoff failed (err=%lu)", sites[i].name, (unsigned long)GetLastError());
      while (i > 0) {
        DWORD ignored = 0;
        i--;
        if (!VirtualProtect(sites[i].addr, sites[i].len, sites[i].old_prot, &ignored) && g_opt_log)
          g_opt_log("%s rollback protection failed (err=%lu)",
                    sites[i].name, (unsigned long)GetLastError());
      }
      return 0;
    }
  }

  /* Phase 3: restore original instruction bytes, flush icache, and restore
     protections in reverse acquisition order before publishing state flags. */
  for (i = nsites; i > 0; i--) {
    SjHandoffSite *s = &sites[i - 1];
    memcpy(s->addr, s->orig_bytes, s->len);
    if (!FlushInstructionCache(GetCurrentProcess(), s->addr, s->len) && g_opt_log)
      g_opt_log("%s flush failed (err=%lu)", s->name, (unsigned long)GetLastError());
  }
  for (i = nsites; i > 0; i--) {
    DWORD ignored = 0;
    SjHandoffSite *s = &sites[i - 1];
    if (!VirtualProtect(s->addr, s->len, s->old_prot, &ignored) && g_opt_log)
      g_opt_log("%s restore protection failed (err=%lu)", s->name, (unsigned long)GetLastError());
  }

  /* Keep the original trampolines valid for any draw already in flight. */
  if (has_matrix)
    g_matrix_redirect[0] = 0;
  if (has_child)
    g_mesh_child_advance = 0;
  if (has_draw)
    g_draw_redirect[0] = 0;
  InterlockedExchange(&g_tween_yielded, 1);
  if (InterlockedExchange(&g_mesh_enabled, 0))
    sj_mesh_clear_sources();
  if (g_fastanim_tls_idx != TLS_OUT_OF_INDEXES)
    TlsSetValue(g_fastanim_tls_idx, (LPVOID)0);
  if (g_opt_log)
    g_opt_log("Client BoneTrim/AnimMeshCache/AnimTween: yielded renderer hooks for native animation plugin");
  return 1;
}

void sj_dst_opt_win64_on_lua_close(lua_State *L)
{
  if (!g_opt_exe_base)
    return;
  if (L == NULL || g_pace_sim_L == L) {
    sj_playback_on_sim(NULL);
    sj_pace_clear_sim_ref();
    sj_pace_reset_join_state();
    if (g_opt3_ready && g_pending.active) {
      int can_dealloc = 0;
      if (g_pending.rm != NULL && g_pending.peer != NULL &&
          *SJ_ABI_PTR(void *const, g_pending.rm, SJ_WCLI_WIN_OFF_RM3_RAKPEER) == g_pending.peer &&
          sj_rakpeer_is_active(g_pending.peer)) {
        can_dealloc = 1;
      }
      sj_pending_release(can_dealloc);
    }
  }
}

static void sj_dst_opt_win64_install_with_rvas(uintptr_t exe_base,
                                               const SjWin64ClientRvas *C,
                                               sj_dst_opt_log_fn log_fn)
{
  LARGE_INTEGER freq;
  int opt3_pace = 0, opt3_phys_defer = 0;
  int opt7_bloom = 0;
  int opt8_uc = 0, opt8_bones = 0;
  int opt9_fps = 0, opt10_tween = 0;
  int want_opt3, want_opt7, want_opt8;
  int want_mesh, want_release, release = 0;
  const char *budget_env;

  if (!exe_base || !C)
    return;

  g_cli_rvas = C;
  g_opt_exe_base = exe_base;
  g_opt_log = log_fn;

  if (sj_opt_env_is_disabled("STARVEJIT_DST_ENGINE_OPT")) {
    if (g_opt_log)
      g_opt_log("Client render/net opts: disabled (STARVEJIT_DST_ENGINE_OPT=0)");
    return;
  }

  QueryPerformanceFrequency(&freq);
  g_qpc_freq = (freq.QuadPart > 0) ? (int64_t)freq.QuadPart : 10000000LL;

  want_opt7 = !sj_opt_env_is_disabled("STARVEJIT_DST_OPT_BLOOM_CULL");
  want_opt8 = !sj_opt_env_is_disabled("STARVEJIT_DST_OPT_UNIFORM_CACHE");
  want_mesh = sj_opt_env_is_enabled("STARVEJIT_DST_OPT_ANIM_MESH_CACHE");

  g_client_net_budget_ms = 5.0;
  g_net_budget_base_ms = 5.0;
  g_net_budget_env_explicit = 0;
  budget_env = getenv("STARVEJIT_DST_CLIENT_NET_BUDGET_MS");
  if (budget_env && budget_env[0] != '\0') {
    char *endp = NULL;
    double val = strtod(budget_env, &endp);
    g_net_budget_env_explicit = 1;
    if (endp != budget_env && val > 0.0 && val < 10000.0) {
      g_client_net_budget_ms = val;
      g_net_budget_base_ms = val;
    } else {
      g_client_net_budget_ms = 0.0;
      g_net_budget_base_ms = 0.0;
    }
  }
  want_opt3 = (g_client_net_budget_ms > 0.0);

  want_release = sj_opt_env_is_enabled("STARVEJIT_DST_OPT_RENDERBUFFER_RELEASE");
  if (want_release)
    release = sj_install_renderbuffer_release();
  if (want_opt3)
    opt3_pace = sj_install_opt3_net_pacing(&opt3_phys_defer);
  opt9_fps = sj_install_opt9_fps_unlock();
  if (want_opt7)
    opt7_bloom = sj_install_opt7_bloom_cull();
  if (want_opt8)
    opt8_uc = sj_install_opt8_uniform_cache();
  opt8_bones = sj_install_draw_anim(opt8_uc, want_mesh, 1);
  opt10_tween = (g_tween_installed && g_tween_draw_hooked);
  if (opt3_pace || opt9_fps || opt10_tween)
    sj_dst_opt_win64_server_set_sim_gc_cb(sj_client_on_sim_update_gc);

  sj_opt_seal_island();

  if (g_opt_log) {
    char pace_buf[48];
    char fps_buf[32];
    const char *tween_str = "SKIP";
    int fmode = (int)InterlockedCompareExchange(&g_fps_target_mode, 0, 0);
    int tmode = (int)InterlockedCompareExchange(&g_tween_mode, 0, 0);

    if (!want_opt3)
      snprintf(pace_buf, sizeof(pace_buf), "OFF");
    else if (opt3_pace)
      snprintf(pace_buf, sizeof(pace_buf), "%.1fms%s",
               g_client_net_budget_ms, opt3_phys_defer ? "+PhysDefer" : "");
    else
      snprintf(pace_buf, sizeof(pace_buf), "SKIP");

    if (!opt9_fps)
      snprintf(fps_buf, sizeof(fps_buf), "SKIP");
    else if (fmode == SJ_FPS_MODE_AUTO)
      snprintf(fps_buf, sizeof(fps_buf), "AUTO(%dHz)", (int)sj_load_control(&g_fps_monitor_hz));
    else if (fmode == SJ_FPS_MODE_UNCAPPED)
      snprintf(fps_buf, sizeof(fps_buf), "UNCAPPED");
    else
      snprintf(fps_buf, sizeof(fps_buf), "%d", fmode);

    if (g_tween_env_locked && tmode == SJ_TWEEN_MODE_OFF)
      tween_str = "OFF";
    else if (g_tween_installed && g_tween_draw_hooked)
      tween_str = (tmode == SJ_TWEEN_MODE_ON) ? "ON" : "AUTO";

    g_opt_log("Client render/net opts: NetPace=%s BloomCull=%s UniformCache=%s%s AnimMeshCache=%s RenderbufferRelease=%s FpsUnlock=%s AnimTween=%s",
              pace_buf,
              !want_opt7 ? "OFF" : (opt7_bloom ? "ON" : "SKIP"),
              !want_opt8 ? "OFF" : (opt8_uc    ? "ON" : "SKIP"),
              (want_opt8 && opt8_uc && opt8_bones) ? "+BoneTrim" : "",
              !want_mesh ? "OFF" : (g_mesh_enabled ? "ON" : "SKIP"),
              !want_release ? "OFF" : (release ? "ON" : "SKIP"),
              fps_buf,
              tween_str);
  }
}

void sj_dst_opt_win64_install_pe(uintptr_t exe_base, uint32_t timestamp,
                                 uint32_t size_of_image, uintptr_t entry_point,
                                 int is_client, sj_dst_opt_log_fn log_fn)
{
  const SjWin64ClientRvas *C;
  if (!exe_base || !is_client)
    return;
  C = sj_dst_win64_client_rvas_for_pe(timestamp, size_of_image, entry_point);
  sj_dst_opt_win64_install_with_rvas(exe_base, C, log_fn);
}

void sj_dst_opt_win64_install(uintptr_t exe_base, int is_client,
                              sj_dst_opt_log_fn log_fn)
{
  const IMAGE_DOS_HEADER *dos;
  const IMAGE_NT_HEADERS64 *nt;
  if (!exe_base || !is_client)
    return;
  dos = (const IMAGE_DOS_HEADER *)exe_base;
  if (dos->e_magic == IMAGE_DOS_SIGNATURE) {
    nt = (const IMAGE_NT_HEADERS64 *)(exe_base + (uintptr_t)dos->e_lfanew);
    if (nt->Signature == IMAGE_NT_SIGNATURE &&
        nt->FileHeader.Machine == IMAGE_FILE_MACHINE_AMD64) {
      sj_dst_opt_win64_install_pe(
          exe_base, nt->FileHeader.TimeDateStamp,
          nt->OptionalHeader.SizeOfImage,
          nt->OptionalHeader.AddressOfEntryPoint, is_client, log_fn);
      return;
    }
  }
#ifdef STARVEJIT_WIN64_CLI_UNIT_TEST
  sj_dst_opt_win64_install_with_rvas(exe_base, &g_sj_win64_client_rvas_active, log_fn);
#endif
}

#endif /* !SJ_BULLET_ADJ_UNIT_TEST */
