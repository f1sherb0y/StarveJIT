/*
** StarveJIT Out-of-Process Native Auto-Updater Worker
**
** Invoked as CLI subcommands of StarveJITReporter.exe / starvejit-reporter:
**   1. --self-test <engine_dll_or_so> [target_game_exe] [--require-match]
**   2. --apply-local <bin_dir> <role> [target_game_exe]
**   3. --auto-update <bin_dir> <role> [watched_pid] [target_game_exe] [--force-check] [--unsafedata <dir>]
**
** Completely independent of crash reporting (STARVEJIT_REPORTS=0 does NOT
** disable updater subcommands, and updater subcommands NEVER talk to Sentry).
*/
#ifndef SJ_UPDATER_WORKER_HPP
#define SJ_UPDATER_WORKER_HPP

#include <filesystem>
#include <vector>

namespace fs = std::filesystem;

bool sj_updater_try_handle_cli(const std::vector<fs::path> &args, int &out_exit_code);

void sj_updater_post_exit_sync(const fs::path &reporter_exe, bool is_client);

#endif /* SJ_UPDATER_WORKER_HPP */
