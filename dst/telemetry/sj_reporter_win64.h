/*
** StarveJIT Win64/Proton Out-of-Process Crash Reporter Launcher & Telemetry
**
** - Default ON; opt-out via STARVEJIT_REPORTS=0 or %LOCALAPPDATA%\StarveJIT\reporting.disabled.
** - Launches StarveJITReporter.exe once at first lua_newstate (outside DllMain).
** - Maintains a 4 KB memory-mapped SJSharedTelemetry page with zero hot-path overhead
**   (cold-path JIT mcode slab ranges, periodic GC/trace stats, panic text, active patches).
** - Never replaces Klei's SEH crash handler.
*/
#ifndef SJ_REPORTER_WIN64_H
#define SJ_REPORTER_WIN64_H

#include <shellapi.h>
#include <shlobj.h>
#include <wchar.h>
#include "luajit.h"
#include "sj_telemetry.h"

#ifndef SJ_ENGINE_VERSION
#define SJ_ENGINE_VERSION "1.3.4"
#endif

#include "../builds/active_meta.inc"
#include "sj_win_crash.h"
static HANDLE g_sj_telem_map = NULL;
static HANDLE g_sj_telem_file = NULL;
static wchar_t g_sj_telem_path[MAX_PATH + 64] = {0};
#define SJ_MAX_ACTIVE_LUA_STATES 8
typedef struct SJActiveLuaSlot {
  SRWLOCK lock;
  lua_State *L;
  DWORD owner_tid;
} SJActiveLuaSlot;

static SJActiveLuaSlot g_sj_active_states[SJ_MAX_ACTIVE_LUA_STATES] = {
  { SRWLOCK_INIT, NULL, 0 }, { SRWLOCK_INIT, NULL, 0 },
  { SRWLOCK_INIT, NULL, 0 }, { SRWLOCK_INIT, NULL, 0 },
  { SRWLOCK_INIT, NULL, 0 }, { SRWLOCK_INIT, NULL, 0 },
  { SRWLOCK_INIT, NULL, 0 }, { SRWLOCK_INIT, NULL, 0 }
};
static volatile LONG g_sj_active_cursor = 0;

static void sj_telemetry_set_lua_state_win64(lua_State *L)
{
  int i;
  DWORD tid;
  if (!L) return;
  tid = GetCurrentThreadId();
  for (i = 0; i < SJ_MAX_ACTIVE_LUA_STATES; i++) {
    int found;
    AcquireSRWLockShared(&g_sj_active_states[i].lock);
    found = (g_sj_active_states[i].L == L && g_sj_active_states[i].owner_tid == tid);
    ReleaseSRWLockShared(&g_sj_active_states[i].lock);
    if (found) return;
  }
  for (i = 0; i < SJ_MAX_ACTIVE_LUA_STATES; i++) {
    int placed = 0;
    AcquireSRWLockExclusive(&g_sj_active_states[i].lock);
    if (g_sj_active_states[i].L == NULL || g_sj_active_states[i].L == L) {
      g_sj_active_states[i].L = L;
      g_sj_active_states[i].owner_tid = tid;
      placed = 1;
    }
    ReleaseSRWLockExclusive(&g_sj_active_states[i].lock);
    if (placed) return;
  }
  {
    LONG idx = (InterlockedIncrement(&g_sj_active_cursor) - 1) & (SJ_MAX_ACTIVE_LUA_STATES - 1);
    AcquireSRWLockExclusive(&g_sj_active_states[idx].lock);
    g_sj_active_states[idx].L = L;
    g_sj_active_states[idx].owner_tid = tid;
    ReleaseSRWLockExclusive(&g_sj_active_states[idx].lock);
  }
}

static void sj_telemetry_clear_lua_state_win64(lua_State *L)
{
  int i;
  if (!L) return;
  for (i = 0; i < SJ_MAX_ACTIVE_LUA_STATES; i++) {
    AcquireSRWLockExclusive(&g_sj_active_states[i].lock);
    if (g_sj_active_states[i].L == L) {
      g_sj_active_states[i].L = NULL;
      g_sj_active_states[i].owner_tid = 0;
    }
    ReleaseSRWLockExclusive(&g_sj_active_states[i].lock);
  }
}

#ifdef STARVEJIT_HAS_FIND_TRACE_BY_PC
static uint32_t sj_win64_trace_lookup(uint64_t pc, char *loc, size_t loc_sz)
{
  int i;
  DWORD cur_tid = GetCurrentThreadId();
  for (i = 0; i < SJ_MAX_ACTIVE_LUA_STATES; i++) {
    SJActiveLuaSlot *slot = &g_sj_active_states[i];
    lua_State *L;
    uint32_t traceno = 0;
    int found = 0;
    if (!TryAcquireSRWLockShared(&slot->lock))
      continue;
    L = (slot->owner_tid == cur_tid) ? slot->L : NULL;
    if (L)
      found = luaSJ_find_trace_by_pc(L, (uintptr_t)pc, &traceno, loc, loc_sz);
    ReleaseSRWLockShared(&slot->lock);
    if (found)
      return traceno;
  }
  return 0;
}
#endif

