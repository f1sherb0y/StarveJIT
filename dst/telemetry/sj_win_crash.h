/* Save a possible hardware fault for the no-dump case. First-chance
 * exceptions may be handled by DST. They are never evidence of a crash
 * unless the observer also sees the process exit with this status. */
#ifndef SJ_WIN_CRASH_H
#define SJ_WIN_CRASH_H
#include <windows.h>
#include "sj_telemetry.h"

static SJSharedTelemetry *g_sj_telem;
static PVOID g_sj_exception_observer;

typedef uint32_t (*sj_trace_lookup_fn)(uint64_t pc, char *loc, size_t loc_sz);
static sj_trace_lookup_fn g_sj_trace_lookup;

static void sj_format_event_name(wchar_t *out, const wchar_t *prefix, DWORD pid)
{
  size_t i = 0;
  wchar_t digits[16];
  size_t nd = 0;
  while (prefix[i]) {
    out[i] = prefix[i];
    i++;
  }
  if (!pid) {
    digits[nd++] = L'0';
  } else {
    while (pid && nd < 16) {
      digits[nd++] = (wchar_t)(L'0' + (pid % 10u));
      pid /= 10u;
    }
  }
  while (nd > 0) out[i++] = digits[--nd];
  out[i] = 0;
}

#ifndef UNW_FLAG_NHANDLER
#define UNW_FLAG_NHANDLER 0x0
#endif

static int sj_win_mem_readable(uintptr_t addr, size_t len)
{
  uintptr_t cur = addr, end = addr + len;
  if (addr < 0x10000u || end < addr) return 0;
  while (cur < end) {
    MEMORY_BASIC_INFORMATION mbi;
    DWORD p;
    uintptr_t rend;
    if (VirtualQuery((LPCVOID)cur, &mbi, sizeof(mbi)) != sizeof(mbi)) return 0;
    if (mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS))) return 0;
    p = mbi.Protect & 0xffu;
    if (p != PAGE_EXECUTE_READ && p != PAGE_EXECUTE_READWRITE &&
        p != PAGE_EXECUTE_WRITECOPY && p != PAGE_READONLY &&
        p != PAGE_READWRITE && p != PAGE_WRITECOPY)
      return 0;
    rend = (uintptr_t)mbi.BaseAddress + mbi.RegionSize;
    if (rend <= cur) return 0;
    cur = rend;
  }
  return 1;
}

static int sj_win_addr_executable(uintptr_t addr)
{
  MEMORY_BASIC_INFORMATION mbi;
  DWORD p;
  if (addr < 0x10000u) return 0;
  if (VirtualQuery((LPCVOID)addr, &mbi, sizeof(mbi)) != sizeof(mbi)) return 0;
  if (mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS))) return 0;
  p = mbi.Protect & 0xffu;
  return p == PAGE_EXECUTE || p == PAGE_EXECUTE_READ ||
         p == PAGE_EXECUTE_READWRITE || p == PAGE_EXECUTE_WRITECOPY;
}

static void sj_capture_rip_mcode(SJSharedTelemetry *t)
{
  MEMORY_BASIC_INFORMATION mbi;
  uintptr_t rip = (uintptr_t)t->crash_rip;
  t->crash_mcode_len = 0;
  t->crash_mcode_off = 0;
  if (rip < 0x10000u) return;
  if (VirtualQuery((LPCVOID)rip, &mbi, sizeof(mbi)) != sizeof(mbi)) return;
  if (mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS))) return;
  {
    DWORD p = mbi.Protect & 0xffu;
    if (p != PAGE_EXECUTE_READ && p != PAGE_EXECUTE_READWRITE &&
        p != PAGE_EXECUTE_WRITECOPY && p != PAGE_READONLY &&
        p != PAGE_READWRITE && p != PAGE_WRITECOPY)
      return;
  }
  {
    uintptr_t rbase = (uintptr_t)mbi.BaseAddress;
    uintptr_t rend = rbase + mbi.RegionSize;
    uintptr_t lo = (rip > rbase + 16u) ? (rip - 16u) : rbase;
    uintptr_t hi = (rend > rip + 16u) ? (rip + 16u) : rend;
    if (hi > lo) {
      size_t avail = hi - lo;
      if (avail > SJ_TELEMETRY_MAX_MCODE) avail = SJ_TELEMETRY_MAX_MCODE;
      memcpy(t->crash_mcode, (const void *)lo, avail);
      t->crash_mcode_len = (uint32_t)avail;
      t->crash_mcode_off = (int32_t)((intptr_t)lo - (intptr_t)rip);
    }
  }
}

