/*
** StarveJIT Windows x86-64 DST Client & Dedicated Server Injector (PLAT-2)
**
** Built as a non-destructive proxy `dbghelp.dll` placed in DST's `bin64/`
** directory (loaded via Wine/Proton per-app DllOverrides or native Windows
** search order). Forwards all 200 dbghelp.dll exports (including
** MiniDumpWriteDump) lazily to `%SystemRoot%\System32\dbghelp.dll`.
**
** Supports BOTH:
**   - dontstarve_steam_x64.exe (DST Client, build 765779)
**   - dontstarve_dedicated_server_nullrenderer_x64.exe (DST Server, build 765779)
**
** Safety guarantees:
**   1. Verifies PE TimeDateStamp + SizeOfImage + AddressOfEntryPoint of the
**      host executable before installing Lua hooks. The temporary entry-point
**      bootstrap also runs on unknown builds to check for updates.
**   2. Verifies the exact 4-byte machine-code prologue of every single one of
**      the 114 hooked functions before patching a single byte.
**   3. Allocates a near trampoline island within +/-1.5GB of .text and patches
**      each 16-byte-aligned target with a 5-byte `jmp rel32` to a 16-byte
**      `jmp qword ptr [rip+0]; <abs64>` stub.
**   4. Preserves all Klei custom Lua 5.1 extensions:
**        - lua_setfuncsource / lua_getfuncsource
**        - luaL_checkboolean / luaL_optboolean
**        - Custom io (VFS + unsafedata/ write sandbox) & restricted os library
**        - Custom luaL_loadfile (VFS reader feeding hooked StarveJIT lua_load)
**        - Custom lua_gc(L, 8, flag) auto-GC toggle
**        - Custom debug.getsize (preserving exact +1 stack balance)
**        - Klei thread-local PCG32 PRNG (shared with WorldSim)
**   5. Supports environment toggles:
**        - STARVEJIT_DST_DISABLE=1    Bypass StarveJIT injection
**        - STARVEJIT_DST_JIT=0        Disable JIT compiler (interpreter mode)
**        - STARVEJIT_DST_OWN_ALLOC=0  Use DST's allocator instead of StarveJIT's (default: 1)
**        - STARVEJIT_DST_DEBUG=1      Verbose panic/pcall diagnostics
**        - STARVEJIT_DST_LOG=<path>   Override log file path
*/

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
#include "luajit.h"
#include "sj_dst_bindings.h"
#include "sj_dst_env.h"
#include "sj_dst_plugins.h"
#include "sj_dst_opt_win64.h"
#include "win64_client/sj_fps_tween_kernels.h"
#include "sj_dst_opt_win64_server.h"
#include "sj_dst_win64_rvas.h"
extern HMODULE sj_dst_win64_module;

/* The shared launcher derives its reporter directory from the image name.
   Use this engine's sibling StarveJIT directory, including for staged engines.
   Keep explicit crash-module queries and the host's updater state unchanged. */
static DWORD sj_report_image_path(HMODULE image, wchar_t *path, DWORD count)
{
  return GetModuleFileNameW(image ? image : sj_dst_win64_module, path, count);
}
#define GetModuleFileNameW sj_report_image_path
#include "sj_reporter_win64.h"
#undef GetModuleFileNameW
#include "sj_updater.h"
#ifdef STARVEJIT_ORACLE_TRACE
#include "sj_dst_oracle_sj.h"
#endif

#ifndef STARVEJIT_WIN64_INJECT_UNIT_TEST
#include "../builds/active_win64_hooks.inc"


/* --- Target binary profiles (Windows x86-64) ---------------------------- */

typedef struct DstProfile {
  const char *name;
  int is_client;
  uint32_t timestamp;
  uint32_t size_of_image;
  uint32_t entry_point;
  uintptr_t off_klei_srand;
  uintptr_t off_klei_rand;
  uintptr_t off_simlua_file;
  uintptr_t off_rdata;
  size_t    sz_rdata;
  uintptr_t off_lua_gc;
  uintptr_t off_updategc_collect_ret;
} DstProfile;

#define SJ_EMIT_WIN64_PROFILES 1
#include "../builds/active_win64_hooks.inc"
#undef SJ_EMIT_WIN64_PROFILES

static uintptr_t g_exe_base = 0;
static uintptr_t g_tramp_base = 0;
static size_t g_tramp_size = 0;
static const DstProfile *g_profile = NULL;
static const SjWin64EngineRvas *g_rvas = NULL;
static int g_dst_debug = 0;
static lua_CFunction g_orig_panic = NULL;
static float g_dst_gc_budget_sec = 0.001f;
static int g_dst_gc_budget_armed = 0;
static uintptr_t g_updategc_collect_ret = 0;
#endif /* !STARVEJIT_WIN64_INJECT_UNIT_TEST */

/* --- Logging ------------------------------------------------------------- */

static void sj_log(const char *fmt, ...)
{
  char msg[1024];
  char line[1152];
  va_list ap;
  DWORD pid = GetCurrentProcessId();

  va_start(ap, fmt);
  vsnprintf(msg, sizeof(msg), fmt, ap);
  va_end(ap);

  snprintf(line, sizeof(line), "[StarveJIT pid=%lu] %s\n",
           (unsigned long)pid, msg);

  fputs(line, stderr);
  fflush(stderr);
  OutputDebugStringA(line);

  {
    wchar_t path[1024];
    FILE *fp = sj_injector_log_path(path, 1024) ? _wfopen(path, L"ab") : NULL;
    if (fp) {
      fputs(line, fp);
      fclose(fp);
    }
  }
}

/* --- Dedicated Server SteamGameServer Exit Teardown (STARVEJIT-2N / 1PP) ---
**
** Windows servers can leave Steam's file writer alive until DLL teardown, where
** Steam aborts the process with 0xc0000409 (STARVEJIT-2N). A Lua close can be a
** world reset, and even the final close precedes DST's last use of Steam, so we
** subscribe sj_finish_steam_server onto the host executable's msvcr90.dll
** _onexit list rather than the proxy's atexit or DllMain.
**
** STARVEJIT-1PP / STARVEJIT-S2 / STARVEJIT-QQ hardening:
**   1. If DST aborts mid-session (e.g. DisplayError() calling exit(6) after a
**      3rd-party mod LuaError while the simulation lua_State is still open, an
**      unprotected Lua panic, or a recent hardware fault), skip
**      SteamGameServer_Shutdown() altogether so Steam's live wait thread is not
**      torn down under an active abort.
**   2. Before calling SteamGameServer_Shutdown(), pin crashhandler64.dll and
**      steamclient64.dll (plus tier0_s64.dll / vstdlib_s64.dll) if loaded via
**      GET_MODULE_HANDLE_EX_FLAG_PIN so SteamGameServer_Shutdown() deregisters
**      the game server cleanly without FreeLibrary unmapping crashhandler64.dll
**      code pages out from under Steam's background wait thread.
*/
#ifdef SJ_DST_VARIANT
extern void sj_win64_on_vm_open(lua_State *L, const SJSharedTelemetry *telem,
                                const volatile ULONGLONG *fault_tick_ptr);
extern void sj_win64_on_vm_close(lua_State *L);
extern void sj_win64_on_vm_panic(void);
extern void sj_win64_register_steam_cleanup(void);
#else
#ifndef GET_MODULE_HANDLE_EX_FLAG_PIN
#define GET_MODULE_HANDLE_EX_FLAG_PIN 0x00000001u
#endif

/* The newstate and close hooks run once per successful VM lifetime. */
static volatile LONG g_sj_win64_tracked_vm_count;
static volatile LONG g_sj_win64_vm_panicked = 0;
static const SJSharedTelemetry * volatile g_sj_win64_active_telem = NULL;
static const volatile ULONGLONG * volatile g_sj_win64_active_fault_tick = NULL;

void sj_win64_on_vm_open(lua_State *L, const SJSharedTelemetry *telem,
                         const volatile ULONGLONG *fault_tick_ptr)
{
  if (telem) {
    InterlockedExchangePointer((PVOID volatile *)&g_sj_win64_active_telem,
                               (PVOID)telem);
  }
  if (fault_tick_ptr) {
    InterlockedExchangePointer((PVOID volatile *)&g_sj_win64_active_fault_tick,
                               (PVOID)fault_tick_ptr);
  }
  if (L) InterlockedIncrement(&g_sj_win64_tracked_vm_count);
}

