/* Shared by the runtime and the standalone oracle. Each compiled profile
** owns its tables and callbacks. Select once, before allocating per-profile
** state, and only run the selected profile's cleanup. */
typedef void (*SjProfileStop)(void);

#ifdef SJ_DST_VARIANT
SjProfileStop SJ_VARIANT(sj_try_profile)(uintptr_t base, const IMAGE_NT_HEADERS64 *nt)
#else
static SjProfileStop sj_try_profile(uintptr_t base, const IMAGE_NT_HEADERS64 *nt)
#endif
{
  size_t i;
  for (i = 0; i < sizeof(g_profiles) / sizeof(g_profiles[0]); i++) {
    if (nt->FileHeader.TimeDateStamp == g_profiles[i].timestamp &&
        nt->OptionalHeader.SizeOfImage == g_profiles[i].size_of_image &&
        nt->OptionalHeader.AddressOfEntryPoint == g_profiles[i].entry_point) {
#if defined(SJ_DST_ORACLE_BUILD) || !defined(STARVEJIT)
      sj_start_profile(base, &g_profiles[i]);
#else
      if (!sj_start_profile(base, &g_profiles[i])) return NULL;
#endif
      return sj_stop_profile;
    }
  }
  return NULL;
}

#if !defined(SJ_DST_ORACLE_BUILD) && defined(STARVEJIT)
#ifdef SJ_DST_VARIANT
int SJ_VARIANT(sj_has_profile)(const IMAGE_NT_HEADERS64 *nt)
#else
static int sj_has_profile(const IMAGE_NT_HEADERS64 *nt)
#endif
{
  size_t i;
  for (i = 0; i < sizeof(g_profiles) / sizeof(g_profiles[0]); i++) {
    if (nt->FileHeader.TimeDateStamp == g_profiles[i].timestamp &&
        nt->OptionalHeader.SizeOfImage == g_profiles[i].size_of_image &&
        nt->OptionalHeader.AddressOfEntryPoint == g_profiles[i].entry_point) {
      return 1;
    }
  }
  return 0;
}
#endif

#ifndef SJ_DST_VARIANT
#include "dbghelp_proxy.h"

/* --- Lazy-forwarding proxy for real system32\dbghelp.dll ----------------- */

void *g_dbghelp_procs[SJ_DBGHELP_NUM_EXPORTS] = { 0 };
static HMODULE volatile g_real_dbghelp = NULL;
HMODULE sj_dst_win64_module = NULL;

void *sj_resolve_dbghelp(uint32_t idx)
{
  HMODULE mod;
  FARPROC fn;

  if (idx >= SJ_DBGHELP_NUM_EXPORTS)
    return NULL;

  mod = (HMODULE)g_real_dbghelp;
  if (!mod) {
    char sysdir[MAX_PATH];
    char path[MAX_PATH + 32];
    UINT n = GetSystemDirectoryA(sysdir, (UINT)sizeof(sysdir));
    if (n == 0 || n >= sizeof(sysdir) - 16)
      return NULL;
    snprintf(path, sizeof(path), "%s\\dbghelp.dll", sysdir);
    HMODULE loaded = LoadLibraryA(path);
    if (!loaded)
      return NULL;
    if (loaded == sj_dst_win64_module) {
      /* Guard against self-recursion if system32 resolves back to this proxy. */
      FreeLibrary(loaded);
      return NULL;
    }
    HMODULE prev = (HMODULE)InterlockedCompareExchangePointer(
        (PVOID volatile *)&g_real_dbghelp, loaded, NULL);
    if (prev != NULL) {
      FreeLibrary(loaded);
      mod = prev;
    } else {
      mod = loaded;
    }
  }

  fn = GetProcAddress(mod, g_dbghelp_names[idx]);
  if (fn) {
    HMODULE fn_mod = NULL;
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                           GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCSTR)(uintptr_t)fn, &fn_mod) &&
        fn_mod == sj_dst_win64_module) {
      return NULL;
    }
    InterlockedExchangePointer(&g_dbghelp_procs[idx], (PVOID)fn);
  }
  return (void *)fn;
}

