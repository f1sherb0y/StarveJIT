/*
** Native Win64 / Wine regression test suite for Track 5 Sentry fixes:
**   1. STARVEJIT-3H / DV / 1KT / FV / 1BS:
**      Dedicated Server server_log.txt path discovery across stale local files,
**      active CloudSaves\<id>\<cluster>\<shard>\server_log.txt, wildcard user
**      directories, forward-slash "-cluster CloudSaves/<id>", and Steam
**      userdata\*\322330\remote\... using ftLastWriteTime >= (proc_start - 5s).
**   2. STARVEJIT-2R & STARVEJIT-DV:
**      Win64 VEH priority (AddVectoredExceptionHandler(1, ...)), observation-only
**      EXCEPTION_CONTINUE_SEARCH contract, capture of 0x80000003
**      (EXCEPTION_BREAKPOINT) and 0xc0000417 (STATUS_INVALID_CRUNTIME_PARAMETER),
**      immediate overwrite of benign first-chance 0x80000003 by subsequent
**      0xc0000005 / 0xc0000417 / fatal 0x80000003, and preservation of primary
**      0xc0000005 against nested SEH-unwind faults and teardown DebugBreak().
**   3. STARVEJIT-1PP / STARVEJIT-S2 / STARVEJIT-QQ:
**      Win64 Dedicated Server sj_finish_steam_server() hardening:
**        - Bypasses SteamGameServer_Shutdown() when an unclosed lua_State
**          (DisplayError() exit(6) mid-tick), Lua panic, or active <5s hardware
**          fault is in progress.
**        - Pins crashhandler64.dll and steamclient64.dll via
**          GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN, ...) before calling
**          SteamGameServer_Shutdown() on clean teardown so internal FreeLibrary
**          calls never unmap code pages under Steam's background wait thread.
*/

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define STARVEJIT_WIN64_UNIT_TEST 1
#define STARVEJIT_WIN64_INJECT_UNIT_TEST 1
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

HMODULE sj_dst_win64_module = NULL;

#include "../../../dst/inject/sj_dst_inject_win64.c"

static int g_tests_run = 0;
static int g_tests_failed = 0;

#define T_ASSERT(cond, msg) do { \
  g_tests_run++; \
  if (!(cond)) { \
    g_tests_failed++; \
    fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, (msg)); \
  } \
} while (0)

/* Reference unused static helpers from sj_reporter_win64.h / sj_telemetry_vm.h under -Wall -Wextra */
static void touch_unused_reporter_statics(void)
{
  (void)&sj_telemetry_set_lua_state_win64;
  (void)&sj_telemetry_clear_lua_state_win64;
  (void)&sj_telemetry_record_panic;
  (void)&sj_telemetry_on_chunk_load;
  (void)&sj_telemetry_on_gc_tick;
  (void)&sj_report_start;
  (void)&sj_win64_register_steam_cleanup;
}

static int ensure_dir_tree_w(const wchar_t *dir)
{
  wchar_t tmp[2048];
  size_t len, i;
  if (!dir || !dir[0]) return 0;
  len = wcslen(dir);
  if (len >= 2048) return 0;
  wcscpy(tmp, dir);
  for (i = 0; i < len; i++) {
    if (tmp[i] == L'/') tmp[i] = L'\\';
  }
  for (i = 1; i < len; i++) {
    if (tmp[i] == L'\\') {
      if (i == 2 && tmp[1] == L':') continue;
      tmp[i] = 0;
      CreateDirectoryW(tmp, NULL);
      tmp[i] = L'\\';
    }
  }
  CreateDirectoryW(tmp, NULL);
  return GetFileAttributesW(tmp) != INVALID_FILE_ATTRIBUTES;
}