void sj_win64_on_vm_close(lua_State *L)
{
  if (L) InterlockedDecrement(&g_sj_win64_tracked_vm_count);
}

void sj_win64_on_vm_panic(void)
{
  InterlockedExchange(&g_sj_win64_vm_panicked, 1);
}

#ifdef STARVEJIT_WIN64_INJECT_UNIT_TEST
static void sj_win64_reset_vm_tracking_for_test(void)
{
  InterlockedExchange(&g_sj_win64_tracked_vm_count, 0);
  InterlockedExchange(&g_sj_win64_vm_panicked, 0);
  InterlockedExchangePointer((PVOID volatile *)&g_sj_win64_active_telem, NULL);
  InterlockedExchangePointer((PVOID volatile *)&g_sj_win64_active_fault_tick, NULL);
}
#endif

static int sj_win64_should_bypass_steam_shutdown(void)
{
  const SJSharedTelemetry *t;
  if (InterlockedCompareExchange(&g_sj_win64_vm_panicked, 0, 0) != 0)
    return 1;
  if (InterlockedCompareExchange(&g_sj_win64_tracked_vm_count, 0, 0) > 0)
    return 1;
  t = (const SJSharedTelemetry *)g_sj_win64_active_telem;
  /* A first-chance DebugBreak can return to normal play and clean exit. */
  if (t && sj_telem_load_acquire_u32(&t->crash_recorded) != 0 &&
      t->crash_signal != EXCEPTION_BREAKPOINT) {
    const volatile ULONGLONG *ft =
        (const volatile ULONGLONG *)g_sj_win64_active_fault_tick;
    ULONGLONG tick = ft ? *ft : 0;
    if (tick != 0 && (GetTickCount64() - tick) < 5000ULL)
      return 1;
  }
  return 0;
}

static unsigned sj_pin_steam_teardown_modules(void)
{
  static const wchar_t * const k_steam_mods[] = {
    L"crashhandler64.dll",
    L"steamclient64.dll",
    L"tier0_s64.dll",
    L"vstdlib_s64.dll"
  };
  unsigned pinned_mask = 0;
  size_t i;
  for (i = 0; i < sizeof(k_steam_mods) / sizeof(k_steam_mods[0]); i++) {
    HMODULE h = NULL;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN, k_steam_mods[i], &h) &&
        h != NULL) {
      pinned_mask |= (1u << i);
    }
  }
  return pinned_mask;
}

typedef int32_t (__cdecl *SjSteamGetPipeFn)(void);
typedef void (__cdecl *SjSteamShutdownFn)(void);

static int sj_finish_steam_server_with(SjSteamGetPipeFn pipe,
                                       SjSteamShutdownFn shutdown,
                                       unsigned *out_pinned_mask)
{
  if (out_pinned_mask) *out_pinned_mask = 0;
  if (sj_win64_should_bypass_steam_shutdown()) {
    sj_log("Steam game server at exit: bypassed shutdown (unclosed VM or fatal abort)");
    return 0;
  }
  if (!pipe || !shutdown) {
    sj_log("Steam game server cleanup failed: SDK exports unavailable");
  } else if (pipe() == 0) {
    sj_log("Steam game server at exit: already closed");
  } else {
    unsigned pinned = sj_pin_steam_teardown_modules();
    if (out_pinned_mask) *out_pinned_mask = pinned;
    shutdown();
    if (pipe() == 0)
      sj_log("Steam game server at exit: closed remaining connection");
    else
      sj_log("Steam game server cleanup failed: connection still open");
  }
  return 0;
}

static int __cdecl sj_finish_steam_server(void)
{
  HMODULE sdk = GetModuleHandleW(L"steam_api64.dll");
  SjSteamGetPipeFn pipe = sdk
    ? (SjSteamGetPipeFn)(void *)GetProcAddress(sdk, "SteamGameServer_GetHSteamPipe")
    : NULL;
  SjSteamShutdownFn shutdown = sdk
    ? (SjSteamShutdownFn)(void *)GetProcAddress(sdk, "SteamGameServer_Shutdown")
    : NULL;
  return sj_finish_steam_server_with(pipe, shutdown, NULL);
}

static BOOL CALLBACK sj_register_host_exit(PINIT_ONCE once, PVOID arg, PVOID *context)
{
  /* Only subscribe to the host's normal exit. No Lua semantics run in its CRT. */
  typedef int (__cdecl *ExitCallback)(void);
  typedef ExitCallback (__cdecl *OnExit)(ExitCallback);
  HMODULE crt = GetModuleHandleW(L"msvcr90.dll");
  OnExit on_exit = crt ? (OnExit)(void *)GetProcAddress(crt, "_onexit") : NULL;
  (void)once; (void)arg; (void)context;
  return on_exit && on_exit(sj_finish_steam_server) != NULL;
}

void sj_win64_register_steam_cleanup(void)
{
  static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
  if (!InitOnceExecuteOnce(&once, sj_register_host_exit, NULL, NULL))
    sj_log("Steam game server cleanup failed: cannot register host exit callback");
}
#endif

#ifndef STARVEJIT_WIN64_INJECT_UNIT_TEST

static void sj_plugin_log_cb(const char *msg)
{
  sj_log("%s", msg);
}

static void sj_win64_plugin_preload_cb(const char *plugin_id, const char *modname)
{
  if (g_profile && g_profile->is_client &&
      sj_plugin_needs_anim_handoff(plugin_id, modname)) {
    if (!sj_dst_opt_win64_yield_draw_anim_frame()) {
      sj_log("WARNING: animation plugin '%s' (mod '%s') requested renderer handoff, "
             "but active renderer prologues could not be handed over cleanly",
             plugin_id ? plugin_id : "?", modname ? modname : "?");
    }
  }
}

static char g_sj_conflict_dlls[128] = { 0 };

/* Detect conflicting third-party proxy/injector DLLs placed directly inside
   <DST>\bin64\ (e.g. old 240FPS / HyperSmooth dinput8.dll, DontStarveLuaJIT2
   winmm.dll / Injector.dll, iphlpapi.dll, version.dll). Checks ONLY the game's
   own executable directory on disk so Windows System32 DLLs never match. */
static void sj_detect_local_bin64_conflicts(void)
{
  static const struct {
    const wchar_t *wname;
    const char *aname;
  } k_proxies[] = {
    { L"dinput8.dll",   "dinput8.dll" },
    { L"winmm.dll",     "winmm.dll" },
    { L"Injector.dll",  "Injector.dll" },
    { L"frida-gum.dll", "frida-gum.dll" },
    { L"iphlpapi.dll",  "iphlpapi.dll" },
    { L"version.dll",   "version.dll" },
  };
  wchar_t exe_dir[MAX_PATH];
  DWORD len = GetModuleFileNameW(NULL, exe_dir, MAX_PATH);
  wchar_t *sep = NULL;
  size_t i, pos = 0;

  g_sj_conflict_dlls[0] = '\0';
  if (len == 0 || len >= MAX_PATH)
    return;
  for (i = 0; i < len; i++) {
    if (exe_dir[i] == L'\\' || exe_dir[i] == L'/')
      sep = &exe_dir[i];
  }
  if (!sep)
    return;
  sep[1] = L'\0';

  for (i = 0; i < sizeof(k_proxies) / sizeof(k_proxies[0]); i++) {
    wchar_t cand[MAX_PATH];
    DWORD attr;
    if (_snwprintf(cand, MAX_PATH, L"%ls%ls", exe_dir, k_proxies[i].wname) < 0)
      continue;
    cand[MAX_PATH - 1] = L'\0';
    attr = GetFileAttributesW(cand);
    if (attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY)) {
      int n = snprintf(g_sj_conflict_dlls + pos, sizeof(g_sj_conflict_dlls) - pos,
                       "%s%s", pos ? ", " : "", k_proxies[i].aname);
      if (n > 0 && pos + (size_t)n < sizeof(g_sj_conflict_dlls))
        pos += (size_t)n;
    }
  }
  if (g_sj_conflict_dlls[0] != '\0') {
    sj_log("WARNING: conflicting local proxy DLL(s) detected in bin64 (%s) — "
           "bypassing colliding Win64 C++ engine/render detours for safety; "
           "please remove %s from bin64",
           g_sj_conflict_dlls, g_sj_conflict_dlls);
  }
}

static volatile LONG g_coload_luajit2_warned = 0;

/* Cold-path-only check for co-loaded DontStarveLuaJIT2 (Injector.dll /
   frida-gum.dll). Never called on any Lua/JIT hot path. */
