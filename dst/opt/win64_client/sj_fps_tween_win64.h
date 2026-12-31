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

#include "../sj_dst_win64_rvas.h"
#if defined(STARVEJIT)
#include "luajit.h"
#include "lj_obj.h"
#include "lj_jit.h"
#include "lj_dispatch.h"
#endif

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
static HMONITOR g_fps_last_hmon = NULL;
static RECT    g_fps_last_win_rect = { 0, 0, 0, 0 };
static int     g_fps_last_is_popup = -1;
static int     g_fps_hz_queried = 0;
static int64_t g_fps_last_win_poll_qpc = 0;
static volatile LONG g_fps_monitor_hz = 60;
static HANDLE           g_fps_hz_worker_thread = NULL;
static HANDLE           g_fps_hz_wake_event = NULL;
static volatile uintptr_t g_fps_hz_req_hmon = 0;
static volatile LONG    g_fps_hz_req_seq = 0;
static volatile LONG    g_fps_hz_done_seq = 0;
static volatile LONG    g_fps_hz_sample_epoch = 0;
static volatile LONG    g_fps_hz_minimized = 0;
static volatile LONG    g_fps_hz_worker_stop = 0;
static volatile LONG    g_fps_hz_worker_init_lock = 0;
static DWORD            g_fps_hz_async_poll_ms = 2000U;
static int     g_fps_is_netbook = 0;
static int     g_fps_is_minimized = 0;
static int     g_fps_ever_overridden = 0;
static int     g_fps_game_was_overridden = 0;
static int     g_fps_last_applied_netbook = 0;
static float   g_fps_target_interval = 1.0f / 60.0f;

static int     g_net_budget_env_explicit = 0;
static double  g_net_budget_base_ms = 5.0;

/* Adaptive per-frame client JIT compile budget state */
static int       g_fps_jit_budget_env_checked = 0;
static int       g_fps_jit_budget_disabled = 0;
static int       g_fps_jit_budget_has_override = 0;
static uint32_t  g_fps_jit_budget_override_us = 0U;
static uintptr_t g_fps_last_jit_L = 0;
static uintptr_t g_fps_last_jit_G = 0;
static uint32_t  g_fps_last_jit_budget_us = UINT32_MAX;
static int       g_fps_last_soft_collect = -1;

/* cSimulation::Update catch-up pacer & FMOD one-shot coalescer state */
#define SJ_WCLI_SIM_OFF_PENDING_STEP_ONCE 0x04du
#define SJ_WCLI_SIM_OFF_STATIC_SIM_ACC    0x23cu
#define SJ_WCLI_SIM_OFF_SHUTTING_DOWN     0x250u
#define SJ_WCLI_SIM_UPDATE_FROM_STEP_OFF  0x3f5UL

typedef uint8_t (*sim_update_fn)(void *sim, float dt, uintptr_t r8, uintptr_t r9);
typedef void (*play_sound_local1_fn)(void *self, const char *sound_path,
                                     const void *params_map, float volume);
typedef void (*play_sound_local2_fn)(void *self, const uint32_t *name_hs,
                                     const char *sound_path, float volume);

static sim_update_fn        g_orig_sim_update = NULL;
static int                  g_sim_catchup_installed = 0;
static int                  g_sim_catchup_enabled = 1;
static SjSimCatchupState    g_sim_catchup_state = { 0, 0.0f, 0 };

static play_sound_local1_fn g_orig_play_sound_local1 = NULL;
static play_sound_local2_fn g_orig_play_sound_local2 = NULL;
static int                  g_fmod_coal_installed = 0;
static int                  g_fmod_coal_enabled = 1;
static DWORD                g_fmod_coal_owner_tid = 0;
static uint32_t             g_fmod_coal_sim_epoch = 1U;
static SjFmodCoalesceTable  g_fmod_coal_table;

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
static int      g_sj_test_win_override = 0;
static int      g_sj_test_monitor_hz = 60;
static int      g_sj_test_is_minimized = 0;
static int      g_sj_test_disp_mock = 0;
static HWND     g_sj_test_disp_hwnd = (HWND)(uintptr_t)0x12340001UL;
static HMONITOR g_sj_test_disp_hmon = (HMONITOR)(uintptr_t)0x56780001UL;
static RECT     g_sj_test_disp_rect = { 0, 0, 1920, 1080 };
static int      g_sj_test_disp_is_popup = 0;
static int      g_sj_test_disp_iconic = 0;
static int      g_sj_test_disp_hz = 144;
static volatile LONG g_sj_test_mon_from_wnd_calls = 0;
static volatile LONG g_sj_test_mon_info_calls = 0;
static volatile LONG g_sj_test_enum_disp_calls = 0;
static volatile DWORD g_sj_test_enum_disp_last_tid = 0;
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

static inline BOOL sj_fps_win_is_window(HWND hwnd)
{
#ifdef STARVEJIT_WIN64_CLI_UNIT_TEST
  if (g_sj_test_disp_mock)
    return (hwnd != NULL && hwnd == g_sj_test_disp_hwnd) ? TRUE : FALSE;
#endif
  return IsWindow(hwnd);
}

static inline BOOL sj_fps_win_is_iconic(HWND hwnd)
{
#ifdef STARVEJIT_WIN64_CLI_UNIT_TEST
  if (g_sj_test_disp_mock)
    return (hwnd != NULL && g_sj_test_disp_iconic != 0) ? TRUE : FALSE;
#endif
  return IsIconic(hwnd);
}

