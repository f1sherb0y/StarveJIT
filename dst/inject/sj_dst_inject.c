/*
** StarveJIT Linux x86-64 DST Dedicated Server Injector (PR-7 / VER-2)
**
** Loaded via LD_PRELOAD=libstarvejit_dst.so when launching DST Dedicated Server
** (dontstarve_dedicated_server_nullrenderer_x64).
**
** Because DST statically links a stripped copy of PUC-Rio Lua 5.1 directly into
** the PIE executable, this library:
**   1. Locates the main PIE executable via dl_iterate_phdr and verifies its
**      GNU Build-ID (safely no-oping in any other process, such as crash
**      reporters or shell wrappers).
**   2. Allocates a nearby executable trampoline island within +/-2GB of .text.
**   3. Verifies the endbr64 prologue at every target entrypoint and patches
**      each statically-linked Lua 5.1 C API function with a 9-byte
**      (endbr64 + jmp rel32) detour redirecting directly into StarveJIT.
**   4. Preserves Klei's custom Lua 5.1 extensions:
**        - lua_setfuncsource / lua_getfuncsource
**        - luaL_checkboolean / luaL_optboolean
**        - Custom io (VFS + unsafedata/ write sandbox) & restricted os library
**        - Custom luaL_loadfile (VFS reader feeding StarveJIT's lua_load)
**        - Custom lua_gc(L, 8, flag) auto-GC toggle
*/

#define _GNU_SOURCE
#include <dlfcn.h>
#include <elf.h>
#include <execinfo.h>
#include <link.h>
#if defined(__GLIBC__)
#include <malloc.h>
#endif
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <ucontext.h>
#include <unistd.h>

#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
#include "luajit.h"
#include "sj_dst_bindings.h"
#include "sj_dst_env.h"
#include "sj_dst_plugins.h"
#include "sj_dst_opt_linux.h"
#include "sj_reporter_linux.h"
#include "sj_updater.h"
#ifdef STARVEJIT_ORACLE_TRACE
#include "sj_dst_oracle_sj.h"
#endif

#include "../builds/active_meta.inc"
#include "../builds/active_linux_hooks.inc"

static uintptr_t g_pie_base = 0;
static uintptr_t g_tramp_base = 0;
static size_t g_tramp_size = 0;
static int g_dst_hooked = 0;

static float g_dst_gc_budget_sec = 0.001f;
static int g_dst_gc_budget_armed = 0;
static uintptr_t g_updategc_collect_ret = 0;

static void sj_dst_prof_push(void *self, const char *name, const char *file, int line)
{
  unsigned char cat = (line == SJ_DST_SIMLUA_PROF_LINE &&
                       file == (const char *)(g_pie_base + DST_OFF_SIMLUA_FILE)) ? 1 : 0;
  (void)self;
  starvejit_profiler_zone_push(name, file, line, cat);
}

static void sj_dst_prof_pop(void *self)
{
  (void)self;
  starvejit_profiler_zone_pop();
}

typedef const char *(*dst_geterror_fn)(void);

static int sj_dst_has_error(void)
{
  if (!g_pie_base) return 0;
  return ((dst_geterror_fn)(g_pie_base + DST_OFF_LUA_GETERROR))() != NULL;
}

