/*
** StarveJIT Win64/Proton Client High-Refresh FPS Unlock (Opt 9) &
** Native C++ Sub-Frame Animation Tweening (Opt 10).
**
** Included inside dst/opt/win64_client/04_opt7_8_bloom_gles2_init.inc.
** All target offsets & prologues are verified across builds 768999 / 768736 /
** 768513 / 765779 via sj_fps_unlock_checks[] and sj_anim_tween_checks[]
** before patching.
*/
#ifndef SJ_FPS_TWEEN_WIN64_H
#define SJ_FPS_TWEEN_WIN64_H

/* =========================================================================
** Phase 1 (Opt 9): Client High-Refresh FPS Unlock, EGL VSync & Frame Pacing
** ========================================================================= */

typedef unsigned int (*egl_swap_buffers_fn)(void *dpy, void *surface);
typedef unsigned int (*egl_swap_interval_fn)(void *dpy, int32_t interval);

static egl_swap_buffers_fn  g_orig_egl_swap_buffers = NULL;
static egl_swap_interval_fn g_egl_swap_interval = NULL;

static int           g_fps_installed = 0;
static int           g_fps_env_locked = 0;
static volatile LONG g_fps_target_mode = SJ_FPS_MODE_STOCK;
/* Publish the mode, minimized state and generation in one word. A generation
   change survives a minimize/restore cycle with no intervening presentation. */
#define SJ_EGL_STOCK 2
#define SJ_EGL_MODE_MASK 3
#define SJ_EGL_MINIMIZED 4
#define SJ_EGL_REQUEST_MASK (SJ_EGL_MODE_MASK | SJ_EGL_MINIMIZED)
static volatile LONG g_fps_swap_request = SJ_EGL_STOCK;
static volatile LONG g_fps_effective_bits = 0x42700000L; /* 60.0f IEEE-754 */
static volatile LONG g_fps_force_window_poll = 1;

static void   *g_fps_game_ptr = NULL;
static HWND    g_fps_hwnd = NULL;
static int64_t g_fps_last_win_poll_qpc = 0;
static int     g_fps_monitor_hz = 60;
static int     g_fps_is_netbook = 0;
static int     g_fps_is_minimized = 0;
static int     g_fps_ever_overridden = 0;
static int     g_fps_game_was_overridden = 0;
static int     g_fps_last_applied_netbook = 0;
static float   g_fps_target_interval = 1.0f / 60.0f;

static int     g_net_budget_env_explicit = 0;
static double  g_net_budget_base_ms = 5.0;

/* Render-thread EGL & frame-boundary state */
#define SJ_EGL_SWAP_IV_MAX_RETRIES 3

static void         *g_egl_last_dpy = NULL;
static void         *g_egl_last_surface = NULL;
static volatile LONG g_egl_applied_swap_iv = -1;
static int           g_egl_fail_count = 0;
static int           g_egl_ever_modified = 0;
static int64_t       g_egl_last_swap_qpc = 0;
static volatile LONG g_egl_failed_request = -1;
static volatile LONG g_egl_swap_seen = 0;
static volatile LONG g_render_frame_id = 1;
static volatile LONG g_render_dt_bits = 0x3c888889L; /* ~1/60s IEEE-754 */

#ifdef STARVEJIT_WIN64_CLI_UNIT_TEST
static int g_sj_test_win_override = 0;
static int g_sj_test_monitor_hz = 60;
static int g_sj_test_is_minimized = 0;
#endif

/* The render thread only reads these controls. Avoid a locked compare and
   exchange for every entry, pass and attachment on Win64. */
static inline LONG sj_load_control(const volatile LONG *src)
{
  return __atomic_load_n(src, __ATOMIC_ACQUIRE);
}

static inline void sj_atomic_store_f32(volatile LONG *dst, float v)
{
  int32_t bits = 0;
  memcpy(&bits, &v, sizeof(bits));
  __atomic_store_n(dst, (LONG)bits, __ATOMIC_RELEASE);
}

static inline float sj_atomic_load_f32(volatile const LONG *src)
{
  int32_t bits = (int32_t)sj_load_control(src);
  float v = 0.0f;
  memcpy(&v, &bits, sizeof(v));
  return v;
}

typedef struct SjEnumWndCtx {
  DWORD pid;
  HWND  found;
} SjEnumWndCtx;

static BOOL CALLBACK sj_fps_enum_wnd_cb(HWND hwnd, LPARAM lparam)
{
  SjEnumWndCtx *ctx = (SjEnumWndCtx *)lparam;
  DWORD wnd_pid = 0;
  GetWindowThreadProcessId(hwnd, &wnd_pid);
  if (wnd_pid == ctx->pid &&
      GetWindow(hwnd, GW_OWNER) == NULL &&
      IsWindowVisible(hwnd)) {
    ctx->found = hwnd;
    return FALSE;
  }
  return TRUE;
}