static inline HWND sj_fps_win_find_hwnd(void)
{
#ifdef STARVEJIT_WIN64_CLI_UNIT_TEST
  if (g_sj_test_disp_mock)
    return g_sj_test_disp_hwnd;
#endif
  SjEnumWndCtx ctx;
  ctx.pid = GetCurrentProcessId();
  ctx.found = NULL;
  EnumWindows(sj_fps_enum_wnd_cb, (LPARAM)&ctx);
  return ctx.found;
}

static inline HMONITOR sj_fps_win_monitor_from_window(HWND hwnd)
{
#ifdef STARVEJIT_WIN64_CLI_UNIT_TEST
  if (g_sj_test_disp_mock) {
    __atomic_add_fetch(&g_sj_test_mon_from_wnd_calls, 1, __ATOMIC_RELAXED);
    return hwnd ? g_sj_test_disp_hmon : NULL;
  }
#endif
  return MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
}

static inline int sj_fps_win_get_rect_and_popup(HWND hwnd, RECT *out_rc)
{
#ifdef STARVEJIT_WIN64_CLI_UNIT_TEST
  if (g_sj_test_disp_mock) {
    if (out_rc)
      *out_rc = g_sj_test_disp_rect;
    return g_sj_test_disp_is_popup ? 1 : 0;
  }
#endif
  if (out_rc) {
    memset(out_rc, 0, sizeof(*out_rc));
    GetWindowRect(hwnd, out_rc);
  }
  return ((GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_POPUP) != 0) ? 1 : 0;
}

static inline BOOL sj_fps_win_get_monitor_info(HMONITOR mon, MONITORINFOEXW *mi)
{
#ifdef STARVEJIT_WIN64_CLI_UNIT_TEST
  if (g_sj_test_disp_mock) {
    __atomic_add_fetch(&g_sj_test_mon_info_calls, 1, __ATOMIC_RELAXED);
    if (!mon || !mi)
      return FALSE;
    wcscpy(mi->szDevice, L"\\\\.\\DISPLAY1");
    return TRUE;
  }
#endif
  return GetMonitorInfoW(mon, (LPMONITORINFO)mi);
}

static inline BOOL sj_fps_win_enum_display_settings(const wchar_t *dev, DEVMODEW *dm)
{
#ifdef STARVEJIT_WIN64_CLI_UNIT_TEST
  if (g_sj_test_disp_mock) {
    (void)dev;
    __atomic_store_n(&g_sj_test_enum_disp_last_tid, GetCurrentThreadId(), __ATOMIC_RELAXED);
    __atomic_add_fetch(&g_sj_test_enum_disp_calls, 1, __ATOMIC_RELAXED);
    if (!dm)
      return FALSE;
    dm->dmDisplayFrequency = (DWORD)__atomic_load_n(&g_sj_test_disp_hz, __ATOMIC_ACQUIRE);
    return TRUE;
  }
#endif
  return EnumDisplaySettingsW(dev, ENUM_CURRENT_SETTINGS, dm);
}

static int sj_fps_query_monitor_hz_for_hmon(HMONITOR mon)
{
  DEVMODEW dm;
  memset(&dm, 0, sizeof(dm));
  dm.dmSize = sizeof(dm);
  if (mon) {
    MONITORINFOEXW mi;
    memset(&mi, 0, sizeof(mi));
    mi.cbSize = sizeof(mi);
    if (sj_fps_win_get_monitor_info(mon, &mi)) {
      if (sj_fps_win_enum_display_settings(mi.szDevice, &dm) &&
          dm.dmDisplayFrequency >= 30U &&
          dm.dmDisplayFrequency <= (DWORD)SJ_FPS_MAX_EXPLICIT) {
        return (int)dm.dmDisplayFrequency;
      }
    }
  }
  memset(&dm, 0, sizeof(dm));
  dm.dmSize = sizeof(dm);
  if (sj_fps_win_enum_display_settings(NULL, &dm) &&
      dm.dmDisplayFrequency >= 30U &&
      dm.dmDisplayFrequency <= (DWORD)SJ_FPS_MAX_EXPLICIT) {
    return (int)dm.dmDisplayFrequency;
  }
  return 0;
}

/* Off-thread display refresh-rate poller for SJ_FPS_MODE_AUTO (-1).
   Eliminates 15-95 ms main-thread EnumDisplaySettingsW kernel display lock
   stalls while still catching live in-place refresh-rate transitions (e.g.,
   gaming laptop AC/battery 165 Hz <-> 60 Hz switch or Windows Display Settings
   Hz change on the same monitor and resolution). Sleeps INFINITE (0% CPU) in
   fixed/uncapped FPS modes or while minimized. */
