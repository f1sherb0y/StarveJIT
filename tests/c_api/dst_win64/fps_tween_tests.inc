/*
** Win64 Client Integration Tests for Phase 1 (Opt 9: FPS Unlock, EGL VSync IAT,
** Adaptive NetPace/GC Budgets) and Phase 2 (Opt 10: Native C++ Sub-Frame
** Animation Tweening across CPU mesh_matrix, FastAnim u_bones, Child Attachments,
** and Plugin Handoff).
*/

static int     g_mock_egl_swap_calls = 0;
static int     g_mock_egl_iv_calls = 0;
static int     g_mock_egl_fail_remaining = 0;
static int32_t g_mock_egl_last_iv = -99;
static int32_t g_mock_egl_hw_iv = 1;
static void   *g_mock_egl_last_dpy = NULL;

static unsigned int mock_egl_swap_buffers(void *dpy, void *surface)
{
  (void)surface;
  g_mock_egl_swap_calls++;
  g_mock_egl_last_dpy = dpy;
  return 1U;
}

static unsigned int mock_egl_swap_interval(void *dpy, int32_t interval)
{
  g_mock_egl_iv_calls++;
  g_mock_egl_last_dpy = dpy;
  g_mock_egl_last_iv = interval;
  if (g_mock_egl_fail_remaining > 0) {
    g_mock_egl_fail_remaining--;
    return 0U;
  }
  g_mock_egl_hw_iv = interval;
  return 1U;
}

static void populate_render_checks(uint8_t *image, const SjRenderCheck *checks, size_t n)
{
  size_t i;
  for (i = 0; i < n; i++)
    memcpy(image + checks[i].rva, checks[i].sig, sizeof(checks[i].sig));
}