static void sj_fps_poll_window_state(int force)
{
  int64_t now;
  DEVMODEW dm;
  int got_hz = 0;

#ifdef STARVEJIT_WIN64_CLI_UNIT_TEST
  if (g_sj_test_win_override) {
    g_fps_monitor_hz = (g_sj_test_monitor_hz >= 30 && g_sj_test_monitor_hz <= 1000)
                         ? g_sj_test_monitor_hz : 60;
    g_fps_is_minimized = g_sj_test_is_minimized ? 1 : 0;
    return;
  }
#endif

  now = sj_qpc_now();
  if (!force &&
      InterlockedExchange(&g_fps_force_window_poll, 0) == 0 &&
      g_fps_last_win_poll_qpc != 0 &&
      g_qpc_freq > 0 &&
      (now - g_fps_last_win_poll_qpc) < (g_qpc_freq + (g_qpc_freq >> 1))) {
    if (g_fps_hwnd && IsWindow(g_fps_hwnd))
      g_fps_is_minimized = IsIconic(g_fps_hwnd) ? 1 : 0;
    return;
  }
  g_fps_last_win_poll_qpc = now;

  if (!g_fps_hwnd || !IsWindow(g_fps_hwnd)) {
    SjEnumWndCtx ctx;
    ctx.pid = GetCurrentProcessId();
    ctx.found = NULL;
    EnumWindows(sj_fps_enum_wnd_cb, (LPARAM)&ctx);
    g_fps_hwnd = ctx.found;
  }

  g_fps_is_minimized = (g_fps_hwnd && IsIconic(g_fps_hwnd)) ? 1 : 0;

  memset(&dm, 0, sizeof(dm));
  dm.dmSize = sizeof(dm);
  if (g_fps_hwnd) {
    HMONITOR mon = MonitorFromWindow(g_fps_hwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFOEXW mi;
    memset(&mi, 0, sizeof(mi));
    mi.cbSize = sizeof(mi);
    if (mon && GetMonitorInfoW(mon, (LPMONITORINFO)&mi)) {
      if (EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm) &&
          dm.dmDisplayFrequency >= 30U &&
          dm.dmDisplayFrequency <= (DWORD)SJ_FPS_MAX_EXPLICIT) {
        g_fps_monitor_hz = (int)dm.dmDisplayFrequency;
        got_hz = 1;
      }
    }
  }
  if (!got_hz) {
    memset(&dm, 0, sizeof(dm));
    dm.dmSize = sizeof(dm);
    if (EnumDisplaySettingsW(NULL, ENUM_CURRENT_SETTINGS, &dm) &&
        dm.dmDisplayFrequency >= 30U &&
        dm.dmDisplayFrequency <= (DWORD)SJ_FPS_MAX_EXPLICIT) {
      g_fps_monitor_hz = (int)dm.dmDisplayFrequency;
    }
  }
}

static void sj_fps_sync_pacing(void *game_ptr, int explicit_request)
{
  int mode = (int)sj_load_control(&g_fps_target_mode);
  float interval = 1.0f / 60.0f;
  float eff_fps = 60.0f;
  int swap_iv = 1;
  int active = 0;

  if (game_ptr != NULL)
    g_fps_game_ptr = game_ptr;

  if (g_fps_game_ptr != NULL)
    g_fps_is_netbook =
      (SJ_ABI_RD(uint8_t, g_fps_game_ptr, SJ_WCLI_WIN_OFF_GAME_NETBOOK_MODE) != 0) ? 1 : 0;

  active = sj_fps_compute_pacing(mode, g_fps_monitor_hz,
                                 g_fps_is_netbook, g_fps_is_minimized,
                                 &interval, &swap_iv, &eff_fps);

  g_fps_target_interval = interval;
  LONG previous = sj_load_control(&g_fps_swap_request);
  int requested = g_fps_installed && active && mode != SJ_FPS_MODE_STOCK ? swap_iv : SJ_EGL_STOCK;
  if (g_fps_is_minimized) requested |= SJ_EGL_MINIMIZED;
  if (explicit_request || (previous & SJ_EGL_REQUEST_MASK) != requested) {
    /* Minimize, restore and Netbook transitions also renew the retry budget.
       The simulation thread is the sole publisher. */
    uint32_t generation = ((uint32_t)previous >> 3) + 1U;
    __atomic_store_n(&g_fps_swap_request, (LONG)((generation << 3) | requested), __ATOMIC_RELEASE);
  }
  sj_atomic_store_f32(&g_fps_effective_bits, g_fps_installed ? eff_fps : 60.0f);

  if (g_fps_installed && g_fps_game_ptr != NULL) {
    if (active) {
      SJ_ABI_WR(float, g_fps_game_ptr, SJ_WCLI_WIN_OFF_GAME_FRAME_INTERVAL, interval);
      g_fps_ever_overridden = 1;
      g_fps_game_was_overridden = 1;
      g_fps_last_applied_netbook = g_fps_is_netbook;
    } else if (g_fps_game_was_overridden ||
               (g_fps_ever_overridden && g_fps_last_applied_netbook != g_fps_is_netbook)) {
      SJ_ABI_WR(float, g_fps_game_ptr, SJ_WCLI_WIN_OFF_GAME_FRAME_INTERVAL,
                g_fps_is_netbook ? (1.0f / 30.0f) : (1.0f / 60.0f));
      g_fps_game_was_overridden = 0;
      g_fps_last_applied_netbook = g_fps_is_netbook;
    }
  }

  if (!g_net_budget_env_explicit && g_net_budget_base_ms > 0.0) {
    g_client_net_budget_ms = sj_fps_scaled_net_budget_ms(
        g_net_budget_base_ms, g_fps_installed ? eff_fps : 60.0f);
  }
}

static void sj_fps_on_sim_update_gc(void *sim, lua_State *L)
{
  void *game;
  if (!g_fps_installed || !sim || !L)
    return;
  /* Verified by sim_game_ptr_load in sj_fps_unlock_checks: [cSimulation + SJ_SIM_WIN_OFF_GAME_PTR] = cGame*. */
  game = *SJ_ABI_PTR(void *const, sim, SJ_SIM_WIN_OFF_GAME_PTR);
  sj_fps_poll_window_state(0);
  sj_fps_sync_pacing(game, 0);
}

