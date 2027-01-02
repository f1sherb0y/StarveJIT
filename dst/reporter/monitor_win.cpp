#ifdef _WIN32
#include "monitor.hpp"
#include <windows.h>
#include <objbase.h>
#include <dbghelp.h>
#include <psapi.h>
#include <tlhelp32.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>

using namespace std;

extern string sj_extract_crash_reporter_dump_path(string_view text);

// Match sj_select_win64_server_log_w's 5s coarse-filesystem tolerance.
static constexpr uint64_t kCoarseFsTolerance100ns = 50000000ULL;

static uint64_t filetime_ticks(FILETIME ft)
{
    return (static_cast<uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
}

static bool filetime_not_before_start(FILETIME written, FILETIME start)
{
    const auto created = filetime_ticks(start);
    return created <= kCoarseFsTolerance100ns || filetime_ticks(written) >= created - kCoarseFsTolerance100ns;
}

struct Handle {
    HANDLE h = nullptr;
    ~Handle() { if (h && h != INVALID_HANDLE_VALUE) CloseHandle(h); }
};
struct Unmap {
    void *view;
    ~Unmap() { if (view) UnmapViewOfFile(view); }
};

fs::path config_root()
{
    auto root = _wgetenv(L"LOCALAPPDATA");
#ifdef SJ_TEST_FIXTURES
    // Wine initializes LOCALAPPDATA itself. Never touch the user's settings.
    if (auto sandbox = getenv("SJ_TEST_LOCALAPPDATA")) return fs::u8path(sandbox) / "StarveJIT";
#endif
    if (!root || !*root) throw runtime_error("Missing LOCALAPPDATA");
    return fs::path(root) / "StarveJIT";
}
fs::path cache_root() { return config_root(); }
fs::path executable()
{
    wchar_t path[32768];
    DWORD n=GetModuleFileNameW(nullptr,path,DWORD(size(path)));
    if (!n || n>=size(path)) throw runtime_error("Missing executable location");
    return path;
}

int configure()
{
    FreeConsole();
    wstring message = reporting_enabled() ? L"已开启 / Enabled\n\n" : L"已关闭 / Disabled\n\n";
    message += L"故障时向 StarveJIT 的 Sentry 发送游戏日志、Lua 错误与局部变量、模组、硬件、运行数据及小型转储。"
        L"可能含聊天、路径和内存片段。离线时本地暂存，联网后重试。\n"
        L"是 = 开启，否 = 关闭，取消 = 保持设置。重启生效，STARVEJIT_REPORTS 环境变量优先。\n\n"
        L"Send game logs, Lua errors and locals, mods, hardware, runtime data and minidumps "
        L"to StarveJIT on Sentry when faults occur. They may include chat, paths and memory fragments. "
        L"Failed reports may be cached for retry.\nYes = enable, No = disable, Cancel = keep. "
        L"Restart the game. STARVEJIT_REPORTS overrides this setting.";
    int selected=MessageBoxW(nullptr,message.c_str(),L"StarveJIT · 故障上报 / Crash reporting",
                             MB_YESNOCANCEL | MB_DEFBUTTON3);
    if (selected == IDYES || selected == IDNO) return set_enabled(selected == IDYES);
    return selected == IDCANCEL ? 0 : 1;
}

template<typename T> static T load_proc(HMODULE module, const char *name)
{
    FARPROC proc=GetProcAddress(module,name);
    T result{};
    static_assert(sizeof(proc)==sizeof(result));
    memcpy(&result,&proc,sizeof(result));
    return result;
}

static void system_info(SystemInfo &sys, bool client)
{
    auto dll=GetModuleHandleW(L"ntdll.dll");
    auto wine=load_proc<const char *(__cdecl *)()>(dll,"wine_get_version");
    sys.platform_tag=wine ? "proton" : "windows";
    if (wine) sys.wine_version=wine();
    sys.os_name="Windows";
    OSVERSIONINFOW version{};
    version.dwOSVersionInfoSize=sizeof(version);
    auto get=load_proc<LONG(WINAPI *)(OSVERSIONINFOW *)>(dll,"RtlGetVersion");
    if (get && !get(&version)) {
        sys.os_version=to_string(version.dwMajorVersion)+"."+to_string(version.dwMinorVersion);
        sys.os_build=to_string(version.dwBuildNumber);
    }
    wchar_t model[256]{};
    DWORD bytes=sizeof(model);
    if (!RegGetValueW(HKEY_LOCAL_MACHINE,L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",
                      L"ProcessorNameString",RRF_RT_REG_SZ,nullptr,model,&bytes))
        sys.cpu_model=fs::path(model).u8string();
    SYSTEM_INFO info{};
    GetNativeSystemInfo(&info);
    sys.logical_cpus=int(info.dwNumberOfProcessors);
    if (!client) return;
    DISPLAY_DEVICEW display{};
    display.cb=sizeof(display);
    for (DWORD i=0;EnumDisplayDevicesW(nullptr,i,&display,0);++i) {
        if (!(display.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE)) continue;
        sys.gpu_name=fs::path(display.DeviceString).u8string();
        constexpr wchar_t prefix[]=L"\\Registry\\Machine\\";
        wchar_t driver[128]{};
        DWORD len=sizeof(driver);
        if (!_wcsnicmp(display.DeviceKey,prefix,size(prefix)-1) &&
            !RegGetValueW(HKEY_LOCAL_MACHINE, display.DeviceKey+size(prefix)-1,
                          L"DriverVersion",RRF_RT_REG_SZ,nullptr,driver,&len))
            sys.gpu_driver=fs::path(driver).u8string();
        break;
    }
}

static string code_id(DWORD timestamp, DWORD bytes)
{
    char code[24];
    snprintf(code,sizeof(code),"%08X%x",unsigned(timestamp),unsigned(bytes));
    return code;
}

static string debug_id(const BYTE *cv)
{
    if (!cv || memcmp(cv,"RSDS",4)) return {};
    GUID guid{};
    DWORD age=0;
    memcpy(&guid,cv+4,sizeof(guid));
    memcpy(&age,cv+20,sizeof(age));
    wchar_t id[40]{};
    if (!StringFromGUID2(guid,id,40)) return {};
    string result;
    for (int j=1;j<=36;++j) result+=char(id[j]);
    char suffix[16];
    snprintf(suffix,sizeof(suffix),"-%lx",static_cast<unsigned long>(age));
    return result+suffix;
}

static void parse_codeview(const BYTE *cv, size_t cv_len, const string &code_leaf,
                           string &out_id, string &out_file)
{
    out_id.clear();
    out_file.clear();
    if (!cv || cv_len < 24 || memcmp(cv, "RSDS", 4)) return;
    out_id = debug_id(cv);
    if (cv_len > 24) {
        size_t max_len = min<size_t>(cv_len - 24, 512);
        const char *raw = reinterpret_cast<const char *>(cv + 24);
        size_t n = 0;
        while (n < max_len && raw[n] != '\0') ++n;
        string pdb(raw, n);
        auto sep = pdb.find_last_of("\\/");
        if (sep != string::npos) pdb.erase(0, sep + 1);
        out_file = move(pdb);
    }
    if (out_file.empty() && !out_id.empty() && !code_leaf.empty())
        out_file = fs::u8path(code_leaf).stem().u8string() + ".pdb";
}

static bool read_pe_image_from_disk(const fs::path &pe_path, uint64_t base, DebugImage &out)
{
    if (!base || pe_path.empty()) return false;
    Handle file{CreateFileW(pe_path.c_str(), GENERIC_READ,
                            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                            nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};
    LARGE_INTEGER length{};
    if (file.h == INVALID_HANDLE_VALUE || !GetFileSizeEx(file.h, &length) ||
        length.QuadPart < static_cast<LONGLONG>(sizeof(IMAGE_DOS_HEADER)))
        return false;
    const uint64_t file_size = static_cast<uint64_t>(length.QuadPart);
    auto read_at = [&](uint64_t off, void *dst, size_t sz) -> bool {
        if (off > file_size || sz > file_size - off) return false;
        LARGE_INTEGER pos{};
        pos.QuadPart = static_cast<LONGLONG>(off);
        DWORD got = 0;
        return SetFilePointerEx(file.h, pos, nullptr, FILE_BEGIN) &&
               ReadFile(file.h, dst, static_cast<DWORD>(sz), &got, nullptr) &&
               got == sz;
    };
    IMAGE_DOS_HEADER dos{};
    IMAGE_NT_HEADERS64 nt{};
    if (!read_at(0, &dos, sizeof(dos)) || dos.e_magic != IMAGE_DOS_SIGNATURE ||
        dos.e_lfanew <= 0 ||
        !read_at(static_cast<uint64_t>(dos.e_lfanew), &nt, sizeof(nt)) ||
        nt.Signature != IMAGE_NT_SIGNATURE || !nt.OptionalHeader.SizeOfImage)
        return false;

    string leaf = pe_path.filename().u8string();
    out = {"pe", leaf, {}, {}, code_id(nt.FileHeader.TimeDateStamp, nt.OptionalHeader.SizeOfImage),
           base, nt.OptionalHeader.SizeOfImage};

    const uint16_t nsec = min<uint16_t>(nt.FileHeader.NumberOfSections, 96);
    vector<IMAGE_SECTION_HEADER> secs(nsec);
    const uint64_t sec_off = static_cast<uint64_t>(dos.e_lfanew) +
        offsetof(IMAGE_NT_HEADERS64, OptionalHeader) + nt.FileHeader.SizeOfOptionalHeader;
    if (nsec && !read_at(sec_off, secs.data(), nsec * sizeof(IMAGE_SECTION_HEADER)))
        secs.clear();

    auto rva_to_off = [&](uint32_t rva, uint64_t &foff) -> bool {
        if (rva < nt.OptionalHeader.SizeOfHeaders) {
            foff = rva;
            return true;
        }
        for (const auto &s : secs) {
            uint32_t span = max<uint32_t>(s.Misc.VirtualSize, s.SizeOfRawData);
            if (rva >= s.VirtualAddress && rva - s.VirtualAddress < span &&
                rva - s.VirtualAddress < s.SizeOfRawData) {
                foff = static_cast<uint64_t>(s.PointerToRawData) + (rva - s.VirtualAddress);
                return true;
            }
        }
        return false;
    };

    auto dir = nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DEBUG];
    uint64_t dir_off = 0;
    if (dir.VirtualAddress && dir.Size >= sizeof(IMAGE_DEBUG_DIRECTORY) &&
        rva_to_off(dir.VirtualAddress, dir_off)) {
        const size_t count = min<size_t>(dir.Size / sizeof(IMAGE_DEBUG_DIRECTORY), 64);
        for (size_t i = 0; i < count; ++i) {
            IMAGE_DEBUG_DIRECTORY rec{};
            if (!read_at(dir_off + i * sizeof(rec), &rec, sizeof(rec))) break;
            if (rec.Type == IMAGE_DEBUG_TYPE_CODEVIEW && rec.SizeOfData >= 24) {
                uint64_t cv_off = rec.PointerToRawData;
                if (!cv_off && rec.AddressOfRawData)
                    rva_to_off(rec.AddressOfRawData, cv_off);
                if (!cv_off) continue;
                BYTE cv[288]{};
                size_t cv_sz = min<size_t>(rec.SizeOfData, sizeof(cv));
                if (read_at(cv_off, cv, cv_sz)) {
                    parse_codeview(cv, cv_sz, leaf, out.debug_id, out.debug_file);
                    if (!out.debug_id.empty()) break;
                }
            }
        }
    }
    return true;
}

static string pe_region(const fs::path &leaf, uint64_t base, const TelemetrySnapshot &t)
{
    if ((!_wcsicmp(leaf.c_str(),L"dbghelp.dll") ||
         !_wcsicmp(leaf.c_str(),L"starvejit_engine.dll")) &&
        (!t.self_base || t.self_base==base))
        return "starvejit";
    if (!_wcsicmp(leaf.c_str(),L"dontstarve_steam_x64.exe") ||
        !_wcsicmp(leaf.c_str(),L"dontstarve_dedicated_server_nullrenderer_x64.exe") ||
        t.exe_base==base) return "dst";
    return "external_module";
}

static constexpr DWORD max_dump=16u*1024*1024;

// Require a current matching process and valid stream bounds. Klei may
// include indirect memory, unloaded modules and extra metadata.
static void dump_site(const fs::path &path, FILETIME start, DWORD pid,
                      const TelemetrySnapshot &telemetry, NativeSite &site)
{
    Handle file{CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
                            nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr)};
    BY_HANDLE_FILE_INFORMATION info{};
    LARGE_INTEGER length{};
    if (file.h==INVALID_HANDLE_VALUE || !GetFileInformationByHandle(file.h,&info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) ||
        !filetime_not_before_start(info.ftLastWriteTime,start) || !GetFileSizeEx(file.h,&length)) return;
    if (length.QuadPart<static_cast<LONGLONG>(sizeof(MINIDUMP_HEADER))) return;
    Handle map{CreateFileMappingW(file.h,nullptr,PAGE_READONLY,0,0,nullptr)};
    if (!map.h) return;
    auto base=static_cast<BYTE *>(MapViewOfFile(map.h,FILE_MAP_READ,0,0,0));
    if (!base) return;
    Unmap guard{base};
    const size_t bytes=static_cast<size_t>(length.QuadPart);
    auto get=[&](size_t off,size_t n)->const BYTE * {
        return off<=bytes && n<=bytes-off ? base+off : nullptr;
    };
    MINIDUMP_HEADER header{};
    memcpy(&header,base,sizeof(header));
    if (memcmp(&header.Signature,"MDMP",4) || header.NumberOfStreams>128) return;
    auto stream=[&](ULONG type,size_t need)->const BYTE * {
        for (unsigned i=0;i<header.NumberOfStreams;++i) {
            MINIDUMP_DIRECTORY entry{};
            auto ptr=get(header.StreamDirectoryRva+i*sizeof(entry),sizeof(entry));
            if (!ptr) return nullptr;
            memcpy(&entry,ptr,sizeof(entry));
            if (entry.StreamType==type && entry.Location.DataSize>=need)
                return get(entry.Location.Rva,entry.Location.DataSize);
        }
        return nullptr;
    };
    MINIDUMP_MISC_INFO misc{};
    MINIDUMP_EXCEPTION_STREAM exc{};
    auto m=stream(MiscInfoStream,sizeof(misc));
    auto e=stream(ExceptionStream,sizeof(exc));
    if (!m || !e) return;
    memcpy(&misc,m,sizeof(misc));
    if (!(misc.Flags1&MINIDUMP_MISC1_PROCESS_ID) || misc.ProcessId!=pid) return;
    memcpy(&exc,e,sizeof(exc));
    site.pc=exc.ExceptionRecord.ExceptionAddress;
    site.reason=hexadecimal(exc.ExceptionRecord.ExceptionCode,8);
    site.status="incomplete";
    auto threads=stream(ThreadListStream,sizeof(ULONG));
    ULONG total=0;
    if (threads) memcpy(&total,threads,sizeof(total));
    bool stack=false;
    if (total && total<=4096 && stream(ThreadListStream,sizeof(ULONG)+total*sizeof(MINIDUMP_THREAD))) {
        for (ULONG i=0;i<total;++i) {
            MINIDUMP_THREAD t{};
            memcpy(&t,threads+sizeof(ULONG)+i*sizeof(t),sizeof(t));
            if (t.ThreadId==exc.ThreadId && t.Stack.Memory.DataSize &&
                get(t.Stack.Memory.Rva,t.Stack.Memory.DataSize)) stack=true;
        }
    }
    if (bytes>max_dump) site.status="too-large";
    else if (stack && exc.ThreadContext.DataSize && get(exc.ThreadContext.Rva,exc.ThreadContext.DataSize)
             && !(header.Flags & MiniDumpWithFullMemory) && !stream(Memory64ListStream,1)) {
        site.dump.assign(reinterpret_cast<const char *>(base),reinterpret_cast<const char *>(base+bytes));
        site.status="attached";
    }
    ULONG count=0;
    if (auto list=stream(ModuleListStream,sizeof(count))) {
        memcpy(&count,list,sizeof(count));
        if (count<=4096 && stream(ModuleListStream,sizeof(count)+count*sizeof(MINIDUMP_MODULE))) {
            vector<DebugImage> essential;
            for (ULONG i=0;i<count;++i) {
                MINIDUMP_MODULE mod{};
                memcpy(&mod,list+sizeof(count)+i*sizeof(mod),sizeof(mod));
                bool hit = (site.pc>=mod.BaseOfImage && site.pc-mod.BaseOfImage<mod.SizeOfImage);
                if (!hit && !site.dump.empty()) continue;
                ULONG len=0;
                auto name=get(mod.ModuleNameRva,sizeof(len));
                if (!name) continue;
                memcpy(&len,name,sizeof(len));
                if (len>65536 || len%2 || !get(mod.ModuleNameRva,sizeof(len)+len)) continue;
                wstring full(len/2,L'\0');
                memcpy(full.data(),name+sizeof(len),len);
                auto leaf=fs::path(full).filename();
                string leaf_u8=leaf.u8string();
                string reg=pe_region(leaf,mod.BaseOfImage,telemetry);
                if (!hit && reg!="dst" && reg!="starvejit") continue;
                size_t cv_sz=min<size_t>(mod.CvRecord.DataSize,512);
                auto cv=cv_sz>=24 ? get(mod.CvRecord.Rva,cv_sz) : nullptr;
                string did, dfile;
                parse_codeview(cv,cv ? cv_sz : 0,leaf_u8,did,dfile);
                DebugImage dimg{"pe",leaf_u8,move(did),move(dfile),
                                code_id(mod.TimeDateStamp,mod.SizeOfImage),
                                mod.BaseOfImage,mod.SizeOfImage};
                if (hit && site.image.empty()) {
                    site.image=leaf_u8;
                    site.offset=site.pc-mod.BaseOfImage;
                    site.region=reg;
                    site.images.insert(site.images.begin(),move(dimg));
                    if (!site.dump.empty()) break;
                } else if (site.dump.empty()) {
                    essential.push_back(move(dimg));
                }
            }
            if (site.dump.empty()) {
                for (auto &eimg : essential) {
                    bool dup=false;
                    for (const auto &cur : site.images) {
                        if (cur.image_addr==eimg.image_addr) { dup=true; break; }
                    }
                    if (!dup) site.images.push_back(move(eimg));
                }
            }
        }
    }
    if (site.image.empty())
        telemetry.classify_code_addr(site.pc,site.region,site.image,site.code_range,site.offset);
    if (site.pc) site.frames.push_back({site.pc,site.image,site.offset,{},site.region});
}