static void test_opt9_fps_unlock_and_egl_hooks(void)
{
  static const uint8_t sim_update[] = { SJ_WCLI_SIG_SIM_UPDATE };
  uintptr_t saved_base = g_opt_exe_base;
  double saved_net_budget = g_client_net_budget_ms;
  int saved_net_explicit = g_net_budget_env_explicit;
  double saved_net_base = g_net_budget_base_ms;
  uint8_t *image = (uint8_t *)VirtualAlloc(NULL, g_cli_rvas->size_of_image,
                                           MEM_RESERVE | MEM_COMMIT,
                                           PAGE_EXECUTE_READWRITE);
  egl_swap_buffers_fn  *iat_swap;
  egl_swap_interval_fn *iat_iv;
  uint8_t mock_game[0x240];
  uint8_t mock_sim[0x100];
  void *game_p = mock_game;
  SjWin64ClientFpsStatus st;

  CHECK(image != NULL);
  if (!image)
    return;

  memset(mock_game, 0, sizeof(mock_game));
  memset(mock_sim, 0, sizeof(mock_sim));
  *(float *)(mock_game + 0x1d0) = 1.0f / 60.0f;
  mock_game[0x1d4] = 0; /* Netbook OFF */
  memcpy(mock_sim + 0xb8, &game_p, sizeof(game_p));

  g_opt_exe_base = (uintptr_t)image;
  g_net_budget_env_explicit = 0;
  g_net_budget_base_ms = 5.0;
  g_client_net_budget_ms = 5.0;
  mock_clock_reset(1000000LL);
  g_sj_test_win_override = 1;
  g_sj_test_monitor_hz = 165;
  g_sj_test_is_minimized = 0;
  g_mock_egl_swap_calls = 0;
  g_mock_egl_iv_calls = 0;
  g_mock_egl_fail_remaining = 0;
  g_mock_egl_last_iv = -99;
  g_mock_egl_hw_iv = 1;

  /* 0. With unlocker disabled (g_fps_installed == 0), set_target_fps MUST fail
        without mutating stored target_fps_mode or turning Auto tweening on! */
  g_fps_installed = 0;
  InterlockedExchange(&g_fps_target_mode, SJ_FPS_MODE_STOCK);
  CHECK_EQ(sj_dst_opt_win64_set_target_fps(144, 1), 0);
  sj_dst_opt_win64_get_fps_status(&st);
  CHECK_EQ(st.fps_installed, 0);
  CHECK_EQ(st.target_fps_mode, SJ_FPS_MODE_STOCK);
  CHECK(sj_fabsf(st.effective_fps - 60.0f) < 1e-4f);
  CHECK_EQ(st.tween_active, 0);

  populate_render_checks(image, sj_fps_unlock_checks,
                         sizeof(sj_fps_unlock_checks) / sizeof(sj_fps_unlock_checks[0]));
  iat_swap = (egl_swap_buffers_fn *)(image + g_cli_rvas->iat_eglSwapBuffers);
  iat_iv   = (egl_swap_interval_fn *)(image + g_cli_rvas->iat_eglSwapInterval);
  *iat_swap = mock_egl_swap_buffers;
  *iat_iv   = mock_egl_swap_interval;

  /* Provide valid simulation anchors so a reintroduced pacer cannot
     silently skip installation on an incomplete mock image. */
  populate_render_checks(image, sj_anim_tween_checks,
                         sizeof(sj_anim_tween_checks) / sizeof(sj_anim_tween_checks[0]));
  memcpy(image + g_cli_rvas->sim_update, sim_update, sizeof(sim_update));
  CHECK_EQ(_putenv("STARVEJIT_DST_OPT_SIM_CATCHUP_PACE=1"), 0);
  CHECK_EQ(sj_install_opt9_fps_unlock(), 1);
  CHECK_EQ(_putenv("STARVEJIT_DST_OPT_SIM_CATCHUP_PACE="), 0);
  CHECK(*iat_swap == sj_egl_swap_buffers_hook);
  CHECK(memcmp(image + g_cli_rvas->sim_update, sim_update, sizeof(sim_update)) == 0);

  /* 1. Default 60 FPS: zero eglSwapInterval calls and stock [cGame+0x1d0] untouched */
  sj_client_on_sim_update_gc(mock_sim, g_test_L);
  mock_clock_advance_ms(16.67);
  (*iat_swap)((void *)0xD1, (void *)0x51);
  CHECK_EQ(g_mock_egl_swap_calls, 1);
  CHECK_EQ(g_mock_egl_iv_calls, 0);
  CHECK(sj_fabsf(*(float *)(mock_game + 0x1d0) - (1.0f / 60.0f)) < 1e-6f);
  CHECK(sj_fabsf((float)g_client_net_budget_ms - 5.0f) < 1e-5f);
  CHECK(sj_fabsf(sj_dst_opt_win64_get_gc_budget_scale() - 1.0f) < 1e-5f);

  /* The stock foreground setting must also throttle when minimized, without
     taking ownership of the driver's stock swap interval. */
  g_sj_test_is_minimized = 1;
  sj_client_on_sim_update_gc(mock_sim, g_test_L);
  (*iat_swap)((void *)0xD1, (void *)0x51);
  sj_dst_opt_win64_get_fps_status(&st);
  CHECK(sj_fabsf(st.effective_fps - 30.0f) < 1e-4f);
  CHECK(sj_fabsf(*(float *)(mock_game + 0x1d0) - (1.0f / 30.0f)) < 1e-6f);
  g_sj_test_is_minimized = 0;
  sj_client_on_sim_update_gc(mock_sim, g_test_L);
  (*iat_swap)((void *)0xD1, (void *)0x51);
  CHECK(sj_fabsf(*(float *)(mock_game + 0x1d0) - (1.0f / 60.0f)) < 1e-6f);
  CHECK_EQ(g_mock_egl_iv_calls, 0);

  /* 2. Unlock to 144 FPS: [cGame+0x1d0] = 1/144, eglSwapInterval(0) called ONCE,
        and NetPace + GC budgets scale proportionally */
  CHECK_EQ(sj_dst_opt_win64_set_target_fps(144, 1), 1);
  sj_client_on_sim_update_gc(mock_sim, g_test_L);
  CHECK(sj_fabsf(*(float *)(mock_game + 0x1d0) - (1.0f / 144.0f)) < 1e-6f);
  CHECK(sj_fabsf((float)g_client_net_budget_ms - (5.0f * 60.0f / 144.0f)) < 1e-4f);
  CHECK(sj_fabsf(sj_dst_opt_win64_get_gc_budget_scale() - (60.0f / 144.0f)) < 1e-4f);

  mock_clock_advance_ms(6.94);
  (*iat_swap)((void *)0xD1, (void *)0x51);
  CHECK_EQ(g_mock_egl_iv_calls, 1);
  CHECK_EQ(g_mock_egl_last_iv, 0);
  /* Second frame on same surface does NOT spam eglSwapInterval */
  mock_clock_advance_ms(6.94);
  (*iat_swap)((void *)0xD1, (void *)0x51);
  CHECK_EQ(g_mock_egl_iv_calls, 1);

  /* 3. Windowed/Fullscreen surface recreation (0x51 -> 0x52) re-applies swap interval */
  mock_clock_advance_ms(6.94);
  (*iat_swap)((void *)0xD1, (void *)0x52);
  CHECK_EQ(g_mock_egl_iv_calls, 2);
  CHECK_EQ(g_mock_egl_last_iv, 0);

  /* 4. Match Monitor VSync (-1) on 165 Hz monitor */
  CHECK_EQ(sj_dst_opt_win64_set_target_fps(SJ_FPS_MODE_AUTO, 1), 1);
  sj_client_on_sim_update_gc(mock_sim, g_test_L);
  (*iat_swap)((void *)0xD1, (void *)0x52);
  CHECK(sj_fabsf(*(float *)(mock_game + 0x1d0) - (1.0f / 171.0f)) < 1e-6f);
  CHECK_EQ(g_mock_egl_iv_calls, 3);
  CHECK_EQ(g_mock_egl_last_iv, 1);

  sj_dst_opt_win64_get_fps_status(&st);
  CHECK_EQ(st.fps_installed, 1);
  CHECK_EQ(st.target_fps_mode, SJ_FPS_MODE_AUTO);
  CHECK_EQ(st.monitor_hz, 165);
  CHECK_EQ(st.swap_interval, 1);
  CHECK(sj_fabsf(st.effective_fps - 165.0f) < 1e-4f);

  /* 5. Reconfiguring an iconic ANGLE surface can stall the next frame.
        Throttle in cGame and leave the live swap interval alone. */
  CHECK_EQ(sj_dst_opt_win64_set_target_fps(144, 1), 1);
  (*iat_swap)((void *)0xD1, (void *)0x52);
  CHECK_EQ(g_mock_egl_hw_iv, 0);
  int before_minimize = g_mock_egl_iv_calls;
  g_sj_test_is_minimized = 1;
  sj_client_on_sim_update_gc(mock_sim, g_test_L);
  (*iat_swap)((void *)0xD1, (void *)0x52);
  CHECK(sj_fabsf(*(float *)(mock_game + 0x1d0) - (1.0f / 30.0f)) < 1e-6f);
  sj_dst_opt_win64_get_fps_status(&st);
  CHECK_EQ(st.swap_interval, 0);
  CHECK_EQ(st.applied_swap_interval, 0);
  CHECK_EQ(g_mock_egl_iv_calls, before_minimize);

  g_sj_test_is_minimized = 0;
  sj_client_on_sim_update_gc(mock_sim, g_test_L);
  (*iat_swap)((void *)0xD1, (void *)0x52);
  CHECK(sj_fabsf(*(float *)(mock_game + 0x1d0) - (1.0f / 144.0f)) < 1e-6f);
  CHECK_EQ(g_mock_egl_last_iv, 0);
  CHECK_EQ(g_mock_egl_iv_calls, before_minimize);

  /* A new mode picked while minimized is applied once after restore. */
  g_sj_test_is_minimized = 1;
  CHECK_EQ(sj_dst_opt_win64_set_target_fps(SJ_FPS_MODE_AUTO, 1), 1);
  (*iat_swap)((void *)0xD1, (void *)0x52);
  sj_dst_opt_win64_get_fps_status(&st);
  CHECK_EQ(st.swap_interval, 1);
  CHECK_EQ(st.applied_swap_interval, 0);
  CHECK_EQ(st.swap_interval_failed, 0);
  CHECK_EQ(g_mock_egl_iv_calls, before_minimize);
  g_sj_test_is_minimized = 0;
  sj_client_on_sim_update_gc(mock_sim, g_test_L);
  (*iat_swap)((void *)0xD1, (void *)0x52);
  CHECK_EQ(g_mock_egl_hw_iv, 1);
  CHECK_EQ(g_mock_egl_iv_calls, before_minimize + 1);
  CHECK_EQ(sj_dst_opt_win64_set_target_fps(144, 1), 1);
  (*iat_swap)((void *)0xD1, (void *)0x52);

  /* 6. Netbook Mode ([cGame+0x1d4] = 1) restores 30 FPS; returning to stock 60
        restores [cGame+0x1d0] = 1/60 and eglSwapInterval(1) */
  mock_game[0x1d4] = 1;
  sj_client_on_sim_update_gc(mock_sim, g_test_L);
  (*iat_swap)((void *)0xD1, (void *)0x52);
  CHECK(sj_fabsf(*(float *)(mock_game + 0x1d0) - (1.0f / 30.0f)) < 1e-6f);
  CHECK_EQ(g_mock_egl_last_iv, 1);

  mock_game[0x1d4] = 0;
  CHECK_EQ(sj_dst_opt_win64_set_target_fps(60, 1), 1);
  sj_client_on_sim_update_gc(mock_sim, g_test_L);
  (*iat_swap)((void *)0xD1, (void *)0x52);
  CHECK(sj_fabsf(*(float *)(mock_game + 0x1d0) - (1.0f / 60.0f)) < 1e-6f);
  CHECK_EQ(g_mock_egl_last_iv, 1);
  CHECK(sj_fabsf((float)g_client_net_budget_ms - 5.0f) < 1e-5f);

  /* 7. Env-lock precedence: STARVEJIT_DST_CLIENT_FPS locks out Lua overrides */
  g_fps_env_locked = 1;
  CHECK_EQ(sj_dst_opt_win64_set_target_fps(240, 1), 0);
  sj_dst_opt_win64_get_fps_status(&st);
  CHECK_EQ(st.fps_env_locked, 1);
  CHECK_EQ(st.target_fps_mode, 60);
  /* Internal (from_lua=0) call still permitted */
  CHECK_EQ(sj_dst_opt_win64_set_target_fps(120, 0), 1);
  CHECK_EQ(sj_dst_opt_win64_set_target_fps(60, 0), 1);
  g_fps_env_locked = 0;

  /* 8. Failed eglSwapInterval handling: transient override failure retries and
        commits only after EGL_TRUE; failed restore retries; persistent failure
        caps at SJ_EGL_SWAP_IV_MAX_RETRIES and resets on surface recreation! */
  g_mock_egl_iv_calls = 0;
  g_mock_egl_hw_iv = 1;
  g_mock_egl_fail_remaining = 1;
  CHECK_EQ(sj_dst_opt_win64_set_target_fps(144, 1), 1);
  /* Swap 1: eglSwapInterval(0) fails -> NOT cached, swap_interval_failed=1 */
  (*iat_swap)((void *)0xD1, (void *)0x52);
  sj_dst_opt_win64_get_fps_status(&st);
  CHECK_EQ(g_mock_egl_iv_calls, 1);
  CHECK_EQ(g_mock_egl_hw_iv, 1);
  CHECK_EQ(st.swap_interval_failed, 1);
  CHECK_EQ(st.applied_swap_interval, 1);
  /* Swap 2..5: retries once on Swap 2 -> succeeds, cached as 0, no further spam */
  (*iat_swap)((void *)0xD1, (void *)0x52);
  (*iat_swap)((void *)0xD1, (void *)0x52);
  (*iat_swap)((void *)0xD1, (void *)0x52);
  sj_dst_opt_win64_get_fps_status(&st);
  CHECK_EQ(g_mock_egl_iv_calls, 2);
  CHECK_EQ(g_mock_egl_hw_iv, 0);
  CHECK_EQ(st.swap_interval_failed, 0);
  CHECK_EQ(st.applied_swap_interval, 0);

  /* Failed restore to VSync=1 retries cleanly on subsequent swap */
  g_mock_egl_fail_remaining = 1;
  CHECK_EQ(sj_dst_opt_win64_set_target_fps(60, 1), 1);
  (*iat_swap)((void *)0xD1, (void *)0x52);
  sj_dst_opt_win64_get_fps_status(&st);
  CHECK_EQ(g_mock_egl_hw_iv, 0);
  CHECK_EQ(st.swap_interval_failed, 1);
  CHECK_EQ(st.applied_swap_interval, 0);
  (*iat_swap)((void *)0xD1, (void *)0x52);
  sj_dst_opt_win64_get_fps_status(&st);
  CHECK_EQ(g_mock_egl_hw_iv, 1);
  CHECK_EQ(st.swap_interval_failed, 0);
  CHECK_EQ(st.applied_swap_interval, 1);

  /* Persistent driver failure caps at SJ_EGL_SWAP_IV_MAX_RETRIES, then new
     surface (0x53) resets retry budget and succeeds once driver accepts */
  g_mock_egl_iv_calls = 0;
  g_mock_egl_fail_remaining = 10;
  CHECK_EQ(sj_dst_opt_win64_set_target_fps(144, 1), 1);
  {
    int sw;
    for (sw = 0; sw < 6; sw++)
      (*iat_swap)((void *)0xD1, (void *)0x52);
  }
  sj_dst_opt_win64_get_fps_status(&st);
  CHECK_EQ(g_mock_egl_iv_calls, SJ_EGL_SWAP_IV_MAX_RETRIES);
  CHECK_EQ(st.swap_interval_failed, 1);
  g_mock_egl_fail_remaining = 0;
  (*iat_swap)((void *)0xD1, (void *)0x53); /* surface recreated */
  sj_dst_opt_win64_get_fps_status(&st);
  CHECK_EQ(g_mock_egl_iv_calls, SJ_EGL_SWAP_IV_MAX_RETRIES + 1);
  CHECK_EQ(g_mock_egl_hw_iv, 0);
  CHECK_EQ(st.swap_interval_failed, 0);
  CHECK_EQ(st.applied_swap_interval, 0);

  /* Same EGL surface. Minimized clients may stop presenting altogether.
     Either way, restoring the window starts a fresh, bounded request. */
  for (int present_minimized = 0; present_minimized <= 1; ++present_minimized) {
    CHECK_EQ(sj_dst_opt_win64_set_target_fps(SJ_FPS_MODE_AUTO, 1), 1);
    (*iat_swap)((void *)0xD1, (void *)0x53);
    CHECK_EQ(g_mock_egl_hw_iv, 1);
    g_mock_egl_iv_calls = 0;
    g_mock_egl_fail_remaining = SJ_EGL_SWAP_IV_MAX_RETRIES;
    CHECK_EQ(sj_dst_opt_win64_set_target_fps(144, 1), 1);
    for (int sw = 0; sw < SJ_EGL_SWAP_IV_MAX_RETRIES + 1; sw++)
      (*iat_swap)((void *)0xD1, (void *)0x53);
    sj_dst_opt_win64_get_fps_status(&st);
    CHECK_EQ(st.swap_interval_failed, 1);
    g_sj_test_is_minimized = 1;
    sj_client_on_sim_update_gc(mock_sim, g_test_L);
    if (present_minimized)
      (*iat_swap)((void *)0xD1, (void *)0x53);
    sj_dst_opt_win64_get_fps_status(&st);
    CHECK_EQ(st.swap_interval_failed, 0);
    CHECK_EQ(st.applied_swap_interval, 1);
    CHECK_EQ(g_mock_egl_iv_calls, SJ_EGL_SWAP_IV_MAX_RETRIES);
    g_sj_test_is_minimized = 0;
    sj_client_on_sim_update_gc(mock_sim, g_test_L);
    sj_dst_opt_win64_get_fps_status(&st);
    CHECK_EQ(st.swap_interval_failed, 0);
    (*iat_swap)((void *)0xD1, (void *)0x53);
    sj_dst_opt_win64_get_fps_status(&st);
    CHECK_EQ(st.swap_interval_failed, 0);
    CHECK_EQ(st.applied_swap_interval, 0);
    CHECK_EQ(g_mock_egl_hw_iv, 0);
    CHECK_EQ(g_mock_egl_iv_calls, SJ_EGL_SWAP_IV_MAX_RETRIES + 1);
  }

  /* Explicit cancellation of a failed restore also clears stale status. */
  g_mock_egl_fail_remaining = 1;
  CHECK_EQ(sj_dst_opt_win64_set_target_fps(60, 1), 1);
  (*iat_swap)((void *)0xD1, (void *)0x53);
  sj_dst_opt_win64_get_fps_status(&st);
  CHECK_EQ(st.swap_interval_failed, 1);
  CHECK_EQ(sj_dst_opt_win64_set_target_fps(144, 1), 1);
  (*iat_swap)((void *)0xD1, (void *)0x53);
  sj_dst_opt_win64_get_fps_status(&st);
  CHECK_EQ(st.swap_interval_failed, 0);
  CHECK_EQ(st.applied_swap_interval, 0);
  CHECK_EQ(g_mock_egl_iv_calls, SJ_EGL_SWAP_IV_MAX_RETRIES + 2);

  g_fps_installed = 0;
  g_fps_game_ptr = NULL;
  g_sj_test_win_override = 0;
  g_client_net_budget_ms = saved_net_budget;
  g_net_budget_env_explicit = saved_net_explicit;
  g_net_budget_base_ms = saved_net_base;
  g_opt_exe_base = saved_base;
  CHECK(VirtualFree(image, 0, MEM_RELEASE));
}