static int write_file_with_mtime_w(const wchar_t *full_path,
                                   const char *content,
                                   uint64_t mtime_100ns)
{
  wchar_t parent[2048];
  wchar_t *sep;
  HANDLE hf;
  FILETIME ft;
  DWORD wr = 0;
  if (!full_path || wcslen(full_path) >= 2048) return 0;
  wcscpy(parent, full_path);
  sep = wcsrchr(parent, L'\\');
  if (!sep) sep = wcsrchr(parent, L'/');
  if (sep) {
    *sep = 0;
    if (!ensure_dir_tree_w(parent)) return 0;
  }
  hf = CreateFileW(full_path, GENERIC_WRITE | FILE_WRITE_ATTRIBUTES,
                   FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                   NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
  if (hf == INVALID_HANDLE_VALUE) return 0;
  if (content && content[0])
    WriteFile(hf, content, (DWORD)strlen(content), &wr, NULL);
  ft.dwLowDateTime = (DWORD)(mtime_100ns & 0xffffffffULL);
  ft.dwHighDateTime = (DWORD)(mtime_100ns >> 32);
  if (!SetFileTime(hf, &ft, &ft, &ft)) {
    CloseHandle(hf);
    return 0;
  }
  CloseHandle(hf);
  return 1;
}

static void remove_tree_w(const wchar_t *dir)
{
  wchar_t pat[2048], child[2048];
  WIN32_FIND_DATAW ffd;
  HANDLE hf;
  int n;
  if (!dir || !dir[0]) return;
  n = swprintf(pat, 2048, L"%ls\\*", dir);
  if (n <= 0 || n >= 2048) return;
  hf = FindFirstFileW(pat, &ffd);
  if (hf != INVALID_HANDLE_VALUE) {
    do {
      if (wcscmp(ffd.cFileName, L".") == 0 || wcscmp(ffd.cFileName, L"..") == 0)
        continue;
      n = swprintf(child, 2048, L"%ls\\%ls", dir, ffd.cFileName);
      if (n <= 0 || n >= 2048) continue;
      if (ffd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
        remove_tree_w(child);
      else
        DeleteFileW(child);
    } while (FindNextFileW(hf, &ffd));
    FindClose(hf);
  }
  RemoveDirectoryW(dir);
}

/* --- Suite 1: STARVEJIT-3H / DV server_log.txt Discovery ---------------- */

static void test_storage_inputs(const wchar_t *base_tmp)
{
  wchar_t raw[1024] = L"C:/Steam/garbage", out[1024], expected[1024];
  DWORD cb = (DWORD)(wcslen(L"C:/Steam/") * sizeof(wchar_t));
  T_ASSERT(sj_decode_steam_path_w(raw, cb, REG_SZ, out, 1024) &&
           wcscmp(out, L"C:\\Steam") == 0,
           "unterminated SteamPath ends at the returned byte count");
  T_ASSERT(!sj_decode_steam_path_w(raw, cb - 1, REG_SZ, out, 1024) && !out[0],
           "reject partial UTF-16 code unit");
  T_ASSERT(!sj_decode_steam_path_w(raw, cb, REG_BINARY, out, 1024) && !out[0],
           "reject non-string SteamPath");
  wcscpy(raw, L"%TEMP%/Steam/");
  cb = (DWORD)((wcslen(raw) + 1) * sizeof(wchar_t));
  DWORD n = ExpandEnvironmentStringsW(L"%TEMP%\\Steam", expected, 1024);
  T_ASSERT(n && n <= 1024 && sj_decode_steam_path_w(raw, cb, REG_EXPAND_SZ, out, 1024) &&
           !wcscmp(out, expected), "expand REG_EXPAND_SZ before normalizing");
  T_ASSERT(!sj_decode_steam_path_w(raw, cb, REG_EXPAND_SZ, out, 4) && !out[0],
           "small SteamPath destination stays empty");
  T_ASSERT(sj_resolve_storage_root_w(L"APP:Klei/", out, 1024) &&
           wcsstr(out, L"\\Klei"), "resolve Documents storage");
  T_ASSERT(!sj_resolve_storage_root_w(L"APP:Klei/", out, 4) && !out[0],
           "failed Documents formatting leaves no partial path");
  wcscpy(out, L"old");
  T_ASSERT(!sj_resolve_storage_root_w(base_tmp, out, 2) && !out[0],
           "too small storage destination stays empty");
  swprintf(raw, 1024, L"%ls//custom/", base_tmp);
  swprintf(expected, 1024, L"%ls\\custom", base_tmp);
  T_ASSERT(sj_resolve_storage_root_w(raw, out, 1024) && !wcscmp(out, expected),
           "normalize custom storage root");
}

static void test_server_log_discovery(const wchar_t *base_tmp)
{
  /* Anchor around 2027-01-02 in Win32 FILETIME 100ns ticks. */
  const uint64_t ONE_SEC = 10000000ULL;
  const uint64_t proc_start = 134435000000000000ULL;
  wchar_t storage[1024], steam_root[1024], chosen[2048];
  wchar_t stale_local[2048], fresh_cloud[2048], fresh_master[2048];
  wchar_t slash_cloud[2048], wild_cloud[2048], steam_remote[2048];
  const wchar_t *steam_roots[1];
  int n;

  swprintf(storage, 1024, L"%ls\\Klei", base_tmp);
  swprintf(steam_root, 1024, L"%ls\\Steam", base_tmp);
  steam_roots[0] = steam_root;

  /* 1a. Steam root extraction from -ugc_directory and module paths. */
  {
    wchar_t sr[512];
    T_ASSERT(sj_extract_steam_root_from_path_w(
               L"D:/Steam/steamapps/workshop", sr, 512) == 1,
             "extract steam root from forward-slash -ugc_directory");
    T_ASSERT(_wcsicmp(sr, L"D:\\Steam") == 0, "normalized D:\\Steam root");
    T_ASSERT(sj_extract_steam_root_from_path_w(
               L"F:\\SteamLibrary\\steamapps\\common\\Don't Starve Together\\bin64\\dbghelp.dll",
               sr, 512) == 1,
             "extract steam root from bin64\\dbghelp.dll");
    T_ASSERT(_wcsicmp(sr, L"F:\\SteamLibrary") == 0, "normalized F:\\SteamLibrary root");
  }

  {
    wchar_t too_long[514], expected[2048];
    wchar_t *args[] = {L"dst.exe", L"-cluster", L"-shard"};
    wmemset(too_long, L'x', 513);
    too_long[513] = 0;
    const wchar_t *invalid[][3] = {
      {L"Custom", L"Cluster_1", sj_report_arg(3, args, L"-shard", L"Master")},
      {L"Custom", sj_report_arg(3, args, L"-cluster", L"Cluster_1"), L"Master"},
      {L"Custom", L"../elsewhere", L"Master"}, {L"Custom", L"", L"Master"},
      {L"Custom", L"Cluster_1", L"bad:name"}, {L"..", L"Cluster_1", L"Master"},
      {too_long, L"Cluster_1", L"Master"}, {L"Custom", too_long, L"Master"},
      {L"Custom", L"Cluster_1", too_long}
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
      wcscpy(chosen, L"old");
      n = sj_select_win64_server_log_w(storage, NULL, NULL, 0,
              invalid[i][0], invalid[i][1], invalid[i][2], NULL, NULL,
              proc_start, chosen, 2048);
      T_ASSERT(!n && !chosen[0], "invalid explicit path cannot select a default log");
    }
    wcscpy(chosen, L"old");
    n = sj_select_win64_server_log_w(storage, NULL, NULL, 0,
            L"Custom", NULL, NULL, NULL, NULL, proc_start, chosen, 8);
    T_ASSERT(!n && !chosen[0], "small server log buffer stays empty");

    swprintf(expected, 2048, L"%ls\\Custom\\Test\\123\\Cluster_1\\Master\\server_log.txt", storage);
    n = sj_select_win64_server_log_w(storage, NULL, NULL, 0,
            L"Custom//Test/", NULL, NULL, L"123", NULL, proc_start, chosen, 2048);
    T_ASSERT(n > 0 && !wcscmp(chosen, expected),
             "custom conf and owner with omitted cluster and shard");
  }

  /* 1b. Stale local Caves\server_log.txt vs fresh CloudSaves Caves\server_log.txt
   *     (exact STARVEJIT-3H / STARVEJIT-DV reproduction). */
  swprintf(stale_local, 2048,
           L"%ls\\DoNotStarveTogether\\851381288\\Cluster_1\\Caves\\server_log.txt",
           storage);
  swprintf(fresh_cloud, 2048,
           L"%ls\\DoNotStarveTogether\\851381288\\CloudSaves\\Cluster_1\\Caves\\server_log.txt",
           storage);
  swprintf(fresh_master, 2048,
           L"%ls\\DoNotStarveTogether\\851381288\\CloudSaves\\Cluster_1\\Master\\server_log.txt",
           storage);

  T_ASSERT(write_file_with_mtime_w(stale_local, "stale local\n",
                                   proc_start - 3600ULL * ONE_SEC),
           "create stale local Caves server_log.txt");
  T_ASSERT(write_file_with_mtime_w(fresh_cloud, "active cloud caves\n",
                                   proc_start + 1ULL * ONE_SEC),
           "create fresh CloudSaves Caves server_log.txt");
  T_ASSERT(write_file_with_mtime_w(fresh_master, "active cloud master\n",
                                   proc_start + 3ULL * ONE_SEC),
           "create fresh CloudSaves Master server_log.txt");

  n = sj_select_win64_server_log_w(storage, NULL, NULL, 0,
                                   L"DoNotStarveTogether", L"Cluster_1", L"Caves",
                                   L"851381288", L"851381288",
                                   proc_start, chosen, 2048);
  T_ASSERT(n > 0 && _wcsicmp(chosen, fresh_cloud) == 0,
           "fresh CloudSaves Caves log selected over stale local log (and never picks Master)");

  /* 1c. Coarse-filesystem timestamp tolerance: CloudSaves written at proc_start - 5s
   *     (>= proc_start - 5s) still beats stale local file at proc_start - 3600s. */
  T_ASSERT(write_file_with_mtime_w(fresh_cloud, "coarse fs cloud\n",
                                   proc_start - 5ULL * ONE_SEC),
           "update CloudSaves mtime to proc_start - 5s");
  n = sj_select_win64_server_log_w(storage, NULL, NULL, 0,
                                   L"DoNotStarveTogether", L"Cluster_1", L"Caves",
                                   L"851381288", L"851381288",
                                   proc_start, chosen, 2048);
  T_ASSERT(n > 0 && _wcsicmp(chosen, fresh_cloud) == 0,
           "coarse-FS (proc_start - 5s) CloudSaves log selected over stale local");

  /* 1d. Reverse switch: user switches back to local save (local is fresh, CloudSaves stale). */
  T_ASSERT(write_file_with_mtime_w(fresh_cloud, "old cloud\n",
                                   proc_start - 7200ULL * ONE_SEC),
           "age CloudSaves log to stale");
  T_ASSERT(write_file_with_mtime_w(stale_local, "now fresh local\n",
                                   proc_start + 2ULL * ONE_SEC),
           "refresh local Caves log");
  n = sj_select_win64_server_log_w(storage, NULL, NULL, 0,
                                   L"DoNotStarveTogether", L"Cluster_1", L"Caves",
                                   L"851381288", L"851381288",
                                   proc_start, chosen, 2048);
  T_ASSERT(n > 0 && _wcsicmp(chosen, stale_local) == 0,
           "fresh local log selected when CloudSaves copy is stale");

  {
    wchar_t expected[2048];
    swprintf(expected, 2048, L"%ls\\DoNotStarveTogether\\Cluster_1\\Caves\\server_log.txt", storage);
    n = sj_select_win64_server_log_w(storage, NULL, NULL, 0,
            L"DoNotStarveTogether", L"Cluster_1", L"Caves", NULL, NULL,
            proc_start + 8 * ONE_SEC, chosen, 2048);
    T_ASSERT(n > 0 && !wcscmp(chosen, expected),
             "stale files from other users cannot redirect the watcher");
  }

  /* 1e. Forward-slash "-cluster CloudSaves/2DD61F1C571E36B1" must normalize slashes
   *     and must NOT double CloudSaves\CloudSaves\. */
  swprintf(slash_cloud, 2048,
           L"%ls\\DoNotStarveTogether\\851381288\\CloudSaves\\2DD61F1C571E36B1\\Master\\server_log.txt",
           storage);
  T_ASSERT(write_file_with_mtime_w(slash_cloud, "cloud slot hex\n",
                                   proc_start + 1ULL * ONE_SEC),
           "create CloudSaves/2DD61F1C571E36B1 log");
  n = sj_select_win64_server_log_w(storage, NULL, NULL, 0,
                                   L"DoNotStarveTogether",
                                   L"CloudSaves/2DD61F1C571E36B1", L"Master",
                                   NULL, L"851381288",
                                   proc_start, chosen, 2048);
  T_ASSERT(n > 0 && _wcsicmp(chosen, slash_cloud) == 0 &&
           wcsstr(chosen, L"CloudSaves\\CloudSaves") == NULL,
           "forward-slash CloudSaves/<id> cluster resolved cleanly without doubling");

  /* 1f. Wildcard user-id scan when -ownerdir / -clouddir are omitted on CLI. */
  {
    wchar_t stale_root_local[2048];
    swprintf(stale_root_local, 2048,
             L"%ls\\DoNotStarveTogether\\Cluster_2\\Master\\server_log.txt", storage);
    swprintf(wild_cloud, 2048,
             L"%ls\\DoNotStarveTogether\\77665544\\CloudSaves\\Cluster_2\\Master\\server_log.txt",
             storage);
    T_ASSERT(write_file_with_mtime_w(stale_root_local, "stale root local\n",
                                     proc_start - 86400ULL * ONE_SEC),
             "create stale root Cluster_2 log");
    T_ASSERT(write_file_with_mtime_w(wild_cloud, "wildcard user cloud\n",
                                     proc_start + 2ULL * ONE_SEC),
             "create wildcard user CloudSaves Cluster_2 log");
    n = sj_select_win64_server_log_w(storage, NULL, NULL, 0,
                                     L"DoNotStarveTogether", L"Cluster_2", L"Master",
                                     NULL, NULL, proc_start, chosen, 2048);
    T_ASSERT(n > 0 && _wcsicmp(chosen, wild_cloud) == 0,
             "wildcard <storage>\\<conf>\\*\\CloudSaves\\... discovered without -clouddir");
  }

  /* 1g. Steam userdata\*\322330\remote\CloudSaves\... discovery over stale local log. */
  {
    wchar_t stale_c3[2048];
    swprintf(stale_c3, 2048,
             L"%ls\\DoNotStarveTogether\\Cluster_3\\Master\\server_log.txt", storage);
    swprintf(steam_remote, 2048,
             L"%ls\\userdata\\12345678\\322330\\remote\\CloudSaves\\Cluster_3\\Master\\server_log.txt",
             steam_root);
    T_ASSERT(write_file_with_mtime_w(stale_c3, "stale c3 local\n",
                                     proc_start - 5000ULL * ONE_SEC),
             "create stale Cluster_3 local log");
    T_ASSERT(write_file_with_mtime_w(steam_remote, "steam remote c3\n",
                                     proc_start + 4ULL * ONE_SEC),
             "create fresh Steam userdata 322330 remote log");
    n = sj_select_win64_server_log_w(storage, NULL, steam_roots, 1,
                                     L"DoNotStarveTogether", L"Cluster_3", L"Master",
                                     NULL, NULL, proc_start, chosen, 2048);
    T_ASSERT(n > 0 && _wcsicmp(chosen, steam_remote) == 0,
             "fresh Steam userdata\\*\\322330\\remote\\... log selected over stale local");
  }

  /* 1h. Non-existent cluster falls back to primary default server_log.txt path. */
  {
    wchar_t expected_def[2048];
    swprintf(expected_def, 2048,
             L"%ls\\DoNotStarveTogether\\851381288\\Cluster_99\\Caves\\server_log.txt",
             storage);
    n = sj_select_win64_server_log_w(storage, NULL, steam_roots, 1,
                                     L"DoNotStarveTogether", L"Cluster_99", L"Caves",
                                     L"851381288", L"851381288",
                                     proc_start, chosen, 2048);
    T_ASSERT(n > 0 && _wcsicmp(chosen, expected_def) == 0,
             "fallback to primary default server_log.txt when no file exists yet");
  }
}

/* --- Suite 2: STARVEJIT-2R & DV Win64 VEH Priority & Fault Capture ------ */

static volatile LONG g_veh_order_seq = 0;
static volatile LONG g_tail_veh_seq = 0;
static volatile LONG g_sj_veh_observed_before_tail = 0;

static LONG CALLBACK mock_tail_veh(EXCEPTION_POINTERS *ep)
{
  if (ep && ep->ExceptionRecord &&
      ep->ExceptionRecord->ExceptionCode == STATUS_INVALID_CRUNTIME_PARAMETER) {
    g_tail_veh_seq = InterlockedIncrement(&g_veh_order_seq);
    if (g_sj_telem && g_sj_telem->crash_recorded &&
        g_sj_telem->crash_signal == STATUS_INVALID_CRUNTIME_PARAMETER) {
      g_sj_veh_observed_before_tail = 1;
    }
  }
  return EXCEPTION_CONTINUE_SEARCH;
}

#define TEST_SEH_CAUGHT_417 0x4170CA

extern int sj_test_seh_catch_417(int (*fn)(void *), void *arg);

int sj_test_seh_417_handler(EXCEPTION_RECORD *rec, void *establisher_frame,
                            CONTEXT *ctx, void *dispatch_raw)
{
  typedef struct TestDispCtx {
    ULONG64 ControlPc;
    ULONG64 ImageBase;
    PRUNTIME_FUNCTION FunctionEntry;
    ULONG64 EstablisherFrame;
    ULONG64 TargetIp;
    PCONTEXT ContextRecord;
    void (*LanguageHandler)(void);
    PVOID HandlerData;
    PUNWIND_HISTORY_TABLE HistoryTable;
    ULONG ScopeIndex;
    ULONG Fill0;
  } TestDispCtx;
  (void)ctx;
  if (!(rec->ExceptionFlags & 6u) &&
      rec->ExceptionCode == STATUS_INVALID_CRUNTIME_PARAMETER &&
      dispatch_raw != NULL) {
    TestDispCtx *disp = (TestDispCtx *)dispatch_raw;
    void *landing_ip = *(void **)((char *)establisher_frame + 32);
    RtlUnwindEx(establisher_frame, landing_ip, rec,
                (PVOID)(intptr_t)TEST_SEH_CAUGHT_417,
                disp->ContextRecord, disp->HistoryTable);
  }
  return 1; /* ExceptionContinueSearch */
}

__asm__(
  ".text\n"
  ".p2align 4\n"
  ".globl sj_test_seh_catch_417\n"
  ".seh_proc sj_test_seh_catch_417\n"
  "sj_test_seh_catch_417:\n\t"
  ".seh_handler sj_test_seh_417_handler, @except, @unwind\n\t"
  "pushq %rbp\n\t.seh_pushreg %rbp\n\t"
  "pushq %rbx\n\t.seh_pushreg %rbx\n\t"
  "subq $40, %rsp\n\t"
  ".seh_stackalloc 40\n\t"
  ".seh_endprologue\n\t"
  "leaq 1f(%rip), %rax\n\t"
  "movq %rax, 32(%rsp)\n\t"
  "movq %rcx, %rax\n\t"
  "movq %rdx, %rcx\n\t"
  "callq *%rax\n\t"
  "nop\n"
  "1:\n\t"
  "nop\n\t"
  "addq $40, %rsp\n\t"
  "popq %rbx\n\t"
  "popq %rbp\n\t"
  "retq\n\t"
  ".seh_endproc\n"
);

static int raise_live_417_body(void *arg)
{
  (void)arg;
  RaiseException(STATUS_INVALID_CRUNTIME_PARAMETER, 0, 0, NULL);
  return 0;
}

static LONG invoke_synth_veh(DWORD code, DWORD64 rip, DWORD64 rax,
                             ULONG_PTR access_type, ULONG_PTR fault_addr,
                             DWORD nparams)
{
  CONTEXT ctx;
  EXCEPTION_RECORD er;
  EXCEPTION_POINTERS ep;
  memset(&ctx, 0, sizeof(ctx));
  RtlCaptureContext(&ctx);
  ctx.Rip = rip;
  ctx.Rax = rax;
  memset(&er, 0, sizeof(er));
  er.ExceptionCode = code;
  er.ExceptionAddress = (PVOID)(uintptr_t)rip;
  er.NumberParameters = nparams;
  er.ExceptionInformation[0] = access_type;
  er.ExceptionInformation[1] = fault_addr;
  ep.ExceptionRecord = &er;
  ep.ContextRecord = &ctx;
  return sj_observe_exception(&ep);
}

static void test_veh_capture_and_priority(void)
{
  SJSharedTelemetry *telem = (SJSharedTelemetry *)VirtualAlloc(
      NULL, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
  T_ASSERT(telem != NULL, "allocate SJSharedTelemetry page");
  if (!telem) return;

  memset(telem, 0, 4096);
  telem->magic = SJ_TELEMETRY_MAGIC;
  telem->version = SJ_TELEMETRY_VERSION;
  telem->pid = (uint32_t)GetCurrentProcessId();
  g_sj_telem = telem;

  /* 2a. Non-crash first-chance exceptions (C++, LuaJIT SEH, OutputDebugString)
   *     must be ignored and return EXCEPTION_CONTINUE_SEARCH. */
  sj_win_crash_reset_for_test();
  T_ASSERT(invoke_synth_veh(0xE06D7363u, 0x14001000ULL, 1, 0, 0, 0) == EXCEPTION_CONTINUE_SEARCH,
           "MSVC C++ exception returns EXCEPTION_CONTINUE_SEARCH");
  T_ASSERT(invoke_synth_veh(0xE24C4A02u, 0x14001004ULL, 2, 0, 0, 0) == EXCEPTION_CONTINUE_SEARCH,
           "LuaJIT SEH unwind returns EXCEPTION_CONTINUE_SEARCH");
  T_ASSERT(invoke_synth_veh(0x40010006u, 0x14001008ULL, 3, 0, 0, 0) == EXCEPTION_CONTINUE_SEARCH,
           "OutputDebugString returns EXCEPTION_CONTINUE_SEARCH");
  T_ASSERT(telem->crash_recorded == 0, "benign non-hardware exceptions never set crash_recorded");

  /* 2b. 0x80000003 (EXCEPTION_BREAKPOINT) recorded, then immediately overwritten
   *     by a real 0xC0000005 (EXCEPTION_ACCESS_VIOLATION). */
  sj_win_crash_reset_for_test();
  memset(telem, 0, 4096);
  telem->num_ranges = 1;
  telem->ranges[0].base = 0x14002000ULL;
  telem->ranges[0].size = 0x4000;
  telem->ranges[0].kind = SJ_RANGE_TRACE_MCODE;
  wchar_t event_name[64];
  sj_format_event_name(event_name, L"Local\\StarveJITCrashReq_", GetCurrentProcessId());
  HANDLE req = CreateEventW(NULL, TRUE, FALSE, event_name);
  sj_format_event_name(event_name, L"Local\\StarveJITCrashAck_", GetCurrentProcessId());
  HANDLE ack = CreateEventW(NULL, TRUE, TRUE, event_name);
  T_ASSERT(req && ack, "create live dump request and pre-signaled acknowledgement");
  T_ASSERT(invoke_synth_veh(EXCEPTION_BREAKPOINT, 0x14002222ULL, 0xaaaaULL, 0, 0, 0) ==
           EXCEPTION_CONTINUE_SEARCH,
           "0x80000003 returns EXCEPTION_CONTINUE_SEARCH");
  T_ASSERT(telem->crash_recorded == 1 && telem->crash_signal == EXCEPTION_BREAKPOINT &&
           telem->crash_rip == 0x14002222ULL,
           "0x80000003 recorded into SJSharedTelemetry");
  T_ASSERT(WaitForSingleObject(req, 0) == WAIT_TIMEOUT,
           "JIT breakpoint leaves the live dump request available");

  T_ASSERT(invoke_synth_veh(EXCEPTION_ACCESS_VIOLATION, 0x14005555ULL, 0xbbbbULL,
                            1, 0xdeadbeefULL, 2) == EXCEPTION_CONTINUE_SEARCH,
           "subsequent 0xc0000005 returns EXCEPTION_CONTINUE_SEARCH");
  T_ASSERT(telem->crash_signal == EXCEPTION_ACCESS_VIOLATION &&
           telem->crash_rip == 0x14005555ULL &&
           telem->crash_fault_addr == 0xdeadbeefULL &&
           telem->crash_si_code == 1 &&
           telem->crash_regs[0] == 0xbbbbULL,
           "real 0xc0000005 immediately overwrites earlier benign 0x80000003");
  T_ASSERT(WaitForSingleObject(req, 0) == WAIT_OBJECT_0,
           "subsequent real JIT AV signals the live dump request");
  if (req) CloseHandle(req);
  if (ack) CloseHandle(ack);

  /* Once dispatched, the dump belongs to the primary JIT fault. */
  (void)invoke_synth_veh(STATUS_INVALID_CRUNTIME_PARAMETER, 0x14004170ULL, 0, 0, 0, 0);
  T_ASSERT(telem->crash_signal == EXCEPTION_ACCESS_VIOLATION,
           "do not reassign an already requested JIT dump to an abort");

  /* Repeat without a listener: a missing request event must not lock the
   * telemetry slot, but the normal first-fault rules still apply. */
  sj_win_crash_reset_for_test();
  (void)invoke_synth_veh(EXCEPTION_BREAKPOINT, 0x14002222ULL, 0, 0, 0, 0);
  (void)invoke_synth_veh(EXCEPTION_ACCESS_VIOLATION, 0x14005555ULL, 0, 1, 0xdeadbeefULL, 2);
  T_ASSERT(telem->crash_signal == EXCEPTION_ACCESS_VIOLATION,
           "real AV replaces a JIT breakpoint even without a listener");

  /* 2c. Secondary 0x80000003 (e.g. crash-teardown DebugBreak) and nested SEH
   *     0xc0000005 (<5s) must NOT overwrite the recorded primary 0xc0000005! */
  T_ASSERT(invoke_synth_veh(EXCEPTION_BREAKPOINT, 0x14009999ULL, 0xccccULL, 0, 0, 0) ==
           EXCEPTION_CONTINUE_SEARCH,
           "teardown 0x80000003 returns EXCEPTION_CONTINUE_SEARCH");
  T_ASSERT(telem->crash_signal == EXCEPTION_ACCESS_VIOLATION &&
           telem->crash_rip == 0x14005555ULL,
           "teardown 0x80000003 cannot clobber primary 0xc0000005");

  T_ASSERT(invoke_synth_veh(EXCEPTION_ACCESS_VIOLATION, 0x14008888ULL, 0xddddULL,
                            0, 0x1111ULL, 2) == EXCEPTION_CONTINUE_SEARCH,
           "nested 0xc0000005 returns EXCEPTION_CONTINUE_SEARCH");
  T_ASSERT(telem->crash_signal == EXCEPTION_ACCESS_VIOLATION &&
           telem->crash_rip == 0x14005555ULL &&
           telem->crash_fault_addr == 0xdeadbeefULL,
           "nested SEH-unwind 0xc0000005 cannot clobber primary 0xc0000005");

  (void)invoke_synth_veh(STATUS_INVALID_CRUNTIME_PARAMETER, 0x14004170ULL, 0, 0, 0, 0);
  T_ASSERT(telem->crash_signal == STATUS_INVALID_CRUNTIME_PARAMETER,
           "missing dump event leaves the telemetry slot available for a terminal abort");

  /* 2d. Earlier benign 0x80000003 is overwritten by a subsequent fatal Klei
   *     ASSERT 0x80000003, AND overwritten by 0xc0000417! */
  sj_win_crash_reset_for_test();
  memset(telem, 0, 4096);
  (void)invoke_synth_veh(EXCEPTION_BREAKPOINT, 0x14001111ULL, 0x11ULL, 0, 0, 0);
  (void)invoke_synth_veh(EXCEPTION_BREAKPOINT, 0x14003333ULL, 0x33ULL, 0, 0, 0);
  T_ASSERT(telem->crash_signal == EXCEPTION_BREAKPOINT &&
           telem->crash_rip == 0x14003333ULL &&
           telem->crash_regs[0] == 0x33ULL,
           "later fatal Klei ASSERT 0x80000003 replaces earlier benign 0x80000003");

  (void)invoke_synth_veh(STATUS_INVALID_CRUNTIME_PARAMETER, 0x14004170ULL, 0x417ULL, 0, 0, 0);
  T_ASSERT(telem->crash_signal == STATUS_INVALID_CRUNTIME_PARAMETER &&
           telem->crash_rip == 0x14004170ULL &&
           telem->crash_regs[0] == 0x417ULL,
           "0xc0000417 (STATUS_INVALID_CRUNTIME_PARAMETER) overwrites earlier 0x80000003");

  /* 2e. Live Win64 VEH chain ordering: AddVectoredExceptionHandler(1, sj_observe_exception)
   *     runs BEFORE a First=0 VEH (crashhandler64.dll) and never swallows SEH! */
  sj_win_crash_reset_for_test();
  memset(telem, 0, 4096);
  g_veh_order_seq = 0;
  g_tail_veh_seq = 0;
  g_sj_veh_observed_before_tail = 0;
  {
    PVOID h_tail = AddVectoredExceptionHandler(0, mock_tail_veh);
    PVOID h_first = AddVectoredExceptionHandler(1, sj_observe_exception);
    int seh_rc = sj_test_seh_catch_417(raise_live_417_body, NULL);
    if (h_first) RemoveVectoredExceptionHandler(h_first);
    if (h_tail) RemoveVectoredExceptionHandler(h_tail);

    T_ASSERT(seh_rc == TEST_SEH_CAUGHT_417,
             "First=1 sj_observe_exception never swallows frame-based Win64 SEH");
    T_ASSERT(g_tail_veh_seq == 1 && g_sj_veh_observed_before_tail == 1,
             "First=1 sj_observe_exception executes BEFORE First=0 VEH handlers");
    T_ASSERT(telem->crash_recorded == 1 &&
             telem->crash_signal == STATUS_INVALID_CRUNTIME_PARAMETER &&
             telem->crash_bt_len >= 1,
             "live RaiseException(0xc0000417) captured with valid RIP and backtrace");
  }

  g_sj_telem = NULL;
  VirtualFree(telem, 0, MEM_RELEASE);
}

/* --- Suite 3: STARVEJIT-1PP / S2 / QQ Dedicated Server Steam Teardown --- */

static int32_t g_mock_steam_pipe = 0;
static int g_mock_shutdown_calls = 0;
static HMODULE g_child_h_crash = NULL;
static HMODULE g_child_h_steam = NULL;

static int32_t __cdecl mock_steam_get_pipe(void)
{
  return g_mock_steam_pipe;
}

static void __cdecl mock_steam_shutdown(void)
{
  g_mock_shutdown_calls++;
  g_mock_steam_pipe = 0;
  /* Simulate SteamGameServer_Shutdown() calling FreeLibrary() on
   * steamclient64.dll and crashhandler64.dll while wait threads are alive. */
  if (g_child_h_steam) FreeLibrary(g_child_h_steam);
  if (g_child_h_crash) FreeLibrary(g_child_h_crash);
}

static void test_steam_teardown_guards_inproc(void)
{
  SJSharedTelemetry *telem = (SJSharedTelemetry *)VirtualAlloc(
      NULL, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
  lua_State *L_boot, *L_sim;
  unsigned pinned_mask = 0;

  T_ASSERT(telem != NULL, "allocate telemetry page for teardown test");
  if (!telem) return;
  memset(telem, 0, 4096);
  sj_win64_reset_vm_tracking_for_test();
  g_sj_last_fault_tick = 0;

  /* 3a. Startup Reset() closes L_boot, then L_sim stays open when DisplayError()
   *     calls exit(6) (STARVEJIT-1PP / S2 / QQ). Shutdown MUST be bypassed! */
  L_boot = luaL_newstate();
  T_ASSERT(L_boot != NULL, "create L_boot");
  sj_win64_on_vm_open(L_boot, telem, &g_sj_last_fault_tick);
  sj_win64_on_vm_close(L_boot);
  lua_close(L_boot);

  L_sim = luaL_newstate();
  T_ASSERT(L_sim != NULL, "create L_sim");
  sj_win64_on_vm_open(L_sim, telem, &g_sj_last_fault_tick);

  g_mock_steam_pipe = 1;
  g_mock_shutdown_calls = 0;
  sj_finish_steam_server_with(mock_steam_get_pipe, mock_steam_shutdown, &pinned_mask);
  T_ASSERT(g_mock_shutdown_calls == 0 && g_mock_steam_pipe == 1,
           "unclosed L_sim (DisplayError exit(6)) bypasses SteamGameServer_Shutdown");

  /* Cleanly closing L_sim re-enables normal SteamGameServer_Shutdown at exit. */
  sj_win64_on_vm_close(L_sim);
  lua_close(L_sim);
  sj_finish_steam_server_with(mock_steam_get_pipe, mock_steam_shutdown, &pinned_mask);
  T_ASSERT(g_mock_shutdown_calls == 1 && g_mock_steam_pipe == 0,
           "cleanly closed L_sim runs SteamGameServer_Shutdown normally");

  /* More concurrent states than the old 32-slot table could remember. */
  lua_State *states[33];
  for (size_t i = 0; i < 33; ++i) {
    states[i] = luaL_newstate();
    T_ASSERT(states[i] != NULL, "open concurrent state");
    sj_win64_on_vm_open(states[i], telem, &g_sj_last_fault_tick);
  }
  for (size_t i = 0; i < 33; ++i) {
    if (!states[i]) continue;
    if (i == 32)
      T_ASSERT(sj_win64_should_bypass_steam_shutdown(), "last VM still open");
    sj_win64_on_vm_close(states[i]);
    lua_close(states[i]);
  }
  T_ASSERT(!sj_win64_should_bypass_steam_shutdown(), "all 33 VMs closed");

  /* 3b. Unprotected Lua panic bypasses SteamGameServer_Shutdown even if VMs closed. */
  sj_win64_reset_vm_tracking_for_test();
  sj_win64_on_vm_panic();
  g_mock_steam_pipe = 1;
  g_mock_shutdown_calls = 0;
  sj_finish_steam_server_with(mock_steam_get_pipe, mock_steam_shutdown, &pinned_mask);
  T_ASSERT(g_mock_shutdown_calls == 0 && g_mock_steam_pipe == 1,
           "Lua panic state bypasses SteamGameServer_Shutdown");

  /* 3c. Active (<5s) VEH hardware fault bypasses SteamGameServer_Shutdown, whereas
   *     an old (>5s) recovered first-chance probe does NOT block clean shutdown. */
  sj_win64_reset_vm_tracking_for_test();
  L_boot = luaL_newstate();
  sj_win64_on_vm_open(L_boot, telem, &g_sj_last_fault_tick);
  sj_win64_on_vm_close(L_boot);
  lua_close(L_boot);

  sj_win_crash_reset_for_test();
  g_sj_telem = telem;
  (void)invoke_synth_veh(EXCEPTION_BREAKPOINT, 0x14001111ULL, 0, 0, 0, 0);
  g_mock_steam_pipe = 1;
  g_mock_shutdown_calls = 0;
  sj_finish_steam_server_with(mock_steam_get_pipe, mock_steam_shutdown, &pinned_mask);
  T_ASSERT(g_mock_shutdown_calls == 1 && g_mock_steam_pipe == 0,
           "handled breakpoint allows immediate clean shutdown");

  (void)invoke_synth_veh(EXCEPTION_ACCESS_VIOLATION, 0x14005555ULL, 0, 1, 0, 2);
  g_mock_steam_pipe = 1;
  g_mock_shutdown_calls = 0;
  sj_finish_steam_server_with(mock_steam_get_pipe, mock_steam_shutdown, &pinned_mask);
  T_ASSERT(g_mock_shutdown_calls == 0 && g_mock_steam_pipe == 1,
           "recent AV after breakpoint bypasses SteamGameServer_Shutdown");

  g_sj_last_fault_tick = GetTickCount64() - 5000ULL;
  sj_finish_steam_server_with(mock_steam_get_pipe, mock_steam_shutdown, &pinned_mask);
  T_ASSERT(g_mock_shutdown_calls == 1 && g_mock_steam_pipe == 0,
           "recovered AV allows clean shutdown at 5s");

  const DWORD aborts[] = {STATUS_INVALID_CRUNTIME_PARAMETER,
                          STATUS_STACK_BUFFER_OVERRUN, STATUS_HEAP_CORRUPTION};
  for (size_t i = 0; i < sizeof(aborts) / sizeof(aborts[0]); ++i) {
    sj_win_crash_reset_for_test();
    (void)invoke_synth_veh(EXCEPTION_BREAKPOINT, 0x14001111ULL, 0, 0, 0, 0);
    (void)invoke_synth_veh(aborts[i], 0x14004170ULL, 0, 0, 0, 0);
    T_ASSERT(telem->crash_signal == aborts[i] && sj_win64_should_bypass_steam_shutdown(),
             "terminal CRT, GS or heap abort after breakpoint bypasses shutdown");
  }

  g_sj_telem = NULL;
  sj_win_crash_reset_for_test();
  sj_win64_reset_vm_tracking_for_test();
  VirtualFree(telem, 0, MEM_RELEASE);
}

static int write_minimal_pe64_dll_w(const wchar_t *dll_path, uint64_t pref_base)
{
  /* Self-contained 1536-byte position-independent x86-64 PE64 DLL with a valid
   * .text section (DllMain at +0x1000, worker stub at +0x1010 returning
   * 0x0534a199) and a valid 8-byte empty .reloc block at +0x2000 so Windows 11
   * ASLR and Wine can map/relocate multiple instances at any base address. */
  uint8_t img[1536];
  IMAGE_DOS_HEADER *dos;
  IMAGE_NT_HEADERS64 *nt;
  IMAGE_SECTION_HEADER *sec;
  uint32_t *reloc_blk;
  HANDLE hf;
  DWORD wr = 0;

  memset(img, 0, sizeof(img));
  dos = (IMAGE_DOS_HEADER *)img;
  dos->e_magic = IMAGE_DOS_SIGNATURE;
  dos->e_lfanew = 0x80;

  nt = (IMAGE_NT_HEADERS64 *)(img + 0x80);
  nt->Signature = IMAGE_NT_SIGNATURE;
  nt->FileHeader.Machine = IMAGE_FILE_MACHINE_AMD64;
  nt->FileHeader.NumberOfSections = 2;
  nt->FileHeader.TimeDateStamp = 0x67760001u;
  nt->FileHeader.SizeOfOptionalHeader = sizeof(IMAGE_OPTIONAL_HEADER64);
  nt->FileHeader.Characteristics = IMAGE_FILE_EXECUTABLE_IMAGE |
                                   IMAGE_FILE_LARGE_ADDRESS_AWARE |
                                   IMAGE_FILE_DLL;

  nt->OptionalHeader.Magic = IMAGE_NT_OPTIONAL_HDR64_MAGIC;
  nt->OptionalHeader.MajorLinkerVersion = 14;
  nt->OptionalHeader.SizeOfCode = 0x200;
  nt->OptionalHeader.SizeOfInitializedData = 0x200;
  nt->OptionalHeader.AddressOfEntryPoint = 0x1000;
  nt->OptionalHeader.BaseOfCode = 0x1000;
  nt->OptionalHeader.ImageBase = pref_base;
  nt->OptionalHeader.SectionAlignment = 0x1000;
  nt->OptionalHeader.FileAlignment = 0x200;
  nt->OptionalHeader.MajorOperatingSystemVersion = 6;
  nt->OptionalHeader.MajorSubsystemVersion = 6;
  nt->OptionalHeader.SizeOfImage = 0x3000;
  nt->OptionalHeader.SizeOfHeaders = 0x200;
  nt->OptionalHeader.Subsystem = IMAGE_SUBSYSTEM_WINDOWS_CUI;
  nt->OptionalHeader.DllCharacteristics = IMAGE_DLLCHARACTERISTICS_HIGH_ENTROPY_VA |
                                          IMAGE_DLLCHARACTERISTICS_DYNAMIC_BASE |
                                          IMAGE_DLLCHARACTERISTICS_NX_COMPAT;
  nt->OptionalHeader.SizeOfStackReserve = 0x100000;
  nt->OptionalHeader.SizeOfStackCommit = 0x1000;
  nt->OptionalHeader.SizeOfHeapReserve = 0x100000;
  nt->OptionalHeader.SizeOfHeapCommit = 0x1000;
  nt->OptionalHeader.NumberOfRvaAndSizes = IMAGE_NUMBEROF_DIRECTORY_ENTRIES;
  nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC].VirtualAddress = 0x2000;
  nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC].Size = 8;

  sec = IMAGE_FIRST_SECTION(nt);
  memcpy(sec[0].Name, ".text", 5);
  sec[0].Misc.VirtualSize = 0x20;
  sec[0].VirtualAddress = 0x1000;
  sec[0].SizeOfRawData = 0x200;
  sec[0].PointerToRawData = 0x200;
  sec[0].Characteristics = IMAGE_SCN_CNT_CODE | IMAGE_SCN_MEM_EXECUTE | IMAGE_SCN_MEM_READ;

  memcpy(sec[1].Name, ".reloc", 6);
  sec[1].Misc.VirtualSize = 8;
  sec[1].VirtualAddress = 0x2000;
  sec[1].SizeOfRawData = 0x200;
  sec[1].PointerToRawData = 0x400;
  sec[1].Characteristics = IMAGE_SCN_CNT_INITIALIZED_DATA |
                           IMAGE_SCN_MEM_DISCARDABLE |
                           IMAGE_SCN_MEM_READ;

  /* +0x1000 (file +0x200): DllMain -> mov eax, 1; ret */
  img[0x200] = 0xb8; img[0x201] = 0x01; img[0x202] = 0x00;
  img[0x203] = 0x00; img[0x204] = 0x00; img[0x205] = 0xc3;
  /* +0x1010 (file +0x210): simulated crashhandler64 wait-thread code -> mov eax, 0x0534a199; ret */
  img[0x210] = 0xb8; img[0x211] = 0x99; img[0x212] = 0xa1;
  img[0x213] = 0x34; img[0x214] = 0x05; img[0x215] = 0xc3;

  /* +0x2000 (file +0x400): empty IMAGE_BASE_RELOCATION block for page 0x1000 */
  reloc_blk = (uint32_t *)(img + 0x400);
  reloc_blk[0] = 0x1000u;
  reloc_blk[1] = 8u;

  hf = CreateFileW(dll_path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                   FILE_ATTRIBUTE_NORMAL, NULL);
  if (hf == INVALID_HANDLE_VALUE) return 0;
  if (!WriteFile(hf, img, (DWORD)sizeof(img), &wr, NULL) || wr != sizeof(img)) {
    CloseHandle(hf);
    return 0;
  }
  CloseHandle(hf);
  return 1;
}

static int run_child_pin_test(const wchar_t *dll_dir)
{
  typedef uint32_t (__cdecl *WaitThreadStubFn)(void);
  wchar_t ctrl_dll[2048], crash_dll[2048], steam_dll[2048];
  HMODULE h_ctrl;
  WaitThreadStubFn crash_fn, steam_fn;
  unsigned pinned_mask = 0;

  swprintf(ctrl_dll, 2048, L"%ls\\unpinned_ctrl64.dll", dll_dir);
  swprintf(crash_dll, 2048, L"%ls\\crashhandler64.dll", dll_dir);
  swprintf(steam_dll, 2048, L"%ls\\steamclient64.dll", dll_dir);
  if (!write_minimal_pe64_dll_w(ctrl_dll, 0x250000000ULL) ||
      !write_minimal_pe64_dll_w(crash_dll, 0x251000000ULL) ||
      !write_minimal_pe64_dll_w(steam_dll, 0x252000000ULL))
    return 12;

  /* Control proof: without GET_MODULE_HANDLE_EX_FLAG_PIN, FreeLibrary unmaps the DLL. */
  h_ctrl = LoadLibraryW(ctrl_dll);
  if (!h_ctrl) return 13;
  FreeLibrary(h_ctrl);
  if (GetModuleHandleW(L"unpinned_ctrl64.dll") != NULL)
    return 14;

  /* Load crashhandler64.dll and steamclient64.dll with refcount = 1, then run
   * sj_finish_steam_server_with whose mock_steam_shutdown calls FreeLibrary on both. */
  g_child_h_crash = LoadLibraryW(crash_dll);
  g_child_h_steam = LoadLibraryW(steam_dll);
  if (!g_child_h_crash || !g_child_h_steam)
    return 15;

  sj_win64_reset_vm_tracking_for_test();
  g_mock_steam_pipe = 1;
  g_mock_shutdown_calls = 0;
  sj_finish_steam_server_with(mock_steam_get_pipe, mock_steam_shutdown, &pinned_mask);

  if (g_mock_shutdown_calls != 1 || g_mock_steam_pipe != 0)
    return 16;
  if ((pinned_mask & 0x3u) != 0x3u)
    return 17;
  /* Both modules MUST remain mapped AND executable after FreeLibrary! */
  if (GetModuleHandleW(L"crashhandler64.dll") != g_child_h_crash ||
      GetModuleHandleW(L"steamclient64.dll") != g_child_h_steam)
    return 18;
  crash_fn = (WaitThreadStubFn)(void *)((uintptr_t)g_child_h_crash + 0x1010u);
  steam_fn = (WaitThreadStubFn)(void *)((uintptr_t)g_child_h_steam + 0x1010u);
  if (!sj_win_addr_executable((uintptr_t)crash_fn) ||
      !sj_win_addr_executable((uintptr_t)steam_fn))
    return 19;
  if (crash_fn() != 0x0534a199u || steam_fn() != 0x0534a199u)
    return 20;
  return 0;
}

static void test_live_dll_pinning_subprocess(const wchar_t *base_tmp)
{
  wchar_t self_exe[1024], dll_dir[1024], cmd[3072];
  STARTUPINFOW si = {0};
  PROCESS_INFORMATION pi = {0};
  DWORD exit_code = 99;
  DWORD n = GetModuleFileNameW(NULL, self_exe, 1024);
  T_ASSERT(n > 0 && n < 1024, "resolve self exe path for child pin test");
  if (n == 0 || n >= 1024) return;

  swprintf(dll_dir, 1024, L"%ls\\pin_dlls", base_tmp);
  T_ASSERT(ensure_dir_tree_w(dll_dir), "create pin_dlls temp directory");
  swprintf(cmd, 3072, L"\"%ls\" --child-pin-test \"%ls\"", self_exe, dll_dir);
  si.cb = sizeof(si);
  T_ASSERT(CreateProcessW(self_exe, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi) != 0,
           "spawn --child-pin-test subprocess");
  if (pi.hProcess) {
    WaitForSingleObject(pi.hProcess, 15000);
    GetExitCodeProcess(pi.hProcess, &exit_code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
  }
  T_ASSERT(exit_code == 0,
           "GET_MODULE_HANDLE_EX_FLAG_PIN keeps crashhandler64.dll & steamclient64.dll mapped across FreeLibrary");
  if (exit_code != 0)
    fprintf(stderr, "  child pin test exited with code %lu\n", (unsigned long)exit_code);
}

int main(void)
{
  int wargc = 0;
  wchar_t **wargv = CommandLineToArgvW(GetCommandLineW(), &wargc);
  wchar_t tmp_root[MAX_PATH], base_tmp[1024];
  DWORD tn;

  /* Safety invariant: never allow live Sentry uploads from unit tests. */
  _putenv("STARVEJIT_REPORTS=0");
  touch_unused_reporter_statics();

  if (wargv && wargc >= 3 && wcscmp(wargv[1], L"--child-pin-test") == 0) {
    int rc = run_child_pin_test(wargv[2]);
    LocalFree(wargv);
    return rc;
  }
  if (wargv) LocalFree(wargv);

  tn = GetTempPathW(MAX_PATH, tmp_root);
  if (!tn || tn >= MAX_PATH) {
    fprintf(stderr, "GetTempPathW failed\n");
    return 1;
  }
  swprintf(base_tmp, 1024, L"%lssj_t5_unit_%lu_%lu",
           tmp_root, (unsigned long)GetCurrentProcessId(),
           (unsigned long)GetTickCount());
  if (!ensure_dir_tree_w(base_tmp)) {
    fprintf(stderr, "Failed to create base temp directory\n");
    return 1;
  }
  {
    wchar_t log_override[1152];
    swprintf(log_override, 1152, L"STARVEJIT_DST_LOG=%ls\\sj_unit.log", base_tmp);
    _wputenv(log_override);
  }

  test_storage_inputs(base_tmp);
  test_server_log_discovery(base_tmp);
  test_veh_capture_and_priority();
  test_steam_teardown_guards_inproc();
  test_live_dll_pinning_subprocess(base_tmp);

  remove_tree_w(base_tmp);

  printf("WIN64_DEDI_TEARDOWN_AND_VEH: %d/%d assertions passed (%d failed)\n",
         g_tests_run - g_tests_failed, g_tests_run, g_tests_failed);
  return g_tests_failed ? 1 : 0;
}
#else
#include <stdio.h>
int main(void)
{
  printf("WIN64_DEDI_TEARDOWN_AND_VEH_SKIP_NON_WIN32\n");
  return 0;
}
#endif