static wstring normalize_win32_dir(const fs::path &dir);

static bool is_klei_storage_root(const fs::path &dir)
{
    auto name = dir.filename().wstring();
    if (!_wcsnicmp(name.c_str(), L"DoNotStarveTogether", 19)) return true;
    auto parent_name = dir.parent_path().filename().wstring();
    if (!_wcsicmp(parent_name.c_str(), L"Klei")) return true;
    return !_wcsicmp(name.c_str(), L"remote") && (parent_name == L"322330" || parent_name == L"343050");
}

static vector<fs::path> allowed_dump_dirs(const fs::path &log_dir, bool client)
{
    vector<fs::path> dirs;
    error_code ec;
    auto norm_log_dir = fs::absolute(log_dir, ec).lexically_normal();
    if (ec || norm_log_dir.empty()) return dirs;
    dirs.push_back(norm_log_dir);
    if (client || is_klei_storage_root(norm_log_dir)) return dirs;

    // A custom log directory alone proves nothing about its ancestors. Walk
    // up at most <userid>/CloudSaves/<cluster>/<shard> to the nearest known
    // configuration or Steam RemoteStorage root, never past it.
    auto cur = norm_log_dir;
    for (int depth = 1; depth <= 4; ++depth) {
        cur = cur.parent_path();
        if (cur.empty() || cur == cur.root_path()) break;
        if (is_klei_storage_root(cur)) {
            dirs.push_back(cur);
            break;
        }
    }
    return dirs;
}