/* Mock original mesh_matrix & DrawAnimFrame for Phase 2 integration test */
static int   g_tween_test_orig_mat_calls = 0;
static float g_tween_test_captured_mat[16];
static float g_tween_test_child_mat[16];
static float g_tween_test_fastanim_bones[16];
static const uint8_t *g_tween_test_last_fast_frame = NULL;
static uintptr_t      g_tween_test_last_fast_a26 = 0;
static int   g_tween_test_do_child = 0;
static int   g_tween_test_do_opt_sibling = 0;
static uint8_t *g_tween_test_opt_sibling_ptr = NULL;
static const uint8_t *g_tween_test_opt_sibling_frame = NULL;
static void *g_tween_test_opt_sibling_build = NULL;
static uint8_t *g_tween_test_child_ptr = NULL;
static const uint8_t *g_tween_test_child_frame = NULL;
static void *g_tween_test_child_build = NULL;

static void mock_orig_mesh_matrix_fn(float *out, const uint8_t *el,
                                     const float *parent_mat, const float *off3,
                                     const float *float_off2)
{
  float a[6];
  (void)parent_mat; (void)off3; (void)float_off2;
  g_tween_test_orig_mat_calls++;
  sj_anim_element_decode_affine(el, a);
  memset(out, 0, 16 * sizeof(float));
  out[0] = a[0]; out[1] = a[2]; out[3] = a[4];
  out[4] = a[1]; out[5] = a[3]; out[7] = a[5];
  out[10] = 1.0f; out[15] = 1.0f;
}