static DWORD WINAPI sj_fps_hz_worker_proc(LPVOID arg)
{
  (void)arg;
  for (;;) {
    int mode, minz, has_req, timed_out = 0;
    LONG rseq, dseq;
    if (sj_load_control(&g_fps_hz_worker_stop) != 0)
      break;
    mode = (int)sj_load_control(&g_fps_target_mode);
    minz = (int)sj_load_control(&g_fps_hz_minimized);
    rseq = sj_load_control(&g_fps_hz_req_seq);
    dseq = sj_load_control(&g_fps_hz_done_seq);
    has_req = (rseq != dseq);
    if (!has_req) {
      DWORD wait_ms = (g_fps_installed && mode == SJ_FPS_MODE_AUTO && !minz)
                        ? __atomic_load_n(&g_fps_hz_async_poll_ms, __ATOMIC_RELAXED)
                        : INFINITE;
      DWORD wrc = WaitForSingleObject(g_fps_hz_wake_event, wait_ms);
      timed_out = (wrc == WAIT_TIMEOUT);
    } else if (g_fps_hz_wake_event != NULL) {
      (void)WaitForSingleObject(g_fps_hz_wake_event, 0U);
    }
    if (sj_load_control(&g_fps_hz_worker_stop) != 0)
      break;
    mode = (int)sj_load_control(&g_fps_target_mode);
    minz = (int)sj_load_control(&g_fps_hz_minimized);
    rseq = sj_load_control(&g_fps_hz_req_seq);
    dseq = sj_load_control(&g_fps_hz_done_seq);
    has_req = (rseq != dseq);
    if (!g_fps_installed) {
      __atomic_store_n(&g_fps_hz_done_seq, rseq, __ATOMIC_RELEASE);
      continue;
    }
    /* Query ONLY on an unsatisfied explicit request (rseq != dseq) or a genuine
       periodic WAIT_TIMEOUT while visible in SJ_FPS_MODE_AUTO — coalesced
       duplicate SetEvent wakes never cause back-to-back EnumDisplaySettingsW! */
    if (!has_req && !(timed_out && mode == SJ_FPS_MODE_AUTO && !minz))
      continue;
    {
      HMONITOR mon = (HMONITOR)__atomic_load_n(&g_fps_hz_req_hmon, __ATOMIC_ACQUIRE);
      int hz = sj_fps_query_monitor_hz_for_hmon(mon);
      if (hz > 0)
        __atomic_store_n(&g_fps_monitor_hz, (LONG)hz, __ATOMIC_RELEASE);
      __atomic_store_n(&g_fps_hz_done_seq, rseq, __ATOMIC_RELEASE);
      (void)InterlockedIncrement(&g_fps_hz_sample_epoch);
    }
  }
  return 0;
}

static int sj_fps_ensure_hz_worker(void)
{
  if (g_fps_hz_worker_thread != NULL)
    return 1;
  while (InterlockedCompareExchange(&g_fps_hz_worker_init_lock, 1, 0) != 0)
    Sleep(0);
  if (g_fps_hz_worker_thread == NULL) {
    __atomic_store_n(&g_fps_hz_worker_stop, 0, __ATOMIC_RELEASE);
    if (g_fps_hz_wake_event == NULL)
      g_fps_hz_wake_event = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (g_fps_hz_wake_event != NULL) {
      g_fps_hz_worker_thread = CreateThread(NULL, 65536U, sj_fps_hz_worker_proc,
                                            NULL, 0, NULL);
      if (g_fps_hz_worker_thread != NULL)
        (void)SetThreadPriority(g_fps_hz_worker_thread, THREAD_PRIORITY_BELOW_NORMAL);
    }
  }
  InterlockedExchange(&g_fps_hz_worker_init_lock, 0);
  return (g_fps_hz_worker_thread != NULL) ? 1 : 0;
}

static void sj_fps_wake_hz_worker(int request_now)
{
  if (!sj_fps_ensure_hz_worker())
    return;
  if (request_now)
    (void)InterlockedIncrement(&g_fps_hz_req_seq);
  if (g_fps_hz_wake_event != NULL)
    (void)SetEvent(g_fps_hz_wake_event);
}

#ifdef STARVEJIT_WIN64_CLI_UNIT_TEST
static void sj_fps_stop_hz_worker_for_test(void)
{
  if (g_fps_hz_worker_thread != NULL) {
    __atomic_store_n(&g_fps_hz_worker_stop, 1, __ATOMIC_RELEASE);
    if (g_fps_hz_wake_event != NULL)
      (void)SetEvent(g_fps_hz_wake_event);
    (void)WaitForSingleObject(g_fps_hz_worker_thread, 2000U);
    CloseHandle(g_fps_hz_worker_thread);
    g_fps_hz_worker_thread = NULL;
  }
  if (g_fps_hz_wake_event != NULL) {
    CloseHandle(g_fps_hz_wake_event);
    g_fps_hz_wake_event = NULL;
  }
  __atomic_store_n(&g_fps_hz_worker_stop, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&g_fps_hz_req_seq, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&g_fps_hz_done_seq, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&g_fps_hz_sample_epoch, 0, __ATOMIC_RELEASE);
}
#endif