static void sj_capture_win64_bt(SJSharedTelemetry *t, const CONTEXT *orig_ctx, DWORD code)
{
  t->crash_bt[0] = t->crash_rip;
  t->crash_bt_len = 1;
  if (code == EXCEPTION_STACK_OVERFLOW || !orig_ctx) return;

#if defined(_M_X64) || defined(__x86_64__)
  {
    CONTEXT uctx = *orig_ctx;
    uint32_t step;
    for (step = 0; step < SJ_TELEMETRY_MAX_BT && t->crash_bt_len < SJ_TELEMETRY_MAX_BT; step++) {
      DWORD64 img_base = 0;
      PRUNTIME_FUNCTION rf = (uctx.Rip >= 0x10000u)
        ? RtlLookupFunctionEntry(uctx.Rip, &img_base, NULL)
        : NULL;
      if (rf) {
        PVOID hdlr_data = NULL;
        DWORD64 establisher = 0;
        DWORD64 prev_rsp = uctx.Rsp;
        if ((uctx.Rsp & 7u) != 0 || !sj_win_mem_readable((uintptr_t)uctx.Rsp, sizeof(uint64_t)))
          break;
        RtlVirtualUnwind(UNW_FLAG_NHANDLER, img_base, uctx.Rip, rf,
                         &uctx, &hdlr_data, &establisher, NULL);
        if (!uctx.Rip || uctx.Rsp < prev_rsp || (uctx.Rsp == prev_rsp && step > 0))
          break;
        t->crash_bt[t->crash_bt_len++] = uctx.Rip;
      } else if (step == 0 && (uctx.Rsp & 7u) == 0 &&
                 sj_win_mem_readable((uintptr_t)uctx.Rsp, sizeof(uint64_t))) {
        /* Faulting RIP has no .pdata (e.g. call to NULL / unmapped / unloaded DLL
         * or leaf/JIT code): pop the return address at [RSP] iff it points to
         * genuine executable/unwindable code, then unwind normally. */
        uint64_t ret_ip = *(const uint64_t *)(uintptr_t)uctx.Rsp;
        DWORD64 ret_base = 0;
        if (ret_ip >= 0x10000u && ret_ip != uctx.Rip &&
            (RtlLookupFunctionEntry(ret_ip, &ret_base, NULL) != NULL ||
             sj_telemetry_range_kind(t, ret_ip) != 0 ||
             sj_win_addr_executable((uintptr_t)ret_ip))) {
          uctx.Rip = ret_ip;
          uctx.Rsp += sizeof(uint64_t);
          t->crash_bt[t->crash_bt_len++] = ret_ip;
          continue;
        }
        break;
      } else {
        break;
      }
    }
  }
#endif

  /* Secondary fallback across KiUserExceptionDispatcher if direct unwind yielded no callers. */
  if (t->crash_bt_len <= 1) {
    void *frames[SJ_TELEMETRY_MAX_BT + 8];
    USHORT n = CaptureStackBackTrace(0, SJ_TELEMETRY_MAX_BT + 8, frames, NULL);
    USHORT i = 0;
    while (i < n && (uintptr_t)frames[i] != t->crash_rip) ++i;
    while (++i < n && t->crash_bt_len < SJ_TELEMETRY_MAX_BT)
      t->crash_bt[t->crash_bt_len++] = (uintptr_t)frames[i];
  }
}

static uintptr_t sj_find_pe_base_for_addr(uintptr_t addr)
{
  PVOID fbase = NULL;
  MEMORY_BASIC_INFORMATION mbi;
  if (addr < 0x10000u) return 0;
#if defined(_M_X64) || defined(__x86_64__)
  if (RtlPcToFileHeader((PVOID)addr, &fbase) && fbase)
    return (uintptr_t)fbase;
#endif
  if (VirtualQuery((LPCVOID)addr, &mbi, sizeof(mbi)) == sizeof(mbi) &&
      mbi.State == MEM_COMMIT && mbi.Type == MEM_IMAGE && mbi.AllocationBase)
    return (uintptr_t)mbi.AllocationBase;
  return 0;
}