// Never open an arbitrary location from a log line. A full path has to
// name an allowed log/storage directory for this role, and only the validated
// .dmp leaf inside that trusted directory is returned.
static fs::path logged_dump(const vector<fs::path> &allowed_dirs, const string &hint)
{
    if (allowed_dirs.empty() || hint.empty() || hint.size()>32767 || hint.find('\0')!=string::npos) return {};
    wstring wide(hint.size(),L'\0');
    int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,hint.data(),int(hint.size()),
                              wide.data(),int(wide.size()));
    if (!n) return {};
    wide.resize(n);
    for (wchar_t &ch : wide) {
        if (ch == L'/') ch = L'\\';
    }
    wstring collapsed;
    collapsed.reserve(wide.size());
    for (size_t i = 0; i < wide.size(); ++i) {
        if (i >= 2 && wide[i] == L'\\' && collapsed.back() == L'\\') continue;
        collapsed.push_back(wide[i]);
    }
    fs::path path(collapsed);
    auto leaf=path.filename();
    if (leaf.empty() || leaf.native().find(L':')!=wstring::npos ||
        _wcsicmp(leaf.extension().c_str(),L".dmp")) return {};
    auto parent=path.parent_path();
    if (!parent.empty() && parent!=L".") {
        if (!parent.is_absolute()) return {};
        wstring norm_parent = normalize_win32_dir(parent);
        for (const auto &allowed : allowed_dirs) {
            if (!_wcsicmp(norm_parent.c_str(), normalize_win32_dir(allowed).c_str()))
                return allowed / leaf;
        }
        return {};
    }
    return leaf;
}