#define SJ_DST_BUILD(id) \
  extern SjProfileStop sj_try_profile_##id(uintptr_t, const IMAGE_NT_HEADERS64 *); \
  extern int sj_has_profile_##id(const IMAGE_NT_HEADERS64 *);
#include "../builds/compat.inc"
#undef SJ_DST_BUILD

static const wchar_t *sj_win64_path_leaf_w(const wchar_t *path)
{
  const wchar_t *leaf = path;
  for (; *path; path++)
    if (*path == L'\\' || *path == L'/') leaf = path + 1;
  return leaf;
}

/* No CRT locale or environment locks during process attach. */
static int sj_leaf_is(const wchar_t *path, const wchar_t *lowercase)
{
  const wchar_t *p = sj_win64_path_leaf_w(path);
  while (*p) {
    wchar_t c = *p++;
    if (c >= L'A' && c <= L'Z') c += L'a' - L'A';
    if (c != *lowercase++) return 0;
  }
  return *lowercase == 0;
}

static int sj_dst_disabled(void)
{
  wchar_t v[2];
  DWORD n = GetEnvironmentVariableW(L"STARVEJIT_DST_DISABLE", v, 2);
  return n && (n != 1 || v[0] != L'0');
}

enum { SJ_EP_BYTES = 14 };

static int sj_valid_pe_layout(const IMAGE_NT_HEADERS64 *nt, size_t offset,
                              size_t available)
{
  const IMAGE_OPTIONAL_HEADER64 *opt = &nt->OptionalHeader;
  size_t headers = opt->SizeOfHeaders, image = opt->SizeOfImage;
  size_t table = offset + offsetof(IMAGE_NT_HEADERS64, OptionalHeader) +
                 nt->FileHeader.SizeOfOptionalHeader;
  return nt->Signature == IMAGE_NT_SIGNATURE &&
         nt->FileHeader.Machine == IMAGE_FILE_MACHINE_AMD64 &&
         nt->FileHeader.SizeOfOptionalHeader >= sizeof(*opt) &&
         opt->Magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC &&
         headers <= available && headers <= image && table <= headers &&
         nt->FileHeader.NumberOfSections != 0 &&
         nt->FileHeader.NumberOfSections <= (headers - table) / sizeof(IMAGE_SECTION_HEADER) &&
         opt->AddressOfEntryPoint >= headers &&
         opt->AddressOfEntryPoint <= image &&
         image - opt->AddressOfEntryPoint >= SJ_EP_BYTES;
}

/* Check the mapped header region before following either offset. A malformed
   SizeOfHeaders must never extend our reads beyond the actual mapping. */
static const IMAGE_NT_HEADERS64 *sj_host_headers(uintptr_t base)
{
  MEMORY_BASIC_INFORMATION region;
  const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)base;
  const IMAGE_NT_HEADERS64 *nt;
  const IMAGE_SECTION_HEADER *secs;
  DWORD ep, image;
  unsigned i;
  int executable = 0;
  if (!base || !VirtualQuery(dos, &region, sizeof(region)) ||
      region.AllocationBase != (void *)base || region.State != MEM_COMMIT ||
      region.Type != MEM_IMAGE || (region.Protect & (PAGE_GUARD | PAGE_NOACCESS)) ||
      region.RegionSize < sizeof(*dos) ||
      dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < (LONG)sizeof(*dos) ||
      (size_t)dos->e_lfanew > region.RegionSize ||
      region.RegionSize - (size_t)dos->e_lfanew < sizeof(*nt))
    return NULL;
  nt = (const IMAGE_NT_HEADERS64 *)(base + (size_t)dos->e_lfanew);
  if (!sj_valid_pe_layout(nt, (size_t)dos->e_lfanew, region.RegionSize))
    return NULL;
  ep = nt->OptionalHeader.AddressOfEntryPoint;
  image = nt->OptionalHeader.SizeOfImage;
  if (image > UINTPTR_MAX - base) return NULL;
  secs = IMAGE_FIRST_SECTION(nt);
  for (i = 0; i < nt->FileHeader.NumberOfSections; i++) {
    DWORD va = secs[i].VirtualAddress;
    DWORD span = secs[i].Misc.VirtualSize;
    if (span < secs[i].SizeOfRawData) span = secs[i].SizeOfRawData;
    if (va > image || span > image - va) return NULL;
    if ((secs[i].Characteristics & IMAGE_SCN_MEM_EXECUTE) &&
        ep >= va && span >= SJ_EP_BYTES && ep - va <= span - SJ_EP_BYTES)
      executable = 1;
  }
  if (!executable || !VirtualQuery((void *)(base + ep), &region, sizeof(region)) ||
      region.AllocationBase != (void *)base || region.State != MEM_COMMIT ||
      (region.Protect & PAGE_GUARD) ||
      !(region.Protect & (PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) ||
      region.RegionSize < SJ_EP_BYTES ||
      base + ep - (uintptr_t)region.BaseAddress > region.RegionSize - SJ_EP_BYTES)
    return NULL;
  return nt;
}