static void sj_record_pe_image(SJSharedTelemetry *t, uintptr_t mod_base)
{
  IMAGE_DOS_HEADER dos;
  IMAGE_NT_HEADERS64 nt;
  SJTelemetryImage *slot;
  uint32_t i;
  if (!t || mod_base < 0x10000u || t->crash_img_count >= SJ_TELEMETRY_MAX_CRASH_IMGS)
    return;
  for (i = 0; i < t->crash_img_count; i++) {
    if (t->crash_imgs[i].image_addr == (uint64_t)mod_base)
      return;
  }
  if (!sj_win_mem_readable(mod_base, sizeof(dos))) return;
  memcpy(&dos, (const void *)mod_base, sizeof(dos));
  if (dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew <= 0 || dos.e_lfanew > 0x100000)
    return;
  if (!sj_win_mem_readable(mod_base + (uintptr_t)dos.e_lfanew, sizeof(nt))) return;
  memcpy(&nt, (const void *)(mod_base + (uintptr_t)dos.e_lfanew), sizeof(nt));
  if (nt.Signature != IMAGE_NT_SIGNATURE || nt.OptionalHeader.SizeOfImage == 0)
    return;

  slot = &t->crash_imgs[t->crash_img_count];
  memset(slot, 0, sizeof(*slot));
  slot->image_addr = (uint64_t)mod_base;
  slot->image_size = (uint32_t)nt.OptionalHeader.SizeOfImage;
  slot->timestamp = (uint32_t)nt.FileHeader.TimeDateStamp;

  {
    wchar_t wpath[512];
    DWORD n = GetModuleFileNameW((HMODULE)mod_base, wpath, 511);
    if (n > 0 && n < 512) {
      const wchar_t *leaf = wpath;
      DWORD k;
      wpath[n] = L'\0';
      for (k = 0; k < n; k++) {
        if (wpath[k] == L'\\' || wpath[k] == L'/')
          leaf = &wpath[k + 1];
      }
      WideCharToMultiByte(CP_UTF8, 0, leaf, -1,
                          slot->code_file, (int)sizeof(slot->code_file), NULL, NULL);
    }
  }
  if (!slot->code_file[0]) {
    IMAGE_DATA_DIRECTORY exp_dir = nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    IMAGE_EXPORT_DIRECTORY exp;
    if (exp_dir.VirtualAddress && exp_dir.Size >= sizeof(exp) &&
        sj_win_mem_readable(mod_base + exp_dir.VirtualAddress, sizeof(exp))) {
      memcpy(&exp, (const void *)(mod_base + exp_dir.VirtualAddress), sizeof(exp));
      if (exp.Name && sj_win_mem_readable(mod_base + exp.Name, 1)) {
        size_t k = 0;
        while (k + 1 < sizeof(slot->code_file) &&
               sj_win_mem_readable(mod_base + exp.Name + k, 1)) {
          char ch = *((const char *)(mod_base + exp.Name + k));
          slot->code_file[k++] = ch;
          if (!ch) break;
        }
        slot->code_file[sizeof(slot->code_file) - 1] = '\0';
      }
    }
  }

  {
    IMAGE_DATA_DIRECTORY dbg_dir = nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DEBUG];
    size_t nrec = dbg_dir.Size / sizeof(IMAGE_DEBUG_DIRECTORY);
    size_t j;
    if (nrec > 32) nrec = 32;
    for (j = 0; dbg_dir.VirtualAddress && j < nrec; j++) {
      IMAGE_DEBUG_DIRECTORY rec;
      uintptr_t rec_va = mod_base + dbg_dir.VirtualAddress + j * sizeof(rec);
      if (!sj_win_mem_readable(rec_va, sizeof(rec))) break;
      memcpy(&rec, (const void *)rec_va, sizeof(rec));
      if (rec.Type == IMAGE_DEBUG_TYPE_CODEVIEW && rec.AddressOfRawData && rec.SizeOfData >= 24) {
        uintptr_t cv_va = mod_base + rec.AddressOfRawData;
        uint8_t hdr[24];
        if (!sj_win_mem_readable(cv_va, sizeof(hdr))) continue;
        memcpy(hdr, (const void *)cv_va, sizeof(hdr));
        if (memcmp(hdr, "RSDS", 4) != 0) continue;
        memcpy(slot->cv_guid, hdr + 4, 16);
        memcpy(&slot->cv_age, hdr + 20, sizeof(uint32_t));
        slot->has_cv = 1u;
        if (rec.SizeOfData > 24) {
          size_t max_pdb = rec.SizeOfData - 24;
          char pdb_buf[260];
          size_t k = 0;
          const char *leaf = pdb_buf;
          if (max_pdb >= sizeof(pdb_buf)) max_pdb = sizeof(pdb_buf) - 1;
          while (k < max_pdb && sj_win_mem_readable(cv_va + 24 + k, 1)) {
            char ch = *((const char *)(cv_va + 24 + k));
            pdb_buf[k++] = ch;
            if (!ch) break;
          }
          pdb_buf[k < sizeof(pdb_buf) ? k : (sizeof(pdb_buf) - 1)] = '\0';
          for (k = 0; pdb_buf[k]; k++) {
            if (pdb_buf[k] == '\\' || pdb_buf[k] == '/')
              leaf = &pdb_buf[k + 1];
          }
          sj_telemetry_copy_str(slot->debug_file, sizeof(slot->debug_file), leaf);
        }
        break;
      }
    }
  }
  if (slot->code_file[0])
    t->crash_img_count++;
}