static int sj_report_env_disabled(const char *v)
{
  if (!v || !*v) return 0;
  return strcmp(v, "0") == 0 || _stricmp(v, "false") == 0 ||
         _stricmp(v, "off") == 0 || _stricmp(v, "no") == 0;
}

static int sj_report_env_enabled(const char *v)
{
  if (!v || !*v) return 0;
  return strcmp(v, "1") == 0 || _stricmp(v, "true") == 0 ||
         _stricmp(v, "on") == 0 || _stricmp(v, "yes") == 0;
}

static int sj_report_is_enabled_win64(void)
{
  const char *opt = getenv("STARVEJIT_REPORTS");
  if (opt && *opt) {
    if (sj_report_env_disabled(opt)) return 0;
    if (sj_report_env_enabled(opt)) return 1;
  }
  {
    const wchar_t *local = _wgetenv(L"LOCALAPPDATA");
    wchar_t marker[1024];
    int n;
    if (local && *local) {
      n = swprintf(marker, 1024, L"%ls\\StarveJIT\\reporting.disabled", local);
      if (n > 0 && n < 1024 && GetFileAttributesW(marker) != INVALID_FILE_ATTRIBUTES)
        return 0;
    }
  }
  return 1; /* Default ON */
}

#include "sj_telemetry_vm.h"

static int sj_injector_log_path(wchar_t *path, DWORD count)
{
  const wchar_t *override = _wgetenv(L"STARVEJIT_DST_LOG");
  DWORD n;
  if (override && *override) {
    n = GetFullPathNameW(override, count, path, NULL);
    return n > 0 && n < count;
  }
  n = GetTempPathW(count, path);
  if (!n || n + 32 >= count) return 0;
  wcscat(path, L"starvejit_dst.log");
  return 1;
}

static void sj_telemetry_init_win64(int client, int jit, int own_alloc, int auto_gc,
                                    uintptr_t exe_base, uintptr_t self_base,
                                    uintptr_t tramp_base, size_t tramp_size,
                                    const char *patches)
{
  wchar_t tmp[MAX_PATH];
  DWORD n;
  DWORD pid = GetCurrentProcessId();
  HANDLE hf, hm;
  void *view;
  if (g_sj_telem) return;
  n = GetTempPathW(MAX_PATH, tmp);
  if (n == 0 || n >= MAX_PATH) return;
  swprintf(g_sj_telem_path, MAX_PATH + 64, L"%lsstarvejit_rt_%lu.bin",
           tmp, (unsigned long)pid);
  hf = CreateFileW(g_sj_telem_path, GENERIC_READ | GENERIC_WRITE,
                   FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                   NULL, CREATE_ALWAYS,
                   FILE_ATTRIBUTE_NORMAL | FILE_ATTRIBUTE_TEMPORARY, NULL);
  if (hf == INVALID_HANDLE_VALUE) {
    g_sj_telem_path[0] = 0;
    return;
  }
  {
    LARGE_INTEGER sz;
    sz.QuadPart = 4096;
    if (!SetFilePointerEx(hf, sz, NULL, FILE_BEGIN) || !SetEndOfFile(hf)) {
      CloseHandle(hf);
      DeleteFileW(g_sj_telem_path);
      g_sj_telem_path[0] = 0;
      return;
    }
  }
  hm = CreateFileMappingW(hf, NULL, PAGE_READWRITE, 0, 4096, NULL);
  if (!hm) {
    CloseHandle(hf);
    DeleteFileW(g_sj_telem_path);
    g_sj_telem_path[0] = 0;
    return;
  }
  view = MapViewOfFile(hm, FILE_MAP_WRITE | FILE_MAP_READ, 0, 0, 4096);
  if (!view) {
    CloseHandle(hm);
    CloseHandle(hf);
    DeleteFileW(g_sj_telem_path);
    g_sj_telem_path[0] = 0;
    return;
  }
  memset(view, 0, 4096);
  g_sj_telem_file = hf;
  g_sj_telem_map = hm;
  g_sj_telem = (SJSharedTelemetry *)view;
  g_sj_telem->magic = SJ_TELEMETRY_MAGIC;
  g_sj_telem->version = SJ_TELEMETRY_VERSION;
  g_sj_telem->pid = (uint32_t)pid;
  g_sj_telem->is_client = client ? 1u : 0u;
  g_sj_telem->jit_requested = jit ? 1u : 0u;
  g_sj_telem->own_alloc = own_alloc ? 1u : 0u;
  g_sj_telem->auto_gc = auto_gc ? 1u : 0u;
  g_sj_telem->exe_base = (uint64_t)exe_base;
  g_sj_telem->self_base = (uint64_t)self_base;
  sj_telemetry_copy_str(g_sj_telem->engine_version,
                        sizeof(g_sj_telem->engine_version), SJ_ENGINE_VERSION);
  sj_telemetry_copy_str(g_sj_telem->dst_build,
                        sizeof(g_sj_telem->dst_build), SJ_DST_TARGET_BUILD_STR);
  sj_telemetry_copy_str(g_sj_telem->active_patches,
                        sizeof(g_sj_telem->active_patches), patches);
  {
    wchar_t path[1024];
    if (sj_injector_log_path(path, 1024))
      WideCharToMultiByte(CP_UTF8, 0, path, -1, g_sj_telem->starvejit_log_path,
                          sizeof(g_sj_telem->starvejit_log_path), NULL, NULL);
  }
  if (tramp_base && tramp_size)
    sj_telemetry_add_range(g_sj_telem, (uint64_t)tramp_base,
                           (uint64_t)tramp_size, SJ_RANGE_TRAMPOLINE);
  starvejit_set_code_range_hook(sj_telemetry_on_code_range);
}