static unsigned int sj_egl_swap_buffers_hook(void *dpy, void *surface)
{
  int64_t now = sj_qpc_now();
  float dt_sec = 1.0f / 60.0f;

  if (g_egl_last_swap_qpc > 0 && g_qpc_freq > 0 && now >= g_egl_last_swap_qpc) {
    dt_sec = (float)((double)(now - g_egl_last_swap_qpc) / (double)g_qpc_freq);
    if (dt_sec < 0.0f)  dt_sec = 0.0f;
    if (dt_sec > 0.10f) dt_sec = 0.10f;
  }
  g_egl_last_swap_qpc = now;
  sj_atomic_store_f32(&g_render_dt_bits, dt_sec);
  InterlockedIncrement(&g_render_frame_id);
  InterlockedExchange(&g_egl_swap_seen, 1);

  if (dpy && g_egl_swap_interval) {
    LONG request = sj_load_control(&g_fps_swap_request);
    int mode = request & SJ_EGL_MODE_MASK;
    int want = mode == SJ_EGL_STOCK ? 1 : mode;
    /* Changing eglSwapInterval on a minimized ANGLE surface can stall
       subsequent presents. Apply any pending mode once visible again. */
    int apply = !(request & SJ_EGL_MINIMIZED) &&
                (mode != SJ_EGL_STOCK || g_egl_ever_modified);
    if (dpy != g_egl_last_dpy || surface != g_egl_last_surface) {
      g_egl_last_dpy = dpy;
      g_egl_last_surface = surface;
      g_egl_fail_count = 0;
      InterlockedExchange(&g_egl_applied_swap_iv, -1);
      InterlockedExchange(&g_egl_failed_request, -1);
      InterlockedExchange(&g_fps_force_window_poll, 1);
    }

    if (g_egl_fail_count && request != sj_load_control(&g_egl_failed_request)) {
      g_egl_fail_count = 0;
      InterlockedExchange(&g_egl_failed_request, -1);
    }
    if (apply && want != sj_load_control(&g_egl_applied_swap_iv) &&
        g_egl_fail_count < SJ_EGL_SWAP_IV_MAX_RETRIES) {
      if (g_egl_swap_interval(dpy, want)) {
        g_egl_ever_modified = 1;
        g_egl_fail_count = 0;
        InterlockedExchange(&g_egl_applied_swap_iv, want);
        InterlockedExchange(&g_egl_failed_request, -1);
      } else {
        InterlockedExchange(&g_egl_failed_request, request);
        ++g_egl_fail_count;
        if (g_egl_fail_count == SJ_EGL_SWAP_IV_MAX_RETRIES && g_opt_log)
          g_opt_log("Client FpsUnlock: eglSwapInterval(%d) failed after %d attempts",
                    want, g_egl_fail_count);
      }
    }
  }

  return g_orig_egl_swap_buffers(dpy, surface);
}

static int sj_install_opt9_fps_unlock(void)
{
  const SjWin64ClientRvas *C = g_cli_rvas;
  egl_swap_buffers_fn  *iat_swap;
  egl_swap_interval_fn *iat_iv;
  DWORD old_prot = 0;
  const char *fps_env;

  g_fps_installed = 0;
  g_fps_env_locked = 0;
  g_fps_game_ptr = NULL;
  g_fps_hwnd = NULL;
  g_fps_last_win_poll_qpc = 0;
  g_fps_monitor_hz = 60;
  g_fps_is_netbook = 0;
  g_fps_is_minimized = 0;
  g_fps_ever_overridden = 0;
  g_fps_game_was_overridden = 0;
  g_fps_last_applied_netbook = 0;
  g_egl_last_dpy = NULL;
  g_egl_last_surface = NULL;
  g_egl_fail_count = 0;
  g_egl_ever_modified = 0;
  g_egl_last_swap_qpc = 0;
  InterlockedExchange(&g_egl_applied_swap_iv, -1);
  InterlockedExchange(&g_egl_failed_request, -1);
  InterlockedExchange(&g_egl_swap_seen, 0);
  InterlockedExchange(&g_render_frame_id, 1);
  sj_atomic_store_f32(&g_render_dt_bits, 1.0f / 60.0f);
  InterlockedExchange(&g_fps_target_mode, SJ_FPS_MODE_STOCK);
  InterlockedExchange(&g_fps_swap_request, SJ_EGL_STOCK);
  sj_atomic_store_f32(&g_fps_effective_bits, 60.0f);

  fps_env = getenv("STARVEJIT_DST_CLIENT_FPS");
  if (fps_env && fps_env[0] != '\0') {
    int parsed = SJ_FPS_MODE_STOCK;
    if (sj_fps_parse_mode(fps_env, &parsed)) {
      InterlockedExchange(&g_fps_target_mode, (LONG)parsed);
      g_fps_env_locked = 1;
    } else if (g_opt_log) {
      g_opt_log("Client FPS unlock: ignoring invalid STARVEJIT_DST_CLIENT_FPS='%s'", fps_env);
    }
  }

  if (sj_opt_env_is_disabled("STARVEJIT_DST_OPT_FPS_UNLOCK"))
    return 0;

  if (!C->iat_eglSwapBuffers || !C->iat_eglSwapInterval)
    return 0;
  if (!SJ_CHECK_RENDER_GROUP(sj_fps_unlock_checks))
    return 0;

  iat_swap = (egl_swap_buffers_fn *)(g_opt_exe_base + C->iat_eglSwapBuffers);
  iat_iv   = (egl_swap_interval_fn *)(g_opt_exe_base + C->iat_eglSwapInterval);
  if (!*iat_swap || !*iat_iv) {
    if (g_opt_log)
      g_opt_log("EngineOpt skip FpsUnlock: unresolved libEGL IAT slot");
    return 0;
  }

  g_orig_egl_swap_buffers = *iat_swap;
  g_egl_swap_interval     = *iat_iv;

  if (!VirtualProtect(iat_swap, sizeof(uintptr_t), PAGE_READWRITE, &old_prot)) {
    if (g_opt_log)
      g_opt_log("EngineOpt skip FpsUnlock: VirtualProtect EGL IAT failed (err=%lu)",
                (unsigned long)GetLastError());
    g_orig_egl_swap_buffers = NULL;
    g_egl_swap_interval = NULL;
    return 0;
  }
  *iat_swap = sj_egl_swap_buffers_hook;
  VirtualProtect(iat_swap, sizeof(uintptr_t), old_prot, &old_prot);

  g_fps_installed = 1;
  sj_fps_poll_window_state(1);
  sj_fps_sync_pacing(NULL, 0);
  return 1;
}

/* =========================================================================
** Phase 2 (Opt 10): Native C++ Sub-Frame Skeletal/Element Animation Tweening
** ========================================================================= */

#define SJ_TWEEN_MAX_DEPTH  8U
#define SJ_TWEEN_MAX_CHILD_SIGS 16U
#define SJ_FASTANIM_MAX_BONES 32U
#define SJ_FASTANIM_MAX_FLOATS (SJ_FASTANIM_MAX_BONES * 8U)