static SjProfileStop sj_start_host(uintptr_t base)
{
  const IMAGE_NT_HEADERS64 *nt = sj_host_headers(base);
  SjProfileStop stop;
  if (!nt) return NULL;
  stop = sj_try_profile(base, nt);
#define SJ_DST_BUILD(id) if (!stop) stop = sj_try_profile_##id(base, nt);
#include "../builds/compat.inc"
#undef SJ_DST_BUILD
  return stop;
}

static SjProfileStop g_active_stop;
static int g_host_is_client;
static uintptr_t g_ep_exe_base;
static uint8_t *g_ep_addr __attribute__((used));
static DWORD g_ep_orig_prot;
static uint8_t g_ep_orig_bytes[SJ_EP_BYTES];
static int g_ep_pending;

extern void sj_win64_ep_thunk(void);
void sj_win64_ep_bootstrap(void);

/* 32-byte shadow space, six 16-byte XMM registers and seven volatile GPRs.
   Entry RSP is 8 mod 16. The RIP-relative tail jump is a Win64 SEH epilogue. */
__asm__(
  ".text\n"
  ".globl sj_win64_ep_thunk\n"
  ".def sj_win64_ep_thunk; .scl 2; .type 32; .endef\n"
  ".seh_proc sj_win64_ep_thunk\n"
  "sj_win64_ep_thunk:\n"
  "  subq $184, %rsp\n"
  "  .seh_stackalloc 184\n"
  "  .seh_endprologue\n"
  "  movaps %xmm0, 32(%rsp)\n"
  "  movaps %xmm1, 48(%rsp)\n"
  "  movaps %xmm2, 64(%rsp)\n"
  "  movaps %xmm3, 80(%rsp)\n"
  "  movaps %xmm4, 96(%rsp)\n"
  "  movaps %xmm5, 112(%rsp)\n"
  "  movq %rax, 128(%rsp)\n"
  "  movq %rcx, 136(%rsp)\n"
  "  movq %rdx, 144(%rsp)\n"
  "  movq %r8, 152(%rsp)\n"
  "  movq %r9, 160(%rsp)\n"
  "  movq %r10, 168(%rsp)\n"
  "  movq %r11, 176(%rsp)\n"
  "  call sj_win64_ep_bootstrap\n"
  "  movaps 32(%rsp), %xmm0\n"
  "  movaps 48(%rsp), %xmm1\n"
  "  movaps 64(%rsp), %xmm2\n"
  "  movaps 80(%rsp), %xmm3\n"
  "  movaps 96(%rsp), %xmm4\n"
  "  movaps 112(%rsp), %xmm5\n"
  "  movq 128(%rsp), %rax\n"
  "  movq 136(%rsp), %rcx\n"
  "  movq 144(%rsp), %rdx\n"
  "  movq 152(%rsp), %r8\n"
  "  movq 160(%rsp), %r9\n"
  "  movq 168(%rsp), %r10\n"
  "  movq 176(%rsp), %r11\n"
  "  addq $184, %rsp\n"
  "  jmp *g_ep_addr(%rip)\n"
  ".seh_endproc\n"
);