static const char *sj_detect_coloaded_luajit2(void)
{
  if (GetModuleHandleA("Injector.dll") != NULL)
    return "Injector.dll";
  if (GetModuleHandleA("frida-gum.dll") != NULL)
    return "frida-gum.dll";
  return NULL;
}

static void sj_warn_if_coloaded_luajit2(const char *phase)
{
  const char *mod = sj_detect_coloaded_luajit2();
  if (mod && InterlockedCompareExchange(&g_coload_luajit2_warned, 1, 0) == 0) {
    sj_log("WARNING: co-loaded DontStarveLuaJIT2 detected (%s at %s) — "
           "running two LuaJIT injectors in the same process is unsupported; "
           "skipping StarveJIT plugin_main.lua dispatch to avoid double-executing plugins",
           mod, phase);
  }
}

/* --- Klei custom wrappers ------------------------------------------------ */

static void sj_build_win64_patches(int is_client, char *buf, size_t sz)
{
  if (sj_env_is_false("STARVEJIT_DST_ENGINE_OPT")) {
    snprintf(buf, sz, "disabled");
    return;
  }
  if (g_sj_conflict_dlls[0] != '\0') {
    snprintf(buf, sz, "bypassed_conflict(%.96s)", g_sj_conflict_dlls);
    return;
  }
  if (is_client) {
    int bullet = !sj_env_is_false("STARVEJIT_DST_BULLET_OPT");
    int vis = !sj_env_is_false("STARVEJIT_DST_CLIENT_VIS_OPT");
    int net = !sj_env_is_false("STARVEJIT_DST_CLIENT_NET_BUDGET_MS");
    snprintf(buf, sz, "%s%s%s%s%s",
             bullet ? "bullet" : "",
             (bullet && (vis || net)) ? "," : "",
             vis ? "client_vis" : "",
             (vis && net) ? "," : "",
             net ? "net_pacing" : "");
    if (!buf[0]) snprintf(buf, sz, "none");
  } else {
    snprintf(buf, sz, "win64_server_opts");
  }
}

#ifdef SJ_DST_VARIANT
extern void sj_win64_updater_on_newstate(lua_State *L);
extern void sj_win64_updater_on_gc_tick(int is_client);
extern void sj_win64_updater_on_lua_close(lua_State *L, int is_client);
#else
static lua_State * volatile g_sj_win64_main_state = NULL;
static volatile LONG g_sj_win64_boot_gc_ticks = 0;
static volatile LONG g_sj_win64_boot_healthy_marked = 0;

static int sj_win64_host_bin_dir_utf8(char *out, size_t out_cap)
{
  wchar_t wpath[1024];
  wchar_t *sep;
  int n;
  DWORD len = GetModuleFileNameW(NULL, wpath, 1024);
  if (!len || len >= 1024) return 0;
  wpath[len] = L'\0';
  sep = wcsrchr(wpath, L'\\');
  if (!sep) sep = wcsrchr(wpath, L'/');
  if (!sep) return 0;
  *sep = L'\0';
  n = WideCharToMultiByte(CP_UTF8, 0, wpath, -1, out, (int)out_cap, NULL, NULL);
  if (n <= 0 || (size_t)n > out_cap) {
    out[0] = '\0';
    return 0;
  }
  return 1;
}

void sj_win64_updater_on_newstate(lua_State *L)
{
  if (!L) return;
  InterlockedCompareExchangePointer(
      (PVOID volatile *)&g_sj_win64_main_state, (PVOID)L, NULL);
}

void sj_win64_updater_on_gc_tick(int is_client)
{
  if (g_sj_win64_boot_healthy_marked)
    return;
  {
    LONG ticks = InterlockedIncrement(&g_sj_win64_boot_gc_ticks);
    uint64_t telem_ticks = g_sj_telem ? g_sj_telem->tick_count : 0;
    if ((uint64_t)ticks >= SJ_UPDATER_HEALTHY_TICKS ||
        telem_ticks >= SJ_UPDATER_HEALTHY_TICKS) {
      if (InterlockedCompareExchange(&g_sj_win64_boot_healthy_marked, 1, 0) == 0) {
        char bin_dir[4096];
        if (sj_win64_host_bin_dir_utf8(bin_dir, sizeof(bin_dir))) {
          sj_updater_mark_boot_healthy_utf8(
              bin_dir, SJ_ENGINE_VERSION, is_client,
              (uint32_t)GetCurrentProcessId());
        }
      }
    }
  }
}

void sj_win64_updater_on_lua_close(lua_State *L, int is_client)
{
  if (!L) return;
  if (InterlockedCompareExchangePointer(
          (PVOID volatile *)&g_sj_win64_main_state, NULL, (PVOID)L) == (PVOID)L) {
    char bin_dir[4096];
    if (sj_win64_host_bin_dir_utf8(bin_dir, sizeof(bin_dir))) {
      sj_updater_mark_clean_close_utf8(
          bin_dir, SJ_ENGINE_VERSION, is_client,
          (uint32_t)GetCurrentProcessId());
    }
  }
}
#endif

static lua_State *sj_dst_newstate(lua_Alloc f, void *ud)
{
  lua_State *L = NULL;
  int jit_on = !sj_env_is_false("STARVEJIT_DST_JIT");
  int own_alloc = !sj_env_is_false("STARVEJIT_DST_OWN_ALLOC");
  int auto_gc = sj_env_is_true("STARVEJIT_DST_AUTO_GC");
  char patches[128];
  sj_build_win64_patches(g_profile ? g_profile->is_client : 0, patches, sizeof(patches));
  sj_report_start(g_profile ? g_profile->is_client : 0, jit_on, own_alloc, auto_gc,
                  g_exe_base, (uintptr_t)sj_dst_win64_module,
                  g_tramp_base, g_tramp_size, patches);

  if (g_dst_debug)
    sj_log("sj_dst_newstate(f=%p, ud=%p)", (void *)f, ud);

  if (own_alloc) {
    L = luaL_newstate();
  } else {
    L = lua_newstate(f, ud);
    if (!L) L = luaL_newstate();
  }

#ifdef STARVEJIT_HAS_TNEW_PRESIZE
  /* Trained sizes change pairs() order. Even a standalone benchmark
     environment override must not leak into a game state. */
  if (L) starvejit_set_tnew_presize(L, 0);
#endif
#ifdef STARVEJIT_HAS_DISALLOW_BYTECODE
  /* Mirror Klei DST's unconditional LoadHeader rejection of \x1b bytecode
     unless explicitly opted out via STARVEJIT_DST_ALLOW_BYTECODE=1. */
  if (L)
    starvejit_set_disallow_bytecode(L, !sj_env_is_true("STARVEJIT_DST_ALLOW_BYTECODE"));
#endif
#ifdef STARVEJIT_HAS_MSVCR90_STRTOD
  /* Mirror Vanilla Win64 DST's MSVCR90.dll strtod() parse-time rounding
     (STARVEJIT-62) via pure-C zero-dependency implementation. */
  if (L)
    starvejit_set_msvcr90_strtod(L, 1);
#endif
#ifdef STARVEJIT_HAS_RODATA_RANGE
  if (L && g_exe_base && g_profile)
    starvejit_set_rodata_range(L, g_exe_base + g_profile->off_rdata, g_profile->sz_rdata);
#endif
#ifdef STARVEJIT_HAS_DIRECT_CFUNC
  if (L && g_exe_base && g_profile)
    sj_dst_opt_win64_server_register_direct(L);
#endif

  if (L && !auto_gc) {
    /* Mirror Klei's persistent L+0xc0 == 0 default (auto-GC disabled unless
       lua_gc(L, 8, 1) / -alternate_gc is requested). */
    starvejit_gc_set_auto(L, 0);
  }
  if (L && !jit_on) {
    luaJIT_setmode(L, 0, LUAJIT_MODE_ENGINE | LUAJIT_MODE_OFF);
  }
#ifdef STARVEJIT_ORACLE_TRACE
  sj_trace_on_newstate(L);
#endif
  if (L) {
    sj_win64_updater_on_newstate(L);
    sj_win64_on_vm_open(L, g_sj_telem, &g_sj_last_fault_tick);
  }
  if (g_dst_debug)
    sj_log("sj_dst_newstate -> L=%p", (void *)L);
  return L;
}

typedef const char *(*dst_geterror_fn)(void);

static int sj_dst_has_error(void)
{
  if (!g_exe_base || !g_rvas) return 0;
  return ((dst_geterror_fn)(g_exe_base + g_rvas->stdlib.lua_geterror))() != NULL;
}