typedef const uint32_t *(*tween_mesh_symbol_fn)(void *build, const void *sym, uint32_t frame_num);
typedef void (*tween_mesh_matrix_fn)(float *out16, const uint8_t *el,
                                     const float *parent_mat, const float *off3,
                                     const float *float_off2);

static tween_mesh_symbol_fn g_tween_mesh_symbol = NULL;
static tween_mesh_matrix_fn g_orig_mesh_matrix = NULL;
static const volatile uint32_t *g_tween_mesh_tick = NULL;
static uint8_t              g_matrix_redirect[5] = {0};
static DWORD                g_tween_tls_idx = TLS_OUT_OF_INDEXES;

static int           g_tween_installed = 0;
static int           g_tween_draw_hooked = 0;
static int           g_tween_env_locked = 0;
static volatile LONG g_tween_mode = SJ_TWEEN_MODE_AUTO;
static volatile LONG g_tween_yielded = 0;

typedef struct SjTweenScope {
  int            active;
  int            fastanim_packed;
  int            scratch_ready;
  float          playback_rate;
  uintptr_t      drawable_key;
  uint32_t       child_counter;
  uint32_t       child_sig_count;
  uint64_t       child_sigs[SJ_TWEEN_MAX_CHILD_SIGS];
  const uint8_t *orig_frame;
  const uint8_t *elements_base;
  uint32_t       elem_count;
  const void    *build;
  float          affine[SJ_TWEEN_MAX_ELEMENTS][6];
  float          u_bones[SJ_FASTANIM_MAX_FLOATS];
  uint8_t        scratch_frame[SJ_TWEEN_FRAME_STRIDE];
  uint8_t        scratch_elems[SJ_TWEEN_MAX_ELEMENTS * SJ_TWEEN_ELEMENT_STRIDE];
} SjTweenScope;

typedef struct SjTweenThreadState {
  uint32_t          depth;
  int               hw_tick_valid;
  uint32_t          last_hw_tick;
  int64_t           synth_frame_start_qpc;
  int64_t           synth_last_draw_qpc;
  uint32_t          synth_frame_id;
  float             synth_dt;
  SjTweenClockTable clock;
  SjTweenScope      stack[SJ_TWEEN_MAX_DEPTH];
} SjTweenThreadState;

static SjTweenThreadState *sj_tween_get_tls(int alloc_if_needed)
{
  SjTweenThreadState *ts;
  if (g_tween_tls_idx == TLS_OUT_OF_INDEXES)
    return NULL;
  ts = (SjTweenThreadState *)TlsGetValue(g_tween_tls_idx);
  if (!ts && alloc_if_needed) {
    ts = (SjTweenThreadState *)calloc(1, sizeof(SjTweenThreadState));
    if (ts) {
      ts->synth_frame_id = 1U;
      ts->synth_dt = 1.0f / 60.0f;
      TlsSetValue(g_tween_tls_idx, ts);
    }
  }
  return ts;
}

static inline int sj_tween_is_currently_enabled(void)
{
  int tmode;
  if (!g_tween_installed || !g_tween_draw_hooked)
    return 0;
  if (sj_load_control(&g_tween_yielded) != 0)
    return 0;
  tmode = (int)sj_load_control(&g_tween_mode);
  return sj_tween_is_active_for_mode(tmode, sj_atomic_load_f32(&g_fps_effective_bits));
}

#include "sj_anim_playback_win64.h"

static void sj_tween_get_render_clock(SjTweenThreadState *ts,
                                      uint32_t *out_frame_id,
                                      float *out_dt)
{
  if (sj_load_control(&g_egl_swap_seen) != 0) {
    *out_frame_id = (uint32_t)sj_load_control(&g_render_frame_id);
    *out_dt = sj_atomic_load_f32(&g_render_dt_bits);
    return;
  }

  /* When FpsUnlock is disabled (STARVEJIT_DST_OPT_FPS_UNLOCK=0), use DST's
     verified per-present renderer frame counter (C->mesh_tick, incremented once
     per presented frame right after SwapBuffers) so Bloom, Stencil, and Colour
     passes always share one exact frame identity regardless of pass duration. */
  if (g_tween_mesh_tick != NULL) {
    uint32_t hw_tick = *g_tween_mesh_tick;
    int64_t now = sj_qpc_now();
    if (!ts->hw_tick_valid) {
      ts->hw_tick_valid = 1;
      ts->last_hw_tick = hw_tick;
      ts->synth_frame_start_qpc = now;
      if (ts->synth_frame_id == 0)
        ts->synth_frame_id = 1U;
      if (ts->synth_dt <= 0.0f)
        ts->synth_dt = 1.0f / 60.0f;
    } else if (hw_tick != ts->last_hw_tick) {
      float dt = (g_qpc_freq > 0 && now >= ts->synth_frame_start_qpc)
                   ? (float)((double)(now - ts->synth_frame_start_qpc) / (double)g_qpc_freq)
                   : (1.0f / 60.0f);
      if (dt < 0.0f)  dt = 0.0f;
      if (dt > 0.10f) dt = 0.10f;
      ts->synth_dt = dt;
      ts->synth_frame_id++;
      if (ts->synth_frame_id == 0)
        ts->synth_frame_id = 1U;
      ts->synth_frame_start_qpc = now;
      ts->last_hw_tick = hw_tick;
    }
    *out_frame_id = ts->synth_frame_id;
    *out_dt = ts->synth_dt;
    return;
  }

  /* Standalone fallback when neither eglSwapBuffers nor mesh_tick is bound
     (e.g. isolated unit tests): keep all back-to-back draws and render passes
     within one frame together, advancing only after an inter-draw presentation
     idle gap (>= 2.5 ms) and measuring dt from frame start to frame start. */
  {
    int64_t now = sj_qpc_now();
    int64_t idle_gap = (g_qpc_freq >= 400) ? (g_qpc_freq / 400) : 1;
    int64_t max_span = (g_qpc_freq >= 20) ? (g_qpc_freq / 20) : (idle_gap * 20);
    if (ts->synth_frame_id == 0)
      ts->synth_frame_id = 1U;
    if (ts->synth_dt <= 0.0f)
      ts->synth_dt = 1.0f / 60.0f;
    if (ts->synth_last_draw_qpc == 0) {
      ts->synth_frame_start_qpc = now;
    } else if ((now - ts->synth_last_draw_qpc) >= idle_gap ||
               (now - ts->synth_frame_start_qpc) >= max_span) {
      float dt = (g_qpc_freq > 0 && now >= ts->synth_frame_start_qpc)
                   ? (float)((double)(now - ts->synth_frame_start_qpc) / (double)g_qpc_freq)
                   : (1.0f / 60.0f);
      if (dt < 0.0f)  dt = 0.0f;
      if (dt > 0.10f) dt = 0.10f;
      ts->synth_dt = dt;
      ts->synth_frame_id++;
      if (ts->synth_frame_id == 0)
        ts->synth_frame_id = 1U;
      ts->synth_frame_start_qpc = now;
    }
    ts->synth_last_draw_qpc = now;
    *out_frame_id = ts->synth_frame_id;
    *out_dt = ts->synth_dt;
  }
}

