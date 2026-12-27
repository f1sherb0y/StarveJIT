/*
** StarveJIT Win64 DST Unified Dual-Profile C++ Engine Compatibility Header
**
** Despite the historical `*_server.{c,h}` filename, sj_dst_opt_win64_server.c
** runs on BOTH `dontstarve_steam_x64.exe` (Client / Self-Hosted / DSA) AND
** `dontstarve_dedicated_server_nullrenderer_x64.exe` (Dedicated Server) across
** all supported Win64 builds (768999 / 768736 / 768513 / 765779).
**
** Canonical declarations now live in `sj_dst_opt_win64_engine.h`. This header
** forwards 100% of existing `sj_dst_opt_win64_server_*` / `sj_dst_opt_win64_engine_*`
** declarations and `STARVEJIT_WIN64_SRV_UNIT_TEST` unit-test types for backward
** compatibility with `dst/Makefile`, injectors, and unit test suites.
*/

#ifndef SJ_DST_OPT_WIN64_SERVER_H
#define SJ_DST_OPT_WIN64_SERVER_H

#include "sj_dst_opt_win64_engine.h"

#endif /* SJ_DST_OPT_WIN64_SERVER_H */
