/*
** StarveJIT Cross-Platform Native Auto-Updater Shared Manifest, State & Boot Contract
**
** Shared by:
**   - Win64 Post-Loader-Lock Bootstrapper (dst/inject/sj_win64_entry.inc)
**   - Linux Server Startup & LD_PRELOAD Injector (dst/inject/sj_dst_inject.c)
**   - Out-of-Process Updater & Crash Reporter (dst/reporter/monitor.cpp)
*/
#ifndef SJ_UPDATER_H
#define SJ_UPDATER_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SJ_UPDATER_MAX_FILES   12
#define SJ_UPDATER_MAX_BUILDS  16
#define SJ_UPDATER_HEALTHY_TICKS 60u

/* Reporter --self-test --require-match: healthy engine, unsupported target. */
#define SJ_UPDATER_SELF_TEST_NO_MATCH 3

typedef struct SjManifestFile {
  char     rel_path[128];   /* e.g. "dbghelp.dll", "StarveJIT/StarveJITReporter.exe" */
  uint64_t size;
  char     sha512[129];
} SjManifestFile;

typedef struct SjManifestPlatform {
  int            present;
  char           archive[128];
  uint64_t       archive_size;
  char           archive_sha512[129];
  size_t         file_count;
  SjManifestFile files[SJ_UPDATER_MAX_FILES];
} SjManifestPlatform;

typedef struct SjUpdaterManifest {
  int                schema;
  char               game[16];
  char               version[32];
  size_t             build_count;
  char               supported_builds[SJ_UPDATER_MAX_BUILDS][16];
  SjManifestPlatform win64;
  SjManifestPlatform linux64;
} SjUpdaterManifest;

/* Persistent key=value state stored in <bin_dir>/StarveJIT/updater.state */
typedef struct SjUpdaterState {
  int      primary_revoked;
  char     install_source[16];       /* "workshop" or "standalone" */
  char     active_version[32];
  char     rejected_client[32];
  char     rejected_server[32];
  uint32_t pending_client_pid;
  char     pending_client_ver[32];
  int      strikes_client;
  char     strikes_client_ver[32];
  uint32_t pending_server_pid;
  char     pending_server_ver[32];
  int      strikes_server;
  char     strikes_server_ver[32];
  uint64_t last_remote_check_sec;
} SjUpdaterState;

typedef enum SjBootAction {
  SJ_BOOT_USE_SELF    = 0,  /* Run this binary's own embedded StarveJIT engine */
  SJ_BOOT_USE_CHAINED = 1,  /* Chain-load newer staged engine path in out_engine_path */
  SJ_BOOT_SKIP_HOOKS  = 2,  /* 2-strike blacklisted (stock Lua fallback; still run updater) */
  SJ_BOOT_DORMANT     = 3   /* Confirmed Workshop unsubscribe: skip hooks & reports & updater */
} SjBootAction;

/* Strict X.Y.Z semver comparison: returns <0 if a<b, 0 if a==b, >0 if a>b.
   Returns 0 if either string is malformed. */
int sj_semver_is_valid(const char *ver);
int sj_semver_cmp(const char *a, const char *b);

/* Verify minisign signature first, then parse manifest.json into `out_manifest`.
   Updates `*io_primary_revoked = 1` if signed by the offline cold-spare key.
   Returns 1 on valid signature + valid manifest schema, 0 on any error. */
int sj_updater_verify_and_parse_manifest(const uint8_t *json_bytes,
                                         size_t json_len,
                                         const char *minisig_text,
                                         int *io_primary_revoked,
                                         SjUpdaterManifest *out_manifest);

/* State file load/save (atomic temp-write + rename) in <starvejit_dir>/updater.state */
void sj_updater_state_init(SjUpdaterState *st);
int  sj_updater_state_load_utf8(const char *state_file_path, SjUpdaterState *out_st);
int  sj_updater_state_save_utf8(const char *state_file_path, const SjUpdaterState *st);

/* Worker snapshot or locked merge of nonzero worker fields. Missing state
   starts empty. Unreadable or malformed state must never be overwritten. */
int sj_updater_worker_state_utf8(const char *path, SjUpdaterState *out,
                                  const SjUpdaterState *changes);

/* Commit a promoted root only while its verified policy still applies. */
int sj_updater_commit_root_utf8(const char *path, const char *version,
                                int is_client, int verified_revoked);

/* Shared nonblocking staging lock. -1 means unavailable. */
intptr_t sj_updater_try_lock_utf8(const char *starvejit_dir);
void sj_updater_unlock(intptr_t lock);

/* A complete Steam ACF with no reference to the Workshop item. */
int sj_updater_acf_unsubscribed(const uint8_t *data, size_t size);

/* Returns 1 if auto-update is enabled (STARVEJIT_AUTO_UPDATE != 0/false/off/no
   AND <starvejit_dir>/updates.disabled does not exist), 0 if disabled. */
int sj_updater_is_enabled_utf8(const char *starvejit_dir);

/* Fast (<2 ms, zero-network) startup evaluation & local-Workshop instant stage:
   - Evaluates 2-strike pending-boot counter (ignoring still-running sibling PIDs)
   - Evaluates confirmed Workshop unsubscribe dormancy
   - Checks local Workshop (3853257361) & <starvejit_dir>/engines/<ver>/
   - If local Workshop has a newer valid signed version, copies & verifies SHA-512
     into <starvejit_dir>/engines/<ver>/ immediately!
   - Records pending boot for (selected_version, role, current_pid)
   - Writes selected chained engine DLL/SO path into `out_engine_path` when returning
     SJ_BOOT_USE_CHAINED. */
SjBootAction sj_updater_boot_select_utf8(const char *bin_dir,
                                         const char *self_version,
                                         int is_client,
                                         uint32_t current_pid,
                                         const char *ugc_dir_arg,
                                         const char *cluster_arg,
                                         const char *shard_arg,
                                         char *out_engine_path,
                                         size_t out_engine_cap,
                                         char *out_selected_ver,
                                         size_t out_ver_cap);

/* Called once gameplay/menu loop reaches >= 60 ticks (clears pending boot & resets strikes)
   or on normal lua_close teardown (clears pending boot without resetting prior strikes). */
void sj_updater_mark_boot_healthy_utf8(const char *bin_dir,
                                       const char *active_version,
                                       int is_client,
                                       uint32_t current_pid);
void sj_updater_mark_clean_close_utf8(const char *bin_dir,
                                      const char *active_version,
                                      int is_client,
                                      uint32_t current_pid);

#ifdef __cplusplus
}
#endif

#endif /* SJ_UPDATER_H */