static int sj_dst_pcall_checked(lua_State *L, int nargs, int nresults, int errfunc)
{
  int rc;
#ifdef STARVEJIT_ORACLE_TRACE
  int tr_active = sj_oracle_is_active();
  int tr_depth = 0;
  int tr_saved_call = 0;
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
  starvejit_profiler_lua_enter(L);
  rc = lua_pcall(L, nargs, nresults, errfunc);
  starvejit_profiler_lua_leave(L);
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
  if (chunkname && strstr(chunkname, "worldgen") != NULL)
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
static void sj_direct_reentry_cb_linux(lua_State *L, void *retaddr)
{
  Dl_info dli;
  char msg[512];
  long pid = (long)getpid();
  if (retaddr && dladdr(retaddr, &dli)) {
    const char *fname = dli.dli_fname ? dli.dli_fname : "<unknown>";
    const char *slash = strrchr(fname, '/');
    const char *mod = slash ? (slash + 1) : fname;
    uintptr_t off = (uintptr_t)retaddr - (uintptr_t)dli.dli_fbase;
    if (dli.dli_sname) {
      snprintf(msg, sizeof(msg),
               "[StarveJIT pid=%ld] WARNING [STARVEJIT-6S]: unexpected Lua C-API re-entry from Direct-Bridge leaf at %s+0x%lx (%s+0x%lx, ra=%p, L=%p) — deferred trace flush armed\n",
               pid, mod, (unsigned long)off, dli.dli_sname,
               (unsigned long)((uintptr_t)retaddr - (uintptr_t)dli.dli_saddr),
               retaddr, (void *)L);
    } else {
      snprintf(msg, sizeof(msg),
               "[StarveJIT pid=%ld] WARNING [STARVEJIT-6S]: unexpected Lua C-API re-entry from Direct-Bridge leaf at %s+0x%lx (ra=%p, L=%p) — deferred trace flush armed\n",
               pid, mod, (unsigned long)off, retaddr, (void *)L);
    }
  } else {
    snprintf(msg, sizeof(msg),
             "[StarveJIT pid=%ld] WARNING [STARVEJIT-6S]: unexpected Lua C-API re-entry from Direct-Bridge leaf at pie+0x%lx (ra=%p, L=%p) — deferred trace flush armed\n",
             pid,
             (retaddr && g_pie_base) ? (unsigned long)((uintptr_t)retaddr - g_pie_base) : 0UL,
             retaddr, (void *)L);
  }
  fputs(msg, stderr);
  fflush(stderr);
  sj_report_append_log_linux(msg);
  sj_telemetry_sync_lua(L);
}
#endif

static int sj_dst_lua_pcall(lua_State *L)
{
  int status;
  luaL_checkany(L, 1);
  status = sj_dst_pcall_checked(L, lua_gettop(L) - 1, LUA_MULTRET, 0);
  lua_pushboolean(L, (status == 0));
  lua_insert(L, 1);
  return lua_gettop(L);
}

static int sj_dst_lua_xpcall(lua_State *L)
{
  int status;
  luaL_checkany(L, 2);
  lua_settop(L, 2);
  lua_insert(L, 1);  /* put error function under function to be called */
  status = sj_dst_pcall_checked(L, 0, LUA_MULTRET, 1);
  lua_pushboolean(L, (status == 0));
  lua_replace(L, 1);
  return lua_gettop(L);
}

/* --- Klei custom wrappers ------------------------------------------------ */

static int g_dst_debug = 0;

static void sj_segv_handler(int sig, siginfo_t *si, void *uctx)
{
  ucontext_t *uc = (ucontext_t *)uctx;
  uintptr_t rip = (uintptr_t)uc->uc_mcontext.gregs[REG_RIP];
  uintptr_t rsp = (uintptr_t)uc->uc_mcontext.gregs[REG_RSP];
  void *bt[24];
  int n;
  Dl_info dli;

  fprintf(stderr, "\n[StarveJIT-DBG] Signal %d at addr=%p RIP=0x%lx (pie+0x%lx) RSP=0x%lx\n",
          sig, si->si_addr, (unsigned long)rip,
          (unsigned long)(rip - g_pie_base), (unsigned long)rsp);
  if (dladdr((void *)rip, &dli)) {
    fprintf(stderr, "[StarveJIT-DBG] dladdr: %s fbase=0x%lx (+0x%lx) sym=%s (+0x%lx)\n",
            dli.dli_fname ? dli.dli_fname : "?",
            (unsigned long)dli.dli_fbase,
            (unsigned long)(rip - (uintptr_t)dli.dli_fbase),
            dli.dli_sname ? dli.dli_sname : "?",
            dli.dli_saddr ? (unsigned long)(rip - (uintptr_t)dli.dli_saddr) : 0UL);
  }
  fflush(stderr);
  /* Print raw stack return addresses if backtrace might crash on assembly frame */
  {
    const uint8_t *code = (const uint8_t *)rip;
    fprintf(stderr, "[StarveJIT-DBG] bytes@RIP:");
    for (int k = 0; k < 16; k++) fprintf(stderr, " %02x", code[k]);
    fprintf(stderr, "\n");
    fflush(stderr);
  }
  n = backtrace(bt, 24);
  for (int i = 0; i < n; i++) {
    uintptr_t a = (uintptr_t)bt[i];
    Dl_info bi;
    if (dladdr(bt[i], &bi) && bi.dli_sname) {
      fprintf(stderr, "  #%d 0x%lx %s (%s+0x%lx)\n", i, (unsigned long)a,
              bi.dli_fname ? bi.dli_fname : "?", bi.dli_sname,
              (unsigned long)(a - (uintptr_t)bi.dli_saddr));
    } else {
      fprintf(stderr, "  #%d 0x%lx (pie+0x%lx)\n", i, (unsigned long)a,
              (unsigned long)(a - g_pie_base));
    }
  }
  fflush(stderr);
  _exit(139);
}

#ifdef SJ_DST_VARIANT
extern void sj_linux_updater_on_newstate(lua_State *L);
extern void sj_linux_updater_on_gc_tick(void);
extern void sj_linux_updater_on_lua_close(lua_State *L);
#else
static char g_sj_linux_so_dir[PATH_MAX] = { 0 };
static lua_State * volatile g_sj_linux_main_state = NULL;
static volatile uint32_t g_sj_linux_boot_gc_ticks = 0;
static volatile int g_sj_linux_boot_healthy_marked = 0;

void sj_linux_updater_on_newstate(lua_State *L)
{
  if (!L) return;
  __sync_bool_compare_and_swap(&g_sj_linux_main_state, (lua_State *)NULL, L);
}

void sj_linux_updater_on_gc_tick(void)
{
  if (__atomic_load_n(&g_sj_linux_boot_healthy_marked, __ATOMIC_RELAXED))
    return;
  {
    uint32_t ticks = __sync_add_and_fetch(&g_sj_linux_boot_gc_ticks, 1u);
    if (ticks >= SJ_UPDATER_HEALTHY_TICKS) {
      if (__sync_bool_compare_and_swap(&g_sj_linux_boot_healthy_marked, 0, 1)) {
        if (g_sj_linux_so_dir[0]) {
          sj_updater_mark_boot_healthy_utf8(
              g_sj_linux_so_dir, SJ_ENGINE_VERSION, 0, (uint32_t)getpid());
        }
      }
    }
  }
}

void sj_linux_updater_on_lua_close(lua_State *L)
{
  if (!L) return;
  if (__sync_bool_compare_and_swap(&g_sj_linux_main_state, L, (lua_State *)NULL)) {
    if (g_sj_linux_so_dir[0]) {
      sj_updater_mark_clean_close_utf8(
          g_sj_linux_so_dir, SJ_ENGINE_VERSION, 0, (uint32_t)getpid());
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

  {
    int has_opt = !sj_env_is_false("STARVEJIT_DST_ENGINE_OPT");
    int has_db = !sj_env_is_false("STARVEJIT_DST_DIRECT_BRIDGE");
    int has_mo = !sj_env_is_true("STARVEJIT_NO_MALLOPT");
    snprintf(patches, sizeof(patches), "%s%s%s",
             has_opt ? "linux_server_opts" : "disabled",
             has_db ? ",direct_bridge" : "",
             has_mo ? ",mallopt" : "");
  }
  sj_report_start_linux(jit_on, own_alloc, auto_gc, g_pie_base,
                        g_tramp_base, g_tramp_size, patches);

  if (g_dst_debug) fprintf(stderr, "[StarveJIT-DBG] sj_dst_newstate(f=%p, ud=%p)\n", (void*)f, ud);

  /* Default to StarveJIT's own allocator (luaL_newstate) unless explicitly
     opted out with STARVEJIT_DST_OWN_ALLOC=0: Klei's 0x1a4c60 realloc wrapper
     performs new[] + unconditional memcpy + delete[] on every allocation. */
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
#ifdef STARVEJIT_HAS_RODATA_RANGE
  if (L && g_pie_base)
    starvejit_set_rodata_range(L, g_pie_base + DST_OFF_RODATA_BASE, DST_OFF_RODATA_SIZE);
#endif
#ifdef STARVEJIT_HAS_DIRECT_CFUNC
  if (L && g_pie_base)
    sj_dst_opt_linux_register_direct(L);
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
  if (L)
    sj_linux_updater_on_newstate(L);
  if (g_dst_debug) fprintf(stderr, "[StarveJIT-DBG] sj_dst_newstate -> L=%p\n", (void*)L);
  return L;
}

static void sj_dst_openlibs(lua_State *L)
{
  static const luaL_Reg sj_libs[] = {
    { LUA_TABLIBNAME,  luaopen_table },
    { LUA_STRLIBNAME,  luaopen_string },
    { LUA_MATHLIBNAME, luaopen_math },
    { LUA_DBLIBNAME,   luaopen_debug },
    /* Omit luaopen_bit: Klei's native Luna<Bit> provides unsigned _G.bit;
       opening LuaJIT's signed bit would leak into package.loaded["bit"]. */
    { LUA_STARVEJITLIBNAME, luaopen_starvejit },
    { NULL, NULL }
  };
  const luaL_Reg *lib;
  lua_CFunction dst_open_io = (lua_CFunction)(g_pie_base + DST_OFF_LUAOPEN_IO);
  lua_CFunction dst_open_os = (lua_CFunction)(g_pie_base + DST_OFF_LUAOPEN_OS);
  lua_CFunction dst_open_package = (lua_CFunction)(g_pie_base + DST_OFF_LUAOPEN_PACKAGE);
  lua_CFunction dst_db_errorfb = (lua_CFunction)(g_pie_base + DST_OFF_DB_ERRORFB);
  sj_dst_loadfile_fn dst_lual_loadfile = (sj_dst_loadfile_fn)(g_pie_base + DST_OFF_LUAL_LOADFILE);

  if (g_dst_debug) fprintf(stderr, "[StarveJIT-DBG] sj_dst_openlibs(L=%p)\n", (void*)L);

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

  if (g_dst_debug) fprintf(stderr, "[StarveJIT-DBG] opening DST io & os\n");

  /* Open Klei's native sandboxed io and restricted os libraries on top of
     StarveJIT's hooked Lua 5.1 C API. */
  lua_pushcfunction(L, dst_open_io);
  lua_pushliteral(L, LUA_IOLIBNAME);
  lua_call(L, 1, 0);

  lua_pushcfunction(L, dst_open_os);
  lua_pushliteral(L, LUA_OSLIBNAME);
  lua_call(L, 1, 0);

  /* Dedicated Server defaults to plugins OFF unless STARVEJIT_DST_PLUGINS=1. */
  sj_dst_plugins_init(L, 0, NULL);

  if (sj_env_is_false("STARVEJIT_DST_JIT"))
    luaJIT_setmode(L, 0, LUAJIT_MODE_ENGINE | LUAJIT_MODE_OFF);

#ifdef STARVEJIT_HAS_DIRECT_REENTRY_CB
  starvejit_set_direct_reentry_cb(L, sj_direct_reentry_cb_linux);
#endif
  sj_telemetry_sync_lua(L);

  if (g_dst_debug && !g_sj_crash_installed) {
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_sigaction = sj_segv_handler;
    sa.sa_flags = SA_SIGINFO;
    sigaction(SIGSEGV, &sa, NULL);
    sigaction(SIGILL, &sa, NULL);
    sigaction(SIGABRT, &sa, NULL);
    fprintf(stderr, "[StarveJIT-DBG] sj_dst_openlibs done\n");
  }
  sj_telemetry_install_signals_linux();
}

static lua_CFunction g_orig_panic = NULL;

static int sj_dst_panic_wrap(lua_State *L)
{
  int top = lua_gettop(L);
  const char *pmsg = (top > 0 && lua_type(L, -1) == LUA_TSTRING)
                       ? lua_tostring(L, -1) : "(non-string)";
  sj_telemetry_record_panic(L, pmsg);
  if (g_dst_debug) {
    void *bt[20];
    int n = backtrace(bt, 20);
    fprintf(stderr, "[StarveJIT-DBG] PANIC: %s (top=%d)\n", pmsg, top);
    for (int k = 1; k <= top; k++) {
      int t = lua_type(L, k);
      fprintf(stderr, "  stack[%d] = %s (%s)\n", k, lua_typename(L, t),
              t == LUA_TSTRING ? lua_tostring(L, k) : "");
    }
    for (int i = 0; i < n; i++) {
      uintptr_t a = (uintptr_t)bt[i];
      Dl_info bi;
      if (dladdr(bt[i], &bi) && bi.dli_sname) {
        fprintf(stderr, "  #%d %s (%s+0x%lx)\n", i,
                bi.dli_fname ? bi.dli_fname : "?", bi.dli_sname,
                (unsigned long)(a - (uintptr_t)bi.dli_saddr));
      } else {
        fprintf(stderr, "  #%d pie+0x%lx\n", i, (unsigned long)(a - g_pie_base));
      }
    }
    fflush(stderr);
  }
  if (g_orig_panic) return g_orig_panic(L);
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
    fprintf(stderr, "[StarveJIT-DBG] lua_pcall failed rc=%d err=%s\n",
            rc, msg ? msg : "(non-string)");
  }
  return rc;
}

/* The Linux server can initialize Steam in offline mode but skip its
** normal SDK shutdown when logged out. At process exit the SDK's worker
** must stop before its queues are destroyed. The pipe, unlike the Steam
** user handle, is cleared by SteamGameServer_Shutdown on these builds.
** Weak imports keep unrelated child processes independent of Steam. */
extern int32_t SteamGameServer_GetHSteamPipe(void) __attribute__((weak));
extern void SteamGameServer_Shutdown(void) __attribute__((weak));

static void sj_finish_steam_server(void)
{
  if (SteamGameServer_GetHSteamPipe() != 0) {
    SteamGameServer_Shutdown();
    fprintf(stderr, "[StarveJIT] Closed the remaining Steam game server connection.\n");
  }
}

static void sj_register_steam_cleanup(void)
{
  if (atexit(sj_finish_steam_server) != 0)
    fprintf(stderr, "[StarveJIT] Could not register Steam game server cleanup.\n");
}

static void sj_dst_lua_close(lua_State *L)
{
  static pthread_once_t cleanup = PTHREAD_ONCE_INIT;
  /* A world reload also closes Lua. Register only after the SDK is live,
  ** and defer cleanup until the game has finished all its own Steam calls. */
  if (SteamGameServer_GetHSteamPipe && SteamGameServer_Shutdown &&
      SteamGameServer_GetHSteamPipe() != 0)
    pthread_once(&cleanup, sj_register_steam_cleanup);
#ifdef STARVEJIT_ORACLE_TRACE
  sj_oracle_flush();
#endif
  sj_linux_updater_on_lua_close(L);
  sj_dst_opt_on_lua_close(L);
  lua_close(L);
}

static void sj_dst_set_gc_time_budget(float budget_sec)
{
  g_dst_gc_budget_sec = budget_sec;
  g_dst_gc_budget_armed = 1;
}

static __attribute__((noinline)) int sj_dst_gc(lua_State *L, int what, int data)
{
  uintptr_t ret_addr = (uintptr_t)__builtin_return_address(0);
  int rc;
  sj_telemetry_on_gc_tick(L);
  if (what == LUA_GCSTEP || what == LUA_GCCOLLECT)
    sj_linux_updater_on_gc_tick();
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

/* StarveJIT-safe replacement for DST's debug.getsize(val) helper (0x1c8960),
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
  /* NOTE: DST's original 0x1c8960 intentionally/historically leaves `debug` on
     the stack (+1), which balances a matching extra pop in AccountManager::Register
     (0xa5008: lua_setfield(L, LUA_GLOBALSINDEX, "Account")). Preserve exact stack! */
}

/* --- Hook table for active DST Dedicated Server build ------------------- */

typedef struct HookEntry {
  uintptr_t offset;
  void *target;
  const char *name;
} HookEntry;

#define SJ_EMIT_LINUX_HOOK_TABLE 1
#include "../builds/active_meta.inc"
#include "../builds/active_linux_hooks.inc"
#undef SJ_EMIT_LINUX_HOOK_TABLE

/* --- ELF Build-ID discovery ---------------------------------------------- */

#ifndef SJ_DST_VARIANT
typedef struct MainExeInfo {
  uintptr_t base;
  int has_build_id;
  uint8_t build_id[20];
} MainExeInfo;

static int sj_note_build_id(const uint8_t *data, size_t len, uint8_t out[20])
{
  while (len >= sizeof(Elf64_Nhdr)) {
    Elf64_Nhdr nh;
    size_t name, desc;
    memcpy(&nh, data, sizeof(nh));
    data += sizeof(nh);
    len -= sizeof(nh);
    name = ((size_t)nh.n_namesz + 3) & ~(size_t)3;
    desc = ((size_t)nh.n_descsz + 3) & ~(size_t)3;
    if (name > len || desc > len - name) break;
    if (nh.n_type == NT_GNU_BUILD_ID && nh.n_namesz == 4 &&
        nh.n_descsz == 20 && !memcmp(data, "GNU\0", 4)) {
      memcpy(out, data + name, 20);
      return 1;
    }
    data += name + desc;
    len -= name + desc;
  }
  return 0;
}

static int find_main_exe_cb(struct dl_phdr_info *info, size_t size, void *data)
{
  MainExeInfo *out = (MainExeInfo *)data;
  int i;
  (void)size;

  if (info->dlpi_name && info->dlpi_name[0] != '\0')
    return 0;  /* Only inspect the main executable. */

  out->base = (uintptr_t)info->dlpi_addr;
  for (i = 0; i < info->dlpi_phnum; i++) {
    const Elf64_Phdr *ph = &info->dlpi_phdr[i];
    if (ph->p_type != PT_NOTE) continue;

    /* PT_NOTE need not be mapped. Only read notes covered by a readable
       PT_LOAD segment, including in unknown builds. */
    for (int j = 0; j < info->dlpi_phnum; j++) {
      const Elf64_Phdr *load = &info->dlpi_phdr[j];
      if (load->p_type == PT_LOAD && (load->p_flags & PF_R) &&
          ph->p_vaddr >= load->p_vaddr && ph->p_memsz <= load->p_memsz &&
          ph->p_vaddr - load->p_vaddr <= load->p_memsz - ph->p_memsz &&
          sj_note_build_id((const uint8_t *)(out->base + ph->p_vaddr),
                           ph->p_memsz, out->build_id)) {
        out->has_build_id = 1;
        return 1;
      }
    }
  }
  return 1;
}
#endif

/* Allocate a RWX trampoline page within +/-1.5GB of near_addr for rel32 jumps. */
static uint8_t *alloc_near_trampoline(uintptr_t near_addr, size_t sz)
{
  long pagesz = sysconf(_SC_PAGESIZE);
  uintptr_t step = 0x200000UL;  /* 2 MB step */
  uintptr_t max_off = 0x60000000UL;  /* 1.5 GB */
  uintptr_t off;
  size_t map_sz = (sz + (size_t)pagesz - 1) & ~((size_t)pagesz - 1);

  for (off = step; off <= max_off; off += step) {
    uintptr_t candidates[2];
    int n = 0, k;
    candidates[n++] = (near_addr + off) & ~((uintptr_t)pagesz - 1);
    if (near_addr > off + 0x100000UL)
      candidates[n++] = (near_addr - off) & ~((uintptr_t)pagesz - 1);

    for (k = 0; k < n; k++) {
      void *mem = mmap((void *)candidates[k], map_sz,
                       PROT_READ | PROT_WRITE | PROT_EXEC,
                       MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
      if (mem == MAP_FAILED) continue;
      intptr_t diff = (intptr_t)((uintptr_t)mem - near_addr);
      if (diff >= -0x70000000L && diff <= 0x70000000L) {
        return (uint8_t *)mem;
      }
      munmap(mem, map_sz);
    }
  }
  return NULL;
}

#ifdef SJ_DST_VARIANT
int SJ_VARIANT(sj_linux_has_build_id)(const uint8_t build_id[20])
#else
static int sj_linux_has_build_id(const uint8_t build_id[20])
#endif
{
  return memcmp(build_id, DST_BUILD_ID_ACTIVE, 20) == 0;
}

#ifdef SJ_DST_VARIANT
int SJ_VARIANT(sj_linux_try_profile)(uintptr_t exe_base, const uint8_t build_id[20])
#else
static int sj_linux_try_profile(uintptr_t exe_base, const uint8_t build_id[20])
#endif
{
  size_t nhooks = sizeof(g_hooks_active) / sizeof(g_hooks_active[0]);
  long pagesz = sysconf(_SC_PAGESIZE);
  uintptr_t pages[sizeof(g_hooks_active) / sizeof(g_hooks_active[0])];
  size_t page_count = 0;
  uint8_t *tramp;
  size_t i;

  if (memcmp(build_id, DST_BUILD_ID_ACTIVE, 20) != 0)
    return 0;

  g_pie_base = exe_base;

#if defined(__GLIBC__)
  if (!sj_env_is_true("STARVEJIT_NO_MALLOPT")) {
    /* Retain the glibc arena across GC and entity cleanup bursts. */
    (void)mallopt(M_TRIM_THRESHOLD, 128 * 1024 * 1024);
    (void)mallopt(M_TOP_PAD, 32 * 1024 * 1024);
    (void)mallopt(M_MMAP_THRESHOLD, 64 * 1024 * 1024);
  }
#endif

  /* Verify every target function starts with endbr64 (f3 0f 1e fa) before
     modifying any executable bytes. */
  {
    const uintptr_t extra_offs[6] = {
      DST_OFF_LUAOPEN_IO, DST_OFF_LUAOPEN_OS, DST_OFF_LUAOPEN_PACKAGE,
      DST_OFF_DB_ERRORFB, DST_OFF_LUA_GETERROR, DST_OFF_LUAL_LOADFILE
    };
    const char *extra_names[6] = {
      "luaopen_io", "luaopen_os", "luaopen_package",
      "db_errorfb", "lua_geterror", "luaL_loadfile"
    };
    for (i = 0; i < 6; i++) {
      const uint8_t *p = (const uint8_t *)(g_pie_base + extra_offs[i]);
      if (p[0] != 0xf3 || p[1] != 0x0f || p[2] != 0x1e || p[3] != 0xfa) {
        fprintf(stderr,
                "[StarveJIT] Abort inject: unexpected prologue at %s (0x%lx)\n",
                extra_names[i], (unsigned long)extra_offs[i]);
        g_pie_base = 0;
        return 0;
      }
    }
  }
  for (i = 0; i < nhooks; i++) {
    uintptr_t addr = g_pie_base + g_hooks_active[i].offset;
    const uint8_t *p = (const uint8_t *)addr;
    if (p[0] != 0xf3 || p[1] != 0x0f || p[2] != 0x1e || p[3] != 0xfa) {
      fprintf(stderr,
              "[StarveJIT] Abort inject: unexpected prologue at %s (0x%lx)\n",
              g_hooks_active[i].name, (unsigned long)g_hooks_active[i].offset);
      g_pie_base = 0;
      return 0;
    }
  }

  tramp = alloc_near_trampoline(g_pie_base + 0x420000UL, nhooks * 16);
  if (!tramp) {
    fprintf(stderr, "[StarveJIT] Abort inject: failed to mmap near trampoline\n");
    g_pie_base = 0;
    return 0;
  }

  for (i = 0; i < nhooks; i++) {
    uint8_t *stub = tramp + i * 16;
    uintptr_t target = (uintptr_t)g_hooks_active[i].target;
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
  if (mprotect(tramp, nhooks * 16, PROT_READ | PROT_EXEC) != 0) {
    perror("[StarveJIT] mprotect trampoline failed");
    munmap(tramp, nhooks * 16);
    return 0;
  }

  /* Prepare all pages before writing. A failed mprotect must leave vanilla
     intact, including earlier hook sites on other pages. */
  for (i = 0; i < nhooks; i++) {
    uintptr_t site = g_pie_base + g_hooks_active[i].offset;
    uintptr_t page = (site + 4) & ~((uintptr_t)pagesz - 1);
    size_t len = site + 9 - page;
    if (mprotect((void *)page, len, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) {
      perror("[StarveJIT] mprotect RWX failed");
      break;
    }
    pages[page_count++] = page;
  }
  if (page_count == nhooks) {
    for (i = 0; i < nhooks; i++) {
      uint8_t *site = (uint8_t *)(g_pie_base + g_hooks_active[i].offset);
      int32_t rel32 = (int32_t)((intptr_t)(tramp + i * 16) - (intptr_t)(site + 9));
      site[4] = 0xe9;
      memcpy(site + 5, &rel32, sizeof(rel32));
      __builtin___clear_cache((char *)site, (char *)(site + 9));
    }
  }
  for (i = 0; i < page_count; i++) {
    size_t len = g_pie_base + g_hooks_active[i].offset + 9 - pages[i];
    if (mprotect((void *)pages[i], len, PROT_READ | PROT_EXEC) != 0)
      perror("[StarveJIT] mprotect RX failed");
  }
  if (page_count != nhooks) {
    munmap(tramp, nhooks * 16);
    g_pie_base = 0;
    return 0;
  }
  g_tramp_base = (uintptr_t)tramp;
  g_tramp_size = nhooks * 16;

  g_dst_hooked = 1;
  {
    const uint8_t *call_site = (const uint8_t *)(g_pie_base + DST_OFF_UPDATEGC_COLLECT_RET - 5);
    if (call_site[0] == 0xe8) {
      int32_t disp = 0;
      uintptr_t target;
      memcpy(&disp, call_site + 1, sizeof(disp));
      target = (g_pie_base + DST_OFF_UPDATEGC_COLLECT_RET) + (intptr_t)disp;
      if (target == g_pie_base + DST_OFF_LUA_GC)
        g_updategc_collect_ret = g_pie_base + DST_OFF_UPDATEGC_COLLECT_RET;
    }
  }
  starvejit_profiler_set_host_info("DST-Server-Linux", g_pie_base);
  /* Strictly read-only ELF PT_LOAD segment (.rodata..eh_frame), never covering writable .data/.bss. */
  starvejit_profiler_set_static_range(g_pie_base + DST_OFF_RODATA_BASE, DST_OFF_RODATA_SIZE);
  /* Route StarveJIT's math.random / math.randomseed through Klei's thread-local
     PCG32 PRNG (shared with DST C++ WorldSim) for 100% worldgen seed parity. */
  starvejit_set_prng_hooks(
      (void (*)(unsigned int))(g_pie_base + DST_OFF_KLEI_SRAND),
      (unsigned int (*)(void))(g_pie_base + DST_OFF_KLEI_RAND),
      4294967295.0);
  if (sj_env_is_true("STARVEJIT_DST_DEBUG")) {
    struct sigaction sa;
    g_dst_debug = 1;
    memset(&sa, 0, sizeof(sa));
    sa.sa_sigaction = sj_segv_handler;
    sa.sa_flags = SA_SIGINFO;
    sigaction(SIGSEGV, &sa, NULL);
    sigaction(SIGILL, &sa, NULL);
    sigaction(SIGABRT, &sa, NULL);
  }
  {
    int jit_on = !sj_env_is_false("STARVEJIT_DST_JIT");
    fprintf(stderr,
            "[StarveJIT] Injected into DST Dedicated Server (build " SJ_DST_TARGET_BUILD_STR "): "
            "%zu Lua 5.1 C API entrypoints redirected -> StarveJIT (JIT=%s)\n",
            nhooks, jit_on ? "ON" : "OFF");
  }
  sj_dst_opt_linux_init(g_pie_base);
#ifdef STARVEJIT_ORACLE_TRACE
  sj_oracle_init_ex(1);
  if (sj_oracle_is_active()) {
    /* Install passthrough trampolines on Klei's native VFS luaL_loadfile and
       ll_require so LOADFILE and REQUIRE match Vanilla Oracle 100%. */
    typedef struct {
      const char *name;
      uintptr_t rva;
      uint8_t sig_len;
      uint8_t sig[16];
      void *hook_fn;
      void **tramp_out;
      int enabled;
    } SjPassHook;
    SjPassHook ph[2] = {
      { "luaL_loadfile", DST_OFF_LUAL_LOADFILE, 4 + SJ_LIN_STOLEN_INJ_LUAL_LOADFILE,
        { SJ_LIN_SIG_INJ_LUAL_LOADFILE },
        (void *)sj_trace_klei_loadfile_hook, (void **)&g_sj_tramp_klei_loadfile,
        sj_oracle_wants_load_or_dump() },
      { "ll_require", DST_OFF_LL_REQUIRE, 4 + SJ_LIN_STOLEN_INJ_LL_REQUIRE,
        { SJ_LIN_SIG_INJ_LL_REQUIRE },
        (void *)sj_trace_klei_require_hook, (void **)&g_sj_tramp_klei_require,
        sj_oracle_wants(SJ_ORACLE_EV_COMPAT) },
    };
    uint8_t *pt = alloc_near_trampoline(g_pie_base + 0x430000UL, 256);
    if (pt) {
      size_t k, installed = 0;
      for (k = 0; k < 2; k++) {
        uint8_t *site = (uint8_t *)(g_pie_base + ph[k].rva);
        uint8_t *slot = pt + k * 64u;
        uint8_t *dstub = slot;
        uint8_t *otramp = slot + 16u;
        size_t stolen = (size_t)ph[k].sig_len - 4u;
        uintptr_t haddr = (uintptr_t)ph[k].hook_fn;
        uintptr_t resume_addr = (uintptr_t)(site + ph[k].sig_len);
        if (!ph[k].enabled) continue;
        if (memcmp(site, ph[k].sig, ph[k].sig_len) != 0) continue;
        dstub[0] = 0xff; dstub[1] = 0x25;
        dstub[2] = dstub[3] = dstub[4] = dstub[5] = 0x00;
        memcpy(dstub + 6, &haddr, sizeof(haddr));
        otramp[0] = 0xf3; otramp[1] = 0x0f; otramp[2] = 0x1e; otramp[3] = 0xfa;
        memcpy(otramp + 4, site + 4, stolen);
        otramp[4 + stolen + 0] = 0xff; otramp[4 + stolen + 1] = 0x25;
        otramp[4 + stolen + 2] = otramp[4 + stolen + 3] = 0x00;
        otramp[4 + stolen + 4] = otramp[4 + stolen + 5] = 0x00;
        memcpy(otramp + 4 + stolen + 6, &resume_addr, sizeof(resume_addr));
        *ph[k].tramp_out = (void *)otramp;
        installed++;
      }
      if (installed > 0) {
        size_t msz = (256u + (size_t)pagesz - 1u) & ~((size_t)pagesz - 1u);
        mprotect(pt, msz, PROT_READ | PROT_EXEC);
        __builtin___clear_cache((char *)pt, (char *)(pt + msz));
        for (k = 0; k < 2; k++) {
          uint8_t *site = (uint8_t *)(g_pie_base + ph[k].rva);
          uint8_t *dstub = pt + k * 64u;
          uintptr_t ps, pe;
          int32_t r32;
          size_t b;
          if (!ph[k].enabled || !*ph[k].tramp_out) continue;
          ps = ((uintptr_t)site) & ~((uintptr_t)pagesz - 1u);
          pe = (((uintptr_t)site + ph[k].sig_len) + (uintptr_t)pagesz - 1u) & ~((uintptr_t)pagesz - 1u);
          if (mprotect((void *)ps, pe - ps, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) continue;
          r32 = (int32_t)((intptr_t)(dstub - (site + 9)));
          site[4] = 0xe9;
          memcpy(site + 5, &r32, sizeof(r32));
          for (b = 9u; b < (size_t)ph[k].sig_len; b++) site[b] = 0x90;
          __builtin___clear_cache((char *)site, (char *)(site + ph[k].sig_len));
          mprotect((void *)ps, pe - ps, PROT_READ | PROT_EXEC);
        }
      }
    }
    fprintf(stderr, "[StarveJIT-Trace] Oracle trace active (mask=0x%x, hook=%s, ring=%u)\n",
            g_sj_oracle.mask, sj_oracle_hook_enabled() ? "ON" : "OFF", g_sj_oracle.ring_cap);
  }
#endif
  return 1;
}

#ifndef SJ_DST_VARIANT

#define SJ_DST_BUILD(id) \
  extern int sj_linux_has_build_id_##id(const uint8_t build_id[20]); \
  extern int sj_linux_try_profile_##id(uintptr_t exe_base, const uint8_t build_id[20]);
#include "../builds/compat.inc"
#undef SJ_DST_BUILD

static int sj_linux_matches_any_build_id(const uint8_t build_id[20])
{
  int matched = sj_linux_has_build_id(build_id);
#define SJ_DST_BUILD(id) if (!matched) matched = sj_linux_has_build_id_##id(build_id);
#include "../builds/compat.inc"
#undef SJ_DST_BUILD
  return matched;
}

static int sj_read_elf_gnu_build_id(const char *path, uint8_t out_bid[20])
{
  int fd;
  Elf64_Ehdr eh;
  uint16_t i, phnum;

  if (!path || !path[0]) return 0;
  fd = open(path, O_RDONLY | O_CLOEXEC);
  if (fd < 0) return 0;

  if (pread(fd, &eh, sizeof(eh), 0) != (ssize_t)sizeof(eh) ||
      memcmp(eh.e_ident, ELFMAG, SELFMAG) != 0 ||
      eh.e_ident[EI_CLASS] != ELFCLASS64 ||
      eh.e_phentsize != sizeof(Elf64_Phdr) ||
      eh.e_phnum == 0 || eh.e_phnum > 128) {
    close(fd);
    return 0;
  }

  phnum = eh.e_phnum;
  for (i = 0; i < phnum; i++) {
    Elf64_Phdr ph;
    uint8_t note_buf[4096];
    size_t fsz;
    off_t off = (off_t)(eh.e_phoff + (uint64_t)i * sizeof(Elf64_Phdr));

    if (pread(fd, &ph, sizeof(ph), off) != (ssize_t)sizeof(ph))
      break;
    if (ph.p_type != PT_NOTE || ph.p_filesz == 0 || ph.p_filesz > sizeof(note_buf))
      continue;
    fsz = (size_t)ph.p_filesz;
    if (pread(fd, note_buf, fsz, (off_t)ph.p_offset) != (ssize_t)fsz)
      continue;

    if (sj_note_build_id(note_buf, fsz, out_bid)) {
      close(fd);
      return 1;
    }
  }
  close(fd);
  return 0;
}

static int sj_run_engine_self_test(lua_State *L)
{
  static const char k_self_test_lua[] =
    "local s = 0\n"
    "for i = 1, 200 do s = s + (i * 3 - 1) end\n"
    "return s\n";
  luaL_openlibs(L);
  if (luaL_loadstring(L, k_self_test_lua) != 0)
    return lua_error(L);
  lua_call(L, 0, 1);
  if (lua_tonumber(L, -1) != 60100)
    return luaL_error(L, "bad sum");
  return 0;
}

__attribute__((visibility("default")))
int starvejit_engine_self_test(const char *target_exe_utf8)
{
  int status;
  lua_State *L = luaL_newstate();
  if (!L)
    return 0;
  status = lua_cpcall(L, sj_run_engine_self_test, NULL);
  lua_close(L);
  if (status != 0)
    return 0;

  if (target_exe_utf8 && target_exe_utf8[0] != '\0') {
    uint8_t bid[20];
    if (sj_read_elf_gnu_build_id(target_exe_utf8, bid) &&
        sj_linux_matches_any_build_id(bid))
      return 2;
  }
  return 1;
}

static void sj_resolve_self_so_dir_linux(char *out, size_t out_sz)
{
  Dl_info dli;
  char resolved[PATH_MAX];
  char *slash;
  out[0] = '\0';
  if (!dladdr((const void *)sj_resolve_self_so_dir_linux, &dli) || !dli.dli_fname)
    return;
  if (!realpath(dli.dli_fname, resolved)) return;
  slash = strrchr(resolved, '/');
  if (!slash) return;
  *slash = '\0';
  snprintf(out, out_sz, "%s", resolved);
}

static int sj_scan_updater_cmdline_linux(char *ugc, char *cluster, char *shard)
{
  FILE *fp = fopen("/proc/self/cmdline", "re");
  char *arg = NULL, *dest = NULL;
  size_t capacity = 0;
  ssize_t n;
  int ok = 0;
  *ugc = *cluster = *shard = 0;
  if (!fp) return 0;
  /* The kernel limits each argument. Don't truncate the whole command line
     (mod lists and administrative flags can easily exceed one page). */
  if (getdelim(&arg, &capacity, 0, fp) < 0) goto done; /* argv[0] */
  while ((n = getdelim(&arg, &capacity, 0, fp)) > 0) {
    if (arg[n - 1]) goto done;
    if (dest) {
      if (n > PATH_MAX) goto done;
      memcpy(dest, arg, (size_t)n);
      dest = NULL;
    } else if (!strcmp(arg, "-ugc_directory")) dest = ugc;
    else if (!strcmp(arg, "-cluster")) dest = cluster;
    else if (!strcmp(arg, "-shard")) dest = shard;
  }
  ok = feof(fp) && !dest;
done:
  free(arg);
  fclose(fp);
  return ok;
}

static void sj_spawn_auto_update_linux(const char *so_dir,
                                       const char *exe_path,
                                       int force_check,
                                       const char *ugc_arg,
                                       const char *cluster_arg,
                                       const char *shard_arg)
{
  char starvejit_dir[PATH_MAX];
  char reporter_bin[PATH_MAX];
  char pid_str[32];
  size_t count = 0, keep = 0;
  char **env;
  pid_t p1;
  int wr;

  if (!so_dir || !so_dir[0]) return;
  wr = snprintf(starvejit_dir, sizeof(starvejit_dir), "%s/StarveJIT", so_dir);
  if (wr <= 0 || (size_t)wr >= sizeof(starvejit_dir)) return;
  if (!sj_updater_is_enabled_utf8(starvejit_dir)) return;
  if (!sj_find_reporter_bin_linux(reporter_bin, sizeof(reporter_bin))) return;

  snprintf(pid_str, sizeof(pid_str), "%ld", (long)getpid());

  /* Build a separate, NULL-terminated vector before fork. Drop every copy
     of the exact key, without changing the host environment or prefix peers. */
  while (environ && environ[count]) ++count;
  env = (char **)calloc(count + 1, sizeof(*env));
  if (!env) return;
  for (size_t i = 0; i < count; ++i) {
    if (strncmp(environ[i], "LD_PRELOAD=", sizeof("LD_PRELOAD=") - 1) != 0 &&
        strcmp(environ[i], "LD_PRELOAD") != 0)
      env[keep++] = environ[i];
  }

  p1 = fork();
  if (p1 == 0) {
    pid_t p2 = fork();
    if (p2 == 0) {
      int devnull;
      char *argv[16];
      int argc = 0;
      setsid();
      devnull = open("/dev/null", O_RDWR);
      if (devnull >= 0) {
        if (devnull != STDIN_FILENO)  dup2(devnull, STDIN_FILENO);
        if (devnull != STDOUT_FILENO) dup2(devnull, STDOUT_FILENO);
        if (devnull != STDERR_FILENO) dup2(devnull, STDERR_FILENO);
        if (devnull > STDERR_FILENO)  close(devnull);
      }
      sj_cloexec_inherited_fds_linux(-1);

      argv[argc++] = reporter_bin;
      argv[argc++] = (char *)"--auto-update";
      argv[argc++] = (char *)so_dir;
      argv[argc++] = (char *)"server";
      argv[argc++] = pid_str;
      argv[argc++] = (char *)(exe_path ? exe_path : "");
      if (force_check)
        argv[argc++] = (char *)"--force-check";
      if (ugc_arg && ugc_arg[0]) {
        argv[argc++] = (char *)"--ugc-dir";
        argv[argc++] = (char *)ugc_arg;
      }
      if (cluster_arg && cluster_arg[0]) {
        argv[argc++] = (char *)"--cluster";
        argv[argc++] = (char *)cluster_arg;
      }
      if (shard_arg && shard_arg[0]) {
        argv[argc++] = (char *)"--shard";
        argv[argc++] = (char *)shard_arg;
      }
      argv[argc] = NULL;
      execve(reporter_bin, argv, env);
      _exit(127);
    }
    _exit(0);
  } else if (p1 > 0) {
    int st = 0;
    while (waitpid(p1, &st, 0) < 0 && errno == EINTR) {}
  }
  free(env);
}

__attribute__((constructor))
static void starvejit_dst_inject_init(void)
{
  char exe_path[PATH_MAX];
  const char *exe_base_name;
  char ugc_arg[PATH_MAX];
  char cluster_arg[PATH_MAX];
  char shard_arg[PATH_MAX];
  SjBootAction boot_action = SJ_BOOT_USE_SELF;
  MainExeInfo exe;
  int matched = 0;
  ssize_t exe_len;

  if (sj_env_is_true("STARVEJIT_DST_DISABLE")) return;

  exe_len = readlink("/proc/self/exe", exe_path, sizeof(exe_path));
  if (exe_len <= 0 || (size_t)exe_len >= sizeof(exe_path)) return;
  if (exe_len >= 10 && !memcmp(exe_path + exe_len - 10, " (deleted)", 10))
    exe_len -= 10;
  exe_path[exe_len] = '\0';
  exe_base_name = strrchr(exe_path, '/');
  exe_base_name = exe_base_name ? (exe_base_name + 1) : exe_path;
  if (strcmp(exe_base_name, "dontstarve_dedicated_server_nullrenderer_x64") != 0)
    return;

  sj_resolve_self_so_dir_linux(g_sj_linux_so_dir, sizeof(g_sj_linux_so_dir));
  if (!sj_scan_updater_cmdline_linux(ugc_arg, cluster_arg, shard_arg))
    return;

  if (g_sj_linux_so_dir[0]) {
    /* Only --apply-local can promote the Linux SO before exec. Never
       report a staged version as running in this already mapped image. */
    boot_action = sj_updater_boot_select_utf8(
        g_sj_linux_so_dir, SJ_ENGINE_VERSION, 0, (uint32_t)getpid(),
        ugc_arg[0] ? ugc_arg : NULL,
        cluster_arg[0] ? cluster_arg : NULL,
        shard_arg[0] ? shard_arg : NULL,
        NULL, 0, NULL, 0);
  }

  if (boot_action == SJ_BOOT_DORMANT)
    return;

  memset(&exe, 0, sizeof(exe));
  dl_iterate_phdr(find_main_exe_cb, &exe);

  if (boot_action != SJ_BOOT_SKIP_HOOKS && exe.has_build_id) {
    matched = sj_linux_try_profile(exe.base, exe.build_id);
#define SJ_DST_BUILD(id) \
    if (!matched) matched = sj_linux_try_profile_##id(exe.base, exe.build_id);
#include "../builds/compat.inc"
#undef SJ_DST_BUILD
  }

  if (!matched && boot_action != SJ_BOOT_SKIP_HOOKS && g_sj_linux_so_dir[0]) {
    /* Unsupported new DST build: clear pending boot so Vanilla run adds 0 strikes. */
    sj_updater_mark_clean_close_utf8(
        g_sj_linux_so_dir, SJ_ENGINE_VERSION, 0, (uint32_t)getpid());
  }

  sj_spawn_auto_update_linux(
      g_sj_linux_so_dir, exe_path,
      (!matched || boot_action == SJ_BOOT_SKIP_HOOKS) ? 1 : 0,
      ugc_arg, cluster_arg, shard_arg);
}

#endif /* !SJ_DST_VARIANT */

#ifdef STARVEJIT_ORACLE_TRACE
__attribute__((destructor))
static void starvejit_dst_trace_fini(void)
{
  sj_oracle_shutdown();
}
#endif