static const wchar_t *sj_report_arg(int argc, wchar_t **argv,
                                    const wchar_t *key, const wchar_t *fallback)
{
  /* Only an absent option gets a default. An explicit missing value is empty. */
  for (int i = 1; i < argc; i++)
    if (_wcsicmp(argv[i], key) == 0) return i + 1 < argc ? argv[i + 1] : L"";
  return fallback;
}

static int sj_clean_subdir_w(const wchar_t *raw, wchar_t *out, size_t out_cap)
{
  size_t len = 0, w = 0;
  if (!raw || !out || out_cap < 2 || raw[0] == L'-') {
    if (out && out_cap) out[0] = 0;
    return 0;
  }
  while (*raw == L'\\' || *raw == L'/') raw++;
  while (raw[len]) len++;
  while (len > 0 && (raw[len - 1] == L'\\' || raw[len - 1] == L'/')) len--;
  if (!len) {
    out[0] = 0;
    return 0;
  }
  for (size_t i = 0; i < len; i++) {
    wchar_t ch = (raw[i] == L'/') ? L'\\' : raw[i];
    if (ch < L' ' || wcschr(L"\"<>:*?|", ch) ||
        (ch == L'.' && i + 1 < len && raw[i + 1] == L'.') ||
        ((ch == L'.' || ch == L' ') &&
         (i + 1 == len || raw[i + 1] == L'/' || raw[i + 1] == L'\\'))) {
      out[0] = 0;
      return 0;
    }
    if (ch == L'\\' && w > 0 && out[w - 1] == L'\\')
      continue;
    if (w + 1 >= out_cap) {
      out[0] = 0;
      return 0;
    }
    out[w++] = ch;
  }
  if (!w) {
    out[0] = 0;
    return 0;
  }
  out[w] = 0;
  return 1;
}

static int sj_resolve_storage_root_w(const wchar_t *storage, wchar_t *out, size_t out_cap)
{
  size_t i = 0;

  if (!out || !out_cap) return 0;
  out[0] = 0;

  /* Klei launches local dedicated servers with "APP:Klei/". Resolve the
   * default and explicit APP: roots against the same Documents directory. */
  if (!storage || !storage[0] || storage[0] == L'-') storage = L"APP:Klei";
  if (_wcsnicmp(storage, L"APP:", 4) == 0) {
    const wchar_t *rest = storage + 4;
    wchar_t docs[MAX_PATH] = {0}, sub[512];
    size_t dlen = 0, slen = 0;
    if (SHGetFolderPathW(NULL, CSIDL_PERSONAL, NULL, SHGFP_TYPE_CURRENT, docs) != S_OK ||
        !wmemchr(docs, 0, MAX_PATH))
      return 0;
    while (docs[dlen]) {
      if (docs[dlen] == L'/') docs[dlen] = L'\\';
      dlen++;
    }
    while (dlen > 0 && docs[dlen - 1] == L'\\') dlen--;
    docs[dlen] = 0;
    if (!dlen) return 0;

    while (*rest == L'\\' || *rest == L'/') rest++;
    while (*rest) {
      wchar_t ch = (*rest == L'/') ? L'\\' : *rest;
      rest++;
      if (ch == L'"') return 0;
      if (ch == L'\\' && slen > 0 && sub[slen - 1] == L'\\') continue;
      if (slen + 1 >= sizeof(sub) / sizeof(sub[0])) return 0;
      sub[slen++] = ch;
    }
    while (slen > 0 && sub[slen - 1] == L'\\') slen--;
    sub[slen] = 0;
    for (size_t k = 0; k + 1 < slen; k++) {
      if (sub[k] == L'.' && sub[k + 1] == L'.' &&
          (k == 0 || sub[k - 1] == L'\\') &&
          (k + 2 == slen || sub[k + 2] == L'\\'))
        return 0;
    }
    int n = slen ? swprintf(out, out_cap, L"%ls\\%ls", docs, sub)
                 : swprintf(out, out_cap, L"%ls", docs);
    if (n <= 0 || (size_t)n >= out_cap) out[0] = 0;
    return out[0] != 0;
  }

  {
    wchar_t norm[1024];
    size_t ncap = sizeof(norm) / sizeof(norm[0]);
    for (const wchar_t *p = storage; *p; p++) {
      wchar_t ch = (*p == L'/') ? L'\\' : *p;
      if (ch == L'"') return 0;
      if (ch == L'\\' && i > 0 && norm[i - 1] == L'\\' && !(i == 1 && norm[0] == L'\\'))
        continue;
      if (i + 1 >= ncap) return 0;
      norm[i++] = ch;
    }
    norm[i] = 0;
    if (!i) return 0;
    {
      /* Resolve relative -persistent_storage_root against DST's current working
       * directory before launching StarveJITReporter.exe with StarveJIT cwd. */
      DWORD full_n = GetFullPathNameW(norm, (DWORD)out_cap, out, NULL);
      if (full_n == 0 || full_n >= (DWORD)out_cap || wcschr(out, L'"')) {
        out[0] = 0;
        return 0;
      }
      i = (size_t)full_n;
      while (i > 0 && out[i - 1] == L'\\') i--;
      out[i] = 0;
      return i > 0;
    }
  }
}