static void sj_dst_prof_push(void *self, const char *name, const char *file, int line)
{
  unsigned char cat = (line == SJ_DST_SIMLUA_PROF_LINE && g_profile &&
                       file == (const char *)(g_exe_base + g_profile->off_simlua_file)) ? 1 : 0;
  (void)self;
  starvejit_profiler_zone_push(name, file, line, cat);
}

static void sj_dst_prof_pop(void *self)
{
  (void)self;
  starvejit_profiler_zone_pop();
}

/* Per-OS-thread C-call nesting depth guard matching PUC-Rio Lua 5.1
   LUAI_MAXCCALLS (200) + error-handler headroom (+25 = 225). Prevents
   recursive GLOBAL.pcall / GLOBAL.xpcall (including across coroutines)
   from exhausting Win64's 1 MiB C stack. Uses native Win32 TLS (zero
   libwinpthread dependency) and always restores depth before returning. */
#define SJ_DST_LUAI_MAXCCALLS     200u
#define SJ_DST_LUAI_MAXCCALLS_ERR (SJ_DST_LUAI_MAXCCALLS + (SJ_DST_LUAI_MAXCCALLS >> 3))

static DWORD g_pcall_depth_tls = TLS_OUT_OF_INDEXES;
static volatile LONG g_pcall_depth_fallback = 0;

static inline DWORD sj_pcall_depth_slot(void)
{
  DWORD slot = g_pcall_depth_tls;
  if (slot == TLS_OUT_OF_INDEXES) {
    DWORD alloc = TlsAlloc();
    if (alloc != TLS_OUT_OF_INDEXES) {
      DWORD prev = (DWORD)InterlockedCompareExchange(
          (LONG volatile *)&g_pcall_depth_tls, (LONG)alloc, (LONG)TLS_OUT_OF_INDEXES);
      if (prev != TLS_OUT_OF_INDEXES) {
        TlsFree(alloc);
        slot = prev;
      } else {
        slot = alloc;
      }
    }
  }
  return slot;
}

static inline uintptr_t sj_pcall_depth_get(void)
{
  DWORD slot = sj_pcall_depth_slot();
  if (slot != TLS_OUT_OF_INDEXES)
    return (uintptr_t)TlsGetValue(slot);
  return (uintptr_t)InterlockedCompareExchange(&g_pcall_depth_fallback, 0, 0);
}

static inline uintptr_t sj_pcall_depth_enter(void)
{
  DWORD slot = sj_pcall_depth_slot();
  if (slot != TLS_OUT_OF_INDEXES) {
    uintptr_t prev = (uintptr_t)TlsGetValue(slot);
    TlsSetValue(slot, (LPVOID)(prev + 1u));
    return prev;
  }
  return (uintptr_t)(InterlockedIncrement(&g_pcall_depth_fallback) - 1);
}

static inline void sj_pcall_depth_leave(uintptr_t prev)
{
  DWORD slot = g_pcall_depth_tls;
  if (slot != TLS_OUT_OF_INDEXES) {
    TlsSetValue(slot, (LPVOID)prev);
  } else {
    InterlockedDecrement(&g_pcall_depth_fallback);
  }
}

static int sj_dst_pcall_checked(lua_State *L, int nargs, int nresults, int errfunc)
{
  uintptr_t depth = sj_pcall_depth_get();
  uintptr_t prev;
  int rc;
#ifdef STARVEJIT_ORACLE_TRACE
  int tr_active = sj_oracle_is_active();
  int tr_depth = 0;
  int tr_saved_call = 0;
#endif
  if (depth >= SJ_DST_LUAI_MAXCCALLS_ERR) {
    int new_top = lua_gettop(L) - (nargs + 1);
    if (new_top < 0) new_top = 0;
    lua_settop(L, new_top);
    lua_pushliteral(L, "C stack overflow");
    return LUA_ERRERR;
  }
#ifdef STARVEJIT_ORACLE_TRACE
  if (tr_active) {
    sj_trace_ensure_hook(L);
    sj_trace_check_reentry(L, "lua_pcall");
    tr_depth = sj_oracle_tls_inc_pcall_depth();
    tr_saved_call = sj_oracle_tls_get_call_depth();
    if (sj_oracle_tls_enter_trace()) {
      sj_oracle_log_pcall_in(tr_depth, nargs, nresults, errfunc);
      sj_oracle_tls_leave_trace();
    }
  }
#endif
  prev = sj_pcall_depth_enter();
  starvejit_profiler_lua_enter(L);
  rc = lua_pcall(L, nargs, nresults, errfunc);
  starvejit_profiler_lua_leave(L);
  sj_pcall_depth_leave(prev);
  if (rc == 0 && sj_dst_has_error())
    rc = LUA_ERRRUN;
#ifdef STARVEJIT_ORACLE_TRACE
  if (tr_active) {
    if (rc != 0) {
      while (sj_oracle_tls_get_call_depth() > tr_saved_call)
        sj_oracle_tls_dec_call_depth();
    }
    if (sj_oracle_tls_enter_trace()) {
      int top_t = (L && lua_gettop(L) > 0) ? lua_type(L, -1) : SJ_ORACLE_TNONE;
      sj_oracle_log_pcall_out_ex((void *)L, &g_sj_trace_api,
                                 tr_depth, nargs, nresults, errfunc, rc,
                                 rc != 0 ? sj_trace_peek_err(L) : NULL, top_t);
      sj_oracle_tls_leave_trace();
    }
    sj_oracle_tls_dec_pcall_depth();
  }
#endif
  return rc;
}

static int sj_dst_load_hook(lua_State *L, lua_Reader reader, void *dt,
                            const char *chunkname)
{
#ifdef STARVEJIT_HAS_TNEW_PRESIZE
  if (L && chunkname && strstr(chunkname, "worldgen") != NULL)
    starvejit_set_tnew_presize(L, 0);
#endif
#ifdef STARVEJIT_ORACLE_TRACE
  int rc = sj_trace_lua_load_wrap(L, reader, dt, chunkname);
#else
  int rc = lua_load(L, reader, dt, chunkname);
#endif
  sj_telemetry_on_chunk_load(L);
  if (rc == 0 && sj_dst_has_error())
    rc = LUA_ERRRUN;
  return rc;
}

#ifndef STARVEJIT_ORACLE_TRACE
static int sj_dst_loadbuffer_hook(lua_State *L, const char *buff, size_t sz,
                                  const char *name)
{
  int rc = luaL_loadbuffer(L, buff, sz, name);
  sj_telemetry_on_chunk_load(L);
  return rc;
}

static int sj_dst_loadstring_hook(lua_State *L, const char *s)
{
  int rc = luaL_loadstring(L, s);
  sj_telemetry_on_chunk_load(L);
  return rc;
}
#endif

#ifdef STARVEJIT_HAS_DIRECT_REENTRY_CB
static void sj_direct_reentry_cb_win64(lua_State *L, void *retaddr)
{
  HMODULE mod = NULL;
  char mod_path[MAX_PATH];
  const char *mod_name = "<unknown>";
  if (retaddr &&
      GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                         GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                         (LPCSTR)retaddr, &mod) && mod != NULL) {
    DWORD n = GetModuleFileNameA(mod, mod_path, (DWORD)sizeof(mod_path));
    if (n > 0 && n < sizeof(mod_path)) {
      const char *slash = strrchr(mod_path, '\\');
      const char *fslash = strrchr(mod_path, '/');
      if (fslash && (!slash || fslash > slash)) slash = fslash;
      mod_name = slash ? (slash + 1) : mod_path;
    }
    sj_log("WARNING [STARVEJIT-6S]: unexpected Lua C-API re-entry from Direct-Bridge leaf at %s+0x%llx (ra=%p, L=%p) — deferred trace flush armed",
           mod_name, (unsigned long long)((uintptr_t)retaddr - (uintptr_t)mod),
           retaddr, (void *)L);
  } else {
    sj_log("WARNING [STARVEJIT-6S]: unexpected Lua C-API re-entry from Direct-Bridge leaf at <unknown> (ra=%p, L=%p) — deferred trace flush armed",
           retaddr, (void *)L);
  }
  sj_telemetry_sync_lua(L);
}
#endif