/* Keep the original write grant until rollback. Restoring RX immediately
   after installing the jump would require another fallible grant to undo it. */
static int sj_restore_entrypoint(void)
{
  DWORD unused;
  BOOL protected_ok, flushed;
  if (!g_ep_pending) return 1;
  memcpy(g_ep_addr, g_ep_orig_bytes, SJ_EP_BYTES);
  g_ep_pending = 0;
  protected_ok = VirtualProtect(g_ep_addr, SJ_EP_BYTES, g_ep_orig_prot, &unused);
  flushed = FlushInstructionCache(GetCurrentProcess(), g_ep_addr, SJ_EP_BYTES);
  return protected_ok && flushed;
}

static void sj_win64_try_hook_entrypoint(uintptr_t base)
{
  const IMAGE_NT_HEADERS64 *nt = sj_host_headers(base);
  uintptr_t thunk = (uintptr_t)&sj_win64_ep_thunk;
  uint8_t *ep;
  uint8_t jump[SJ_EP_BYTES] = { 0xff, 0x25 };
  if (!nt) return;
  ep = (uint8_t *)(base + nt->OptionalHeader.AddressOfEntryPoint);
  if (!VirtualProtect(ep, SJ_EP_BYTES, PAGE_EXECUTE_READWRITE, &g_ep_orig_prot))
    return;
  g_ep_exe_base = base;
  g_ep_addr = ep;
  memcpy(g_ep_orig_bytes, ep, SJ_EP_BYTES);
  memcpy(jump + 6, &thunk, sizeof(thunk));
  g_ep_pending = 1;
  memcpy(ep, jump, SJ_EP_BYTES);
  if (!FlushInstructionCache(GetCurrentProcess(), ep, SJ_EP_BYTES))
    sj_restore_entrypoint();
}

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, LPVOID reserved)
{
  if (reason == DLL_PROCESS_ATTACH) {
    wchar_t path[1024];
    DWORD n;
    sj_dst_win64_module = (HMODULE)module;
    DisableThreadLibraryCalls(module);
    /* Only a startup import can intercept the EXE entry point. LoadLibrary
       (chaining, self-test or a late dbghelp user) must never patch it. */
    if (!reserved || sj_dst_disabled()) return TRUE;
    n = GetModuleFileNameW(module, path, 1024);
    if (!n || n >= 1024 || !sj_leaf_is(path, L"dbghelp.dll")) return TRUE;
    n = GetModuleFileNameW(NULL, path, 1024);
    if (!n || n >= 1024) return TRUE;
    g_host_is_client = sj_leaf_is(path, L"dontstarve_steam_x64.exe");
    if (!g_host_is_client &&
        !sj_leaf_is(path, L"dontstarve_dedicated_server_nullrenderer_x64.exe"))
      return TRUE;
    sj_win64_try_hook_entrypoint((uintptr_t)GetModuleHandleW(NULL));
  } else if (reason == DLL_PROCESS_DETACH && !reserved) {
    sj_restore_entrypoint();
    /* An activated engine owns its own stop callback. Never FreeLibrary
       a chained engine (whose hooks are live) from the proxy's DllMain. */
    if (g_active_stop) g_active_stop();
    g_active_stop = NULL;
  }
  return TRUE;
}

#if defined(SJ_DST_ORACLE_BUILD) || !defined(STARVEJIT)

void sj_win64_ep_bootstrap(void)
{
  if (sj_restore_entrypoint()) g_active_stop = sj_start_host(g_ep_exe_base);
}

int starvejit_win64_activate(uintptr_t exe_base)
{
  (void)exe_base;
  return 0;
}

int starvejit_engine_self_test(const char *target_exe_utf8)
{
  (void)target_exe_utf8;
  return 0;
}

#else /* !SJ_DST_ORACLE_BUILD */