/* Push a render-thread animation scope for outer (`a26 != 0`) or recursive
   child (`a26 == 0`) DrawAnimFrame calls. Self-validates every engine pointer
   relationship before reading fields. Always balanced by sj_tween_pop_scope()
   whenever non-NULL is returned. */
static SjTweenScope *sj_tween_push_scope(const uint8_t *frame,
                                         uintptr_t a5, uintptr_t a8,
                                         uintptr_t a13, uintptr_t a14,
                                         uintptr_t a15, uintptr_t a25,
                                         uintptr_t a26)
{
  SjTweenThreadState *ts;
  SjTweenScope *sc;
  const uint8_t *elements_base;
  uint32_t elem_count;
  const uint8_t *anim_def = NULL;
  uintptr_t frames_begin = 0;
  uint32_t num_frames = 0;
  float anim_fps = 30.0f;
  uint32_t play_mode = 0;
  float raw_time = 0.0f;
  uintptr_t drawable_key = 0;
  uint32_t curr_frame_idx = 0;
  uint32_t next_frame_idx = 0;
  float alpha = 0.0f;
  SjTweenPlayback playback;
  uint32_t render_frame_id = 1U;
  float render_dt = 1.0f / 60.0f;

  if (!frame || !sj_tween_is_currently_enabled())
    return NULL;

  ts = sj_tween_get_tls(1);
  if (!ts || ts->depth >= SJ_TWEEN_MAX_DEPTH)
    return NULL;

  if (a26 != 0) {
    /* Outer cRenderAnimData::Render -> DrawAnimFrame call:
       a5 = render_anim + SJ_WCLI_RANIM_OFF_HIDDEN_LAYERS; a26 = anim_def->frames_begin. */
    const uint8_t *render_anim;
    uintptr_t diff;
    if (a5 <= 0x10000UL || a26 <= 0x10000UL || (uintptr_t)frame < a26)
      return NULL;
    render_anim = (const uint8_t *)(a5 - SJ_WCLI_RANIM_OFF_HIDDEN_LAYERS);
    anim_def = SJ_ABI_RD(const uint8_t *, render_anim, SJ_WCLI_RANIM_OFF_ANIM_DEF);
    if ((uintptr_t)anim_def <= 0x10000UL)
      return NULL;
    frames_begin = SJ_ABI_RD(uintptr_t, anim_def, SJ_WCLI_ADEF_OFF_FRAMES_BEGIN);
    if (frames_begin != a26)
      return NULL; /* Reject any non-standard caller whose a26 != frames_begin */
    num_frames = SJ_ABI_RD(uint32_t, anim_def, SJ_WCLI_ADEF_OFF_NUM_FRAMES);
    diff = (uintptr_t)frame - frames_begin;
    if (num_frames == 0 || (diff % SJ_TWEEN_FRAME_STRIDE) != 0)
      return NULL;
    curr_frame_idx = (uint32_t)(diff / SJ_TWEEN_FRAME_STRIDE);
    if (curr_frame_idx >= num_frames)
      return NULL;
    anim_fps  = SJ_ABI_RD(float, anim_def, SJ_WCLI_ADEF_OFF_FPS);
    play_mode = SJ_ABI_RD(uint32_t, render_anim, SJ_WCLI_RANIM_OFF_PLAY_MODE);
    raw_time  = SJ_ABI_RD(float, render_anim, SJ_WCLI_RANIM_OFF_RAW_TIME);
    drawable_key = SJ_ABI_RD(uintptr_t, render_anim, SJ_WCLI_RANIM_OFF_DRAWABLE_KEY);
    if (drawable_key == 0)
      drawable_key = (uintptr_t)render_anim;
    playback = sj_playback_sample(
        drawable_key, SJ_ABI_RD(uint8_t, render_anim, SJ_WCLI_RANIM_OFF_WHILE_PAUSED), raw_time);
  } else {
    /* Recursive child attachment call (`0x120`-byte child struct at a5 - SJ_WCLI_CANIM_OFF_HIDDEN_LAYERS). */
    const uint8_t *child;
    SjTweenScope *parent_sc;
    uintptr_t diff;
    uint32_t ord;
    if (ts->depth == 0 || a5 <= 0x10000UL || a8 <= 0x10000UL ||
        !a13 || !a14 || !a15 || (uint32_t)a25 != UINT32_MAX)
      return NULL;
    child = (const uint8_t *)(a5 - SJ_WCLI_CANIM_OFF_HIDDEN_LAYERS);
    if (SJ_ABI_RD(uintptr_t, child, SJ_WCLI_CANIM_OFF_BUILD) != a8)
      return NULL; /* Self-validate child->build == build */
    anim_def = SJ_ABI_RD(const uint8_t *, child, SJ_WCLI_CANIM_OFF_ANIM_DEF);
    if ((uintptr_t)anim_def <= 0x10000UL)
      return NULL;
    frames_begin = SJ_ABI_RD(uintptr_t, anim_def, SJ_WCLI_ADEF_OFF_FRAMES_BEGIN);
    num_frames   = SJ_ABI_RD(uint32_t, anim_def, SJ_WCLI_ADEF_OFF_NUM_FRAMES);
    if (frames_begin <= 0x10000UL || (uintptr_t)frame < frames_begin || num_frames == 0)
      return NULL;
    diff = (uintptr_t)frame - frames_begin;
    if ((diff % SJ_TWEEN_FRAME_STRIDE) != 0)
      return NULL;
    curr_frame_idx = (uint32_t)(diff / SJ_TWEEN_FRAME_STRIDE);
    if (curr_frame_idx >= num_frames)
      return NULL;
    anim_fps  = SJ_ABI_RD(float, anim_def, SJ_WCLI_ADEF_OFF_FPS);
    play_mode = SJ_ABI_RD(uint32_t, child, SJ_WCLI_CANIM_OFF_PLAY_MODE);
    raw_time  = SJ_ABI_RD(float, child, SJ_WCLI_CANIM_OFF_RAW_TIME);
    parent_sc = &ts->stack[ts->depth - 1U];
    /* Attachments have independent clocks but belong to the same UI/world
       render tree. Their synthetic keys are never component addresses. */
    playback.rate = sj_load_control(&g_tween_world_paused) && parent_sc->playback_rate == 0.f
                      ? 0.f : 1.f;
    playback.pending_pose = 0;
    {
      uint16_t frame_range = SJ_ABI_RD(uint16_t, child, SJ_WCLI_CANIM_OFF_FRAME_RANGE);
      uint64_t csig = sj_tween_child_signature((uintptr_t)anim_def, a8,
                                               frame_range, (const float *)a14);
      uint32_t si, same_ord = 0;
      for (si = 0; si < parent_sc->child_sig_count; si++) {
        if (parent_sc->child_sigs[si] == csig)
          same_ord++;
      }
      if (parent_sc->child_sig_count < SJ_TWEEN_MAX_CHILD_SIGS)
        parent_sc->child_sigs[parent_sc->child_sig_count++] = csig;
      else
        same_ord = parent_sc->child_counter;
      parent_sc->child_counter++;
      ord = same_ord;
      drawable_key = sj_tween_child_key(parent_sc->drawable_key, ord, csig);
    }
  }

  sc = &ts->stack[ts->depth++];
  sc->active = 0;
  sc->fastanim_packed = 0;
  sc->scratch_ready = 0;
  sc->drawable_key = drawable_key;
  sc->playback_rate = playback.rate;
  sc->child_counter = 0;
  sc->child_sig_count = 0;
  sc->orig_frame = frame;
  sc->elements_base = NULL;
  sc->elem_count = 0;
  sc->build = (const void *)a8;

  elements_base = SJ_ABI_RD(const uint8_t *, frame, SJ_WCLI_AFRAME_OFF_ELEMS_PTR);
  elem_count    = SJ_ABI_RD(uint32_t, frame, SJ_WCLI_AFRAME_OFF_ELEM_COUNT);
  if (!elements_base || elem_count == 0 || elem_count > SJ_TWEEN_MAX_ELEMENTS)
    return sc;

  sj_tween_get_render_clock(ts, &render_frame_id, &render_dt);
  if (!sj_tween_clock_step(&ts->clock, drawable_key, (uintptr_t)anim_def,
                           num_frames, anim_fps, play_mode, raw_time,
                           curr_frame_idx, render_frame_id, render_dt,
                           playback, &next_frame_idx, &alpha)) {
    return sc;
  }

  {
    const uint8_t *next_frame = (const uint8_t *)(frames_begin +
                                  (size_t)next_frame_idx * SJ_TWEEN_FRAME_STRIDE);
    const uint8_t *next_elems = SJ_ABI_RD(const uint8_t *, next_frame, SJ_WCLI_AFRAME_OFF_ELEMS_PTR);
    uint32_t next_count       = SJ_ABI_RD(uint32_t, next_frame, SJ_WCLI_AFRAME_OFF_ELEM_COUNT);
    if (!next_elems || next_count == 0)
      return sc;
    sj_tween_interpolate_elements(sc->affine,
                                  elements_base, elem_count,
                                  next_elems, next_count, alpha);
  }

  sc->elements_base = elements_base;
  sc->elem_count = elem_count;
  sc->active = 1;
  return sc;
}

