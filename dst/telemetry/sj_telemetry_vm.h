/* Cold-path telemetry shared by the Linux and Windows injectors.
 * The platform owns the lifetime of g_sj_telem. */
#ifndef SJ_TELEMETRY_VM_H
#define SJ_TELEMETRY_VM_H
#ifndef _WIN32
#include <time.h>
#endif
#include "luajit.h"
#include "sj_telemetry.h"

/* Minimum wall-clock interval between periodic runtime snapshot scans so
 * high-refresh clients never scan J->sizetrace or dirty mapped telemetry pages
 * multiple times per second. Crash/panic and openlibs force immediate sync. */
#define SJ_TELEMETRY_SYNC_MIN_INTERVAL_MS 500ULL

static volatile uint64_t  g_sj_load_chunks;
static volatile uint64_t  g_sj_last_sync_ms;
static volatile uintptr_t g_sj_last_sync_L;
#ifdef _WIN32
static volatile uint64_t  g_sj_telem_qpc_freq;
#endif

#ifdef STARVEJIT_WIN64_CLI_UNIT_TEST
static int      g_sj_telem_test_clock_override = 0;
static uint64_t g_sj_telem_test_now_ms = 0ULL;
#endif

/* Monotonic millisecond timestamp (+1 so 0 means uninitialized). */
static inline uint64_t sj_telemetry_now_ms(void)
{
#ifdef STARVEJIT_WIN64_CLI_UNIT_TEST
  if (g_sj_telem_test_clock_override)
    return g_sj_telem_test_now_ms + 1ULL;
#endif
#ifdef _WIN32
  LARGE_INTEGER now;
  uint64_t freq = __atomic_load_n(&g_sj_telem_qpc_freq, __ATOMIC_RELAXED);
  uint64_t q;
  if (freq == 0ULL) {
    LARGE_INTEGER lf;
    if (QueryPerformanceFrequency(&lf) && lf.QuadPart > 0) {
      freq = (uint64_t)lf.QuadPart;
      __atomic_store_n(&g_sj_telem_qpc_freq, freq, __ATOMIC_RELAXED);
    } else {
      return 0ULL;
    }
  }
  if (!QueryPerformanceCounter(&now) || now.QuadPart < 0)
    return 0ULL;
  q = (uint64_t)now.QuadPart;
  return (q / freq) * 1000ULL + ((q % freq) * 1000ULL) / freq + 1ULL;
#else
  struct timespec ts;
  if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0 && ts.tv_sec >= 0)
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000L) + 1ULL;
  return 0ULL;
#endif
}

static void sj_telemetry_on_code_range(uint64_t base, uint64_t size, uint32_t kind)
{
  if (g_sj_telem)
    sj_telemetry_add_range(g_sj_telem, base, size, kind);
}

static void sj_telemetry_sync_lua_ex(lua_State *L, int force)
{
  SJRuntimeSnapshot snap;
  uint32_t i, seq;
  uint64_t now_ms;
  if (!g_sj_telem || !L) return;
  now_ms = sj_telemetry_now_ms();
  if (!force && now_ms != 0ULL) {
    uint64_t prev_ms = __atomic_load_n(&g_sj_last_sync_ms, __ATOMIC_ACQUIRE);
    uintptr_t prev_L = __atomic_load_n(&g_sj_last_sync_L, __ATOMIC_ACQUIRE);
    if (prev_ms != 0ULL && prev_L == (uintptr_t)L &&
        now_ms >= prev_ms &&
        (now_ms - prev_ms) < SJ_TELEMETRY_SYNC_MIN_INTERVAL_MS) {
      return;
    }
  }
  if (!starvejit_get_runtime_snapshot(L, &snap)) return;
  if (!sj_telemetry_write_begin(g_sj_telem, &seq)) return;
  g_sj_telem->gc_total_bytes = snap.gc_total_bytes;
  g_sj_telem->mcode_total_bytes = snap.mcode_total_bytes;
  g_sj_telem->mcode_free_bytes = snap.mcode_free_bytes;
  g_sj_telem->traces_compiled = snap.traces_compiled;
  g_sj_telem->traces_aborted = snap.traces_aborted;
  g_sj_telem->traces_flushed = snap.traces_flushed;
  g_sj_telem->live_traces = snap.live_traces;
  g_sj_telem->jit_flags = snap.jit_flags;
  g_sj_telem->mjit_enabled = snap.mjit_enabled;
  g_sj_telem->mjit_active = snap.mjit_active;
  g_sj_telem->mjit_compiled_funcs = snap.mjit_compiled_funcs;
  g_sj_telem->mjit_failed_funcs = snap.mjit_failed_funcs;
  g_sj_telem->mjit_mcode_bytes = snap.mjit_mcode_bytes;
  g_sj_telem->mjit_arenas = snap.mjit_arenas;
  g_sj_telem->last_trace_no = snap.last_trace_no;
  g_sj_telem->last_abort_code = snap.last_abort_code;
  sj_telemetry_copy_str(g_sj_telem->last_trace_loc,
                        sizeof(g_sj_telem->last_trace_loc),
                        snap.last_trace_loc);
  for (i = 0; i < snap.num_code_ranges && i < SJ_MAX_CODE_RANGES; i++) {
    sj_telemetry_add_range_unlocked(g_sj_telem,
                                    snap.code_ranges[i].base,
                                    snap.code_ranges[i].size,
                                    snap.code_ranges[i].kind);
  }
  if (now_ms != 0ULL) {
    __atomic_store_n(&g_sj_last_sync_L, (uintptr_t)L, __ATOMIC_RELEASE);
    __atomic_store_n(&g_sj_last_sync_ms, now_ms, __ATOMIC_RELEASE);
  }
  sj_telemetry_write_end(g_sj_telem, seq);
}

static inline void sj_telemetry_sync_lua(lua_State *L)
{
  sj_telemetry_sync_lua_ex(L, 0);
}

static void sj_telemetry_on_gc_tick(lua_State *L)
{
  uint64_t ticks;
  if (!g_sj_telem) return;
  ticks = sj_telem_add_fetch_u64(&g_sj_telem->tick_count, 1ULL);
  if ((ticks & 63ULL) == 1ULL)
    sj_telemetry_sync_lua(L);
}

static void sj_telemetry_on_chunk_load(lua_State *L)
{
  uint64_t n;
  if (!g_sj_telem || !L) return;
  n = sj_telem_add_fetch_u64(&g_sj_load_chunks, 1ULL);
  if ((n & 31ULL) == 0ULL)
    sj_telemetry_sync_lua(L);
}

static void sj_telemetry_record_panic(lua_State *L, const char *msg)
{
  uint32_t seq;
  if (!g_sj_telem) return;
  if (sj_telemetry_write_begin(g_sj_telem, &seq)) {
    sj_telemetry_copy_str(g_sj_telem->panic_msg, sizeof(g_sj_telem->panic_msg),
                          msg ? msg : "(non-string)");
    sj_telemetry_write_end(g_sj_telem, seq);
  } else {
    sj_telemetry_copy_str(g_sj_telem->panic_msg, sizeof(g_sj_telem->panic_msg),
                          msg ? msg : "(non-string)");
  }
  sj_telemetry_sync_lua_ex(L, 1);
}

#endif