static int sj_dst_lua_pcall(lua_State *L)
{
  int status;
  luaL_checkany(L, 1);
  if (sj_pcall_depth_get() >= SJ_DST_LUAI_MAXCCALLS) {
    lua_settop(L, 0);
    lua_pushboolean(L, 0);
    lua_pushliteral(L, "C stack overflow");
    return 2;
  }
  status = sj_dst_pcall_checked(L, lua_gettop(L) - 1, LUA_MULTRET, 0);
  lua_pushboolean(L, (status == 0));
  lua_insert(L, 1);
  return lua_gettop(L);
}

static int sj_dst_lua_xpcall(lua_State *L)
{
  int status;
  uintptr_t depth;
  luaL_checkany(L, 2);
  lua_settop(L, 2);
  depth = sj_pcall_depth_get();
  if (depth >= SJ_DST_LUAI_MAXCCALLS) {
    if (depth >= SJ_DST_LUAI_MAXCCALLS_ERR) {
      lua_settop(L, 0);
      lua_pushboolean(L, 0);
      lua_pushliteral(L, "error in error handling");
      return 2;
    }
    {
      uintptr_t prev;
      lua_pushvalue(L, 2); /* errfunc */
      lua_pushliteral(L, "C stack overflow");
      /* Invoke errfunc without sj_dst_has_error() override: Klei's
         debug.traceback (db_errorfb) unconditionally calls lua_seterror(), so
         sj_dst_pcall_checked() would flip rc=0 to LUA_ERRRUN and discard the
         traceback string with "error in error handling". */
      prev = sj_pcall_depth_enter();
      starvejit_profiler_lua_enter(L);
      status = lua_pcall(L, 1, 1, 0);
      starvejit_profiler_lua_leave(L);
      sj_pcall_depth_leave(prev);
    }
    if (status != 0) {
      lua_settop(L, 0);
      lua_pushboolean(L, 0);
      lua_pushliteral(L, "error in error handling");
      return 2;
    }
    lua_pushboolean(L, 0);
    lua_insert(L, -2);
    return 2;
  }
  lua_insert(L, 1);  /* put error function under function to be called */
  status = sj_dst_pcall_checked(L, 0, LUA_MULTRET, 1);
  lua_pushboolean(L, (status == 0));
  lua_replace(L, 1);
  return lua_gettop(L);
}

#ifndef STARVEJIT_ORACLE_TRACE
#include "sj_win64_lua_fps_bridge.inc"

/* Read-only C getter for <exe_dir>\StarveJIT\updater_status.txt so the
   Workshop companion mod never depends on Klei VFS unsafedata/ paths or
   untrusted mod-writable files when StarveJIT is active. */
