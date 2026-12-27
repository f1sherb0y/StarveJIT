/*
** StarveJIT Win64 DST Client-Only Render & Network Optimizations
**
** Shared simulation, Bullet physics, SpatialHash/FindEntities, Luna thunk,
** Direct-Bridge, mmap ZIP/zlib, AnimCache, NetVar, and RM3 optimizations are
** unified in sj_dst_opt_win64_server.c (sj_dst_opt_win64_engine.h).
**
** This module installs ONLY client-exclusive hooks into
** dontstarve_steam_x64.exe (builds 768999 / 768736 / 768513 / 765779, ImageBase 0x140000000):
**
**   Opt 3: Client strictly-FIFO frame-budgeted OnFramePacket pacing (atomic
**          CONSTRUCT..SERIALIZE per packet + packet-boundary pacing + PhysDefer)
**   Opt 7: 100%-bit-identical Bloom Occluder Culling
**   Opt 8: Shader Uniform Cache + FastAnim Bone Trim
**   Opt 9: High-Refresh FPS Unlock + EGL VSync Control + Adaptive Pacing Budgets
**   Opt 10: Sub-Frame Skeletal/Element Animation Tweening (FP32 FastAnim + CPU Matrix)
**
** Call sj_dst_opt_win64_engine_init() FIRST, then sj_dst_opt_win64_install().
**
** Environment toggles:
**   STARVEJIT_DST_ENGINE_OPT=0            Disable all Win64 engine hooks
**   STARVEJIT_DST_CLIENT_NET_BUDGET_MS=N  Opt 3 budget in ms (default 5.0; 0 disables)
**   STARVEJIT_DST_OPT_BLOOM_CULL=0        Disable Opt 7 (Bloom occluder culling)
**   STARVEJIT_DST_OPT_UNIFORM_CACHE=0     Disable Opt 8 (Shader uniform cache)
**   STARVEJIT_DST_CLIENT_FPS=<mode>       Target FPS: 60 (default), auto/-1, 30..1000, uncapped/0
**   STARVEJIT_DST_ANIM_TWEEN=<mode>       Sub-frame tween: auto (default), on/1, off/0
*/

#ifndef SJ_DST_OPT_WIN64_H
#define SJ_DST_OPT_WIN64_H

#include <stdint.h>

struct lua_State;

typedef void (*sj_dst_opt_log_fn)(const char *fmt, ...);

typedef struct SjWin64ClientFpsStatus {
  int   fps_installed;     /* 1 if EGL + cGame pacing hooks verified & installed */
  int   fps_env_locked;    /* 1 if STARVEJIT_DST_CLIENT_FPS env var takes precedence */
  int   target_fps_mode;   /* 60=stock, -1=auto(monitor VSync), 0=uncapped, 30..1000 */
  int   monitor_hz;        /* Detected monitor refresh rate in Hz (default 60) */
  int   swap_interval;     /* Target EGL swap interval (1=VSync ON, 0=VSync OFF) */
  int   applied_swap_interval; /* Last EGL_TRUE-confirmed swap interval (-1 if unset) */
  int   swap_interval_failed;  /* 1 if the current request failed and hasn't recovered */
  int   is_netbook;        /* 1 if DST Netbook Mode (30 FPS) is active */
  int   is_minimized;      /* 1 if client window is minimized (30 FPS throttle) */
  float target_interval;   /* Target frame interval in seconds */
  float effective_fps;     /* Effective target FPS used for budget scaling */
  float net_budget_ms;     /* Current scaled Opt 3 NetPace budget in ms */
  float gc_budget_scale;   /* Current Lua GC frame-budget multiplier [0.25..1.0] */
  int   tween_installed;   /* 1 if DrawAnimFrame + mesh_matrix tween hooks installed */
  int   tween_env_locked;  /* 1 if STARVEJIT_DST_ANIM_TWEEN env var takes precedence */
  int   tween_yielded;     /* 1 if yielded to external native animation plugin */
  int   tween_mode;        /* 0=off, 1=on, 2=auto (active when unlocked >60 FPS) */
  int   tween_active;      /* 1 if sub-frame tweening is currently active */
} SjWin64ClientFpsStatus;

/* Install verified Win64 DST Client engine optimizations matching full PE triple.
   No-ops cleanly when !is_client, PE triple mismatch, or STARVEJIT_DST_ENGINE_OPT=0. */
void sj_dst_opt_win64_install_pe(uintptr_t exe_base, uint32_t timestamp,
                                 uint32_t size_of_image, uintptr_t entry_point,
                                 int is_client, sj_dst_opt_log_fn log_fn);

/* Install verified Win64 DST Client engine optimizations.
   No-ops cleanly when !is_client or STARVEJIT_DST_ENGINE_OPT=0. */
void sj_dst_opt_win64_install(uintptr_t exe_base, int is_client,
                              sj_dst_opt_log_fn log_fn);

/* Clear cached Lua/cSimulation pointers and abort any active paced RM3 packet
   when a Lua state closes (prevents UAF across StartNextInstance / shard switches). */
void sj_dst_opt_win64_on_lua_close(struct lua_State *L);

/* Atomically restore all active owned animation renderer prologues
   (DrawAnimFrame, mesh_child_loop, and mesh_matrix) before loading native client
   animation-interpolation FFI plugins (e.g. workshop-3844633071 dst_animation_tween)
   that verify untouched prologues at initialization.
   Returns 1 on complete handoff (or if already yielded), 0 if nothing owned or if
   any ownership/permission check failed (leaving all owned sites intact). */
int sj_dst_opt_win64_yield_draw_anim_frame(void);

/* Configure client target FPS mode at runtime (-1=auto/VSync, 0=uncapped, 60=stock,
   or 30..1000). If `from_lua != 0` and STARVEJIT_DST_CLIENT_FPS was explicitly set
   in the environment, the env override stays authoritative and returns 0.
   Returns 1 if applied, 0 if rejected/env-locked/invalid. */
int sj_dst_opt_win64_set_target_fps(int mode, int from_lua);

/* Configure client sub-frame animation tweening mode at runtime
   (0=off, 1=on, 2=auto). Respects STARVEJIT_DST_ANIM_TWEEN when `from_lua != 0`.
   Returns 1 if applied, 0 if rejected/env-locked/invalid. */
int sj_dst_opt_win64_set_anim_tween(int mode, int from_lua);

/* Query live client FPS pacing & animation tweening status. */
void sj_dst_opt_win64_get_fps_status(SjWin64ClientFpsStatus *out);

/* Return per-frame Lua GC slice multiplier in [0.25f, 1.0f] (1.0f at <=60 FPS). */
float sj_dst_opt_win64_get_gc_budget_scale(void);

#endif /* SJ_DST_OPT_WIN64_H */