static void capture_live_minidump(HANDLE process, DWORD pid, NativeSite &site,
                                  DWORD crash_tid = 0, uint64_t crash_ep = 0)
{
    wchar_t sys[MAX_PATH], temp[MAX_PATH], name[MAX_PATH];
    UINT n=GetSystemDirectoryW(sys,MAX_PATH);
    if (!n || n>=MAX_PATH) return;
    auto path=fs::path(sys)/L"dbghelp.dll";
    HMODULE library=LoadLibraryW(path.c_str());
    if (!library) return;
    struct Module { HMODULE lib; ~Module() { FreeLibrary(lib); } } module{library};
    auto write_dump=load_proc<decltype(&MiniDumpWriteDump)>(library,"MiniDumpWriteDump");
    DWORD m=GetTempPathW(MAX_PATH,temp);
    if (!write_dump || !m || m>=MAX_PATH || !GetTempFileNameW(temp,L"SJD",0,name)) return;
    Handle file{CreateFileW(name,GENERIC_READ|GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,
                            FILE_ATTRIBUTE_TEMPORARY|FILE_FLAG_DELETE_ON_CLOSE,nullptr)};
    if (file.h==INVALID_HANDLE_VALUE) { DeleteFileW(name); return; }
    site.status="incomplete";
    auto flags=static_cast<MINIDUMP_TYPE>(MiniDumpWithThreadInfo|MiniDumpWithUnloadedModules);
    LARGE_INTEGER size{}, origin{};
    BOOL wrote=FALSE;
    if (crash_tid && crash_ep) {
        MINIDUMP_EXCEPTION_INFORMATION exc{
            crash_tid, reinterpret_cast<PEXCEPTION_POINTERS>(static_cast<uintptr_t>(crash_ep)), TRUE};
        auto exc_flags=static_cast<MINIDUMP_TYPE>(flags|MiniDumpWithIndirectlyReferencedMemory);
        wrote=write_dump(process,pid,file.h,exc_flags,&exc,nullptr,nullptr);
        if (!wrote) {
            SetFilePointerEx(file.h,origin,nullptr,FILE_BEGIN);
            SetEndOfFile(file.h);
        }
    }
    if (!wrote) wrote=write_dump(process,pid,file.h,flags,nullptr,nullptr,nullptr);
    if (!wrote || !GetFileSizeEx(file.h,&size) || size.QuadPart<static_cast<LONGLONG>(sizeof(MINIDUMP_HEADER))) return;
    if (size.QuadPart>max_dump) { site.status="too-large"; return; }
    if (!SetFilePointerEx(file.h,origin,nullptr,FILE_BEGIN)) return;
    vector<char> dump(size_t(size.QuadPart));
    DWORD read=0;
    if (!ReadFile(file.h,dump.data(),DWORD(dump.size()),&read,nullptr) || read!=dump.size() ||
        memcmp(dump.data(),"MDMP",4)) return;
    site.dump=move(dump);
    site.status="captured";
}

static constexpr const wchar_t *kThirdPartyProxies[] = {
    L"d3d9.dll", L"d3d11.dll", L"dinput8.dll", L"dsound.dll",
    L"dxgi.dll", L"iphlpapi.dll", L"opengl32.dll", L"version.dll",
    L"winhttp.dll", L"winmm.dll", L"xinput1_3.dll", L"xinput1_4.dll"
};

// Non-system injector/runtime DLLs (e.g. DontStarveLuaJIT2) that are typically
// loaded from workshop mod directories outside bin64/.
static constexpr const wchar_t *kThirdPartyInjected[] = {
    L"Injector.dll", L"frida-gum.dll"
};

static vector<wstring> third_party_proxy_list()
{
    vector<wstring> list(begin(kThirdPartyProxies), end(kThirdPartyProxies));
#ifdef SJ_TEST_FIXTURES
    if (const wchar_t *extra = _wgetenv(L"SJ_TEST_PROXY_DLL")) {
        if (*extra) list.emplace_back(extra);
    }
#endif
    return list;
}

static vector<wstring> third_party_injected_list()
{
    vector<wstring> list(begin(kThirdPartyInjected), end(kThirdPartyInjected));
#ifdef SJ_TEST_FIXTURES
    if (const wchar_t *extra = _wgetenv(L"SJ_TEST_INJECTED_DLL")) {
        if (*extra) list.emplace_back(extra);
    }
#endif
    return list;
}