static int sj_host_matches_any_profile(const IMAGE_NT_HEADERS64 *nt)
{
  int matched = sj_has_profile(nt);
#define SJ_DST_BUILD(id) if (!matched) matched = sj_has_profile_##id(nt);
#include "../builds/compat.inc"
#undef SJ_DST_BUILD
  return matched;
}

static int sj_win64_wide_to_utf8(const wchar_t *w, char *out, size_t out_cap)
{
  int n;
  if (!w || !out || out_cap == 0) return 0;
  n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, w, -1, out, (int)out_cap, NULL, NULL);
  if (n <= 0 || (size_t)n > out_cap) {
    out[0] = '\0';
    return 0;
  }
  return 1;
}

int starvejit_win64_activate(uintptr_t exe_base)
{
  uintptr_t host = (uintptr_t)GetModuleHandleW(NULL);
  if (!exe_base) exe_base = host;
  if (exe_base != host || g_ep_exe_base || sj_dst_disabled()) return 0;
  if (g_active_stop) return 1;
  g_active_stop = sj_start_host(exe_base);
  return g_active_stop != NULL ? 1 : 0;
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
    wchar_t wpath[2048];
    int wn = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                                 target_exe_utf8, -1, wpath, 2048);
    if (wn > 0) {
      HANDLE hf = CreateFileW(wpath, GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
      if (hf != INVALID_HANDLE_VALUE) {
        IMAGE_DOS_HEADER dos;
        LARGE_INTEGER size;
        DWORD got = 0;
        if (ReadFile(hf, &dos, sizeof(dos), &got, NULL) &&
            got == sizeof(dos) &&
            dos.e_magic == IMAGE_DOS_SIGNATURE &&
            dos.e_lfanew >= (LONG)sizeof(dos) &&
            GetFileSizeEx(hf, &size) && size.QuadPart >= dos.e_lfanew) {
          LARGE_INTEGER pos;
          IMAGE_NT_HEADERS64 nt;
          pos.QuadPart = (LONGLONG)dos.e_lfanew;
          if (SetFilePointerEx(hf, pos, NULL, FILE_BEGIN) &&
              ReadFile(hf, &nt, sizeof(nt), &got, NULL) &&
              got == sizeof(nt) &&
              sj_valid_pe_layout(&nt, (size_t)dos.e_lfanew, (size_t)size.QuadPart)) {
            CloseHandle(hf);
            return sj_host_matches_any_profile(&nt) ? 2 : 1;
          }
        }
        CloseHandle(hf);
      }
    }
  }
  return 1;
}

/* Encode one argv element using the Windows CRT rules. Backslashes have
   special meaning only before a quote (including the closing quote). */
static int sj_cmd_arg(wchar_t **next, wchar_t *end, const wchar_t *arg)
{
  wchar_t *p = *next;
  size_t slashes = 0;
  if (end - p < 3) return 0;
  *p++ = L'"';
  for (;; arg++) {
    if (*arg == L'\\') {
      slashes++;
      continue;
    }
    if (!*arg || *arg == L'"') slashes = slashes * 2 + (*arg == L'"');
    if ((size_t)(end - p) < slashes + 2) return 0;
    while (slashes) {
      *p++ = L'\\';
      slashes--;
    }
    if (!*arg) break;
    *p++ = *arg;
  }
  *p++ = L'"';
  *p++ = L' ';
  *next = p;
  return 1;
}