static int sj_resolve_alt_docs_storage_w(const wchar_t *raw_storage,
                                         wchar_t *out, size_t out_cap)
{
  const wchar_t *prof;
  wchar_t base[1024];
  size_t blen = 0;
  int n;
  if (!out || !out_cap) return 0;
  out[0] = 0;
  if (raw_storage && raw_storage[0] && raw_storage[0] != L'-' &&
      _wcsnicmp(raw_storage, L"APP:", 4) != 0)
    return 0;
  prof = _wgetenv(L"USERPROFILE");
  if (!prof || !prof[0]) return 0;
  while (prof[blen]) {
    if (blen + 1 >= sizeof(base) / sizeof(base[0]) || prof[blen] == L'"')
      return 0;
    base[blen] = (prof[blen] == L'/') ? L'\\' : prof[blen];
    blen++;
  }
  while (blen > 0 && base[blen - 1] == L'\\') blen--;
  base[blen] = 0;
  if (!blen) return 0;
  if (raw_storage && _wcsnicmp(raw_storage, L"APP:", 4) == 0) {
    wchar_t sub[512];
    const wchar_t *rest = raw_storage + 4;
    while (*rest == L'\\' || *rest == L'/') rest++;
    if (*rest && !sj_clean_subdir_w(rest, sub, 512)) return 0;
    if (*rest)
      n = swprintf(out, out_cap, L"%ls\\Documents\\%ls", base, sub);
    else
      n = swprintf(out, out_cap, L"%ls\\Documents", base);
  } else {
    n = swprintf(out, out_cap, L"%ls\\Documents\\Klei", base);
  }
  if (n <= 0 || (size_t)n >= out_cap) out[0] = 0;
  return out[0] != 0;
}

static int sj_extract_steam_root_from_path_w(const wchar_t *raw_path,
                                             wchar_t *out, size_t out_cap)
{
  wchar_t norm[2048];
  size_t n = 0, i;
  if (!raw_path || !raw_path[0] || !out || out_cap < 4) {
    if (out && out_cap) out[0] = 0;
    return 0;
  }
  for (const wchar_t *p = raw_path; *p; p++) {
    wchar_t ch = (*p == L'/') ? L'\\' : *p;
    if (ch == L'"') { out[0] = 0; return 0; }
    if (ch == L'\\' && n > 0 && norm[n - 1] == L'\\' && !(n == 1 && norm[0] == L'\\'))
      continue;
    if (n + 1 >= sizeof(norm) / sizeof(norm[0])) { out[0] = 0; return 0; }
    norm[n++] = ch;
  }
  while (n > 0 && norm[n - 1] == L'\\') n--;
  norm[n] = 0;
  for (i = 1; i + 10 <= n; i++) {
    if (norm[i] == L'\\' && _wcsnicmp(norm + i + 1, L"steamapps", 9) == 0 &&
        (i + 10 == n || norm[i + 10] == L'\\')) {
      if (i >= out_cap) { out[0] = 0; return 0; }
      memcpy(out, norm, i * sizeof(wchar_t));
      out[i] = 0;
      return 1;
    }
  }
  out[0] = 0;
  return 0;
}

/* RegQueryValueExW may omit the terminator. The caller reserves one extra
 * wchar_t beyond the byte count passed to the registry. */
static int sj_decode_steam_path_w(wchar_t *raw, DWORD cb, DWORD type,
                                   wchar_t *out, size_t out_cap)
{
  wchar_t expanded[1024];
  size_t w = 0, len = cb / sizeof(wchar_t);
  if (!out || !out_cap) return 0;
  out[0] = 0;
  if ((type != REG_SZ && type != REG_EXPAND_SZ) || cb % sizeof(wchar_t) || !len)
    return 0;
  raw[len] = 0;
  if (wmemchr(raw, 0, len - 1)) return 0;
  if (type == REG_EXPAND_SZ) {
    DWORD n = ExpandEnvironmentStringsW(raw, expanded, 1024);
    if (!n || n > 1024) return 0;
    raw = expanded;
  }
  for (const wchar_t *p = raw; *p; p++) {
    wchar_t ch = (*p == L'/') ? L'\\' : *p;
    if (ch == L'"') { out[0] = 0; return 0; }
    if (ch == L'\\' && w > 0 && out[w - 1] == L'\\' && !(w == 1 && out[0] == L'\\'))
      continue;
    if (w + 1 >= out_cap) { out[0] = 0; return 0; }
    out[w++] = ch;
  }
  while (w > 0 && out[w - 1] == L'\\') w--;
  out[w] = 0;
  return w > 0;
}