static wstring normalize_win32_dir(const fs::path &dir)
{
    wstring s = dir.lexically_normal().wstring();
    if (s.size() >= 8 && _wcsnicmp(s.c_str(), L"\\\\?\\UNC\\", 8) == 0) {
        s.replace(0, 8, L"\\\\");
    } else if (s.size() >= 4 && s.compare(0, 4, L"\\\\?\\") == 0) {
        s.erase(0, 4);
    }
    while (s.size() > 3 && (s.back() == L'\\' || s.back() == L'/')) s.pop_back();
    return s;
}

static string scan_third_party_dlls_on_disk(const fs::path &dir)
{
    string out;
    for (const auto &dll : third_party_proxy_list()) {
        DWORD attr=GetFileAttributesW((dir/dll).c_str());
        if (attr!=INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY)) {
            if (!out.empty()) out+=',';
            out+=fs::path(dll).u8string();
        }
    }
    return out;
}

static bool scan_loaded_third_party_dlls(DWORD pid, HANDLE process, bool can_read,
                                         const fs::path &dir, string &out)
{
    const wstring target_dir = normalize_win32_dir(dir);
    if (target_dir.empty()) return false;
    wchar_t sys_buf[MAX_PATH]{};
    wstring sys_dir;
    UINT sys_len = GetSystemDirectoryW(sys_buf, MAX_PATH);
    if (sys_len && sys_len < MAX_PATH) sys_dir = normalize_win32_dir(fs::path(sys_buf));

    const auto proxies = third_party_proxy_list();
    const auto injected = third_party_injected_list();
    vector<bool> found_proxy(proxies.size(), false);
    vector<bool> found_injected(injected.size(), false);
    auto consider = [&](const wchar_t *full_path) {
        if (!full_path || !*full_path) return;
        fs::path mp(full_path);
        wstring mod_dir = normalize_win32_dir(mp.parent_path());
        if (mod_dir.empty()) return;
        wstring leaf = mp.filename().wstring();
        if (_wcsicmp(mod_dir.c_str(), target_dir.c_str()) == 0) {
            for (size_t i = 0; i < proxies.size(); ++i) {
                if (_wcsicmp(leaf.c_str(), proxies[i].c_str()) == 0) {
                    found_proxy[i] = true;
                    break;
                }
            }
        }
        if (sys_dir.empty() || _wcsicmp(mod_dir.c_str(), sys_dir.c_str()) != 0) {
            for (size_t i = 0; i < injected.size(); ++i) {
                if (_wcsicmp(leaf.c_str(), injected[i].c_str()) == 0) {
                    found_injected[i] = true;
                    break;
                }
            }
        }
    };

    bool enumerated = false;
    HANDLE snap = INVALID_HANDLE_VALUE;
    for (int attempt = 0; attempt < 3; ++attempt) {
        snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
        if (snap != INVALID_HANDLE_VALUE) break;
        if (GetLastError() != ERROR_BAD_LENGTH) break;
    }
    if (snap != INVALID_HANDLE_VALUE) {
        Handle guard{snap};
        MODULEENTRY32W me{};
        me.dwSize = sizeof(me);
        if (Module32FirstW(snap, &me)) {
            enumerated = true;
            do {
                consider(me.szExePath);
            } while (Module32NextW(snap, &me));
        }
    }

    if (!enumerated && can_read && process) {
        HMODULE modules[1024];
        DWORD bytes = 0;
        if (EnumProcessModulesEx(process, modules, sizeof(modules), &bytes, LIST_MODULES_ALL)) {
            enumerated = true;
            const size_t count = min<size_t>(bytes / sizeof(HMODULE), size(modules));
            for (size_t i = 0; i < count; ++i) {
                wchar_t mod_path[1024]{};
                DWORD len = GetModuleFileNameExW(process, modules[i], mod_path, DWORD(size(mod_path)));
                if (len > 0) {
                    mod_path[min<size_t>(len, size(mod_path) - 1)] = L'\0';
                    consider(mod_path);
                }
            }
        }
    }

    if (!enumerated) return false;
    out.clear();
    auto append = [&](const wstring &name) {
        if (!out.empty()) out += ',';
        out += fs::path(name).u8string();
    };
    for (size_t i = 0; i < proxies.size(); ++i) {
        if (found_proxy[i]) append(proxies[i]);
    }
    for (size_t i = 0; i < injected.size(); ++i) {
        if (found_injected[i]) append(injected[i]);
    }
    return true;
}

struct WinProcess final : Process {
    using Process::Process;
    Handle process, data, map, crash_req, crash_ack;
    FILETIME started{};
    DWORD code=0;
    LogTail tail;
    bool can_dump=false;
    bool jit_dump_captured=false;
    bool modules_sampled=false;
    bool was_ready=false;
    NativeSite jit_dump_site;
    fs::path exe_path;
    fs::path image_dir;
    fs::path telemetry_file;
    ULONGLONG next_sample=0;
    ULONGLONG next_dll_sample=0;
    uint64_t last_tick=0;
    std::map<uint64_t,DebugImage> images;

    void sample_third_party_dlls(Diagnostics &s) {
        string loaded;
        if (scan_loaded_third_party_dlls(pid, process.h, can_dump, image_dir, loaded)) {
            s.third_party_dlls = move(loaded);
            modules_sampled = true;
        } else if (!modules_sampled && s.third_party_dlls.empty()) {
            s.third_party_dlls = scan_third_party_dlls_on_disk(image_dir);
        }
    }

    static void insert_non_overlapping_or_replace(std::map<uint64_t,DebugImage> &table, DebugImage img) {
        if (!img.image_addr || !img.image_size) return;
        const uint64_t lo = img.image_addr;
        const uint64_t hi = lo + img.image_size;
        auto it = table.lower_bound(hi);
        while (it != table.begin()) {
            auto prev = std::prev(it);
            if (prev->second.image_addr + prev->second.image_size <= lo) break;
            table.erase(prev);
        }
        table[lo] = move(img);
    }