static inline void sj_tween_pop_scope(void)
{
  SjTweenThreadState *ts = sj_tween_get_tls(0);
  if (ts && ts->depth > 0)
    ts->depth--;
}

static inline SjTweenScope *sj_tween_top_active_scope(void)
{
  SjTweenThreadState *ts = sj_tween_get_tls(0);
  if (ts && ts->depth > 0) {
    SjTweenScope *sc = &ts->stack[ts->depth - 1U];
    if (sc->active)
      return sc;
  }
  return NULL;
}

/* Detour on C->mesh_matrix (0x0dc580 in 768736):
   Computes full 32-bit FP32 4x4 element matrices for the per-element CPU path
   (players with equipment overrides, stencil fades, recursive child attachments,
   and UI animations), bypassing FP16 0.25-unit translation quantization. */
static void sj_mesh_matrix_hook(float *out, const uint8_t *el,
                                const float *parent_mat, const float *off3,
                                const float *float_off2)
{
  SjTweenScope *sc = sj_tween_top_active_scope();
  if (sc && out && el &&
      el >= sc->elements_base &&
      (size_t)(el - sc->elements_base) < (size_t)sc->elem_count * SJ_TWEEN_ELEMENT_STRIDE) {
    size_t byte_off = (size_t)(el - sc->elements_base);
    if ((byte_off % SJ_TWEEN_ELEMENT_STRIDE) == 0) {
      uint32_t idx = (uint32_t)(byte_off / SJ_TWEEN_ELEMENT_STRIDE);
      const float *a = sc->affine[idx];

      out[0]  = a[0];  out[1]  = a[2];  out[2]  = 0.0f; out[3]  = a[4];
      out[4]  = a[1];  out[5]  = a[3];  out[6]  = 0.0f; out[7]  = a[5];
      out[8]  = 0.0f;  out[9]  = 0.0f;  out[10] = 1.0f; out[11] = 0.0f;
      out[12] = 0.0f;  out[13] = 0.0f;  out[14] = 0.0f; out[15] = 1.0f;

      if (float_off2 &&
          (float_off2[0] != 0.0f || float_off2[1] != 0.0f ||
           !sj_isfinitef(float_off2[0]) || !sj_isfinitef(float_off2[1])) &&
          SJ_ABI_RD(uint32_t, el, SJ_ANIM_ELEM_OFF_SYMBOL_HASH) == SJ_ANIM_FLOAT_FX_SYM_HASH) {
        float fx = float_off2[0];
        float fy = float_off2[1];
        out[3] += fx * out[0] + fy * out[1];
        out[7] += fx * out[4] + fy * out[5];
      }

      if (off3) {
        out[3]  += off3[0];
        out[7]  += off3[1];
        out[11] += off3[2];
      }

      if (parent_mat)
        sj_mat4_mul_win64(out, parent_mat, out);
      return;
    }
  }
  g_orig_mesh_matrix(out, el, parent_mat, off3, float_off2);
}