static const uint32_t *mock_tween_mesh_symbol_fn(void *build, const void *sym,
                                                 uint32_t frame_num)
{
  static const uint32_t k_valid_range[6] = { 0, 0, 0, 6, 0, 0 };
  static const uint32_t k_empty_range[6] = { 0, 0, 0, 0, 0, 0 };
  uint32_t h = *(const uint32_t *)sym;
  (void)build; (void)frame_num;
  return (h == 0xDEAD0000U) ? k_empty_range : k_valid_range;
}

static void mock_tween_orig_draw_fn(
  void *a1, const uint8_t *frame, uintptr_t a3, uintptr_t a4,
  uintptr_t a5,  uintptr_t a6,  uintptr_t a7,  uintptr_t a8,
  uintptr_t a9,  uintptr_t a10, uintptr_t a11, uintptr_t a12,
  uintptr_t a13, uintptr_t a14, uintptr_t a15, uintptr_t a16,
  uintptr_t a17, uintptr_t a18, uintptr_t a19, uintptr_t a20,
  uintptr_t a21, uintptr_t a22, uintptr_t a23, uintptr_t a24,
  uintptr_t a25, uintptr_t a26)
{
  static const float k_zero2[2] = { 0.0f, 0.0f };
  const uint8_t *elems = *(const uint8_t *const *)(frame + 0x18);
  (void)a1; (void)a3; (void)a4; (void)a5; (void)a6; (void)a7; (void)a8;
  (void)a9; (void)a10; (void)a11; (void)a12; (void)a16; (void)a17; (void)a18;
  (void)a19; (void)a20; (void)a21; (void)a22; (void)a23; (void)a25;

  if (a24 != 0) {
    /* FastAnim path: record (frame, a26) and simulate SJ_FASTANIM_BONES_HASH upload */
    float orig_bones[16];
    const float *uploaded;
    g_tween_test_last_fast_frame = frame;
    g_tween_test_last_fast_a26 = a26;
    memset(orig_bones, 0, sizeof(orig_bones));
    if (g_orig_apply_uniforms != NULL) {
      uploaded = sj_tween_override_fastanim_bones(orig_bones, 4);
      memcpy(g_tween_test_fastanim_bones, uploaded, sizeof(g_tween_test_fastanim_bones));
    } else {
      /* UniformCache=0 fallback: DrawAnimFrame unpacks FP16 directly from `frame` */
      sj_anim_element_decode_affine(elems, g_tween_test_fastanim_bones);
    }
    return;
  }

  /* Per-element CPU path: invoke detoured mesh_matrix on element 0 */
  sj_mesh_matrix_hook(a26 ? g_tween_test_captured_mat : g_tween_test_child_mat,
                      elems,
                      (const float *)a13, (const float *)a14,
                      a15 ? (const float *)a15 : k_zero2);

  if (a26 && g_tween_test_do_opt_sibling && g_tween_test_opt_sibling_ptr) {
    static const float k_sib_off3[3] = { -5.0f, 12.0f, 0.0f };
    float saved_child_mat[16];
    uint32_t sib_drawn = 0;
    memcpy(saved_child_mat, g_tween_test_child_mat, sizeof(saved_child_mat));
    sj_draw_anim_frame_hook(
        a1, g_tween_test_opt_sibling_frame, 0, 0,
        (uintptr_t)(g_tween_test_opt_sibling_ptr + 0x70), 0, 0,
        (uintptr_t)g_tween_test_opt_sibling_build, 0, 0, 0, 0,
        (uintptr_t)g_tween_test_captured_mat, (uintptr_t)k_sib_off3,
        (uintptr_t)k_zero2, 0, 0, 0, 0, 0, 8, 1,
        (uintptr_t)&sib_drawn, 0, UINT32_MAX, 0);
    memcpy(g_tween_test_child_mat, saved_child_mat, sizeof(saved_child_mat));
  }

  if (a26 && g_tween_test_do_child && g_tween_test_child_ptr) {
    static const float k_child_off3[3] = { 2.0f, 3.0f, 0.0f };
    uint32_t child_drawn = 0;
    sj_draw_anim_frame_hook(
        a1, g_tween_test_child_frame, 0, 0,
        (uintptr_t)(g_tween_test_child_ptr + 0x70), 0, 0,
        (uintptr_t)g_tween_test_child_build, 0, 0, 0, 0,
        (uintptr_t)g_tween_test_captured_mat, (uintptr_t)k_child_off3,
        (uintptr_t)k_zero2, 0, 0, 0, 0, 0, 8, 1,
        (uintptr_t)&child_drawn, 0, UINT32_MAX, 0);
  }
}

static void encode_elem_helper(uint8_t *el, uint32_t lay, uint32_t sym, uint32_t frm,
                               float m00, float m10, float m01, float m11,
                               float tx, float ty)
{
  float a[6];
  memset(el, 0, SJ_TWEEN_ELEMENT_STRIDE);
  *(uint32_t *)(el + 0x00) = lay;
  *(uint32_t *)(el + 0x10) = sym;
  *(uint32_t *)(el + 0x20) = frm;
  a[0] = m00; a[1] = m10; a[2] = m01; a[3] = m11; a[4] = tx; a[5] = ty;
  sj_anim_element_encode_affine(el, a);
}

static void mock_set_pause(void *component, uint8_t paused)
{
  ((uint8_t *)component)[SJ_ANIM_WIN_OFF_PAUSED] = paused;
}

static void mock_set_speed(void *component, float rate)
{
  memcpy((uint8_t *)component + SJ_ANIM_WIN_OFF_DT_MULTIPLIER, &rate, sizeof(rate));
}

static void mock_while_paused(void *component, uint8_t allowed)
{
  ((uint8_t *)component)[SJ_ANIM_WIN_OFF_ANIMATE_WHILE_PAUSED] = allowed;
}

static void mock_read_playback(void *component, void *stream)
{
  /* The stock same-clip packet updates only the component's time and
     pause flag. The drawable normally catches up on the next tick. */
  memcpy((uint8_t *)component + SJ_ANIM_WIN_OFF_TIME, stream, sizeof(float));
  mock_set_pause(component, 1);
}

static void *mock_release_playback(void *component, unsigned flags)
{
  CHECK_EQ(flags, 1);
  return component;
}