static int l_sj_client_updater_ready_version(lua_State *L)
{
  wchar_t exe[1024], status_path[1280], *sep;
  DWORD len = GetModuleFileNameW(NULL, exe, 1024);
  HANDLE h;
  BY_HANDLE_FILE_INFORMATION fi;
  char buf[64];
  DWORD nread = 0;
  size_t end;
  const char *ver;
  int n;

  if (!len || len >= 1024) {
    lua_pushnil(L);
    return 1;
  }
  sep = wcsrchr(exe, L'\\');
  if (!sep) sep = wcsrchr(exe, L'/');
  if (!sep) {
    lua_pushnil(L);
    return 1;
  }
  *sep = 0;
  n = swprintf(status_path, 1280, L"%ls\\StarveJIT\\updater_status.txt", exe);
  if (n <= 0 || n >= 1280) {
    lua_pushnil(L);
    return 1;
  }
  h = CreateFileW(status_path, GENERIC_READ,
                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                  NULL, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
  if (h == INVALID_HANDLE_VALUE) {
    lua_pushnil(L);
    return 1;
  }
  if (!GetFileInformationByHandle(h, &fi) ||
      (fi.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0 ||
      fi.nFileSizeHigh != 0 || fi.nFileSizeLow < 16 || fi.nFileSizeLow > 45 ||
      !ReadFile(h, buf, sizeof(buf) - 1, &nread, NULL)) {
    CloseHandle(h);
    lua_pushnil(L);
    return 1;
  }
  CloseHandle(h);
  if (nread != fi.nFileSizeLow || memchr(buf, '\0', nread) != NULL ||
      strncmp(buf, "ready_version=", 14) != 0) {
    lua_pushnil(L);
    return 1;
  }
  end = (size_t)nread;
  if (buf[end - 1] != '\n') {
    lua_pushnil(L);
    return 1;
  }
  end--;
  if (end > 14 && buf[end - 1] == '\r')
    end--;
  buf[end] = '\0';
  ver = buf + 14;
  if (!sj_semver_is_valid(ver)) {
    lua_pushnil(L);
    return 1;
  }
  lua_pushstring(L, ver);
  return 1;
}
#endif

static void sj_dst_openlibs(lua_State *L)
{
  static const luaL_Reg sj_libs[] = {
    { LUA_TABLIBNAME,       luaopen_table },
    { LUA_STRLIBNAME,       luaopen_string },
    { LUA_MATHLIBNAME,      luaopen_math },
    { LUA_DBLIBNAME,        luaopen_debug },
    /* Omit luaopen_bit: Klei's native Luna<Bit> provides unsigned _G.bit;
       opening LuaJIT's signed bit would leak into package.loaded["bit"]. */
    { LUA_STARVEJITLIBNAME, luaopen_starvejit },
    { NULL, NULL }
  };
  const luaL_Reg *lib;
  lua_CFunction dst_open_io = (lua_CFunction)(g_exe_base + g_rvas->stdlib.luaopen_io);
  lua_CFunction dst_open_os = (lua_CFunction)(g_exe_base + g_rvas->stdlib.luaopen_os);
  lua_CFunction dst_open_package = (lua_CFunction)(g_exe_base + g_rvas->stdlib.luaopen_package);
  lua_CFunction dst_db_errorfb = (lua_CFunction)(g_exe_base + g_rvas->stdlib.db_errorfb);
  sj_dst_loadfile_fn dst_lual_loadfile = (sj_dst_loadfile_fn)(g_exe_base + g_rvas->stdlib.lual_loadfile);
  int jit_off = sj_env_is_false("STARVEJIT_DST_JIT");

  if (g_dst_debug)
    sj_log("sj_dst_openlibs(L=%p)", (void *)L);

  lua_pushcfunction(L, luaopen_base);
  lua_pushliteral(L, "");
  lua_call(L, 1, 0);

  /* Open Klei's native package library so package.loaders[2] (loader_Lua) uses
     Klei's VFS and package.loadlib / C loaders keep DST's native DLL sandbox,
     then link package.preload to StarveJIT's registry _PRELOAD table. */
  lua_pushcfunction(L, dst_open_package);
  lua_pushliteral(L, LUA_LOADLIBNAME);
  lua_call(L, 1, 0);
  starvejit_dst_sync_package_preload(L);

  for (lib = sj_libs; lib->func; lib++) {
    lua_pushcfunction(L, lib->func);
    lua_pushstring(L, lib->name);
    lua_call(L, 1, 0);
  }

  /* Restore Klei's native debug.traceback (db_errorfb) which flags DST's engine
     error buffer, route pcall/xpcall through sj_dst_pcall_hook to mirror
     Klei's luaD_pcall error-flag check, and route dofile/loadfile through
     Klei's VFS luaL_loadfile (instead of raw C fopen). */
  lua_getfield(L, LUA_GLOBALSINDEX, LUA_DBLIBNAME);
  if (lua_istable(L, -1)) {
    lua_pushcfunction(L, dst_db_errorfb);
    lua_setfield(L, -2, "traceback");
  }
  lua_pop(L, 1);

  lua_pushcfunction(L, sj_dst_lua_pcall);
  lua_setfield(L, LUA_GLOBALSINDEX, "pcall");
  lua_pushcfunction(L, sj_dst_lua_xpcall);
  lua_setfield(L, LUA_GLOBALSINDEX, "xpcall");
  starvejit_dst_install_vfs_file_funcs(L, dst_lual_loadfile);
#ifdef STARVEJIT_ORACLE_TRACE
  sj_trace_install_openlibs_hooks(L);
#endif

  /* Open Klei's native sandboxed io and restricted os libraries on top of
     StarveJIT's hooked Lua 5.1 C API. */
  lua_pushcfunction(L, dst_open_io);
  lua_pushliteral(L, LUA_IOLIBNAME);
  lua_call(L, 1, 0);

  lua_pushcfunction(L, dst_open_os);
  lua_pushliteral(L, LUA_OSLIBNAME);
  lua_call(L, 1, 0);

  sj_warn_if_coloaded_luajit2("openlibs");
  lua_getfield(L, LUA_GLOBALSINDEX, LUA_STARVEJITLIBNAME);
  if (lua_istable(L, -1)) {
    if (g_sj_conflict_dlls[0] != '\0') {
      lua_pushstring(L, g_sj_conflict_dlls);
      lua_setfield(L, -2, "conflict_dlls");
    }
#ifndef STARVEJIT_ORACLE_TRACE
    if (g_profile && g_profile->is_client) {
      lua_pushcfunction(L, l_sj_client_set_target_fps);
      lua_setfield(L, -2, "set_target_fps");
      lua_pushcfunction(L, l_sj_client_set_anim_tween);
      lua_setfield(L, -2, "set_anim_tween");
      lua_pushcfunction(L, l_sj_client_fps_status);
      lua_setfield(L, -2, "client_fps_status");
      lua_pushcfunction(L, l_sj_client_updater_ready_version);
      lua_setfield(L, -2, "updater_ready_version");
    }
#endif
  }
  lua_pop(L, 1);
  sj_dst_plugins_set_preload_cb(sj_win64_plugin_preload_cb);
  sj_dst_plugins_init(L, g_profile ? g_profile->is_client : 0, sj_plugin_log_cb);

  if (jit_off) {
    luaJIT_setmode(L, 0, LUAJIT_MODE_ENGINE | LUAJIT_MODE_OFF);
  }
#ifdef STARVEJIT_HAS_DIRECT_REENTRY_CB
  starvejit_set_direct_reentry_cb(L, sj_direct_reentry_cb_win64);
#endif
  sj_telemetry_set_lua_state_win64(L);
  sj_telemetry_sync_lua_ex(L, 1);

  if (g_dst_debug)
    sj_log("sj_dst_openlibs done");
}

static int sj_dst_panic_wrap(lua_State *L)
{
  int top = lua_gettop(L);
  const char *msg = (top > 0 && lua_type(L, -1) == LUA_TSTRING)
                      ? lua_tostring(L, -1) : NULL;
  sj_win64_on_vm_panic();
  sj_telemetry_record_panic(L, msg);
  if (g_dst_debug) {
    sj_log("PANIC: %s (top=%d)", msg ? msg : "(non-string)", top);
  }
  if (g_orig_panic)
    return g_orig_panic(L);
  return 0;
}

static lua_CFunction sj_dst_atpanic_hook(lua_State *L, lua_CFunction panicf)
{
  lua_CFunction prev = g_orig_panic;
  if (panicf != sj_dst_panic_wrap)
    g_orig_panic = panicf;
  lua_atpanic(L, sj_dst_panic_wrap);
  return prev;
}

static int sj_dst_pcall_hook(lua_State *L, int nargs, int nresults, int errfunc)
{
  int rc = sj_dst_pcall_checked(L, nargs, nresults, errfunc);
  if (rc != 0 && g_dst_debug) {
    const char *msg = (lua_gettop(L) > 0 && lua_type(L, -1) == LUA_TSTRING)
                        ? lua_tostring(L, -1) : NULL;
    sj_log("lua_pcall failed rc=%d err=%s", rc, msg ? msg : "(non-string)");
  }
  return rc;
}

static void sj_dst_lua_close(lua_State *L)
{
#ifdef STARVEJIT_ORACLE_TRACE
  sj_oracle_flush();
#endif
  sj_win64_on_vm_close(L);
  if (g_profile) {
    sj_win64_updater_on_lua_close(L, g_profile->is_client);
    if (g_profile->is_client)
      sj_dst_opt_win64_on_lua_close(L);
    else
      sj_win64_register_steam_cleanup();
    sj_dst_opt_win64_server_on_lua_close(L);
  }
  sj_telemetry_clear_lua_state_win64(L);
  lua_close(L);
}

static void sj_dst_set_gc_time_budget(float budget_sec)
{
  if (g_profile && g_profile->is_client && budget_sec > 0.0f) {
    float scale = sj_dst_opt_win64_get_gc_budget_scale();
    if (scale < 0.999f) {
      budget_sec *= scale;
      if (budget_sec < 0.00025f)
        budget_sec = 0.00025f;
    }
  }
  g_dst_gc_budget_sec = budget_sec;
  g_dst_gc_budget_armed = 1;
}

static __attribute__((noinline)) int sj_dst_gc(lua_State *L, int what, int data)
{
  uintptr_t ret_addr = (uintptr_t)__builtin_return_address(0);
  int rc;
  if (what == LUA_GCSTEP || what == LUA_GCCOLLECT) {
    sj_telemetry_on_gc_tick(L);
    if (g_profile)
      sj_win64_updater_on_gc_tick(g_profile->is_client);
  }
  /* Klei extension: what == 8 toggles persistent automatic GC gate (L+0xc0). */
  if (what == 8) {
    starvejit_gc_set_auto(L, data ? 1 : 0);
    rc = 0;
  } else if (what == LUA_GCSTEP && data == 0 && g_dst_gc_budget_armed) {
    float budget = g_dst_gc_budget_sec;
    g_dst_gc_budget_armed = 0;
    rc = starvejit_gc_step_budget(L, budget);
  } else if (what == LUA_GCCOLLECT && g_updategc_collect_ret &&
             ret_addr == g_updategc_collect_ret &&
             starvejit_gc_update_collect_guard(L, g_dst_gc_budget_sec)) {
    rc = 0;
  } else {
    rc = lua_gc(L, what, data);
  }
#ifdef STARVEJIT_ORACLE_TRACE
  if (sj_oracle_tls_enter_trace()) {
    sj_oracle_log_compat_gc(what, data, rc);
    sj_oracle_tls_leave_trace();
  }
#endif
  return rc;
}

static const char SJ_IO_SANDBOX_KEY = 0;

static int sj_dst_is_io_sandboxed(lua_State *L)
{
  int res = 1;  /* Default: enforce DST's unsafedata/ write sandbox. */
  if (!L) return 1;
  lua_pushlightuserdata(L, (void *)&SJ_IO_SANDBOX_KEY);
  lua_rawget(L, LUA_REGISTRYINDEX);
  if (lua_isboolean(L, -1))
    res = lua_toboolean(L, -1);
  lua_pop(L, 1);
  return res;
}

static void sj_dst_set_io_sandboxed(lua_State *L, int enabled)
{
  if (!L) return;
  lua_pushlightuserdata(L, (void *)&SJ_IO_SANDBOX_KEY);
  lua_pushboolean(L, enabled ? 1 : 0);
  lua_rawset(L, LUA_REGISTRYINDEX);
}

/* StarveJIT-safe replacement for DST's debug.getsize(val) helper,
   which otherwise inspects PUC-Rio Lua 5.1 internal TValue/Table structs. */
static int l_sj_debug_getsize(lua_State *L)
{
  int t = lua_type(L, 1);
  size_t sz = 0;
  if (t == LUA_TSTRING) {
    size_t len = 0;
    lua_tolstring(L, 1, &len);
    sz = 24 + len + 1;
  } else if (t == LUA_TTABLE) {
    sz = 64 + lua_objlen(L, 1) * 8;
  } else if (t == LUA_TUSERDATA) {
    sz = 48 + lua_objlen(L, 1);
  } else if (t == LUA_TFUNCTION) {
    sz = 48;
  } else if (t == LUA_TTHREAD) {
    sz = 128;
  }
  lua_pushinteger(L, (lua_Integer)sz);
  return 1;
}

static void sj_dst_register_debug_getsize(lua_State *L)
{
  lua_getfield(L, LUA_GLOBALSINDEX, "debug");
  if (lua_istable(L, -1)) {
    lua_pushcfunction(L, l_sj_debug_getsize);
    lua_setfield(L, -2, "getsize");
  }
  /* NOTE: DST's original helper (0x139940 client / 0x129010 server) pushes
     `debug` and an unused table, sets debug.getsize, and pops only 1 item,
     leaving `debug` (+1) on the stack to balance a matching pop in the caller.
     Preserve exact stack balance! */
}

/* --- Verified 111-entry hook table (Client + Server build 765779) --------
**
** Note: lua_gethook and lua_gethookcount are intentionally omitted because
** MSVC /OPT:ICF folded them with unrelated C++ member getters in the binary,
** and DST C++ never calls either function (debug.gethook is supplied directly
** by StarveJIT's luaopen_debug).
*/

typedef struct WinHookEntry {
  uintptr_t client_rva;
  uintptr_t server_rva;
  uint8_t sig[4];
  void *target;
  const char *name;
} WinHookEntry;

#define SJ_EMIT_WIN64_HOOK_TABLE 1
#include "../builds/active_win64_hooks.inc"
#undef SJ_EMIT_WIN64_HOOK_TABLE

static uint8_t *alloc_near_trampoline(uintptr_t near_addr, size_t sz)
{
  SYSTEM_INFO si;
  uintptr_t gran, map_sz, off;
  const uintptr_t max_off = 0x60000000UL;  /* +/- 1.5 GB */

  GetSystemInfo(&si);
  gran = (uintptr_t)(si.dwAllocationGranularity ? si.dwAllocationGranularity : 0x10000U);
  map_sz = (sz + gran - 1) & ~(gran - 1);

  for (off = gran; off <= max_off; off += gran) {
    uintptr_t candidates[2];
    int n = 0, k;
    candidates[n++] = (near_addr + off) & ~(gran - 1);
    if (near_addr > off + 0x100000UL)
      candidates[n++] = (near_addr - off) & ~(gran - 1);

    for (k = 0; k < n; k++) {
      MEMORY_BASIC_INFORMATION mbi;
      uintptr_t cand = candidates[k];
      if (VirtualQuery((LPCVOID)cand, &mbi, sizeof(mbi)) == 0)
        continue;
      if (mbi.State != MEM_FREE)
        continue;
      if (mbi.RegionSize < map_sz)
        continue;

      void *mem = VirtualAlloc((LPVOID)cand, map_sz,
                               MEM_RESERVE | MEM_COMMIT,
                               PAGE_EXECUTE_READWRITE);
      if (!mem)
        continue;
      intptr_t diff = (intptr_t)((uintptr_t)mem - near_addr);
      if (diff >= -0x70000000LL && diff <= 0x70000000LL) {
        return (uint8_t *)mem;
      }
      VirtualFree(mem, 0, MEM_RELEASE);
    }
  }
  return NULL;
}

static int sj_start_profile(uintptr_t exe_base, const DstProfile *prof)
{
  size_t nhooks = sizeof(g_hooks_active) / sizeof(g_hooks_active[0]);
  uint8_t *tramp;
  DWORD old_prot = 0;
  size_t i;

  if (sj_env_is_true("STARVEJIT_DST_DISABLE")) {
    sj_log("Bypassed (STARVEJIT_DST_DISABLE)");
    return 0;
  }

  g_exe_base = exe_base;
  g_profile = prof;
  g_rvas = sj_dst_win64_rvas_for_pe(prof->timestamp, prof->size_of_image,
                                    prof->entry_point, prof->is_client);
  if (!g_rvas) {
    sj_log("Abort inject (%s): missing Win64 RVA profile", prof->name);
    g_exe_base = 0; g_profile = NULL;
    return 0;
  }

  /* 1. Verify exact machine-code prologues for Klei stdlib/VFS entrypoints and
        EVERY hook site before modifying anything. */
  {
    typedef struct StdlibSigCheck {
      const char *name;
      uintptr_t rva;
      uint8_t sig[16];
      size_t len;
    } StdlibSigCheck;
    const StdlibSigCheck checks[6] = {
      { "stdlib.luaopen_io",      g_rvas->stdlib.luaopen_io,      { SJ_WIN_SIG_STDLIB_LUAOPEN_IO },      4 },
      { "stdlib.luaopen_os",      g_rvas->stdlib.luaopen_os,      { SJ_WIN_SIG_STDLIB_LUAOPEN_OS },      4 },
      { "stdlib.luaopen_package", g_rvas->stdlib.luaopen_package, { SJ_WIN_SIG_STDLIB_LUAOPEN_PACKAGE }, 4 },
      { "stdlib.db_errorfb",      g_rvas->stdlib.db_errorfb,      { SJ_WIN_SIG_STDLIB_DB_ERRORFB },      4 },
      { "stdlib.lua_geterror",    g_rvas->stdlib.lua_geterror,    { SJ_WIN_SIG_STDLIB_LUA_GETERROR },    3 },
      { "stdlib.lual_loadfile",   g_rvas->stdlib.lual_loadfile,   { SJ_WIN_SIG_STDLIB_LUAL_LOADFILE },   4 }
    };
    for (i = 0; i < 6; i++) {
      const uint8_t *p = (const uint8_t *)(g_exe_base + checks[i].rva);
      if (memcmp(p, checks[i].sig, checks[i].len) != 0) {
        sj_log("Abort inject (%s): unexpected prologue at %s (rva=0x%llx got %02x %02x %02x %02x)",
               prof->name, checks[i].name, (unsigned long long)checks[i].rva,
               p[0], p[1], p[2], p[3]);
        g_exe_base = 0; g_profile = NULL; g_rvas = NULL;
        return 0;
      }
    }
  }
  for (i = 0; i < nhooks; i++) {
    uintptr_t rva = prof->is_client ? g_hooks_active[i].client_rva
                                    : g_hooks_active[i].server_rva;
    const uint8_t *p = (const uint8_t *)(g_exe_base + rva);
    if (memcmp(p, g_hooks_active[i].sig, 4) != 0) {
      sj_log("Abort inject (%s): unexpected prologue at %s (rva=0x%llx got %02x %02x %02x %02x)",
             prof->name, g_hooks_active[i].name, (unsigned long long)rva,
             p[0], p[1], p[2], p[3]);
      g_exe_base = 0; g_profile = NULL; g_rvas = NULL;
      return 0;
    }
  }

  /* 2. Allocate near trampoline island within +/-1.5GB of .text. */
  tramp = alloc_near_trampoline(g_exe_base + 0x420000UL, nhooks * 16);
  if (!tramp) {
    sj_log("Abort inject (%s): failed to VirtualAlloc near trampoline", prof->name);
    return 0;
  }

  /* 2b. Verify every rel32 displacement is in range and build trampoline stubs
         BEFORE modifying a single byte in the host executable. */
  for (i = 0; i < nhooks; i++) {
    uintptr_t rva = prof->is_client ? g_hooks_active[i].client_rva
                                    : g_hooks_active[i].server_rva;
    uint8_t *site = (uint8_t *)(g_exe_base + rva);
    uint8_t *stub = tramp + i * 16;
    uintptr_t target = (uintptr_t)g_hooks_active[i].target;
    intptr_t rel = (intptr_t)stub - (intptr_t)(site + 5);

    if (rel < INT32_MIN || rel > INT32_MAX) {
      sj_log("Abort inject (%s): rel32 out of range for %s", prof->name, g_hooks_active[i].name);
      VirtualFree(tramp, 0, MEM_RELEASE);
      return 0;
    }

    /* Trampoline stub: jmp qword ptr [rip+0]; <uint64_t target>; nop; nop */
    stub[0] = 0xff;
    stub[1] = 0x25;
    stub[2] = 0x00;
    stub[3] = 0x00;
    stub[4] = 0x00;
    stub[5] = 0x00;
    memcpy(stub + 6, &target, sizeof(target));
    stub[14] = 0x90;
    stub[15] = 0x90;
  }

  /* Acquire every writable range before committing any jump. Restore in
     reverse order because multiple sites may share a protection page. */
  if (!VirtualProtect(tramp, nhooks * 16, PAGE_EXECUTE_READ, &old_prot) ||
      !FlushInstructionCache(GetCurrentProcess(), tramp, nhooks * 16)) {
    sj_log("Abort inject (%s): cannot finalize trampoline", prof->name);
    VirtualFree(tramp, 0, MEM_RELEASE);
    return 0;
  }
  {
    DWORD saved[sizeof(g_hooks_active) / sizeof(g_hooks_active[0])];
    uint8_t *sites[sizeof(g_hooks_active) / sizeof(g_hooks_active[0])];
    for (i = 0; i < nhooks; i++) {
      uintptr_t rva = prof->is_client ? g_hooks_active[i].client_rva
                                      : g_hooks_active[i].server_rva;
      sites[i] = (uint8_t *)(g_exe_base + rva);
      if (!VirtualProtect(sites[i], 5, PAGE_EXECUTE_READWRITE, &saved[i])) {
        sj_log("Abort inject (%s): VirtualProtect failed at %s (err=%lu)",
               prof->name, g_hooks_active[i].name, (unsigned long)GetLastError());
        while (i) {
          --i;
          if (!VirtualProtect(sites[i], 5, saved[i], &old_prot))
            sj_log("Cannot restore protection at %s", g_hooks_active[i].name);
        }
        VirtualFree(tramp, 0, MEM_RELEASE);
        return 0;
      }
    }
    for (i = 0; i < nhooks; i++) {
      int32_t rel32 = (int32_t)((intptr_t)(tramp + i * 16) - (intptr_t)(sites[i] + 5));
      sites[i][0] = 0xe9;
      memcpy(sites[i] + 1, &rel32, sizeof(rel32));
    }
    while (i) {
      --i;
      if (!VirtualProtect(sites[i], 5, saved[i], &old_prot))
        sj_log("Cannot restore protection at %s", g_hooks_active[i].name);
      if (!FlushInstructionCache(GetCurrentProcess(), sites[i], 5))
        sj_log("Cannot flush instruction cache at %s", g_hooks_active[i].name);
    }
  }
  g_tramp_base = (uintptr_t)tramp;
  g_tramp_size = nhooks * 16;

  /* 4. Route StarveJIT's math.random / math.randomseed through Klei's
        thread-local PCG32 PRNG (shared with WorldSim) for 100% seed parity. */
  starvejit_set_prng_hooks(
      (void (*)(unsigned int))(g_exe_base + prof->off_klei_srand),
      (unsigned int (*)(void))(g_exe_base + prof->off_klei_rand),
      4294967295.0);

  if (sj_env_is_true("STARVEJIT_DST_DEBUG")) {
    g_dst_debug = 1;
  }

  {
    const uint8_t *call_site = (const uint8_t *)(g_exe_base + prof->off_updategc_collect_ret - 5);
    if (call_site[0] == 0xe8) {
      int32_t disp = 0;
      uintptr_t target;
      memcpy(&disp, call_site + 1, sizeof(disp));
      target = (g_exe_base + prof->off_updategc_collect_ret) + (intptr_t)disp;
      if (target == g_exe_base + prof->off_lua_gc)
        g_updategc_collect_ret = g_exe_base + prof->off_updategc_collect_ret;
    }
  }
  starvejit_profiler_set_host_info(prof->is_client ? "DST-Client-Win64" : "DST-Server-Win64",
                                   g_exe_base);
  /* Strictly read-only PE .rdata section, never covering writable .data/.tls. */
  starvejit_profiler_set_static_range(g_exe_base + prof->off_rdata, prof->sz_rdata);
  {
    int jit_on = !sj_env_is_false("STARVEJIT_DST_JIT");
    sj_log("Injected into %s: %zu Lua 5.1 C API entrypoints redirected -> StarveJIT (JIT=%s)",
           prof->name, nhooks, jit_on ? "ON" : "OFF");
  }
  sj_warn_if_coloaded_luajit2("attach");

#ifdef STARVEJIT_ORACLE_TRACE
  sj_oracle_init_ex(1);
  if (sj_oracle_is_active() && !getenv("STARVEJIT_DST_LOADLUA_OPT")) {
    /* Route Win64 kleiloadlua through Klei's hooked luaL_loadbuffer so LOADBUF
       events align 1:1 with Vanilla dbghelp_oracle.dll from event #1. */
    _putenv("STARVEJIT_DST_LOADLUA_OPT=0");
  }
#endif

  /* 5. Detect conflicting local bin64 proxy DLLs (e.g. old 240FPS/HyperSmooth
        dinput8.dll or residual winmm.dll) before installing C++ engine/render
        detours so colliding C++ hooks are safely bypassed and warned in UI. */
  sj_detect_local_bin64_conflicts();
  if (g_sj_conflict_dlls[0] == '\0') {
    sj_dst_opt_win64_engine_init_pe(g_exe_base, prof->timestamp,
                                    prof->size_of_image, prof->entry_point,
                                    prof->is_client, NULL, sj_log);
    sj_dst_opt_win64_server_set_chunk_load_cb(sj_telemetry_on_chunk_load);
    if (prof->is_client)
      sj_dst_opt_win64_install_pe(g_exe_base, prof->timestamp,
                                  prof->size_of_image, prof->entry_point,
                                  prof->is_client, sj_log);
  }

#ifdef STARVEJIT_ORACLE_TRACE
  if (sj_oracle_is_active()) {
    typedef struct {
      uintptr_t rva;
      uint8_t stolen;
      uint8_t sig[16];
      void *hook_fn;
      void **tramp_out;
      int enabled;
    } SjWinPassHook;
    SjWinPassHook ph[2] = {
      { g_rvas->stdlib.lual_loadfile, SJ_WIN_STOLEN_STDLIB_LUAL_LOADFILE,
        { SJ_WIN_SIG_STDLIB_LUAL_LOADFILE },
        (void *)sj_trace_klei_loadfile_hook, (void **)&g_sj_tramp_klei_loadfile,
        sj_oracle_wants_load_or_dump() },
      { prof->is_client ? DST_WIN_RVA_LL_REQUIRE_CLI : DST_WIN_RVA_LL_REQUIRE_SRV,
        SJ_WIN_STOLEN_INJ_LL_REQUIRE,
        { SJ_WIN_SIG_INJ_LL_REQUIRE },
        (void *)sj_trace_klei_require_hook, (void **)&g_sj_tramp_klei_require,
        sj_oracle_wants(SJ_ORACLE_EV_COMPAT) },
    };
    uint8_t *pt = alloc_near_trampoline(g_exe_base + 0x430000UL, 256);
    if (pt) {
      size_t k, installed = 0;
      for (k = 0; k < 2; k++) {
        uint8_t *site = (uint8_t *)(g_exe_base + ph[k].rva);
        uint8_t *slot = pt + k * 64u;
        uint8_t *dstub = slot;
        uint8_t *otramp = slot + 16u;
        uintptr_t haddr = (uintptr_t)ph[k].hook_fn;
        uintptr_t resume_addr = (uintptr_t)(site + ph[k].stolen);
        if (!ph[k].enabled) continue;
        if (memcmp(site, ph[k].sig, ph[k].stolen) != 0) continue;
        dstub[0] = 0xff; dstub[1] = 0x25;
        dstub[2] = dstub[3] = dstub[4] = dstub[5] = 0x00;
        memcpy(dstub + 6, &haddr, sizeof(haddr));
        memcpy(otramp, site, ph[k].stolen);
        otramp[ph[k].stolen + 0] = 0xff; otramp[ph[k].stolen + 1] = 0x25;
        otramp[ph[k].stolen + 2] = otramp[ph[k].stolen + 3] = 0x00;
        otramp[ph[k].stolen + 4] = otramp[ph[k].stolen + 5] = 0x00;
        memcpy(otramp + ph[k].stolen + 6, &resume_addr, sizeof(resume_addr));
        *ph[k].tramp_out = (void *)otramp;
        installed++;
      }
      if (installed > 0) {
        DWORD prot = 0;
        VirtualProtect(pt, 256, PAGE_EXECUTE_READ, &prot);
        FlushInstructionCache(GetCurrentProcess(), pt, 256);
        for (k = 0; k < 2; k++) {
          uint8_t *site = (uint8_t *)(g_exe_base + ph[k].rva);
          uint8_t *dstub = pt + k * 64u;
          DWORD op = 0;
          int32_t r32;
          size_t b;
          if (!ph[k].enabled || !*ph[k].tramp_out) continue;
          if (!VirtualProtect(site, 16, PAGE_EXECUTE_READWRITE, &op)) continue;
          r32 = (int32_t)((intptr_t)(dstub - (site + 5)));
          site[0] = 0xe9;
          memcpy(site + 1, &r32, sizeof(r32));
          for (b = 5u; b < (size_t)ph[k].stolen; b++) site[b] = 0x90;
          FlushInstructionCache(GetCurrentProcess(), site, 16);
          VirtualProtect(site, 16, op, &op);
        }
      }
    }
    sj_log("Oracle trace active (mask=0x%x, hook=%s, ring=%u)",
           g_sj_oracle.mask, sj_oracle_hook_enabled() ? "ON" : "OFF", g_sj_oracle.ring_cap);
  }
#endif
  return 1;
}

static void sj_stop_profile(void)
{
#ifdef STARVEJIT_ORACLE_TRACE
  sj_oracle_shutdown();
#endif
  if (g_sj_exception_observer)
    RemoveVectoredExceptionHandler(g_sj_exception_observer);
  if (g_pcall_depth_tls != TLS_OUT_OF_INDEXES) {
    TlsFree(g_pcall_depth_tls);
    g_pcall_depth_tls = TLS_OUT_OF_INDEXES;
  }
}

#include "sj_win64_entry.inc"
#endif /* !STARVEJIT_WIN64_INJECT_UNIT_TEST */