/* Override SJ_FASTANIM_BONES_HASH (0x16b27f9d) uniform upload with full 32-bit
   FP32 interpolated bone transforms (2 x vec4 per visible element in reverse
   DrawAnimFrame element order). */
static const float *sj_tween_override_fastanim_bones(const float *orig_data,
                                                     int32_t trimmed_vec4s)
{
  SjTweenScope *sc;
  uint32_t edi, out_bone = 0;
  size_t copy_floats;

  if (!orig_data || trimmed_vec4s <= 0 || !g_tween_mesh_symbol)
    return orig_data;
  sc = sj_tween_top_active_scope();
  if (!sc || !sc->build || !sc->elements_base || sc->elem_count == 0)
    return orig_data;

  if (!sc->fastanim_packed) {
    copy_floats = (size_t)trimmed_vec4s * 4U;
    if (copy_floats > SJ_FASTANIM_MAX_FLOATS)
      copy_floats = SJ_FASTANIM_MAX_FLOATS;
    memcpy(sc->u_bones, orig_data, copy_floats * sizeof(float));

    for (edi = 0; edi < sc->elem_count && out_bone < SJ_FASTANIM_MAX_BONES; edi++) {
      uint32_t idx = sc->elem_count - 1U - edi;
      const uint8_t *el = sc->elements_base + (size_t)idx * SJ_TWEEN_ELEMENT_STRIDE;
      const uint32_t *range = g_tween_mesh_symbol(
          (void *)sc->build, SJ_ABI_CPTR(void, el, SJ_ANIM_ELEM_OFF_SYMBOL_HASH),
          SJ_ABI_RD(uint32_t, el, SJ_ANIM_ELEM_OFF_FRAME_NUM));
      if (!range || range[3] == 0U)
        continue;
      memcpy(&sc->u_bones[out_bone * 8U], sc->affine[idx], 6U * sizeof(float));
      out_bone++;
    }
    sc->fastanim_packed = 1;
  }
  return sc->u_bones;
}

/* Fallback scratch FP16 AnimFrame builder used ONLY when FastAnim (a24 != 0)
   runs with STARVEJIT_DST_OPT_UNIFORM_CACHE=0. Preserves exact (frame - a26)
   byte offset so DrawAnimFrame's FastAnim index arithmetic stays identical. */
static const uint8_t *sj_tween_prepare_scratch_fastanim(SjTweenScope *sc,
                                                        const uint8_t *frame,
                                                        uintptr_t a26,
                                                        uintptr_t *out_a26)
{
  uint32_t i;
  size_t elems_bytes;
  uint8_t *dst_elems;
  uintptr_t frame_offset;

  if (!sc || !sc->active || !frame || a26 == 0 || (uintptr_t)frame < a26) {
    if (out_a26) *out_a26 = a26;
    return frame;
  }
  if (!sc->scratch_ready) {
    elems_bytes = (size_t)sc->elem_count * SJ_TWEEN_ELEMENT_STRIDE;
    dst_elems = sc->scratch_elems;
    memcpy(sc->scratch_frame, frame, SJ_TWEEN_FRAME_STRIDE);
    memcpy(dst_elems, sc->elements_base, elems_bytes);
    for (i = 0; i < sc->elem_count; i++) {
      sj_anim_element_encode_affine(
          dst_elems + (size_t)i * SJ_TWEEN_ELEMENT_STRIDE, sc->affine[i]);
    }
    memcpy(SJ_ABI_PTR(uint8_t, sc->scratch_frame, SJ_WCLI_AFRAME_OFF_ELEMS_PTR),
           &dst_elems, sizeof(dst_elems));
    /* Update sc->elements_base so sj_mesh_matrix_hook also matches if FastAnim
       falls back internally to the per-element loop! */
    sc->elements_base = dst_elems;
    sc->scratch_ready = 1;
  }
  frame_offset = (uintptr_t)frame - a26;
  if ((uintptr_t)sc->scratch_frame <= frame_offset) {
    if (out_a26) *out_a26 = a26;
    return frame;
  }
  if (out_a26)
    *out_a26 = (uintptr_t)sc->scratch_frame - frame_offset;
  return sc->scratch_frame;
}