static void test_opt10_anim_tween_cpu_fastanim_and_handoff(void)
{
  uintptr_t saved_base = g_opt_exe_base;
  uint8_t *saved_island = g_opt_island;
  size_t saved_island_used = g_opt_island_used;
  size_t saved_island_cap = g_opt_island_cap;
  draw_anim_frame_fn saved_orig_draw = g_orig_draw_anim_frame;
  uint8_t saved_draw_redir[sizeof(g_draw_redirect)];
  LONG saved_mesh_en = g_mesh_enabled;

  uint8_t *image = (uint8_t *)VirtualAlloc(NULL, g_cli_rvas->size_of_image,
                                           MEM_RESERVE | MEM_COMMIT,
                                           PAGE_EXECUTE_READWRITE);
  uint8_t anim_def[0x60];
  uint8_t frames[2 * SJ_TWEEN_FRAME_STRIDE];
  uint8_t elems_f0[2 * SJ_TWEEN_ELEMENT_STRIDE];
  uint8_t elems_f1[2 * SJ_TWEEN_ELEMENT_STRIDE];
  uint8_t render_anim[0x200];
  uint8_t drawable_obj[SJ_DRAWABLE_ANIM_WIN_OFF_UI + 1] = {0};

  uint8_t child_def[0x60];
  uint8_t child_frames[2 * SJ_TWEEN_FRAME_STRIDE];
  uint8_t child_el0[SJ_TWEEN_ELEMENT_STRIDE];
  uint8_t child_el1[SJ_TWEEN_ELEMENT_STRIDE];
  uint8_t child_obj[0x120];
  uint8_t dummy_build[0x40];
  uint32_t drawn = 0;
  float ty_bloom = 0.0f;
  SjWin64ClientFpsStatus st;

  CHECK(image != NULL);
  if (!image)
    return;

  memcpy(saved_draw_redir, g_draw_redirect, sizeof(saved_draw_redir));
  g_opt_exe_base = (uintptr_t)image;
  g_opt_island = NULL;
  g_opt_island_used = 0;
  g_opt_island_cap = 0;

  uintptr_t *anim_methods = (uintptr_t *)(image + g_cli_rvas->vtbl_comp_animstate);
  anim_methods[0] = (uintptr_t)image + g_cli_rvas->anim_release;
  anim_methods[20] = (uintptr_t)image + g_cli_rvas->anim_read_playback;
  populate_render_checks(image, sj_anim_tween_checks,
                         sizeof(sj_anim_tween_checks) / sizeof(sj_anim_tween_checks[0]));
  populate_render_checks(image, sj_mesh_checks,
                         sizeof(sj_mesh_checks) / sizeof(sj_mesh_checks[0]));
  populate_render_checks(image, sj_mesh_pass_checks,
                         sizeof(sj_mesh_pass_checks) / sizeof(sj_mesh_pass_checks[0]));
  populate_render_checks(image, sj_mesh_stencil_checks,
                         sizeof(sj_mesh_stencil_checks) / sizeof(sj_mesh_stencil_checks[0]));
  memcpy(image + g_cli_rvas->draw_anim_frame, sj_sig_draw_anim_frame,
         sizeof(sj_sig_draw_anim_frame));
  memcpy(image + g_cli_rvas->mesh_child_loop, sj_sig_mesh_child_loop,
         sizeof(sj_sig_mesh_child_loop));

  /* Regression test for live coexistence bug: installing BOTH AnimMeshCache=1
     AND AnimTween=1 via sj_install_draw_anim(1, 1, 1) MUST install mesh hooks
     BEFORE AnimTween patches mesh_matrix, leaving both active and wiring
     g_mesh_api.matrix to g_orig_mesh_matrix! */
  CHECK_EQ(sj_install_draw_anim(1, 1, 1), 1);
  CHECK_EQ(g_mesh_enabled, 1);
  CHECK_EQ(g_tween_installed, 1);
  CHECK_EQ(g_tween_draw_hooked, 1);
  CHECK(g_orig_mesh_matrix != NULL);
  CHECK(g_mesh_api.matrix == (void *)g_orig_mesh_matrix);
  sj_opt_seal_island();

  /* Route orig trampolines to our deterministic test harness functions */
  g_orig_mesh_matrix = mock_orig_mesh_matrix_fn;
  g_tween_mesh_symbol = mock_tween_mesh_symbol_fn;
  g_orig_draw_anim_frame = mock_tween_orig_draw_fn;
  g_orig_apply_uniforms = (apply_uniforms_fn)(uintptr_t)1; /* Simulate UniformCache=ON */

  /* Enable 120 FPS + AnimTween ON */
  g_fps_installed = 1;
  CHECK_EQ(sj_dst_opt_win64_set_target_fps(120, 0), 1);
  CHECK_EQ(sj_dst_opt_win64_set_anim_tween(SJ_TWEEN_MODE_ON, 0), 1);
  InterlockedExchange(&g_egl_swap_seen, 1);
  InterlockedExchange(&g_render_frame_id, 100);
  sj_atomic_store_f32(&g_render_dt_bits, 1.0f / 120.0f);

  /* Build parent 2-frame breathing clip:
     Element 0 (empty symbol 0xDEAD0000 skipped by FastAnim),
     Element 1 (visible torso moving ty: -170.0 -> -171.0; FP16 step at -170 is 0.125,
     so full-FP32 sub-frame tween produces smooth non-quantized sub-steps!). */
  memset(anim_def, 0, sizeof(anim_def));
  memset(frames, 0, sizeof(frames));
  memset(render_anim, 0, sizeof(render_anim));
  memset(dummy_build, 0, sizeof(dummy_build));

  encode_elem_helper(elems_f0 + 0 * 48, 1U, 0xDEAD0000U, 0U, 1, 0, 0, 1, 0.0f, 0.0f);
  encode_elem_helper(elems_f0 + 1 * 48, 2U, 0x11112222U, 0U, 1, 0, 0, 1, 10.0f, -170.0f);
  encode_elem_helper(elems_f1 + 0 * 48, 1U, 0xDEAD0000U, 0U, 1, 0, 0, 1, 0.0f, 0.0f);
  encode_elem_helper(elems_f1 + 1 * 48, 2U, 0x11112222U, 0U, 1, 0, 0, 1, 14.0f, -171.0f);

  {
    const uint8_t *p0 = elems_f0, *p1 = elems_f1;
    uintptr_t fb = (uintptr_t)frames;
    const uint8_t *def_p = anim_def;
    uintptr_t dkey = (uintptr_t)drawable_obj;
    memcpy(frames + 0 * 40 + 0x18, &p0, sizeof(p0));
    *(uint32_t *)(frames + 0 * 40 + 0x20) = 2U;
    memcpy(frames + 1 * 40 + 0x18, &p1, sizeof(p1));
    *(uint32_t *)(frames + 1 * 40 + 0x20) = 2U;

    memcpy(anim_def + 0x08, &fb, sizeof(fb));
    *(float *)(anim_def + 0x10) = 30.0f;
    *(uint32_t *)(anim_def + 0x38) = 2U;

    memcpy(render_anim + 0xb0, &def_p, sizeof(def_p));
    *(uint32_t *)(render_anim + 0xc0) = 1U; /* PLAY_LOOP */
    *(float *)(render_anim + 0xc4) = 0.0f;
    memcpy(render_anim + 0x128, &dkey, sizeof(dkey));
  }

  /* Build recursive child attachment (flame moving tx: 0 -> 12) */
  memset(child_def, 0, sizeof(child_def));
  memset(child_frames, 0, sizeof(child_frames));
  memset(child_obj, 0, sizeof(child_obj));
  encode_elem_helper(child_el0, 1U, 0x33334444U, 0U, 1, 0, 0, 1, 0.0f, 5.0f);
  encode_elem_helper(child_el1, 1U, 0x33334444U, 0U, 1, 0, 0, 1, 12.0f, 5.0f);
  {
    const uint8_t *cp0 = child_el0, *cp1 = child_el1;
    uintptr_t cfb = (uintptr_t)child_frames;
    const uint8_t *cdef_p = child_def;
    void *b_p = dummy_build;
    memcpy(child_frames + 0 * 40 + 0x18, &cp0, sizeof(cp0));
    *(uint32_t *)(child_frames + 0 * 40 + 0x20) = 1U;
    memcpy(child_frames + 1 * 40 + 0x18, &cp1, sizeof(cp1));
    *(uint32_t *)(child_frames + 1 * 40 + 0x20) = 1U;

    memcpy(child_def + 0x08, &cfb, sizeof(cfb));
    *(float *)(child_def + 0x10) = 30.0f;
    *(uint32_t *)(child_def + 0x38) = 2U;

    memcpy(child_obj + 0x00, &cdef_p, sizeof(cdef_p));
    memcpy(child_obj + 0x08, &b_p, sizeof(b_p));
    *(uint32_t *)(child_obj + 0x10) = 1U; /* PLAY_LOOP */
    *(float *)(child_obj + 0x14) = 0.0f;
  }
  g_tween_test_do_child = 1;
  g_tween_test_child_ptr = child_obj;
  g_tween_test_child_frame = child_frames;
  g_tween_test_child_build = dummy_build;

  /* Also attach an earlier conditional sibling child (e.g. hat spark active only
     on parent frames [0..2)) that is drawn on frames 100 & 104, then SKIPPED on
     sub-frame 105: Child B (torchfire) MUST keep its exact clock key & tween! */
  {
    static uint8_t sib_obj[0x120];
    static uint8_t sib_build[0x40];
    const uint8_t *cdef_p = child_def;
    void *sb_p = sib_build;
    memset(sib_obj, 0, sizeof(sib_obj));
    memset(sib_build, 0, sizeof(sib_build));
    memcpy(sib_obj + 0x00, &cdef_p, sizeof(cdef_p));
    memcpy(sib_obj + 0x08, &sb_p, sizeof(sb_p));
    *(uint32_t *)(sib_obj + 0x10) = 1U;
    *(float *)(sib_obj + 0x14) = 0.0f;
    sib_obj[0x11a] = 0U;
    sib_obj[0x11b] = 2U; /* conditional frame range [0..2) */
    g_tween_test_do_opt_sibling = 1;
    g_tween_test_opt_sibling_ptr = sib_obj;
    g_tween_test_opt_sibling_frame = child_frames;
    g_tween_test_opt_sibling_build = sib_build;
  }

  /* Swap element 0/1 test target: make element 0 the moving torso for CPU test,
     and element 1 empty symbol so BOTH CPU path (elems[0]) and FastAnim reverse
     loop (idx=1 skipped, idx=0 packed at bone 0!) exercise empty-symbol skipping! */
  encode_elem_helper(elems_f0 + 0 * 48, 2U, 0x11112222U, 0U, 1, 0, 0, 1, 10.0f, -170.0f);
  encode_elem_helper(elems_f0 + 1 * 48, 1U, 0xDEAD0000U, 0U, 1, 0, 0, 1, 0.0f, 0.0f);
  encode_elem_helper(elems_f1 + 0 * 48, 2U, 0x11112222U, 0U, 1, 0, 0, 1, 14.0f, -171.0f);
  encode_elem_helper(elems_f1 + 1 * 48, 1U, 0xDEAD0000U, 0U, 1, 0, 0, 1, 0.0f, 0.0f);

  /* Frame 100: seed initial pose at raw_time = 0 */
  sj_draw_anim_frame_hook(NULL, frames + 0 * 40, 0, 0,
                          (uintptr_t)(render_anim + 0x140), 0, 0,
                          (uintptr_t)dummy_build, 0, 0, 0, 0, 0, 0, 0, 0,
                          0, 0, 0, 0, 0, 1, (uintptr_t)&drawn, 0, 0, (uintptr_t)frames);

  /* Frame 104: 30 Hz sim tick advances raw_time = 1/30s (frame 1) */
  *(float *)(render_anim + 0xc4) = 1.0f / 30.0f;
  *(float *)(child_obj + 0x14)   = 1.0f / 30.0f;
  g_tween_test_child_frame = child_frames + 1 * 40;
  InterlockedExchange(&g_render_frame_id, 104);
  sj_draw_anim_frame_hook(NULL, frames + 1 * 40, 0, 0,
                          (uintptr_t)(render_anim + 0x140), 0, 0,
                          (uintptr_t)dummy_build, 0, 0, 0, 0, 0, 0, 0, 0,
                          0, 0, 0, 0, 0, 1, (uintptr_t)&drawn, 0, 0, (uintptr_t)frames);

  /* Frame 105 (first 240 Hz sub-frame after 30 Hz tick -> alpha = 0.125):
     Conditional sibling Child A is NOW SKIPPED on this pass/frame, verifying
     Child B's per-signature key never shifts when earlier siblings toggle! */
  g_tween_test_do_opt_sibling = 0;
  sj_atomic_store_f32(&g_render_dt_bits, 1.0f / 240.0f); /* alpha = 0.125 */
  InterlockedExchange(&g_render_frame_id, 105);
  memset(g_tween_test_captured_mat, 0, sizeof(g_tween_test_captured_mat));
  memset(g_tween_test_child_mat, 0, sizeof(g_tween_test_child_mat));
  sj_draw_anim_frame_hook(NULL, frames + 1 * 40, 0, 0,
                          (uintptr_t)(render_anim + 0x140), 0, 0,
                          (uintptr_t)dummy_build, 0, 0, 0, 0, 0, 0, 0, 0,
                          0, 1, 0, 0, 0, 1, (uintptr_t)&drawn, 0, 0, (uintptr_t)frames);
  ty_bloom = g_tween_test_captured_mat[7];
  /* parent: -171.0 + 0.125 * 1.0 = -170.875; tx: 14.0 + 0.125 * (-4.0) = 13.5 */
  CHECK(sj_fabsf(ty_bloom - (-170.875f)) < 1e-3f);
  CHECK(sj_fabsf(g_tween_test_captured_mat[3] - 13.5f) < 1e-2f);
  /* child: 12.0 + 0.125 * (-12.0) = 10.5; total world tx = parent(13.5) + off3(2.0) + child(10.5) = 26.0! */
  CHECK(sj_fabsf(g_tween_test_child_mat[3] - 26.0f) < 1e-2f);

  /* 2) Main Color pass on SAME render_frame_id=105 produces bit-identical matrix! */
  sj_draw_anim_frame_hook(NULL, frames + 1 * 40, 0, 0,
                          (uintptr_t)(render_anim + 0x140), 0, 0,
                          (uintptr_t)dummy_build, 0, 0, 0, 0, 0, 0, 0, 0,
                          0, 0, 0, 0, 0, 1, (uintptr_t)&drawn, 0, 0, (uintptr_t)frames);
  CHECK(g_tween_test_captured_mat[7] == ty_bloom);

  /* 3) FastAnim path (a24 != 0) on SAME render_frame_id=105 packs exact matching
        FP32 u_bones[0..5] (skipping empty element 1 in reverse traversal)! */
  memset(g_tween_test_fastanim_bones, 0, sizeof(g_tween_test_fastanim_bones));
  sj_draw_anim_frame_hook(NULL, frames + 1 * 40, 0, 0,
                          (uintptr_t)(render_anim + 0x140), 0, 0,
                          (uintptr_t)dummy_build, 0, 0, 0, 0, 0, 0, 0, 0,
                          0, 0, 0, 0, 0, 1, (uintptr_t)&drawn, 0x1234UL, 0, (uintptr_t)frames);
  CHECK(sj_fabsf(g_tween_test_fastanim_bones[4] - g_tween_test_captured_mat[3]) < 1e-6f);
  CHECK(sj_fabsf(g_tween_test_fastanim_bones[5] - ty_bloom) < 1e-6f);

  /* 3b) UniformCache=0 scratch FP16 FastAnim fallback (g_orig_apply_uniforms == NULL):
         verifies DrawAnimFrame receives scratch_frame with exact (frame - a26) == 40
         byte offset and interpolated FP16 element affine values! */
  {
    apply_uniforms_fn saved_apply = g_orig_apply_uniforms;
    g_orig_apply_uniforms = NULL;
    g_tween_test_last_fast_frame = NULL;
    g_tween_test_last_fast_a26 = 0;
    memset(g_tween_test_fastanim_bones, 0, sizeof(g_tween_test_fastanim_bones));
    sj_draw_anim_frame_hook(NULL, frames + 1 * 40, 0, 0,
                            (uintptr_t)(render_anim + 0x140), 0, 0,
                            (uintptr_t)dummy_build, 0, 0, 0, 0, 0, 0, 0, 0,
                            0, 0, 0, 0, 0, 1, (uintptr_t)&drawn, 0x1234UL, 0, (uintptr_t)frames);
    CHECK(g_tween_test_last_fast_frame != NULL &&
          g_tween_test_last_fast_frame != (frames + 1 * 40));
    CHECK_EQ((uintptr_t)(g_tween_test_last_fast_frame - g_tween_test_last_fast_a26),
             (uintptr_t)SJ_TWEEN_FRAME_STRIDE);
    CHECK(sj_fabsf(g_tween_test_fastanim_bones[4] - 13.5f) < 0.05f);
    CHECK(sj_fabsf(g_tween_test_fastanim_bones[5] - (-170.875f)) < 0.15f);
    g_orig_apply_uniforms = saved_apply;
  }

  /* A command between passes cannot split a pose. The next presentation
     must use the pause immediately. Replicated controls use the same path. */
  {
    uint8_t component[SJ_ANIM_WIN_OFF_ANIMATE_WHILE_PAUSED + 1] = {0};
    float prior = 1.366667f, held = .137f;
    uintptr_t drawable;
    memcpy(&drawable, render_anim + 0x128, sizeof(drawable));
    memcpy(component + SJ_ANIM_WIN_OFF_DRAWABLE, &drawable, sizeof(drawable));
    memcpy(component + SJ_ANIM_WIN_OFF_TIME, render_anim + 0xc4, sizeof(float));
    g_orig_anim_pause = mock_set_pause;
    g_orig_anim_speed = mock_set_speed;
    g_orig_anim_while_paused = mock_while_paused;
    g_orig_anim_read = mock_read_playback;
    g_orig_anim_release = mock_release_playback;
    sj_anim_speed_hook(component, 1.f);
    sj_anim_pause_hook(component, 1);
    for (int id = 105; id <= 110; ++id) {
      InterlockedExchange(&g_render_frame_id, id);
      sj_draw_anim_frame_hook(NULL, frames + 40, 0, 0,
                              (uintptr_t)(render_anim + 0x140), 0, 0,
                              (uintptr_t)dummy_build, 0, 0, 0, 0, 0, 0, 0, 0,
                              0, 0, 0, 0, 0, 1, (uintptr_t)&drawn, 0, 0, (uintptr_t)frames);
      CHECK(g_tween_test_captured_mat[7] == (id == 105 ? ty_bloom : -171.f));
    }
    sj_anim_speed_hook(component, .4f);
    CHECK(sj_playback_sample(drawable, 0, held).rate == 0.f);
    sj_anim_pause_hook(component, 0);
    CHECK(sj_playback_sample(drawable, 0, held).rate == .4f);
    uint8_t sim[0x100] = {0};
    for (unsigned flag = 0x48; flag <= 0x4a; ++flag) {
      sim[flag] = 1;
      sj_playback_on_sim(sim);
      CHECK(sj_playback_sample(drawable, 0, held).rate == 0.f);
      sj_anim_while_paused_hook(component, 1);
      CHECK(sj_playback_sample(drawable, 0, held).rate == .4f);
      sj_anim_while_paused_hook(component, 0);
      sim[0x4e] = 1; /* single frame advance */
      sj_playback_on_sim(sim);
      CHECK(sj_playback_sample(drawable, 0, held).rate == .4f);
      sim[0x4e] = sim[flag] = 0;
    }
    sj_playback_on_sim(NULL);
    /* Remote SetTime(.137) + Pause on frame 41 must reach the drawable
       even though no further simulation step will advance this clip. */
    uint8_t *draw_time = drawable_obj + SJ_DRAWABLE_ANIM_WIN_OFF_TIME;
    memcpy(draw_time, &prior, sizeof(prior));
    CHECK_EQ(sj_dst_opt_win64_set_anim_tween(SJ_TWEEN_MODE_OFF, 1), 1);
    ((void (*)(void *, void *))anim_methods[20])(component, &held);
    CHECK(memcmp(draw_time, &prior, sizeof(prior)) == 0);
    CHECK_EQ(sj_dst_opt_win64_set_anim_tween(SJ_TWEEN_MODE_ON, 1), 1);
    ((void (*)(void *, void *))anim_methods[20])(component, &held);
    CHECK(memcmp(draw_time, &held, sizeof(held)) == 0);
    CHECK(sj_playback_sample(drawable, 0, prior).pending_pose);
    CHECK(!sj_playback_sample(drawable, 0, held).pending_pose);
    CHECK(sj_playback_sample(drawable, 0, held).rate == 0.f);
    CHECK(((void *(*)(void *, unsigned))anim_methods[0])(component, 1) == component);
    CHECK(sj_playback_sample(drawable, 0, held).rate == 1.f);
  }

  /* 3c) Special 0x64c0fbaf float_off2 symbol & identical-sibling ordinal separation */
  {
    SjTweenThreadState *ts = sj_tween_get_tls(1);
    SjTweenScope *sc;
    float m_out[16];
    const float foff[2] = { 4.0f, -2.0f };
    const float sib_off[3] = { 1.0f, 2.0f, 0.0f };
    uint64_t sig_id;
    uintptr_t k_ord0, k_ord1;

    CHECK(ts != NULL);
    sc = &ts->stack[0];
    ts->depth = 1U;
    sc->active = 1;
    sc->elements_base = elems_f0;
    sc->elem_count = 2U;
    sc->affine[0][0] = 2.0f; sc->affine[0][1] = 0.0f;
    sc->affine[0][2] = 0.0f; sc->affine[0][3] = 3.0f;
    sc->affine[0][4] = 10.0f; sc->affine[0][5] = 20.0f;

    /* Non-0x64c0fbaf symbol (0x11112222): float_off2 MUST NOT be applied */
    sj_mesh_matrix_hook(m_out, elems_f0, NULL, NULL, foff);
    CHECK(sj_fabsf(m_out[3] - 10.0f) < 1e-6f && sj_fabsf(m_out[7] - 20.0f) < 1e-6f);

    /* 0x64c0fbaf symbol: out[3] += fx*m00 + fy*m01 = 10 + 4*2 = 18;
                          out[7] += fx*m10 + fy*m11 = 20 + (-2)*3 = 14 */
    *(uint32_t *)(elems_f0 + 0x10) = 0x64c0fbafU;
    sj_mesh_matrix_hook(m_out, elems_f0, NULL, NULL, foff);
    CHECK(sj_fabsf(m_out[3] - 18.0f) < 1e-6f && sj_fabsf(m_out[7] - 14.0f) < 1e-6f);
    *(uint32_t *)(elems_f0 + 0x10) = 0x11112222U;
    ts->depth = 0U;

    /* Two identical sibling children get distinct keys via same_sig_ordinal 0 vs 1 */
    sig_id = sj_tween_child_signature((uintptr_t)child_def, (uintptr_t)dummy_build,
                                      0U, sib_off);
    k_ord0 = sj_tween_child_key(0xABCD1234UL, 0U, sig_id);
    k_ord1 = sj_tween_child_key(0xABCD1234UL, 1U, sig_id);
    CHECK(k_ord0 != k_ord1 && k_ord0 != 0 && k_ord1 != 0);
  }

  /* 3d) AnimTween env-lock precedence & FPS_UNLOCK=0 multi-pass render clock */
  g_tween_env_locked = 1;
  CHECK_EQ(sj_dst_opt_win64_set_anim_tween(SJ_TWEEN_MODE_OFF, 1), 0);
  CHECK_EQ(sj_dst_opt_win64_set_anim_tween(SJ_TWEEN_MODE_ON, 0), 1);
  g_tween_env_locked = 0;

  /* 3e) With FpsUnlock disabled (g_egl_swap_seen == 0), BOTH the verified
         C->mesh_tick renderer counter AND the standalone idle-gap fallback
         must give identical (frame_id, dt) across busy passes > 0.5 ms apart! */
  {
    SjTweenThreadState *ts = sj_tween_get_tls(1);
    volatile uint32_t *hw_tick_ptr = (volatile uint32_t *)(image + g_cli_rvas->mesh_tick);
    const volatile uint32_t *saved_tick_ptr = g_tween_mesh_tick;
    uint32_t id_a = 0, id_b = 0, id_c = 0;
    float dt_a = 0.0f, dt_b = 0.0f, dt_c = 0.0f;

    CHECK(ts != NULL && g_tween_mesh_tick == hw_tick_ptr);
    InterlockedExchange(&g_egl_swap_seen, 0);
    ts->hw_tick_valid = 0;
    ts->synth_frame_id = 1U;
    ts->synth_dt = 1.0f / 60.0f;
    *hw_tick_ptr = 10U;
    mock_clock_reset(1000000LL);
    sj_tween_get_render_clock(ts, &id_a, &dt_a);
    mock_clock_advance_ms(0.8); /* Bloom -> Stencil pass 0.8 ms later */
    sj_tween_get_render_clock(ts, &id_b, &dt_b);
    mock_clock_advance_ms(3.2); /* Stencil -> Colour pass 3.2 ms later (4.0 ms total) */
    sj_tween_get_render_clock(ts, &id_c, &dt_c);
    CHECK_EQ(id_a, id_b);
    CHECK_EQ(id_b, id_c);
    /* Present increments C->mesh_tick once -> next frame advances cleanly */
    mock_clock_advance_ms(12.67);
    *hw_tick_ptr = 11U;
    sj_tween_get_render_clock(ts, &id_b, &dt_b);
    CHECK_EQ(id_b, id_a + 1U);
    CHECK(sj_fabsf(dt_b - (16.67f / 1000.0f)) < 0.001f);

    /* Standalone fallback (g_tween_mesh_tick == NULL): 5 draws 0.3 ms apart +
       0.6 ms Bloom->Colour pass stay on the exact same frame_id! */
    g_tween_mesh_tick = NULL;
    ts->synth_last_draw_qpc = 0;
    ts->synth_frame_start_qpc = 0;
    ts->synth_frame_id = 1U;
    ts->synth_dt = 1.0f / 60.0f;
    mock_clock_reset(2000000LL);
    sj_tween_get_render_clock(ts, &id_a, &dt_a);
    {
      int di;
      for (di = 0; di < 5; di++) {
        mock_clock_advance_ms(0.6);
        sj_tween_get_render_clock(ts, &id_b, &dt_b);
        CHECK_EQ(id_b, id_a);
        CHECK(dt_b == dt_a);
      }
    }
    /* After VSync idle gap (13.67 ms >= 2.5 ms), next frame advances with full 16.67 ms dt */
    mock_clock_advance_ms(13.67);
    sj_tween_get_render_clock(ts, &id_c, &dt_c);
    CHECK_EQ(id_c, id_a + 1U);
    CHECK(sj_fabsf(dt_c - (16.67f / 1000.0f)) < 0.001f);

    g_tween_mesh_tick = saved_tick_ptr;
    InterlockedExchange(&g_egl_swap_seen, 1);
  }

  /* 4) Scoped + atomic native plugin handoff:
        - Unrelated plugin leaves DrawAnimFrame, mesh_child_loop, and mesh_matrix active
        - Animation plugin yields all 3 atomically; rejected setter after yield preserves mode */
  CHECK_EQ(sj_plugin_needs_anim_handoff("bbgoat.dst_fastloading", "workshop-3833494568"), 0);
  CHECK_EQ(sj_plugin_needs_anim_handoff("dst_animation_tween", "workshop-3844633071"), 1);
  CHECK(memcmp(image + g_cli_rvas->draw_anim_frame, sj_sig_draw_anim_frame, 5) != 0);
  CHECK(memcmp(image + g_cli_rvas->mesh_matrix,
               sj_anim_tween_checks[SJ_CHECK_ANIM_TWEEN_MESH_MATRIX].sig, 5) != 0);

  CHECK_EQ(sj_dst_opt_win64_yield_draw_anim_frame(), 1);
  CHECK(memcmp(image + g_cli_rvas->draw_anim_frame, sj_sig_draw_anim_frame, 5) == 0);
  CHECK(memcmp(image + g_cli_rvas->mesh_child_loop, sj_sig_mesh_child_loop, sizeof(g_child_step)) == 0);
  CHECK(memcmp(image + g_cli_rvas->mesh_matrix,
               sj_anim_tween_checks[SJ_CHECK_ANIM_TWEEN_MESH_MATRIX].sig, 5) == 0);
  sj_dst_opt_win64_get_fps_status(&st);
  CHECK_EQ(st.tween_yielded, 1);
  CHECK_EQ(st.tween_active, 0);
  CHECK_EQ(st.tween_mode, SJ_TWEEN_MODE_ON);
  /* Rejected setter after handoff must return 0 AND leave tween_mode untouched! */
  CHECK_EQ(sj_dst_opt_win64_set_anim_tween(SJ_TWEEN_MODE_OFF, 1), 0);
  sj_dst_opt_win64_get_fps_status(&st);
  CHECK_EQ(st.tween_mode, SJ_TWEEN_MODE_ON);

  /* Restore globals cleanly */
  g_orig_apply_uniforms = NULL;
  g_tween_test_do_opt_sibling = 0;
  g_tween_test_do_child = 0;
  g_fps_installed = 0;
  g_tween_installed = 0;
  g_tween_draw_hooked = 0;
  g_mesh_child_advance = 0;
  g_mesh_enabled = saved_mesh_en;
  InterlockedExchange(&g_tween_yielded, 0);
  InterlockedExchange(&g_egl_swap_seen, 0);
  InterlockedExchange(&g_fps_target_mode, SJ_FPS_MODE_STOCK);
  InterlockedExchange(&g_tween_mode, SJ_TWEEN_MODE_AUTO);
  if (g_opt_island)
    VirtualFree(g_opt_island, 0, MEM_RELEASE);
  g_opt_island = saved_island;
  g_opt_island_used = saved_island_used;
  g_opt_island_cap = saved_island_cap;
  g_orig_draw_anim_frame = saved_orig_draw;
  memcpy(g_draw_redirect, saved_draw_redir, sizeof(saved_draw_redir));
  g_mesh_enabled = saved_mesh_en;
  g_opt_exe_base = saved_base;
  CHECK(VirtualFree(image, 0, MEM_RELEASE));
}
