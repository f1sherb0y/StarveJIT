/*
** StarveJIT Win64 DST Unified Dual-Profile C++ Engine Optimizations
** (dontstarve_dedicated_server_nullrenderer_x64.exe & dontstarve_steam_x64.exe
**  — Builds 770015 / 768999 / 768736 / 768513 / 765779, PE64/MSVC)
**
** Single-TU unity driver including ordered modular .inc slices under
** dst/opt/win64_engine/ (canonical public header: sj_dst_opt_win64_engine.h;
** compatibility alias: sj_dst_opt_win64_server.h). Keeping all slices in one
** translation unit preserves static globals, static inline inlining, and
** non-LTO -O2 codegen with bit-identical machine code. See dst/opt/README.md.
*/

#include "win64_engine/01_layouts_and_patch.inc"
#include "win64_engine/02_bullet_core_and_math.inc"
#include "win64_engine/03_entity_and_spatial.inc"
#include "win64_engine/04_luna_thunks.inc"
#include "win64_engine/05_db_core_leaves.inc"
#include "win64_engine/06_db_ext_leaves.inc"
#include "win64_engine/07_db_register.inc"
#include "win64_engine/08_zip_anim_proxies.inc"
#include "win64_engine/09_rm3_and_netvars.inc"
#include "win64_engine/10_bullet_pipeline_and_vismask.inc"
#include "win64_engine/11_epochs_and_init.inc"
#include "win64_engine/12_opts_33_75_port.inc"