static void sj_win64_spawn_auto_update(const wchar_t *bin, const wchar_t *exe,
                                       const char *chained_ver, int client,
                                       DWORD pid, int force_check,
                                       const wchar_t *klei_conf,
                                       const wchar_t *ugc, const wchar_t *cluster,
                                       const wchar_t *shard)
{
  wchar_t reporter[2048], work_dir[2048], pid_arg[16];
  wchar_t cmd[32767], *next = cmd;
  const wchar_t *args[20];
  int argc = 0, n, i;
  STARTUPINFOW si = {0};
  PROCESS_INFORMATION pi;
  n = swprintf(work_dir, 2048, L"%ls\\StarveJIT", bin);
  if (n <= 0 || n >= 2048) return;
  reporter[0] = 0;
  if (chained_ver) {
    wchar_t ver[32];
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, chained_ver, -1, ver, 32))
      return;
    n = swprintf(reporter, 2048, L"%ls\\engines\\%ls\\StarveJIT\\StarveJITReporter.exe",
                 work_dir, ver);
    if (n <= 0 || n >= 2048) return;
    if (GetFileAttributesW(reporter) == INVALID_FILE_ATTRIBUTES) reporter[0] = 0;
  }
  if (!reporter[0]) {
    n = swprintf(reporter, 2048, L"%ls\\StarveJITReporter.exe", work_dir);
    if (n <= 0 || n >= 2048 || GetFileAttributesW(reporter) == INVALID_FILE_ATTRIBUTES)
      return;
  }
  n = swprintf(pid_arg, 16, L"%lu", (unsigned long)pid);
  if (n <= 0 || n >= 16) return;
  args[argc++] = reporter;
  args[argc++] = L"--auto-update";
  args[argc++] = bin;
  args[argc++] = client ? L"client" : L"server";
  args[argc++] = pid_arg;
  args[argc++] = exe;
  if (force_check) args[argc++] = L"--force-check";
  /* Never pass <DST>\data\unsafedata: Klei's VFS redirects Lua io.open("unsafedata/...")
     to <PersistUserStorage>\client_save\unsafedata\, while <DST>\data\unsafedata\ only
     holds Klei's hashed fileforpackaging sentinel. */
  if (client && klei_conf && *klei_conf) {
    args[argc++] = L"--klei-conf";
    args[argc++] = klei_conf;
  }
  if (ugc && *ugc) {
    args[argc++] = L"--ugc-dir";
    args[argc++] = ugc;
  }
  if (cluster && *cluster) {
    args[argc++] = L"--cluster";
    args[argc++] = cluster;
  }
  if (shard && *shard) {
    args[argc++] = L"--shard";
    args[argc++] = shard;
  }
  for (i = 0; i < argc; i++)
    if (!sj_cmd_arg(&next, cmd + 32767, args[i])) return;
  next[-1] = 0;
  si.cb = sizeof(si);
  if (CreateProcessW(reporter, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW,
                     NULL, work_dir, &si, &pi)) {
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
  } else {
    sj_log("Cannot start auto-updater (err=%lu)", (unsigned long)GetLastError());
  }
}

static int sj_activate_chained(const char *path)
{
  typedef int (*Activate)(uintptr_t);
  wchar_t wide[4096];
  HMODULE mod;
  Activate activate;
  if (!*path || !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide, 4096))
    return 0;
  mod = LoadLibraryExW(wide, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
  if (!mod) return 0;
  activate = (Activate)(void *)GetProcAddress(mod, "starvejit_win64_activate");
  /* Successful hooks reference the engine for the rest of the process. */
  if (mod != sj_dst_win64_module && activate && activate(g_ep_exe_base)) return 1;
  FreeLibrary(mod);
  return 0;
}