static void sj_capture_win64_crash_images(SJSharedTelemetry *t)
{
  uint32_t i;
  t->crash_img_count = 0;
  for (i = 0; i < t->crash_bt_len && t->crash_img_count < SJ_TELEMETRY_MAX_CRASH_IMGS; i++) {
    uintptr_t mbase = sj_find_pe_base_for_addr((uintptr_t)t->crash_bt[i]);
    if (mbase) sj_record_pe_image(t, mbase);
  }
  if (t->exe_base && t->crash_img_count < SJ_TELEMETRY_MAX_CRASH_IMGS)
    sj_record_pe_image(t, (uintptr_t)t->exe_base);
  if (t->self_base && t->crash_img_count < SJ_TELEMETRY_MAX_CRASH_IMGS)
    sj_record_pe_image(t, (uintptr_t)t->self_base);
}

#ifndef EXCEPTION_BREAKPOINT
#define EXCEPTION_BREAKPOINT ((DWORD)0x80000003u)
#endif
#ifndef STATUS_HEAP_CORRUPTION
#define STATUS_HEAP_CORRUPTION ((DWORD)0xC0000374u)
#endif
#ifndef STATUS_STACK_BUFFER_OVERRUN
#define STATUS_STACK_BUFFER_OVERRUN ((DWORD)0xC0000409u)
#endif
#ifndef STATUS_INVALID_CRUNTIME_PARAMETER
#define STATUS_INVALID_CRUNTIME_PARAMETER ((DWORD)0xC0000417u)
#endif

static volatile LONG g_sj_veh_busy;
static volatile LONG g_sj_veh_claimed;
static volatile LONG g_sj_veh_jit_dump_req;
static volatile DWORD g_sj_veh_last_code;
static volatile ULONGLONG g_sj_last_fault_tick;

static inline int sj_is_terminal_crt_abort_code(DWORD code)
{
  return code == STATUS_INVALID_CRUNTIME_PARAMETER ||
         code == STATUS_STACK_BUFFER_OVERRUN ||
         code == STATUS_HEAP_CORRUPTION;
}

#ifdef STARVEJIT_WIN64_UNIT_TEST
static inline void sj_win_crash_reset_for_test(void)
{
  InterlockedExchange(&g_sj_veh_busy, 0);
  InterlockedExchange(&g_sj_veh_claimed, 0);
  InterlockedExchange(&g_sj_veh_jit_dump_req, 0);
  g_sj_veh_last_code = 0;
  g_sj_last_fault_tick = 0;
}
#endif

