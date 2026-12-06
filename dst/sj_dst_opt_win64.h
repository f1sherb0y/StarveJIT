/*
** StarveJIT Win64 DST Client C++ Engine Optimizations (build 765779)
**
** Cleanly isolated native C++ engine hooks installed into
** dontstarve_steam_x64.exe (build 765779, ImageBase 0x140000000):
**
**   Opt 1: Bullet Physics 3-layer fix (450-550ms -> <2ms)
**     - Layer A: Per-proxy O(degree) adjacency index on btHashedOverlappingPairCache
**     - Layer B: Enable btDbvtBroadphase::m_deferedcollide = 1
**     - Layer C: Fix Klei PhysicsComponent::Deserialize 0xac -> 0xb0 typo
**
**   Opt 2: Client dead OrderedList::Insert short-circuit (~15ms -> 0ms)
**     - Bypass UpdateReplicaVisibilityMask / RemoveReplicaFromAllMaps on pure client
**
**   Opt 3: Client strictly-FIFO frame-budgeted OnFramePacket pacing
**     - Pace large construction bursts (>16 replicas) across frames using a
**       QPC budget (default 8.0ms) without PushBackPacket reordering
**
** Environment toggles:
**   STARVEJIT_DST_ENGINE_OPT=0            Disable all Win64 engine hooks
**   STARVEJIT_DST_BULLET_OPT=0            Disable Opt 1 (Bullet 3-layer fix)
**   STARVEJIT_DST_CLIENT_VIS_OPT=0        Disable Opt 2 (Client visibility short-circuit)
**   STARVEJIT_DST_CLIENT_NET_BUDGET_MS=N  Opt 3 budget in ms (default 8.0; 0 disables)
*/

#ifndef SJ_DST_OPT_WIN64_H
#define SJ_DST_OPT_WIN64_H

#include <stdint.h>

typedef void (*sj_dst_opt_log_fn)(const char *fmt, ...);

/* Install verified Win64 DST Client engine optimizations.
   No-ops cleanly when !is_client or STARVEJIT_DST_ENGINE_OPT=0. */
void sj_dst_opt_win64_install(uintptr_t exe_base, int is_client,
                              sj_dst_opt_log_fn log_fn);

#endif /* SJ_DST_OPT_WIN64_H */