static int sj_install_opt10_anim_tween(void)
{
  const SjWin64ClientRvas *C = g_cli_rvas;
  uintptr_t orig_mat = 0;
  const char *tween_env;

  g_tween_installed = 0;
  g_tween_draw_hooked = 0;
  g_tween_env_locked = 0;
  g_orig_mesh_matrix = NULL;
  g_tween_mesh_symbol = NULL;
  g_tween_mesh_tick = NULL;
  memset(g_matrix_redirect, 0, sizeof(g_matrix_redirect));
  InterlockedExchange(&g_tween_mode, SJ_TWEEN_MODE_AUTO);
  InterlockedExchange(&g_tween_yielded, 0);

  tween_env = getenv("STARVEJIT_DST_ANIM_TWEEN");
  if (tween_env && tween_env[0] != '\0') {
    int parsed = SJ_TWEEN_MODE_AUTO;
    if (sj_tween_parse_mode(tween_env, &parsed)) {
      InterlockedExchange(&g_tween_mode, (LONG)parsed);
      g_tween_env_locked = 1;
    } else if (g_opt_log) {
      g_opt_log("Client AnimTween: ignoring invalid STARVEJIT_DST_ANIM_TWEEN='%s'", tween_env);
    }
  }

  if (g_tween_env_locked &&
      sj_load_control(&g_tween_mode) == SJ_TWEEN_MODE_OFF)
    return 0;

  if (!C->mesh_matrix || !C->mesh_symbol)
    return 0;
  if (!SJ_CHECK_RENDER_GROUP(sj_anim_tween_checks))
    return 0;

  if (g_tween_tls_idx == TLS_OUT_OF_INDEXES) {
    g_tween_tls_idx = TlsAlloc();
    if (g_tween_tls_idx == TLS_OUT_OF_INDEXES)
      return 0;
  } else {
    SjTweenThreadState *ts = (SjTweenThreadState *)TlsGetValue(g_tween_tls_idx);
    if (ts)
      memset(ts, 0, sizeof(*ts));
  }

  if (!sj_install_anim_playback()) return 0;

  {
    const SjRenderCheck *mat_site = &sj_anim_tween_checks[SJ_CHECK_ANIM_TWEEN_MESH_MATRIX];
    if (!sj_opt_install_detour(C->mesh_matrix, mat_site->sig,
                               sizeof(mat_site->sig), sizeof(g_matrix_redirect),
                               (uintptr_t)sj_mesh_matrix_hook, &orig_mat,
                               mat_site->name)) {
      return 0;
    }
  }

  g_orig_mesh_matrix  = (tween_mesh_matrix_fn)orig_mat;
  g_tween_mesh_symbol = (tween_mesh_symbol_fn)(g_opt_exe_base + C->mesh_symbol);
  if (C->mesh_tick != 0) {
    size_t mi;
    for (mi = 0; mi < sizeof(sj_mesh_checks) / sizeof(sj_mesh_checks[0]); mi++) {
      if (strcmp(sj_mesh_checks[mi].name, "mesh_tick_site") == 0) {
        if (memcmp((const void *)(g_opt_exe_base + sj_mesh_checks[mi].rva),
                   sj_mesh_checks[mi].sig, sizeof(sj_mesh_checks[mi].sig)) == 0) {
          g_tween_mesh_tick = (const volatile uint32_t *)(g_opt_exe_base + C->mesh_tick);
        }
        break;
      }
    }
  }
  memcpy(g_matrix_redirect, (const void *)(g_opt_exe_base + C->mesh_matrix),
         sizeof(g_matrix_redirect));
  g_tween_installed = 1;
  return 1;
}

/* =========================================================================
** Public Runtime Control & Status APIs (invoked by Win64 Lua C Bridge)
** ========================================================================= */

int sj_dst_opt_win64_set_target_fps(int mode, int from_lua)
{
  int norm = SJ_FPS_MODE_STOCK;
  int prev;
  if (!sj_fps_normalize_int_mode(mode, &norm))
    return 0;
  if (!g_fps_installed)
    return 0;
  if (from_lua && g_fps_env_locked)
    return 0;
  prev = (int)InterlockedExchange(&g_fps_target_mode, (LONG)norm);
  if (prev != norm && g_fps_ever_overridden)
    g_fps_game_was_overridden = 1;
  sj_fps_poll_window_state(1);
  sj_fps_sync_pacing(NULL, 1);
  return 1;
}

int sj_dst_opt_win64_set_anim_tween(int mode, int from_lua)
{
  if (mode != SJ_TWEEN_MODE_OFF &&
      mode != SJ_TWEEN_MODE_ON &&
      mode != SJ_TWEEN_MODE_AUTO)
    return 0;
  if (!g_tween_installed || !g_tween_draw_hooked ||
      sj_load_control(&g_tween_yielded) != 0)
    return 0;
  if (from_lua && g_tween_env_locked)
    return 0;
  InterlockedExchange(&g_tween_mode, (LONG)mode);
  return 1;
}

float sj_dst_opt_win64_get_gc_budget_scale(void)
{
  if (!g_fps_installed)
    return 1.0f;
  return sj_fps_gc_budget_scale(sj_atomic_load_f32(&g_fps_effective_bits));
}

void sj_dst_opt_win64_get_fps_status(SjWin64ClientFpsStatus *out)
{
  float eff_fps;
  int fmode, tmode;
  if (!out)
    return;
  memset(out, 0, sizeof(*out));
  if (g_fps_installed) {
    sj_fps_poll_window_state(0);
    sj_fps_sync_pacing(NULL, 0);
  }
  fmode = (int)sj_load_control(&g_fps_target_mode);
  tmode = (int)sj_load_control(&g_tween_mode);
  eff_fps = g_fps_installed ? sj_atomic_load_f32(&g_fps_effective_bits) : 60.0f;

  out->fps_installed   = g_fps_installed;
  out->fps_env_locked  = g_fps_env_locked;
  out->target_fps_mode = fmode;
  out->monitor_hz      = g_fps_monitor_hz;
  LONG request = sj_load_control(&g_fps_swap_request);
  out->swap_interval   = request & SJ_EGL_MODE_MASK;
  if (out->swap_interval == SJ_EGL_STOCK) out->swap_interval = 1;
  out->applied_swap_interval = (int)sj_load_control(&g_egl_applied_swap_iv);
  out->swap_interval_failed  = request == sj_load_control(&g_egl_failed_request);
  out->is_netbook      = g_fps_is_netbook;
  out->is_minimized    = g_fps_is_minimized;
  out->target_interval = g_fps_target_interval;
  out->effective_fps   = eff_fps;
  out->net_budget_ms   = (float)g_client_net_budget_ms;
  out->gc_budget_scale = sj_dst_opt_win64_get_gc_budget_scale();
  out->tween_installed = (g_tween_installed && g_tween_draw_hooked) ? 1 : 0;
  out->tween_env_locked = g_tween_env_locked;
  out->tween_yielded   = (int)sj_load_control(&g_tween_yielded);
  out->tween_mode      = tmode;
  out->tween_active    = sj_tween_is_currently_enabled();
}

#endif /* SJ_FPS_TWEEN_WIN64_H */