void sj_win64_ep_bootstrap(void)
{
  wchar_t exe[1024], bin[1024], ugc_path[4096];
  char bin_u8[4096], updater_dir[4096], chained[4096], version[32];
  char ugc_u8[4096], cluster_u8[4096], shard_u8[4096];
  const wchar_t *ugc, *cluster, *shard;
  wchar_t **argv, *sep;
  int argc, n, matched = 0, used_chained = 0;
  DWORD len, pid;
  SjBootAction action;

  if (!sj_restore_entrypoint()) {
    sj_log("Entry point restored but protection or cache flush failed, skipping injection");
    return;
  }
  len = GetModuleFileNameW(NULL, exe, 1024);
  if (!len || len >= 1024) return;
  memcpy(bin, exe, (len + 1) * sizeof(*bin));
  sep = wcsrchr(bin, L'\\');
  if (!sep) sep = wcsrchr(bin, L'/');
  if (!sep) return;
  *sep = 0;
  if (!sj_win64_wide_to_utf8(bin, bin_u8, sizeof(bin_u8))) return;
  n = snprintf(updater_dir, sizeof(updater_dir), "%s\\StarveJIT", bin_u8);
  if (n <= 0 || (size_t)n >= sizeof(updater_dir)) return;

  argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  if (!argv) return;
  ugc = sj_report_arg(argc, argv, L"-ugc_directory", L"");
  cluster = sj_report_arg(argc, argv, L"-cluster", L"");
  shard = sj_report_arg(argc, argv, L"-shard", L"");
  if (*ugc) {
    /* The reporter has a different working directory from DST. */
    len = GetFullPathNameW(ugc, 4096, ugc_path, NULL);
    if (!len || len >= 4096) goto done;
    ugc = ugc_path;
  }
  if (!sj_win64_wide_to_utf8(ugc, ugc_u8, sizeof(ugc_u8)) ||
      !sj_win64_wide_to_utf8(cluster, cluster_u8, sizeof(cluster_u8)) ||
      !sj_win64_wide_to_utf8(shard, shard_u8, sizeof(shard_u8))) goto done;

  pid = GetCurrentProcessId();
  action = sj_updater_boot_select_utf8(bin_u8, SJ_ENGINE_VERSION, g_host_is_client, pid,
      *ugc_u8 ? ugc_u8 : NULL, *cluster_u8 ? cluster_u8 : NULL, *shard_u8 ? shard_u8 : NULL,
      chained, sizeof(chained), version, sizeof(version));
  if (action == SJ_BOOT_USE_CHAINED) {
    used_chained = sj_activate_chained(chained);
    matched = used_chained;
    if (!used_chained) {
      sj_updater_mark_clean_close_utf8(bin_u8, version, g_host_is_client, pid);
      /* Re-select with no chain output. The updater owns the rejection
         policy and records the actual fallback version as pending. */
      action = sj_updater_boot_select_utf8(bin_u8, SJ_ENGINE_VERSION, g_host_is_client, pid,
          *ugc_u8 ? ugc_u8 : NULL, *cluster_u8 ? cluster_u8 : NULL, *shard_u8 ? shard_u8 : NULL,
          NULL, 0, version, sizeof(version));
    }
  }
  if (action == SJ_BOOT_DORMANT) goto done;
  if (action == SJ_BOOT_USE_SELF) {
    g_active_stop = sj_start_host(g_ep_exe_base);
    matched = g_active_stop != NULL;
    if (!matched)
      sj_updater_mark_clean_close_utf8(bin_u8, version, g_host_is_client, pid);
  }
  if (sj_updater_is_enabled_utf8(updater_dir)) {
    wchar_t storage_root[1024], conf_buf[256], klei_conf_dir[1400];
    klei_conf_dir[0] = 0;
    if (g_host_is_client) {
      const wchar_t *raw_storage = sj_report_arg(argc, argv, L"-persistent_storage_root", NULL);
      const wchar_t *raw_conf = sj_report_arg(argc, argv, L"-conf_dir", NULL);
      const wchar_t *conf;
      if (!raw_conf) raw_conf = sj_report_arg(argc, argv, L"-config_dir", NULL);
      conf = sj_clean_subdir_w(raw_conf, conf_buf, 256) ? conf_buf : L"DoNotStarveTogether";
      if (sj_resolve_storage_root_w(raw_storage, storage_root, 1024)) {
        int kn = swprintf(klei_conf_dir, 1400, L"%ls\\%ls", storage_root, conf);
        if (kn <= 0 || kn >= 1400) klei_conf_dir[0] = 0;
      }
    }
    sj_win64_spawn_auto_update(bin, exe, used_chained ? version : NULL, g_host_is_client,
                               pid, !matched, klei_conf_dir, ugc, cluster, shard);
  }
done:
  LocalFree(argv);
}

#endif /* runtime */
#endif /* !SJ_DST_VARIANT */