static int sj_query_registry_steam_root_w(wchar_t *out, size_t out_cap)
{
  HKEY hkey;
  wchar_t raw[1024];
  DWORD type, cb = sizeof(raw) - sizeof(wchar_t);
  if (!out || !out_cap) return 0;
  out[0] = 0;
  if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam",
                    0, KEY_QUERY_VALUE, &hkey) != ERROR_SUCCESS)
    return 0;
  LONG status = RegQueryValueExW(hkey, L"SteamPath", NULL, &type, (LPBYTE)raw, &cb);
  RegCloseKey(hkey);
  return status == ERROR_SUCCESS && sj_decode_steam_path_w(raw, cb, type, out, out_cap);
}

typedef struct SjServerLogCandidateState {
  uint64_t fresh_floor;
  uint64_t best_fresh_wt;
  wchar_t best_fresh[2048];
} SjServerLogCandidateState;

static void sj_probe_server_log_candidate_w(SjServerLogCandidateState *st,
                                            const wchar_t *cand)
{
  WIN32_FILE_ATTRIBUTE_DATA fad;
  uint64_t wt;
  if (!st || !cand || !cand[0] || wcschr(cand, L'"')) return;
  if (!GetFileAttributesExW(cand, GetFileExInfoStandard, &fad)) return;
  if (fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) return;
  wt = ((uint64_t)fad.ftLastWriteTime.dwHighDateTime << 32) |
       (uint64_t)fad.ftLastWriteTime.dwLowDateTime;
  if (wt >= st->fresh_floor && (!st->best_fresh[0] || wt > st->best_fresh_wt)) {
    st->best_fresh_wt = wt;
    wcscpy(st->best_fresh, cand);  /* All probes fit the same 2048-wide buffer. */
  }
}