static LONG CALLBACK sj_observe_exception(EXCEPTION_POINTERS *ep)
{
  SJSharedTelemetry *t = g_sj_telem;
  DWORD code;
  uint32_t rkind = 0;
  ULONGLONG now_tick;
  if (!t || !ep || !ep->ExceptionRecord || !ep->ContextRecord)
    return EXCEPTION_CONTINUE_SEARCH;
  code = ep->ExceptionRecord->ExceptionCode;
  switch (code) {
  case EXCEPTION_ACCESS_VIOLATION:
  case EXCEPTION_IN_PAGE_ERROR:
  case EXCEPTION_ILLEGAL_INSTRUCTION:
  case EXCEPTION_PRIV_INSTRUCTION:
  case EXCEPTION_INT_DIVIDE_BY_ZERO:
  case EXCEPTION_FLT_DIVIDE_BY_ZERO:
  case EXCEPTION_STACK_OVERFLOW:
  case EXCEPTION_BREAKPOINT:
  case STATUS_HEAP_CORRUPTION:
  case STATUS_STACK_BUFFER_OVERRUN:
  case STATUS_INVALID_CRUNTIME_PARAMETER:
    break;
  default:
    return EXCEPTION_CONTINUE_SEARCH;
  }
  if (InterlockedCompareExchange(&g_sj_veh_busy, 1, 0) != 0)
    return EXCEPTION_CONTINUE_SEARCH;
  /* Preserve the first fatal hardware fault if a secondary/nested fault fires
   * during SEH unwind or teardown (e.g. recursive AV or crash-handler
   * DebugBreak). Never clear t->crash_recorded back to 0 once set.
   * However, if the previously recorded exception was a first-chance
   * breakpoint (0x80000003, e.g. debugger attach), always allow a subsequent
   * real crash (0xc0000005, 0xc0000417, or a later Klei ASSERT 0x80000003) to
   * overwrite it immediately; likewise allow unrecoverable CRT/security abort
   * codes (0xc0000417, 0xc0000409, 0xc0000374) or >5s-recovered faults to
   * replace an earlier recovered first-chance probe. */
  now_tick = GetTickCount64();
  if (InterlockedCompareExchange(&g_sj_veh_claimed, 1, 0) != 0) {
    DWORD prev_code = g_sj_veh_last_code;
    int allow_replace = 0;
    if (!g_sj_veh_jit_dump_req) {
      if (prev_code == EXCEPTION_BREAKPOINT)
        allow_replace = 1;
      else if (sj_is_terminal_crt_abort_code(code) &&
               !sj_is_terminal_crt_abort_code(prev_code))
        allow_replace = 1;
      else if ((now_tick - g_sj_last_fault_tick) >= 5000ULL)
        allow_replace = 1;
    }
    if (!allow_replace) {
      InterlockedExchange(&g_sj_veh_busy, 0);
      return EXCEPTION_CONTINUE_SEARCH;
    }
  }
  g_sj_last_fault_tick = now_tick;
  g_sj_veh_last_code = code;
  {
    const CONTEXT *c = ep->ContextRecord;
    t->crash_signal = code;
    if ((code == EXCEPTION_ACCESS_VIOLATION || code == EXCEPTION_IN_PAGE_ERROR) &&
        ep->ExceptionRecord->NumberParameters >= 2) {
      t->crash_si_code = (int32_t)ep->ExceptionRecord->ExceptionInformation[0];
      t->crash_fault_addr = (uint64_t)ep->ExceptionRecord->ExceptionInformation[1];
    } else {
      t->crash_si_code = -1;
      t->crash_fault_addr = 0;
    }
    t->crash_rip = c->Rip;
    t->crash_rsp = c->Rsp;
    t->crash_rbp = c->Rbp;
    t->crash_tid = GetCurrentThreadId();
    t->crash_ep = (uint64_t)(uintptr_t)ep;
    t->crash_regs[0]  = c->Rax;
    t->crash_regs[1]  = c->Rbx;
    t->crash_regs[2]  = c->Rcx;
    t->crash_regs[3]  = c->Rdx;
    t->crash_regs[4]  = c->Rsi;
    t->crash_regs[5]  = c->Rdi;
    t->crash_regs[6]  = c->R8;
    t->crash_regs[7]  = c->R9;
    t->crash_regs[8]  = c->R10;
    t->crash_regs[9]  = c->R11;
    t->crash_regs[10] = c->R12;
    t->crash_regs[11] = c->R13;
    t->crash_regs[12] = c->R14;
    t->crash_regs[13] = c->R15;
    t->crash_has_regs = 1;
    t->crash_trace_no = 0;
    t->crash_trace_loc[0] = '\0';
    t->crash_img_count = 0;
    if (code != EXCEPTION_STACK_OVERFLOW)
      sj_capture_rip_mcode(t);
    else {
      t->crash_mcode_len = 0;
      t->crash_mcode_off = 0;
    }
    sj_capture_win64_bt(t, c, code);
    /* Publish core crash telemetry before optional module/JIT trace enrichment so
     * crash_rip/regs/bt are never lost if a corrupted heap faults during lookup. */
    MemoryBarrier();
    sj_telem_store_release_u32(&t->crash_recorded, 1u);

    if (code != EXCEPTION_STACK_OVERFLOW) {
      sj_capture_win64_crash_images(t);
      MemoryBarrier();
    }

    rkind = sj_telemetry_range_kind(t, t->crash_rip);
    if ((rkind == 0 || rkind == SJ_RANGE_TRACE_MCODE || rkind == SJ_RANGE_ESTUB) &&
        g_sj_trace_lookup && code != EXCEPTION_STACK_OVERFLOW) {
      MEMORY_BASIC_INFORMATION mbi;
      int allow_lookup = (rkind != 0);
      int has_mbi = 0;
      /* Gate unknown-range lookup on MEM_PRIVATE committed pages (JIT mcode slabs)
       * so ordinary DLL/EXE faults never inspect LuaJIT trace tables. */
      if (rkind == 0 && (uintptr_t)t->crash_rip >= 0x10000u &&
          VirtualQuery((LPCVOID)(uintptr_t)t->crash_rip, &mbi, sizeof(mbi)) == sizeof(mbi) &&
          mbi.State == MEM_COMMIT && mbi.Type == MEM_PRIVATE) {
        allow_lookup = 1;
        has_mbi = 1;
      }
      if (allow_lookup) {
        uint32_t tno = g_sj_trace_lookup(t->crash_rip, t->crash_trace_loc,
                                         sizeof(t->crash_trace_loc));
        t->crash_trace_no = tno;
        if (rkind == 0 && tno != 0) {
          /* Sessions >8 MiB (>64 slabs) can overflow SJ_TELEMETRY_MAX_RANGES.
           * Promote matched trace PCs so out-of-proc minidump + region work. */
          rkind = SJ_RANGE_TRACE_MCODE;
          if (has_mbi && mbi.RegionSize) {
            uint32_t slot = t->num_ranges;
            int append = (slot < SJ_TELEMETRY_MAX_RANGES);
            if (!append) slot = SJ_TELEMETRY_MAX_RANGES - 1u;
            t->ranges[slot].base = (uint64_t)(uintptr_t)mbi.BaseAddress;
            t->ranges[slot].size = (uint64_t)mbi.RegionSize;
            t->ranges[slot].kind = SJ_RANGE_TRACE_MCODE;
            t->ranges[slot].pad = 0;
            if (append) sj_telem_store_release_u32(&t->num_ranges, slot + 1u);
          }
        }
        MemoryBarrier();
      }
    }
    /* JIT/trampoline mcode lacks .pdata unwind info, so Windows x64 SEH often
     * terminates without invoking Klei's SEH handler to write a .dmp. Ask the
     * out-of-process reporter to capture a live minidump before returning
     * EXCEPTION_CONTINUE_SEARCH. A handled breakpoint must leave both the
     * telemetry slot and the one-shot dump available for a real fault. */
    if (rkind != 0 && code != EXCEPTION_STACK_OVERFLOW &&
        code != EXCEPTION_BREAKPOINT) {
      wchar_t req_name[64], ack_name[64];
      DWORD pid = GetCurrentProcessId();
      HANDLE req;
      sj_format_event_name(req_name, L"Local\\StarveJITCrashReq_", pid);
      req = OpenEventW(EVENT_MODIFY_STATE, FALSE, req_name);
      if (req) {
        HANDLE ack;
        sj_format_event_name(ack_name, L"Local\\StarveJITCrashAck_", pid);
        ack = OpenEventW(SYNCHRONIZE, FALSE, ack_name);
        if (SetEvent(req)) {
          g_sj_veh_jit_dump_req = 1;  /* Serialized by g_sj_veh_busy. */
          if (ack) WaitForSingleObject(ack, 2000);
        }
        if (ack) CloseHandle(ack);
        CloseHandle(req);
      }
    }
  }
  InterlockedExchange(&g_sj_veh_busy, 0);
  return EXCEPTION_CONTINUE_SEARCH;
}
#endif