    // If DST cannot write a dump, the process will already be gone when
    // we see its exit status. Cache loaded modules' PE identities and retain
    // non-overlapping unloaded DLL ranges so dangling post-FreeLibrary exec
    // faults (e.g. crashhandler64.dll+0x47bd) remain attributable.
    void sample_images() {
        HMODULE modules[1024];
        DWORD bytes=0;
        if (!EnumProcessModules(process.h,modules,sizeof(modules),&bytes)) return;
        std::map<uint64_t,DebugImage> current;
        for (size_t i=0; i<min<size_t>(bytes/sizeof(HMODULE),size(modules)); ++i) {
            MODULEINFO info{};
            wchar_t name[1024]{};
            if (!GetModuleInformation(process.h,modules[i],&info,sizeof(info)) ||
                !GetModuleBaseNameW(process.h,modules[i],name,DWORD(size(name)))) continue;
            uint64_t base=reinterpret_cast<uintptr_t>(info.lpBaseOfDll);
            auto leaf=fs::path(name).u8string();
            auto cached=images.find(base);
            if (cached!=images.end() && cached->second.code_file==leaf &&
                cached->second.image_size==info.SizeOfImage) {
                current.emplace(*cached);
                continue;
            }
            auto &img=current[base];
            img={"pe",leaf,{},{},{},base,info.SizeOfImage};
            auto read=[&](uint64_t offset, void *dest, size_t length) {
                return offset<=img.image_size && length<=img.image_size-offset &&
                    ReadProcessMemory(process.h,reinterpret_cast<const void *>(base+offset),dest,length,nullptr);
            };
            IMAGE_DOS_HEADER dos{};
            IMAGE_NT_HEADERS64 nt{};
            if (!read(0,&dos,sizeof(dos)) || dos.e_magic!=IMAGE_DOS_SIGNATURE ||
                !read(dos.e_lfanew,&nt,sizeof(nt)) || nt.Signature!=IMAGE_NT_SIGNATURE) continue;
            img.code_id=code_id(nt.FileHeader.TimeDateStamp,info.SizeOfImage);
            auto dir=nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DEBUG];
            for (size_t j=0; j<min<size_t>(dir.Size/sizeof(IMAGE_DEBUG_DIRECTORY),64); ++j) {
                IMAGE_DEBUG_DIRECTORY record{};
                if (!read(dir.VirtualAddress+j*sizeof(record),&record,sizeof(record))) break;
                if (record.Type==IMAGE_DEBUG_TYPE_CODEVIEW && record.SizeOfData>=24) {
                    BYTE cv[288]{};
                    size_t cv_sz=min<size_t>(record.SizeOfData,sizeof(cv));
                    if (read(record.AddressOfRawData,cv,cv_sz)) {
                        parse_codeview(cv,cv_sz,leaf,img.debug_id,img.debug_file);
                        break;
                    }
                }
            }
        }
        if (!current.empty()) {
            for (const auto &[old_base, old_img] : images) {
                if (current.size() >= 2048) break;
                if (!old_img.image_size) continue;
                uint64_t old_end = old_base + old_img.image_size;
                auto it = current.lower_bound(old_end);
                bool overlaps = false;
                if (it != current.begin()) {
                    const auto &prev = std::prev(it)->second;
                    if (prev.image_addr + prev.image_size > old_base) overlaps = true;
                }
                if (!overlaps) current.emplace(old_base, old_img);
            }
            images=move(current);
        }
    }

    void merge_telemetry_and_disk_images(const TelemetrySnapshot &t) {
        for (const auto &cimg : t.crash_images)
            insert_non_overlapping_or_replace(images, cimg);
        auto has_addr = [&](uint64_t addr) {
            if (!addr) return true;
            auto it = images.upper_bound(addr);
            if (it == images.begin()) return false;
            const auto &img = std::prev(it)->second;
            return addr - img.image_addr < img.image_size;
        };
        if (t.exe_base && !has_addr(t.exe_base) && !exe_path.empty()) {
            DebugImage dimg;
            if (read_pe_image_from_disk(exe_path, t.exe_base, dimg))
                insert_non_overlapping_or_replace(images, move(dimg));
        }
        if (t.self_base && !has_addr(t.self_base)) {
            fs::path self_pe;
            if (can_dump && process.h) {
                wchar_t mod_path[32768]{};
                DWORD len = GetModuleFileNameExW(
                    process.h,
                    reinterpret_cast<HMODULE>(static_cast<uintptr_t>(t.self_base)),
                    mod_path, DWORD(size(mod_path)));
                if (len > 0 && len < size(mod_path))
                    self_pe = fs::path(mod_path);
            }
            if (self_pe.empty() && !image_dir.empty())
                self_pe = image_dir / L"dbghelp.dll";
            DebugImage dimg;
            if (!self_pe.empty() && read_pe_image_from_disk(self_pe, t.self_base, dimg))
                insert_non_overlapping_or_replace(images, move(dimg));
        }
    }

    void append_essential_images(Diagnostics &s) const {
        auto &site = s.native;
        set<uint64_t> present;
        for (const auto &img : site.images) present.insert(img.image_addr);
        auto add = [&](const DebugImage &img) {
            if (img.image_addr && img.image_size && !img.code_file.empty() &&
                present.insert(img.image_addr).second)
                site.images.push_back(img);
        };
        if (s.telemetry.exe_base) {
            auto it = images.find(s.telemetry.exe_base);
            if (it != images.end()) add(it->second);
        }
        const auto exe_leaf = exe_path.filename();
        for (const auto &[base, img] : images) {
            auto leaf = fs::u8path(img.code_file);
            if (pe_region(leaf, base, s.telemetry) == "dst" ||
                (!exe_leaf.empty() && !_wcsicmp(leaf.c_str(), exe_leaf.c_str()))) {
                add(img);
                break;
            }
        }
        if (s.telemetry.self_base) {
            auto it = images.find(s.telemetry.self_base);
            if (it != images.end()) add(it->second);
        }
        for (const auto &[base, img] : images) {
            auto leaf = fs::u8path(img.code_file);
            if (pe_region(leaf, base, s.telemetry) == "starvejit" ||
                !_wcsicmp(leaf.c_str(), L"dbghelp.dll") ||
                !_wcsicmp(leaf.c_str(), L"starvejit_engine.dll")) {
                add(img);
                break;
            }
        }
    }

    void fallback_stack(Diagnostics &s) const {
        auto &site=s.native;
        set<uint64_t> used;
        for (const auto &img : site.images) used.insert(img.image_addr);
        site.pc=s.telemetry.crash_rip;
        site.reason = !s.exit_code.empty() ? s.exit_code : hexadecimal(code,8);
        auto addresses=s.telemetry.crash_bt;
        if (site.pc && (addresses.empty() || addresses.front()!=site.pc))
            addresses.insert(addresses.begin(),site.pc);
        for (auto addr : addresses) {
            if (!addr) continue;
            NativeFrame frame;
            frame.addr=addr;
            string desc;
            // A JIT allocation can reuse the address of a retained unloaded DLL.
            auto it=images.upper_bound(addr);
            if (!s.telemetry.classify_code_addr(addr,frame.region,frame.module,desc,frame.offset) &&
                it!=images.begin()) {
                const auto &img=(--it)->second;
                if (addr-img.image_addr<img.image_size) {
                    frame.module=img.code_file;
                    frame.offset=addr-img.image_addr;
                    frame.region=pe_region(fs::u8path(frame.module),img.image_addr,s.telemetry);
                    if (used.insert(img.image_addr).second) site.images.push_back(img);
                }
            }
            if ((site.region.empty() || site.region=="unknown") &&
                !frame.region.empty() && frame.region!="unknown") {
                site.region=frame.region;
                site.image=frame.module;
                site.offset=frame.offset;
                site.code_range=desc;
            }
            site.frames.push_back(move(frame));
        }
    }

    ~WinProcess() override {
        if (crash_ack.h) SetEvent(crash_ack.h);
        if (page) UnmapViewOfFile(page);
    }
    bool open(const fs::path &telemetry, Diagnostics &s) override {
        process.h=OpenProcess(SYNCHRONIZE|PROCESS_QUERY_INFORMATION|PROCESS_VM_READ,FALSE,pid);
        can_dump=process.h!=nullptr;
        if (!process.h) process.h=OpenProcess(SYNCHRONIZE|PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);
        FILETIME end{},kernel{},user{};
        wchar_t image[32768];
        DWORD length=DWORD(size(image));
        if (!process.h || !GetProcessTimes(process.h,&started,&end,&kernel,&user) ||
            !QueryFullProcessImageNameW(process.h,0,image,&length)) return false;
        auto image_path=fs::path(image);
        auto leaf=image_path.filename();
#ifdef SJ_TEST_FIXTURES
        fixture=!_wcsicmp(leaf.c_str(), L"SJReportFixture.exe");
#endif
        auto expected=client ? L"dontstarve_steam_x64.exe" : L"dontstarve_dedicated_server_nullrenderer_x64.exe";
        if (!fixture && _wcsicmp(leaf.c_str(),expected)) return false;
        exe_path=image_path;
        image_dir=image_path.parent_path();
        if (!telemetry.empty()) {
            data.h=CreateFileW(telemetry.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
                               nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
            LARGE_INTEGER bytes{};
            if (data.h!=INVALID_HANDLE_VALUE && GetFileSizeEx(data.h,&bytes) && bytes.QuadPart==4096) {
                map.h=CreateFileMappingW(data.h,nullptr,PAGE_READONLY,0,0,nullptr);
                if (map.h) {
                    page=static_cast<const SJSharedTelemetry*>(MapViewOfFile(map.h,FILE_MAP_READ,0,0,4096));
                    if (valid_page()) telemetry_file=telemetry;
                    else if (page) { UnmapViewOfFile(page); page=nullptr; }
                }
            }
        }
        if (can_dump && page) {
            wstring pid_str=to_wstring(pid);
            crash_req.h=CreateEventW(nullptr,TRUE,FALSE,(L"Local\\StarveJITCrashReq_"+pid_str).c_str());
            crash_ack.h=CreateEventW(nullptr,TRUE,FALSE,(L"Local\\StarveJITCrashAck_"+pid_str).c_str());
        }
        system_info(s.sys,client);
        sample(s,false);
        return true;
    }
    bool wait(unsigned millis) override {
        if (crash_req.h && !jit_dump_captured) {
            HANDLE handles[2]={process.h,crash_req.h};
            DWORD result=WaitForMultipleObjects(2,handles,FALSE,millis);
            if (result==WAIT_FAILED) throw runtime_error("Process wait failed");
            if (result==WAIT_OBJECT_0) {
                GetExitCodeProcess(process.h,&code);
                return true;
            }
            if (result==WAIT_OBJECT_0+1) {
                jit_dump_captured=true;
                if (images.empty()) sample_images();
                DWORD tid=0;
                uint64_t ep=0;
                if (valid_page() && page->crash_recorded) {
                    tid=page->crash_tid;
                    ep=page->crash_ep;
                }
                capture_live_minidump(process.h,pid,jit_dump_site,tid,ep);
                if (crash_ack.h) SetEvent(crash_ack.h);
                return false;
            }
            return false;
        }
        DWORD result=WaitForSingleObject(process.h,millis);
        if (result==WAIT_FAILED) throw runtime_error("Process wait failed");
        if (result==WAIT_OBJECT_0) {
            GetExitCodeProcess(process.h,&code);
            return true;
        }
        return false;
    }
    void sample(Diagnostics &s, bool exited) override {
        if (!exited) {
            ULONGLONG now = GetTickCount64();
            const bool ready_edge = s.ready && !was_ready;
            was_ready = s.ready;
            if (now >= next_dll_sample || ready_edge) {
                sample_third_party_dlls(s);
                next_dll_sample = now + 10000;
            }
            if (can_dump && page && (now >= next_sample || ready_edge)) {
                sample_images();
                next_sample = now + 10000;
            }
        }
        MEMORYSTATUSEX ram{};
        ram.dwLength=sizeof(ram);
        if (GlobalMemoryStatusEx(&ram)) {
            s.sys.ram_bytes=ram.ullTotalPhys;
            s.sys.avail_ram_bytes=ram.ullAvailPhys;
        }
        PROCESS_MEMORY_COUNTERS mem{};
        if (GetProcessMemoryInfo(process.h,&mem,sizeof(mem))) {
            if (mem.WorkingSetSize) s.working_mib=unsigned(mem.WorkingSetSize>>20);
            s.peak_mib=max(s.peak_mib,unsigned(mem.PeakWorkingSetSize>>20));
        }
        FILETIME end{},kernel{},user{};
        if (GetProcessTimes(process.h,&started,&end,&kernel,&user)) {
            auto ticks=[](FILETIME t) { return (uint64_t(t.dwHighDateTime)<<32) | t.dwLowDateTime; };
            s.cpu_seconds=unsigned((ticks(kernel)+ticks(user))/10000000);
        }
    }
    bool stalled(const Diagnostics &s) override {
        if (!client) {
            auto tick = s.telemetry.tick_count;
            bool stuck = s.ready && !s.paused && s.telemetry.valid && tick && last_tick == tick;
            last_tick = tick;
            return stuck;
        }
        struct Search { DWORD pid; HWND hwnd; } query{pid,nullptr};
        EnumWindows([](HWND hwnd, LPARAM data) -> BOOL {
            auto &q=*reinterpret_cast<Search *>(data);
            DWORD owner=0;
            GetWindowThreadProcessId(hwnd,&owner);
            if (owner!=q.pid || !IsWindowVisible(hwnd) || GetWindow(hwnd,GW_OWNER)) return TRUE;
            q.hwnd=hwnd;
            return FALSE;
        },reinterpret_cast<LPARAM>(&query));
        if (!query.hwnd) return false;
        DWORD_PTR reply=0;
        return !SendMessageTimeoutW(query.hwnd, WM_NULL, 0, 0, SMTO_ABORTIFHUNG|SMTO_BLOCK,
                                    fixture ? 100 : 500, &reply) && IsWindow(query.hwnd);
    }
    void read_log(Diagnostics &s, bool exited) override {
        Handle f{CreateFileW(log.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
                             nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr)};
        FILETIME written{};
        LARGE_INTEGER length{},pos{};
        if (f.h==INVALID_HANDLE_VALUE || !GetFileTime(f.h,nullptr,nullptr,&written) ||
            !filetime_not_before_start(written,started) || !GetFileSizeEx(f.h,&length)) return;
        if (uint64_t(length.QuadPart)<tail.offset) tail={};
        pos.QuadPart=static_cast<LONGLONG>(tail.offset);
        if (!SetFilePointerEx(f.h,pos,nullptr,FILE_BEGIN)) return;
        char buf[16384];
        DWORD n=0;
        while (tail.offset<uint64_t(length.QuadPart) && ReadFile(f.h,buf,sizeof(buf),&n,nullptr) && n)
            tail.consume(s,buf,n);
        if (exited) tail.end(s);
    }
    uint64_t log_offset() const override { return tail.offset; }
    void diagnose(Diagnostics &s, bool hang, bool exited) override {
        if (!hang) {
            const auto allowed_dirs = allowed_dump_dirs(log.parent_path(), client);
            auto probe=[&](const fs::path &candidate_path) {
                if (candidate_path.empty() || !s.native.dump.empty()) return;
                auto try_one=[&](const fs::path &full) {
                    if (!s.native.dump.empty()) return;
                    NativeSite candidate;
                    dump_site(full,started,pid,s.telemetry,candidate);
                    if (candidate.status.empty()) return; // Includes mismatched MiscInfoStream PID.
                    if (s.native.status.empty() || !candidate.dump.empty()) s.native=move(candidate);
                };
                if (candidate_path.is_absolute()) {
                    try_one(candidate_path);
                } else {
                    for (const auto &d : allowed_dirs) try_one(d / candidate_path);
                }
            };
            const auto hint=logged_dump(allowed_dirs,s.dump_path);
            probe(hint);
            if (s.native.dump.empty() && !s.log.empty()) {
                string cr_path = sj_extract_crash_reporter_dump_path(s.log.render(65536));
                if (!cr_path.empty()) {
                    const auto cr_hint = logged_dump(allowed_dirs, cr_path);
                    if (!cr_hint.empty() && _wcsicmp(cr_hint.c_str(), hint.c_str()))
                        probe(cr_hint);
                }
            }
            auto fallback=[&](const wchar_t *name) {
                if (hint.is_absolute() || _wcsicmp(name,hint.c_str())) probe(name);
            };
            if (client) fallback(L"donotstarvetogether_client.dmp");
            else {
                const wchar_t *master=L"donotstarvetogether_master.dmp";
                const wchar_t *caves=L"donotstarvetogether_caves.dmp";
                fallback(s.shard=="Caves" ? caves : master);
                fallback(s.shard=="Caves" ? master : caves);
            }
        }
        if (!hang) merge_telemetry_and_disk_images(s.telemetry);
        if (!hang && exited && s.telemetry.crash_recorded && s.native.dump.empty() &&
            (s.native.frames.empty() || s.native.pc==s.telemetry.crash_rip)) {
            if (!s.native.frames.empty() &&
                (s.telemetry.crash_bt.size()>1 || s.native.images.empty()) &&
                !images.empty()) {
                s.native.frames.clear();
                s.native.images.clear();
            }
            if (s.native.frames.empty()) fallback_stack(s);
            if (!jit_dump_site.dump.empty()) {
                s.native.dump=move(jit_dump_site.dump);
                s.native.status="captured";
            }
        }
        if (s.dump_written && s.native.status.empty()) s.native.status="incomplete";
        if (!exited && can_dump && (hang || (!s.assertion.empty() && s.native.dump.empty() && s.native.status!="too-large")))
            capture_live_minidump(process.h,pid,s.native);
        if (!hang && s.native.dump.empty()) {
            const uint32_t eff_code = !s.exit_code.empty()
                ? static_cast<uint32_t>(strtoul(s.exit_code.c_str(), nullptr, 0))
                : code;
            const bool server_exit_six = !client && eff_code == 6u &&
                s.native.pc == 0 && !s.telemetry.crash_recorded &&
                (s.native.reason.empty() || s.native.reason == "0x00000006" || s.native.reason == "0x00000000");
            const bool native_fault = !server_exit_six &&
                (!s.native.reason.empty() || s.dump_written || s.telemetry.crash_recorded ||
                 ((((eff_code & 0xc0000000u) == 0xc0000000u) || eff_code == 0x80000003u) &&
                  eff_code != 0xc000013au && eff_code != 0xcfffffffu && eff_code != 0xffffffffu));
            if (native_fault) append_essential_images(s);
        }
    }
    uint32_t exit_code() const override { return code; }
    void cleanup() override {
        if (telemetry_file.empty()) return;
        if (page) { UnmapViewOfFile(page); page=nullptr; }
        if (map.h) { CloseHandle(map.h); map.h=nullptr; }
        Handle check{CreateFileW(telemetry_file.c_str(),GENERIC_READ|DELETE,
            FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr)};
        BY_HANDLE_FILE_INFORMATION a{}, b{};
        if (GetFileInformationByHandle(data.h,&a) && GetFileInformationByHandle(check.h,&b) &&
            a.dwVolumeSerialNumber==b.dwVolumeSerialNumber && a.nFileIndexHigh==b.nFileIndexHigh &&
            a.nFileIndexLow==b.nFileIndexLow) {
            FILE_DISPOSITION_INFO remove{TRUE};
            SetFileInformationByHandle(check.h,FileDispositionInfo,&remove,sizeof(remove));
        }
    }
};

unique_ptr<Process> make_process(uint32_t pid, bool client, const fs::path &log)
{
    return make_unique<WinProcess>(pid,client,log);
}
#endif