static void sj_probe_storage_conf_candidates_w(SjServerLogCandidateState *st,
                                               const wchar_t *storage_root,
                                               const wchar_t *conf,
                                               const wchar_t *cluster,
                                               const wchar_t *cluster_leaf,
                                               int has_cloud_prefix,
                                               const wchar_t *shard,
                                               const wchar_t *ownerdir,
                                               const wchar_t *clouddir)
{
  wchar_t probe[2048], pattern[1536];
  WIN32_FIND_DATAW ffd;
  HANDLE hfind;
  int m, scanned = 0;
  if (!storage_root || !storage_root[0] || !conf || !conf[0]) return;

  if (ownerdir && ownerdir[0]) {
    m = swprintf(probe, 2048, L"%ls\\%ls\\%ls\\%ls\\%ls\\server_log.txt",
                 storage_root, conf, ownerdir, cluster, shard);
    if (m > 0 && m < 2048) sj_probe_server_log_candidate_w(st, probe);
    if (!has_cloud_prefix) {
      m = swprintf(probe, 2048, L"%ls\\%ls\\%ls\\CloudSaves\\%ls\\%ls\\server_log.txt",
                   storage_root, conf, ownerdir, cluster_leaf, shard);
      if (m > 0 && m < 2048) sj_probe_server_log_candidate_w(st, probe);
    }
  }

  m = swprintf(probe, 2048, L"%ls\\%ls\\%ls\\%ls\\server_log.txt",
               storage_root, conf, cluster, shard);
  if (m > 0 && m < 2048) sj_probe_server_log_candidate_w(st, probe);
  if (!has_cloud_prefix) {
    m = swprintf(probe, 2048, L"%ls\\%ls\\CloudSaves\\%ls\\%ls\\server_log.txt",
                 storage_root, conf, cluster_leaf, shard);
    if (m > 0 && m < 2048) sj_probe_server_log_candidate_w(st, probe);
  }

  if (clouddir && clouddir[0] &&
      (!ownerdir || !ownerdir[0] || _wcsicmp(clouddir, ownerdir) != 0)) {
    if (!has_cloud_prefix) {
      m = swprintf(probe, 2048, L"%ls\\%ls\\%ls\\CloudSaves\\%ls\\%ls\\server_log.txt",
                   storage_root, conf, clouddir, cluster_leaf, shard);
      if (m > 0 && m < 2048) sj_probe_server_log_candidate_w(st, probe);
    }
    m = swprintf(probe, 2048, L"%ls\\%ls\\%ls\\%ls\\%ls\\server_log.txt",
                 storage_root, conf, clouddir, cluster, shard);
    if (m > 0 && m < 2048) sj_probe_server_log_candidate_w(st, probe);
  }

  m = swprintf(pattern, 1536, L"%ls\\%ls\\*", storage_root, conf);
  if (m <= 0 || m >= 1536) return;
  hfind = FindFirstFileW(pattern, &ffd);
  if (hfind == INVALID_HANDLE_VALUE) return;
  do {
    wchar_t sub[256];
    if (!(ffd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
    if (wcscmp(ffd.cFileName, L".") == 0 || wcscmp(ffd.cFileName, L"..") == 0)
      continue;
    if (_wcsicmp(ffd.cFileName, L"CloudSaves") == 0) continue;
    if (ownerdir && ownerdir[0] && _wcsicmp(ffd.cFileName, ownerdir) == 0) continue;
    if (clouddir && clouddir[0] && _wcsicmp(ffd.cFileName, clouddir) == 0) continue;
    if (!sj_clean_subdir_w(ffd.cFileName, sub, 256)) continue;
    m = swprintf(probe, 2048, L"%ls\\%ls\\%ls\\%ls\\%ls\\server_log.txt",
                 storage_root, conf, sub, cluster, shard);
    if (m > 0 && m < 2048) sj_probe_server_log_candidate_w(st, probe);
    if (!has_cloud_prefix) {
      m = swprintf(probe, 2048, L"%ls\\%ls\\%ls\\CloudSaves\\%ls\\%ls\\server_log.txt",
                   storage_root, conf, sub, cluster_leaf, shard);
      if (m > 0 && m < 2048) sj_probe_server_log_candidate_w(st, probe);
    }
  } while (++scanned < 64 && FindNextFileW(hfind, &ffd));
  FindClose(hfind);
}

static void sj_probe_steam_account_candidates_w(SjServerLogCandidateState *st,
                                                const wchar_t *steam_root,
                                                const wchar_t *acct_id,
                                                const wchar_t *cluster,
                                                const wchar_t *cluster_leaf,
                                                int has_cloud_prefix,
                                                const wchar_t *shard)
{
  static const wchar_t * const k_appids[2] = { L"322330", L"343050" };
  wchar_t probe[2048];
  int i, m;
  for (i = 0; i < 2; i++) {
    m = swprintf(probe, 2048,
                 L"%ls\\userdata\\%ls\\%ls\\remote\\%ls\\%ls\\server_log.txt",
                 steam_root, acct_id, k_appids[i], cluster, shard);
    if (m > 0 && m < 2048) sj_probe_server_log_candidate_w(st, probe);
    if (!has_cloud_prefix) {
      m = swprintf(probe, 2048,
                   L"%ls\\userdata\\%ls\\%ls\\remote\\CloudSaves\\%ls\\%ls\\server_log.txt",
                   steam_root, acct_id, k_appids[i], cluster_leaf, shard);
      if (m > 0 && m < 2048) sj_probe_server_log_candidate_w(st, probe);
    }
  }
}

static void sj_probe_steam_userdata_candidates_w(SjServerLogCandidateState *st,
                                                 const wchar_t *steam_root,
                                                 const wchar_t *cluster,
                                                 const wchar_t *cluster_leaf,
                                                 int has_cloud_prefix,
                                                 const wchar_t *shard,
                                                 const wchar_t *ownerdir,
                                                 const wchar_t *clouddir)
{
  wchar_t pattern[1536];
  WIN32_FIND_DATAW ffd;
  HANDLE hfind;
  int m, scanned = 0;
  if (!steam_root || !steam_root[0]) return;
  if (clouddir && clouddir[0])
    sj_probe_steam_account_candidates_w(st, steam_root, clouddir,
                                        cluster, cluster_leaf, has_cloud_prefix, shard);
  if (ownerdir && ownerdir[0] &&
      (!clouddir || !clouddir[0] || _wcsicmp(ownerdir, clouddir) != 0))
    sj_probe_steam_account_candidates_w(st, steam_root, ownerdir,
                                        cluster, cluster_leaf, has_cloud_prefix, shard);

  m = swprintf(pattern, 1536, L"%ls\\userdata\\*", steam_root);
  if (m <= 0 || m >= 1536) return;
  hfind = FindFirstFileW(pattern, &ffd);
  if (hfind == INVALID_HANDLE_VALUE) return;
  do {
    wchar_t sub[256];
    if (!(ffd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
    if (wcscmp(ffd.cFileName, L".") == 0 || wcscmp(ffd.cFileName, L"..") == 0)
      continue;
    if (clouddir && clouddir[0] && _wcsicmp(ffd.cFileName, clouddir) == 0) continue;
    if (ownerdir && ownerdir[0] && _wcsicmp(ffd.cFileName, ownerdir) == 0) continue;
    if (!sj_clean_subdir_w(ffd.cFileName, sub, 256)) continue;
    sj_probe_steam_account_candidates_w(st, steam_root, sub,
                                        cluster, cluster_leaf, has_cloud_prefix, shard);
  } while (++scanned < 64 && FindNextFileW(hfind, &ffd));
  FindClose(hfind);
}

/* Resolve the active Dedicated Server server_log.txt path across local storage,
 * CloudSaves\<id>\..., and Steam userdata\*\322330\remote\... (STARVEJIT-3H/DV).
 * Because DST's main() creates/truncates server_log.txt before lua_newstate,
 * preferring the freshest candidate with ftLastWriteTime >= (proc_start - 5s)
 * prevents pre-existing stale local server_log.txt files from shadowing active
 * CloudSaves or Steam RemoteStorage server logs. */
static int sj_select_win64_server_log_w(const wchar_t *storage,
                                        const wchar_t *alt_storage,
                                        const wchar_t * const *steam_roots,
                                        size_t num_steam_roots,
                                        const wchar_t *raw_conf,
                                        const wchar_t *raw_cluster,
                                        const wchar_t *raw_shard,
                                        const wchar_t *raw_ownerdir,
                                        const wchar_t *raw_clouddir,
                                        uint64_t proc_start_100ns,
                                        wchar_t *out_log,
                                        size_t out_cap)
{
  wchar_t conf[256], cluster[512], shard[256], ownerdir[256], clouddir[256];
  wchar_t default_log[2048];
  const wchar_t *cluster_leaf, *chosen;
  int has_owner, has_cloud, has_cloud_prefix, def_n, out_n;
  SjServerLogCandidateState st;

  if (!out_log || !out_cap) return 0;
  out_log[0] = 0;
  if (!storage || !storage[0] ||
      !sj_clean_subdir_w(raw_conf, conf, 256) ||
      !sj_clean_subdir_w(raw_cluster ? raw_cluster : L"Cluster_1", cluster, 512) ||
      !sj_clean_subdir_w(raw_shard ? raw_shard : L"Master", shard, 256))
    return 0;
  has_owner = sj_clean_subdir_w(raw_ownerdir, ownerdir, 256);
  has_cloud = sj_clean_subdir_w(raw_clouddir, clouddir, 256);
  has_cloud_prefix = (_wcsnicmp(cluster, L"CloudSaves\\", 11) == 0 && cluster[11] != 0);
  cluster_leaf = has_cloud_prefix ? (cluster + 11) : cluster;

  if (has_owner)
    def_n = swprintf(default_log, 2048, L"%ls\\%ls\\%ls\\%ls\\%ls\\server_log.txt",
                     storage, conf, ownerdir, cluster, shard);
  else
    def_n = swprintf(default_log, 2048, L"%ls\\%ls\\%ls\\%ls\\server_log.txt",
                     storage, conf, cluster, shard);
  if (def_n <= 0 || def_n >= 2048)
    return 0;

  memset(&st, 0, sizeof(st));
  /* 5-second coarse-filesystem tolerance (5 * 10^7 100ns FILETIME ticks). */
  st.fresh_floor = (proc_start_100ns > 50000000ULL)
                 ? (proc_start_100ns - 50000000ULL) : 0ULL;

  sj_probe_storage_conf_candidates_w(&st, storage, conf, cluster, cluster_leaf,
                                     has_cloud_prefix, shard,
                                     has_owner ? ownerdir : NULL,
                                     has_cloud ? clouddir : NULL);
  if (alt_storage && alt_storage[0] && _wcsicmp(alt_storage, storage) != 0) {
    sj_probe_storage_conf_candidates_w(&st, alt_storage, conf, cluster, cluster_leaf,
                                       has_cloud_prefix, shard,
                                       has_owner ? ownerdir : NULL,
                                       has_cloud ? clouddir : NULL);
  }
  if (steam_roots) {
    for (size_t i = 0; i < num_steam_roots; i++) {
      if (steam_roots[i] && steam_roots[i][0]) {
        sj_probe_steam_userdata_candidates_w(&st, steam_roots[i], cluster, cluster_leaf,
                                             has_cloud_prefix, shard,
                                             has_owner ? ownerdir : NULL,
                                             has_cloud ? clouddir : NULL);
      }
    }
  }

  /* Never follow a stale wildcard hit into another user's directory. */
  chosen = st.best_fresh[0] ? st.best_fresh : default_log;
  out_n = swprintf(out_log, out_cap, L"%ls", chosen);
  if (out_n <= 0 || (size_t)out_n >= out_cap || wcschr(out_log, L'"')) {
    out_log[0] = 0;
    return 0;
  }
  return out_n;
}

static void sj_add_unique_steam_root_w(const wchar_t *cand,
                                       wchar_t roots[3][1024],
                                       const wchar_t *ptrs[3],
                                       size_t *count)
{
  size_t i;
  if (!cand || !cand[0] || *count >= 3) return;
  for (i = 0; i < *count; i++) {
    if (_wcsicmp(roots[i], cand) == 0) return;
  }
  wcsncpy(roots[*count], cand, 1023);
  roots[*count][1023] = 0;
  ptrs[*count] = roots[*count];
  (*count)++;
}

static void sj_report_start(int client, int jit, int own_alloc, int auto_gc,
                            uintptr_t exe_base, uintptr_t self_base,
                            uintptr_t tramp_base, size_t tramp_size,
                            const char *patches)
{
  static volatile LONG started;
  wchar_t exe[1024], dir[1024], mod_path[1024], root[1024], conf_buf[256];
  wchar_t log[2048], cmd[4096];
  wchar_t *sep, **argv;
  int argc, n;
  STARTUPINFOW startup = {0};
  PROCESS_INFORMATION child = {0};

  if (InterlockedExchange(&started, 1)) {
    if (g_sj_telem) g_sj_telem->lua_states_created++;
    return;
  }
  if (!sj_report_is_enabled_win64()) return;

  n = (int)GetModuleFileNameW(NULL, mod_path, 1024);
  if (n <= 0 || n >= 1024) return;
  wcscpy(dir, mod_path);
  if (!(sep = wcsrchr(dir, L'\\'))) return;
  *sep = 0;
  n = swprintf(exe, 1024, L"%ls\\StarveJIT\\StarveJITReporter.exe", dir);
  if (n <= 0 || n >= 1024 || GetFileAttributesW(exe) == INVALID_FILE_ATTRIBUTES)
    return;
  wcscpy(dir, exe);
  *wcsrchr(dir, L'\\') = 0;

  argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  if (!argv) return;
  const wchar_t *raw_storage = sj_report_arg(argc, argv, L"-persistent_storage_root", NULL);
  const wchar_t *raw_conf = sj_report_arg(argc, argv, L"-conf_dir", NULL);
  if (!raw_conf) raw_conf = sj_report_arg(argc, argv, L"-config_dir", L"DoNotStarveTogether");
  if ((raw_storage && (!*raw_storage || *raw_storage == L'-')) ||
      !sj_resolve_storage_root_w(raw_storage, root, 1024) ||
      (client && !sj_clean_subdir_w(raw_conf, conf_buf, 256))) {
    LocalFree(argv);
    return;
  }
  const wchar_t *storage = root;
  if (client)
    n = swprintf(log, 2048, L"%ls\\%ls\\client_log.txt", storage, conf_buf);
  else {
    wchar_t alt_root[1024], steam_tmp[1024], steam_roots_buf[3][1024];
    const wchar_t *steam_ptrs[3] = { NULL, NULL, NULL };
    size_t n_steam = 0;
    FILETIME ft_create = {0}, ft_exit = {0}, ft_kernel = {0}, ft_user = {0};
    uint64_t proc_start_100ns = 0;
    const wchar_t *raw_ugc = sj_report_arg(argc, argv, L"-ugc_directory", NULL);

    if (GetProcessTimes(GetCurrentProcess(), &ft_create, &ft_exit, &ft_kernel, &ft_user)) {
      proc_start_100ns = ((uint64_t)ft_create.dwHighDateTime << 32) |
                         (uint64_t)ft_create.dwLowDateTime;
    }
    if (!sj_resolve_alt_docs_storage_w(raw_storage, alt_root, 1024))
      alt_root[0] = 0;
    if (raw_ugc && sj_extract_steam_root_from_path_w(raw_ugc, steam_tmp, 1024))
      sj_add_unique_steam_root_w(steam_tmp, steam_roots_buf, steam_ptrs, &n_steam);
    if (sj_extract_steam_root_from_path_w(mod_path, steam_tmp, 1024))
      sj_add_unique_steam_root_w(steam_tmp, steam_roots_buf, steam_ptrs, &n_steam);
    if (sj_query_registry_steam_root_w(steam_tmp, 1024))
      sj_add_unique_steam_root_w(steam_tmp, steam_roots_buf, steam_ptrs, &n_steam);

    n = sj_select_win64_server_log_w(
        storage, alt_root, steam_ptrs, n_steam, raw_conf,
        sj_report_arg(argc, argv, L"-cluster", NULL),
        sj_report_arg(argc, argv, L"-shard", NULL),
        sj_report_arg(argc, argv, L"-ownerdir", NULL),
        sj_report_arg(argc, argv, L"-clouddir", NULL),
        proc_start_100ns, log, 2048);
  }
  LocalFree(argv);
  if (n <= 0 || n >= 2048 || wcschr(log, L'"')) return;
  sj_telemetry_init_win64(client, jit, own_alloc, auto_gc,
                          exe_base, self_base, tramp_base, tramp_size, patches);
  if (g_sj_telem) g_sj_telem->lua_states_created = 1;
  if (g_sj_telem_path[0] && !wcschr(g_sj_telem_path, L'"')) {
    n = swprintf(cmd, 4096, L"\"%ls\" --watch %lu \"%ls\" %ls %ls \"%ls\"",
                 exe, GetCurrentProcessId(), log, client ? L"client" : L"server",
                 jit ? L"on" : L"off", g_sj_telem_path);
  } else {
    n = swprintf(cmd, 4096, L"\"%ls\" --watch %lu \"%ls\" %ls %ls",
                 exe, GetCurrentProcessId(), log, client ? L"client" : L"server",
                 jit ? L"on" : L"off");
  }
  if (n <= 0 || n >= 4096) return;
  startup.cb = sizeof(startup);
  if (CreateProcessW(exe, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW,
                     NULL, dir, &startup, &child)) {
#ifdef STARVEJIT_HAS_FIND_TRACE_BY_PC
    g_sj_trace_lookup = sj_win64_trace_lookup;
#endif
    if (g_sj_telem) g_sj_exception_observer = AddVectoredExceptionHandler(1, sj_observe_exception);
    CloseHandle(child.hThread);
    CloseHandle(child.hProcess);
  } else if (g_sj_telem_path[0]) {
    DeleteFileW(g_sj_telem_path);
  }
}

#endif /* SJ_REPORTER_WIN64_H */