static void sj_fps_poll_window_state(int force)
{
  int64_t now;
  int surface_forced;
  int mode;

#ifdef STARVEJIT_WIN64_CLI_UNIT_TEST
  if (g_sj_test_win_override) {
    int mock_hz = (g_sj_test_monitor_hz >= 30 && g_sj_test_monitor_hz <= 1000)
                    ? g_sj_test_monitor_hz : 60;
    __atomic_store_n(&g_fps_monitor_hz, (LONG)mock_hz, __ATOMIC_RELEASE);
    g_fps_is_minimized = g_sj_test_is_minimized ? 1 : 0;
    __atomic_store_n(&g_fps_hz_minimized, (LONG)g_fps_is_minimized, __ATOMIC_RELEASE);
    return;
  }
#endif

  now = sj_qpc_now();
  surface_forced = (InterlockedExchange(&g_fps_force_window_poll, 0) != 0);
  if (!force && !surface_forced &&
      g_fps_last_win_poll_qpc != 0 &&
      g_qpc_freq > 0 &&
      (now - g_fps_last_win_poll_qpc) < (g_qpc_freq + (g_qpc_freq >> 1))) {
    if (g_fps_hwnd && sj_fps_win_is_window(g_fps_hwnd)) {
      int min_now = sj_fps_win_is_iconic(g_fps_hwnd) ? 1 : 0;
      if (min_now != g_fps_is_minimized) {
        g_fps_is_minimized = min_now;
        __atomic_store_n(&g_fps_hz_minimized, (LONG)min_now, __ATOMIC_RELEASE);
        if (!min_now && sj_load_control(&g_fps_target_mode) == SJ_FPS_MODE_AUTO)
          sj_fps_wake_hz_worker(1);
      }
    }
    return;
  }
  g_fps_last_win_poll_qpc = now;

  if (!g_fps_hwnd || !sj_fps_win_is_window(g_fps_hwnd)) {
    HWND found = sj_fps_win_find_hwnd();
    if (found != g_fps_hwnd) {
      g_fps_hwnd = found;
      g_fps_last_hmon = NULL;
      g_fps_last_is_popup = -1;
    }
  }

  {
    int prev_min = g_fps_is_minimized;
    g_fps_is_minimized = (g_fps_hwnd && sj_fps_win_is_iconic(g_fps_hwnd)) ? 1 : 0;
    __atomic_store_n(&g_fps_hz_minimized, (LONG)g_fps_is_minimized, __ATOMIC_RELEASE);
    if (prev_min && !g_fps_is_minimized &&
        sj_load_control(&g_fps_target_mode) == SJ_FPS_MODE_AUTO) {
      surface_forced = 1;
    }
  }
  if (surface_forced) {
    /* EGL surface recreation (fullscreen/resolution switch) or restore from
       minimize: invalidate cached monitor state so AUTO refreshes Hz async. */
    g_fps_last_hmon = NULL;
    g_fps_last_is_popup = -1;
  }

  mode = (int)sj_load_control(&g_fps_target_mode);
  /* (1) Fixed FPS modes (g_fps_target_mode > 0: 60/120/144/240) and uncapped
     (0) do not use g_fps_monitor_hz: skip MonitorFromWindow / GetMonitorInfoW /
     EnumDisplaySettingsW completely and keep the async worker asleep. */
  if (!force && mode != SJ_FPS_MODE_AUTO)
    return;

  if (!force && g_fps_is_minimized && g_fps_hz_queried)
    return;

  /* (2) Cold one-time bootstrap (!g_fps_hz_queried) seeds g_fps_monitor_hz at
     startup; every subsequent SJ_FPS_MODE_AUTO refresh runs off-thread on
     g_fps_hz_worker_thread (woken immediately on force/surface/monitor/popup
     transitions, plus periodic 2.0s off-thread polling for in-place AC/battery
     or Display Settings refresh-rate switches). */
  {
    HMONITOR mon = g_fps_hwnd ? sj_fps_win_monitor_from_window(g_fps_hwnd) : NULL;
    RECT rc = { 0, 0, 0, 0 };
    int is_popup = g_fps_hwnd ? sj_fps_win_get_rect_and_popup(g_fps_hwnd, &rc) : 0;
    int win_w = (int)(rc.right - rc.left);
    int win_h = (int)(rc.bottom - rc.top);
    int prev_w = (int)(g_fps_last_win_rect.right - g_fps_last_win_rect.left);
    int prev_h = (int)(g_fps_last_win_rect.bottom - g_fps_last_win_rect.top);
    int mode_switch = (is_popup != g_fps_last_is_popup) ||
                      (is_popup && (win_w != prev_w || win_h != prev_h));

    __atomic_store_n(&g_fps_hz_req_hmon, (uintptr_t)mon, __ATOMIC_RELEASE);

    if (!g_fps_hz_queried) {
      int hz = sj_fps_query_monitor_hz_for_hmon(mon);
      if (hz > 0)
        __atomic_store_n(&g_fps_monitor_hz, (LONG)hz, __ATOMIC_RELEASE);
      g_fps_last_hmon = mon;
      g_fps_last_win_rect = rc;
      g_fps_last_is_popup = is_popup;
      g_fps_hz_queried = 1;
      if (mode == SJ_FPS_MODE_AUTO)
        (void)sj_fps_ensure_hz_worker();
      return;
    }

    if (mode == SJ_FPS_MODE_AUTO) {
      int need_wake = force || surface_forced ||
                      (mon != NULL && mon != g_fps_last_hmon) || mode_switch;
      g_fps_last_hmon = mon;
      g_fps_last_win_rect = rc;
      g_fps_last_is_popup = is_popup;
      if (sj_fps_ensure_hz_worker()) {
        if (need_wake)
          sj_fps_wake_hz_worker(1);
      } else if (need_wake) {
        /* Fallback only if OS denied CreateThread */
        int hz = sj_fps_query_monitor_hz_for_hmon(mon);
        if (hz > 0)
          __atomic_store_n(&g_fps_monitor_hz, (LONG)hz, __ATOMIC_RELEASE);
      }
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

  active = sj_fps_compute_pacing(mode, (int)sj_load_control(&g_fps_monitor_hz),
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

static void sj_fps_init_jit_budget_env_once(void)
{
  const char *env;
  if (g_fps_jit_budget_env_checked)
    return;
  g_fps_jit_budget_env_checked = 1;
  g_fps_jit_budget_disabled = sj_opt_env_is_disabled("STARVEJIT_DST_JIT_FRAME_BUDGET");
  g_fps_jit_budget_has_override = 0;
  g_fps_jit_budget_override_us = 0U;

  env = getenv("STARVEJIT_DST_JIT_FRAME_BUDGET_US");
  if (!env || env[0] == '\0')
    env = getenv("STARVEJIT_JIT_FRAME_BUDGET_US");
  if (env && env[0] != '\0') {
    uint32_t parsed = 0U;
    if (sj_fps_parse_jit_budget_env(env, &parsed)) {
      g_fps_jit_budget_has_override = 1;
      g_fps_jit_budget_override_us = parsed;
    } else if (g_opt_log) {
      g_opt_log("Client JIT budget: ignoring invalid STARVEJIT_DST_JIT_FRAME_BUDGET_US='%s'",
                env);
    }
  }
}

static inline void sj_fps_set_vm_jit_frame_budget_us(lua_State *L, uint32_t us)
{
  if (!L)
    return;
#if defined(STARVEJIT_HAS_JIT_SET_FRAME_BUDGET)
  starvejit_jit_set_frame_budget_us(L, us);
#elif defined(STARVEJIT) && LJ_HASJIT
  {
    jit_State *J = L2J(L);
    uint64_t want_ns = (us > SJ_JIT_BUDGET_MAX_US)
                         ? ((uint64_t)SJ_JIT_BUDGET_MAX_US * 1000ULL)
                         : ((uint64_t)us * 1000ULL);
    J->sj_frame_budget_ns = want_ns;
  }
#else
  (void)us;
#endif
}

/* Track 2 VM soft-collect integration hook point: automatically invokes
   starvejit_gc_set_soft_collect(L, in_gameplay) once Track 2's VM commit is
   merged (or provides a single 1-line hook point for coordinator integration). */
static inline void sj_fps_sync_vm_gc_soft_collect(lua_State *L, int in_gameplay)
{
#ifdef STARVEJIT_HAS_GC_SOFT_COLLECT
  if (L)
    starvejit_gc_set_soft_collect(L, in_gameplay ? 1 : 0);
#else
  (void)L;
  (void)in_gameplay;
#endif
}

static void sj_fps_sync_jit_frame_budget(lua_State *L)
{
  int in_gameplay;
  float eff_fps;
  uint32_t budget_us;
  uintptr_t cur_L, cur_G = 0;
  int fresh_vm = 0;

  if (!L)
    return;
  sj_fps_init_jit_budget_env_once();

  in_gameplay = sj_client_done_loading_map() ? 1 : 0;
  eff_fps = g_fps_installed ? sj_atomic_load_f32(&g_fps_effective_bits) : 60.0f;
  budget_us = g_fps_jit_budget_disabled
                ? 0U
                : sj_fps_compute_jit_frame_budget_us(
                      in_gameplay, eff_fps,
                      g_fps_jit_budget_has_override,
                      g_fps_jit_budget_override_us);

  cur_L = (uintptr_t)L;
#if defined(STARVEJIT) && LJ_HASJIT
  {
    jit_State *J = L2J(L);
    uint64_t want_ns = (uint64_t)budget_us * 1000ULL;
    cur_G = (uintptr_t)G(L);
    /* ABA immunity if heap recycles exact L/G addresses across lua_close:
       fresh VM starts with sj_frame_start_ns == 0 before starvejit_jit_frame_reset. */
    if (J->sj_frame_start_ns == 0ULL || J->sj_frame_budget_ns != want_ns)
      fresh_vm = 1;
  }
#endif

  if (fresh_vm || cur_L != g_fps_last_jit_L || cur_G != g_fps_last_jit_G ||
      budget_us != g_fps_last_jit_budget_us) {
    sj_fps_set_vm_jit_frame_budget_us(L, budget_us);
    g_fps_last_jit_budget_us = budget_us;
  }

  if (fresh_vm || cur_L != g_fps_last_jit_L || cur_G != g_fps_last_jit_G ||
      in_gameplay != g_fps_last_soft_collect) {
    sj_fps_sync_vm_gc_soft_collect(L, in_gameplay);
    g_fps_last_soft_collect = in_gameplay;
  }

  g_fps_last_jit_L = cur_L;
  g_fps_last_jit_G = cur_G;
}

static void sj_fps_on_sim_update_gc(void *sim, lua_State *L)
{
  void *game;
  if (!sim || !L)
    return;
  if (g_fmod_coal_installed) {
    g_fmod_coal_owner_tid = GetCurrentThreadId();
    g_fmod_coal_sim_epoch++;
    if (g_fmod_coal_sim_epoch == 0U)
      g_fmod_coal_sim_epoch = 1U;
  }
  if (g_fps_installed) {
    /* Verified by sim_game_ptr_load in sj_fps_unlock_checks: [cSimulation + SJ_SIM_WIN_OFF_GAME_PTR] = cGame*. */
    game = *SJ_ABI_PTR(void *const, sim, SJ_SIM_WIN_OFF_GAME_PTR);
    sj_fps_poll_window_state(0);
    sj_fps_sync_pacing(game, 0);
  }
  sj_fps_sync_jit_frame_budget(L);
}

/* Detour on cSimulation::Update (sim_frame_step - 0x3f5 across all 5 builds):
   breaks Klei's 4-tick single-frame catch-up death spiral while preserving
   exact 30.0 Hz simulation time conservation. */
static uint8_t sj_sim_update_hook(void *sim, float dt, uintptr_t r8, uintptr_t r9)
{
  SjSimCatchupPlan plan;
  float *fixed_acc;
  float *static_acc;
  float time_scale, eff_fps;
  int in_gameplay, paused_or_step, shutting_down;
  uint8_t rc;

  if (!sim || !g_sim_catchup_enabled)
    return g_orig_sim_update(sim, dt, r8, r9);

  fixed_acc  = SJ_ABI_PTR(float, sim, SJ_SIM_WIN_OFF_FIXED_SIM_ACC);
  static_acc = SJ_ABI_PTR(float, sim, SJ_WCLI_SIM_OFF_STATIC_SIM_ACC);
  time_scale = SJ_ABI_RD(float, sim, SJ_SIM_WIN_OFF_TIME_SCALE);
  in_gameplay = sj_client_done_loading_map() ? 1 : 0;
  paused_or_step =
      (SJ_ABI_RD(uint8_t, sim, SJ_SIM_WIN_OFF_PAUSED) != 0 ||
       SJ_ABI_RD(uint8_t, sim, SJ_WCLI_SIM_OFF_SERVER_PAUSED) != 0 ||
       SJ_ABI_RD(uint8_t, sim, SJ_WCLI_SIM_OFF_DEBUG_PAUSED) != 0 ||
       SJ_ABI_RD(uint8_t, sim, SJ_WCLI_SIM_OFF_PENDING_STEP_ONCE) != 0 ||
       SJ_ABI_RD(uint8_t, sim, SJ_WCLI_SIM_OFF_STEP_ONCE) != 0);
  shutting_down = (SJ_ABI_RD(uint8_t, sim, SJ_WCLI_SIM_OFF_SHUTTING_DOWN) != 0);
  eff_fps = g_fps_installed ? sj_atomic_load_f32(&g_fps_effective_bits) : 60.0f;

  plan = sj_sim_catchup_pace_begin(&g_sim_catchup_state, (uintptr_t)sim, dt,
                                   fixed_acc, static_acc, time_scale,
                                   g_sim_catchup_enabled, in_gameplay,
                                   paused_or_step, shutting_down, eff_fps);

  rc = g_orig_sim_update(sim, plan.dt_for_update, r8, r9);

  shutting_down = (SJ_ABI_RD(uint8_t, sim, SJ_WCLI_SIM_OFF_SHUTTING_DOWN) != 0);
  sj_sim_catchup_pace_end(&g_sim_catchup_state, &plan,
                          fixed_acc, static_acc, shutting_down);
  return rc;
}

static const SjRenderCheck *sj_find_anim_tween_check(const char *name)
{
  size_t i;
  for (i = 0; i < sizeof(sj_anim_tween_checks) / sizeof(sj_anim_tween_checks[0]); i++) {
    if (strcmp(sj_anim_tween_checks[i].name, name) == 0)
      return &sj_anim_tween_checks[i];
  }
  return NULL;
}

static int sj_install_sim_catchup_pace(void)
{
  /* 16-byte prologue of cSimulation::Update verified across builds
     770015 / 768999 / 768736 / 768513 / 765779 (stolen_len = 7:
     `48 8b c4` mov rax, rsp; `48 89 58 18` mov [rax+18h], rbx). */
  static const uint8_t sig_sim_update[16] = {
    0x48, 0x8b, 0xc4, 0x48, 0x89, 0x58, 0x18, 0x48,
    0x89, 0x70, 0x20, 0xf3, 0x0f, 0x11, 0x48, 0x10
  };
  const SjRenderCheck *step_chk = sj_find_anim_tween_check("sim_frame_step");
  const SjRenderCheck *pause_chk = sj_find_anim_tween_check("sim_pause_flags");
  uintptr_t sim_update_rva;
  uintptr_t orig = 0;

  g_sim_catchup_installed = 0;
  g_orig_sim_update = NULL;
  sj_sim_catchup_reset(&g_sim_catchup_state);
  g_sim_catchup_enabled = !sj_opt_env_is_disabled("STARVEJIT_DST_OPT_SIM_CATCHUP_PACE");
  if (!g_sim_catchup_enabled || !step_chk || !pause_chk)
    return 0;

  if (step_chk->rva <= SJ_WCLI_SIM_UPDATE_FROM_STEP_OFF)
    return 0;
  sim_update_rva = step_chk->rva - SJ_WCLI_SIM_UPDATE_FROM_STEP_OFF;

  /* Silent skip when running against minimal unit-test mock images that only
     populate sj_fps_unlock_checks. */
  if (memcmp((const void *)(g_opt_exe_base + step_chk->rva),
             step_chk->sig, sizeof(step_chk->sig)) != 0 ||
      memcmp((const void *)(g_opt_exe_base + pause_chk->rva),
             pause_chk->sig, sizeof(pause_chk->sig)) != 0) {
    if (g_opt_log)
      g_opt_log("EngineOpt skip SimCatchupPace: cSimulation::Update anchor mismatch");
    return 0;
  }

  if (!sj_opt_install_detour(sim_update_rva, sig_sim_update,
                             sizeof(sig_sim_update), 7U,
                             (uintptr_t)sj_sim_update_hook, &orig,
                             "cSimulation::Update")) {
    return 0;
  }

  g_orig_sim_update = (sim_update_fn)orig;
  g_sim_catchup_installed = 1;
  return 1;
}

static inline uint32_t sj_fmod_current_frame_epoch(void)
{
  uint32_t rframe = (uint32_t)sj_load_control(&g_render_frame_id);
  uint32_t ep = g_fmod_coal_sim_epoch ^ (rframe * 0x9e3779b1U);
  return ep ? ep : 1U;
}

static inline int sj_fmod_try_coalesce_unnamed(const void *self,
                                               const char *sound_path)
{
  const uint8_t *ent;
  DWORD tid;
  float x, z;
  int32_t qx = 0, qz = 0;
  uint64_t shash;

  if (!g_fmod_coal_enabled || !self || !sound_path || sound_path[0] == '\0')
    return 0;
  if (!sj_client_done_loading_map())
    return 0;

  tid = GetCurrentThreadId();
  if (g_fmod_coal_owner_tid == 0)
    g_fmod_coal_owner_tid = tid;
  else if (tid != g_fmod_coal_owner_tid)
    return 0;

  ent = SJ_ABI_RD(const uint8_t *, self, SJ_SOUND_WIN_OFF_OWNER_ENT);
  if (!ent)
    return 0;
  x = SJ_ABI_RD(float, ent, SJ_ENT_WIN_OFF_CACHED_POS_X);
  z = SJ_ABI_RD(float, ent, SJ_ENT_WIN_OFF_CACHED_POS_Z);
  if (!sj_fmod_quantize_1m(x, z, &qx, &qz))
    return 0;

  shash = sj_fmod_hash_path(sound_path);
  if (shash == 0ULL)
    return 0;

  return sj_fmod_coalesce_should_skip(&g_fmod_coal_table, shash, qx, qz,
                                      sj_fmod_current_frame_epoch());
}

/* Detour on cSoundEmitterComponent::PlaySoundLocal1 (unnamed one-shot sounds;
   called AFTER server network sound replication [self+0x80] in fn_snd_play1 and
   by SoundEmitter::Deserialize on clients). */
static void sj_play_sound_local1_hook(void *self, const char *sound_path,
                                      const void *params_map, float volume)
{
  if (sj_fmod_try_coalesce_unnamed(self, sound_path))
    return;
  g_orig_play_sound_local1(self, sound_path, params_map, volume);
}

/* Detour on cSoundEmitterComponent::PlaySoundLocal2: NEVER coalesces named
   sounds (`name_hs != NULL && *name_hs != 0`) so Lua KillSound / PlayingSound /
   SetParameter / SetVolume remain 100% intact; coalesces only empty-name calls. */
static void sj_play_sound_local2_hook(void *self, const uint32_t *name_hs,
                                      const char *sound_path, float volume)
{
  if (name_hs == NULL || *name_hs == 0U) {
    const char *nstr = name_hs ? SJ_ABI_RD(const char *, name_hs, 8U) : NULL;
    if (!nstr || nstr[0] == '\0') {
      if (sj_fmod_try_coalesce_unnamed(self, sound_path))
        return;
    }
  }
  g_orig_play_sound_local2(self, name_hs, sound_path, volume);
}

static int sj_resolve_rel32_call_target(uintptr_t site_rva,
                                        const uint8_t *prefix_and_e8,
                                        size_t prefix_and_e8_len,
                                        uint32_t size_of_image,
                                        uintptr_t *out_target_rva)
{
  const uint8_t *p;
  int32_t rel = 0;
  int64_t target;

  if (!out_target_rva || prefix_and_e8_len < 1U ||
      site_rva + prefix_and_e8_len + 4U > (uintptr_t)size_of_image)
    return 0;
  p = (const uint8_t *)(g_opt_exe_base + site_rva);
  if (memcmp(p, prefix_and_e8, prefix_and_e8_len) != 0)
    return 0;
  memcpy(&rel, p + prefix_and_e8_len, sizeof(rel));
  target = (int64_t)(site_rva + prefix_and_e8_len + 4U) + (int64_t)rel;
  if (target <= 0x1000LL || target + 16LL > (int64_t)size_of_image)
    return 0;
  *out_target_rva = (uintptr_t)target;
  return 1;
}

static int sj_install_fmod_coalesce(void)
{
  /* Verified across all 5 builds (770015 / 768999 / 768736 / 768513 / 765779):
     fn_snd_play1 + 0x22d -> call PlaySoundLocal1 at +0x241 (stolen_len = 5)
     fn_snd_play2 + 0x278 -> call PlaySoundLocal2 at +0x284 (stolen_len = 5) */
  static const uint8_t sig_call1[21] = {
    0x41, 0x80, 0x7c, 0x24, 0x78, 0x00, 0x74, 0x11,
    0x0f, 0x28, 0xde, 0x4c, 0x8b, 0xc5, 0x49, 0x8b,
    0xd6, 0x49, 0x8b, 0xcc, 0xe8
  };
  static const uint8_t sig_local1[16] = {
    0x48, 0x89, 0x6c, 0x24, 0x18, 0x56, 0x57, 0x41,
    0x54, 0x48, 0x81, 0xec, 0x80, 0x00, 0x00, 0x00
  };
  static const uint8_t sig_call2[13] = {
    0x0f, 0x28, 0xde, 0x4d, 0x8b, 0xc5, 0x49, 0x8b,
    0xd4, 0x48, 0x8b, 0xcd, 0xe8
  };
  static const uint8_t sig_local2[16] = {
    0x40, 0x53, 0x56, 0x41, 0x56, 0x41, 0x57, 0x48,
    0x81, 0xec, 0x88, 0x00, 0x00, 0x00, 0x48, 0x8b
  };
  const SjWin64ClientRvas *C = g_cli_rvas;
  const SjWin64EngineRvas *ER;
  uintptr_t loc1_rva = 0, loc2_rva = 0;
  uintptr_t orig1 = 0, orig2 = 0;

  g_fmod_coal_installed = 0;
  g_orig_play_sound_local1 = NULL;
  g_orig_play_sound_local2 = NULL;
  g_fmod_coal_owner_tid = 0;
  g_fmod_coal_sim_epoch = 1U;
  sj_fmod_coalesce_reset(&g_fmod_coal_table);

  g_fmod_coal_enabled = !sj_opt_env_is_disabled("STARVEJIT_DST_OPT_FMOD_COALESCE");
  if (!g_fmod_coal_enabled || !C)
    return 0;

  ER = sj_dst_win64_rvas_for_pe(C->timestamp, C->size_of_image, C->entry_point, 1);
  if (!ER || !ER->direct.fn_snd_play1 || !ER->direct.fn_snd_play2)
    return 0;

  if (!sj_resolve_rel32_call_target(ER->direct.fn_snd_play1 + 0x22dUL,
                                    sig_call1, sizeof(sig_call1),
                                    C->size_of_image, &loc1_rva) ||
      !sj_resolve_rel32_call_target(ER->direct.fn_snd_play2 + 0x278UL,
                                    sig_call2, sizeof(sig_call2),
                                    C->size_of_image, &loc2_rva)) {
    if (g_opt_log)
      g_opt_log("EngineOpt skip FmodCoalesce: PlaySoundLocal call-site mismatch");
    return 0;
  }

  /* Verify both target prologues before patching PlaySoundLocal1. */
  if (!sj_opt_verify_bytes(loc1_rva, sig_local1, sizeof(sig_local1),
                           "cSoundEmitterComponent::PlaySoundLocal1") ||
      !sj_opt_verify_bytes(loc2_rva, sig_local2, sizeof(sig_local2),
                           "cSoundEmitterComponent::PlaySoundLocal2")) {
    return 0;
  }

  if (!sj_opt_install_detour(loc1_rva, sig_local1, sizeof(sig_local1), 5U,
                             (uintptr_t)sj_play_sound_local1_hook, &orig1,
                             "cSoundEmitterComponent::PlaySoundLocal1")) {
    return 0;
  }
  g_orig_play_sound_local1 = (play_sound_local1_fn)orig1;

  if (sj_opt_install_detour(loc2_rva, sig_local2, sizeof(sig_local2), 5U,
                            (uintptr_t)sj_play_sound_local2_hook, &orig2,
                            "cSoundEmitterComponent::PlaySoundLocal2")) {
    g_orig_play_sound_local2 = (play_sound_local2_fn)orig2;
  }

  g_fmod_coal_installed = 1;
  return 1;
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
  g_fps_last_hmon = NULL;
  memset(&g_fps_last_win_rect, 0, sizeof(g_fps_last_win_rect));
  g_fps_last_is_popup = -1;
  g_fps_hz_queried = 0;
  g_fps_last_win_poll_qpc = 0;
  __atomic_store_n(&g_fps_monitor_hz, 60L, __ATOMIC_RELEASE);
  __atomic_store_n(&g_fps_hz_minimized, 0L, __ATOMIC_RELEASE);
  __atomic_store_n(&g_fps_hz_req_hmon, 0UL, __ATOMIC_RELEASE);
  g_fps_is_netbook = 0;
  g_fps_is_minimized = 0;
  g_fps_ever_overridden = 0;
  g_fps_game_was_overridden = 0;
  g_fps_last_applied_netbook = 0;
  g_fps_jit_budget_env_checked = 0;
  g_fps_last_jit_L = 0;
  g_fps_last_jit_G = 0;
  g_fps_last_jit_budget_us = UINT32_MAX;
  g_fps_last_soft_collect = -1;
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
  InterlockedExchange(&g_fps_force_window_poll, 1);

  /* Always register the client SimUpdateGC callback and install the 1%-low
     catch-up pacer + unnamed FMOD one-shot coalescer even if FPSUnlock itself
     is disabled via STARVEJIT_DST_OPT_FPS_UNLOCK=0. */
  sj_dst_opt_win64_server_set_sim_gc_cb(sj_client_on_sim_update_gc);
  (void)sj_install_sim_catchup_pace();
  (void)sj_install_fmod_coalesce();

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
  if (prev == SJ_FPS_MODE_AUTO && norm != SJ_FPS_MODE_AUTO &&
      g_fps_hz_wake_event != NULL) {
    /* Wake worker once so it drops from 2.0s AUTO polling into INFINITE sleep. */
    (void)SetEvent(g_fps_hz_wake_event);
  }
  sj_fps_poll_window_state((norm == SJ_FPS_MODE_AUTO || !g_fps_hz_queried) ? 1 : 0);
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
  out->monitor_hz      = (int)sj_load_control(&g_fps_monitor_hz);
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
