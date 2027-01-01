#include "sj_updater_worker.hpp"
#include "sj_archive_min.h"
#include "sj_minisign.h"
#include "sj_updater.h"
#include "sj_updater_keys.h"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <winhttp.h>
#else
#include <dlfcn.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <linux/fs.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#if __has_include(<curl/curl.h>)
#include <curl/curl.h>
#else
struct curl_slist;
using CURL = void;
using CURLcode = int;
constexpr int CURLINFO_RESPONSE_CODE = 0x200002;
constexpr int CURLINFO_REDIRECT_URL = 0x10001f;
constexpr int CURLOPT_WRITEDATA = 10001;
constexpr int CURLOPT_URL = 10002;
constexpr int CURLOPT_TIMEOUT = 13;
constexpr int CURLOPT_LOW_SPEED_LIMIT = 19;
constexpr int CURLOPT_LOW_SPEED_TIME = 20;
constexpr int CURLOPT_USERAGENT = 10018;
constexpr int CURLOPT_FOLLOWLOCATION = 52;
constexpr int CURLOPT_MAXREDIRS = 68;
constexpr int CURLOPT_CONNECTTIMEOUT = 78;
constexpr int CURLOPT_NOSIGNAL = 99;
constexpr int CURLOPT_PROTOCOLS = 181;
constexpr int CURLOPT_REDIR_PROTOCOLS = 182;
constexpr int CURLOPT_NOPROXY = 10177;
constexpr int CURLOPT_WRITEFUNCTION = 20011;
constexpr long CURLPROTO_HTTPS = (1L << 1);
#endif
#endif

#ifndef SJ_RELEASE
#define SJ_RELEASE "1.3.2"
#endif

#ifndef _WIN32
extern "C" char **environ;
#endif

namespace {

constexpr size_t kMaxManifestBytes = 64u * 1024u;
constexpr size_t kMaxMinisigBytes  = 16u * 1024u;
constexpr unsigned kMaxRedirects = 5;
constexpr size_t kMaxArchiveBytes  = 32u * 1024u * 1024u;
constexpr uint64_t kRemoteThrottleSec = 1800u;
constexpr unsigned kSelfTestTimeoutMs = 5000u;

std::atomic<uint32_t> g_tmp_seq{0};

uint32_t current_pid_u32()
{
#ifdef _WIN32
    return static_cast<uint32_t>(GetCurrentProcessId());
#else
    return static_cast<uint32_t>(getpid());
#endif
}

uint64_t epoch_now_sec()
{
    auto now = std::chrono::system_clock::now().time_since_epoch();
    auto secs = std::chrono::duration_cast<std::chrono::seconds>(now).count();
    return secs > 0 ? static_cast<uint64_t>(secs) : 0u;
}

fs::path self_executable_path()
{
#ifdef _WIN32
    wchar_t buf[32768];
    DWORD n = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
    if (!n || n >= std::size(buf)) return {};
    return fs::path(buf);
#else
    char buf[4096];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n <= 0) return {};
    buf[n] = '\0';
    return fs::path(buf);
#endif
}

std::string trim_ascii(std::string s)
{
    while (!s.empty() && (s.back() == '\r' || s.back() == '\n' || s.back() == ' ' || s.back() == '\t'))
        s.pop_back();
    size_t i = 0;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n'))
        ++i;
    if (i > 0) s.erase(0, i);
    return s;
}

std::string lower_ascii(std::string s)
{
    for (char &c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool ends_with_ci(const std::string &s, const char *suffix)
{
    size_t slen = std::strlen(suffix);
    if (s.size() < slen) return false;
    for (size_t i = 0; i < slen; ++i) {
        char a = static_cast<char>(std::tolower(static_cast<unsigned char>(s[s.size() - slen + i])));
        char b = static_cast<char>(std::tolower(static_cast<unsigned char>(suffix[i])));
        if (a != b) return false;
    }
    return true;
}

bool is_executable_rel_path(const std::string &rel)
{
    return ends_with_ci(rel, ".so") ||
           ends_with_ci(rel, ".dll") ||
           ends_with_ci(rel, ".exe") ||
           ends_with_ci(rel, ".sh") ||
           ends_with_ci(rel, "starvejit-reporter") ||
           ends_with_ci(rel, "starvejit-dst-launch");
}

#ifdef _WIN32
constexpr DWORD kFileShare = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;

bool transient_file_error(DWORD error)
{
    return error == ERROR_ACCESS_DENIED || error == ERROR_SHARING_VIOLATION ||
           error == ERROR_LOCK_VIOLATION;
}

struct SharedFile {
    HANDLE handle = INVALID_HANDLE_VALUE;
    SharedFile(const fs::path &path, DWORD access, DWORD mode)
    {
        for (unsigned attempt = 0; ; ++attempt) {
            handle = CreateFileW(path.c_str(), access, kFileShare, nullptr, mode,
                                 FILE_ATTRIBUTE_NORMAL, nullptr);
            if (handle != INVALID_HANDLE_VALUE || attempt == 5 || !transient_file_error(GetLastError())) break;
            Sleep(2u << attempt);
        }
    }
    SharedFile(const SharedFile &) = delete;
    SharedFile &operator=(const SharedFile &) = delete;
    ~SharedFile() { if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle); }
};
#endif

bool read_file_capped(const fs::path &p, size_t max_bytes, std::vector<uint8_t> &out)
{
    out.clear();
#ifdef _WIN32
    SharedFile file(p, GENERIC_READ, OPEN_EXISTING);
    LARGE_INTEGER size;
    if (file.handle == INVALID_HANDLE_VALUE || !GetFileSizeEx(file.handle, &size) ||
        size.QuadPart < 0 || static_cast<uint64_t>(size.QuadPart) > max_bytes) return false;
    out.resize(static_cast<size_t>(size.QuadPart));
    DWORD got = 0;
    if (!out.empty() && (!ReadFile(file.handle, out.data(), static_cast<DWORD>(out.size()), &got, nullptr)
                         || got != out.size())) return false;
    uint8_t extra;
    return ReadFile(file.handle, &extra, 1, &got, nullptr) && !got;
#else
    std::error_code ec;
    if (!fs::is_regular_file(p, ec)) return false;
    uintmax_t fsz = fs::file_size(p, ec);
    if (ec || fsz > max_bytes) return false;
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    out.resize(static_cast<size_t>(fsz));
    if (fsz > 0 && !f.read(reinterpret_cast<char *>(out.data()), static_cast<std::streamsize>(fsz)))
        return false;
    return f.get() == EOF && !f.bad();
#endif
}

fs::path make_temp_sibling(const fs::path &dest)
{
    uint32_t seq = ++g_tmp_seq;
    std::string suffix = ".tmp." + std::to_string(current_pid_u32()) + "." + std::to_string(seq);
    fs::path tmp = dest;
    tmp += fs::u8path(suffix);
    return tmp;
}

bool atomic_replace_from_temp(const fs::path &tmp, const fs::path &dest, bool exec_mode, unsigned retry_ms = 0)
{
#ifdef _WIN32
    (void)exec_mode;
    unsigned waited = 0;
    for (;;) {
        if (MoveFileExW(tmp.c_str(), dest.c_str(),
                        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            return true;
        DWORD err = GetLastError();
        if (waited >= std::max(retry_ms, 100u) || !transient_file_error(err))
            return false;
        Sleep(50);
        waited += 50;
    }
#else
    (void)retry_ms;
    if (chmod(tmp.c_str(), exec_mode ? 0755 : 0644) != 0)
        return false;
    return ::rename(tmp.c_str(), dest.c_str()) == 0;
#endif
}

bool write_temp(const fs::path &tmp, const void *data, size_t len)
{
    bool ok;
#ifdef _WIN32
    {
        SharedFile file(tmp, GENERIC_WRITE, CREATE_NEW);
        if (file.handle == INVALID_HANDLE_VALUE) return false;
        DWORD wrote = 0;
        ok = (!len || (WriteFile(file.handle, data, static_cast<DWORD>(len), &wrote, nullptr) &&
                       wrote == len)) && FlushFileBuffers(file.handle);
    }
#else
    FILE *file = std::fopen(tmp.c_str(), "wbx");
    if (!file) return false;
    ok = !len || std::fwrite(data, 1, len, file) == len;
    if (std::fclose(file) != 0) ok = false;
#endif
    if (!ok) {
        std::error_code ec;
        fs::remove(tmp, ec);
    }
    return ok;
}

bool write_bytes_atomic(const fs::path &dest, const void *data, size_t len,
                        bool exec_mode = false, unsigned retry_ms = 0)
{
    std::error_code ec;
    if (dest.has_parent_path())
        fs::create_directories(dest.parent_path(), ec);
    if (ec) return false;
    fs::path tmp = make_temp_sibling(dest);
    if (!write_temp(tmp, data, len)) return false;
    if (!atomic_replace_from_temp(tmp, dest, exec_mode, retry_ms)) {
        fs::remove(tmp, ec);
        return false;
    }
    return true;
}

bool copy_file_atomic(const fs::path &src, const fs::path &dest,
                      bool exec_mode = false, unsigned retry_ms = 0)
{
    std::vector<uint8_t> buf;
    if (!read_file_capped(src, kMaxArchiveBytes, buf)) return false;
    return write_bytes_atomic(dest, buf.data(), buf.size(), exec_mode, retry_ms);
}

// Boot and all reporter entry points share publication/cleanup ownership.
struct UpdateLock {
    const intptr_t handle;
    explicit UpdateLock(const fs::path &dir) : handle(sj_updater_try_lock_utf8(dir.u8string().c_str())) {}
    UpdateLock(const UpdateLock &) = delete;
    UpdateLock &operator=(const UpdateLock &) = delete;
    ~UpdateLock() { sj_updater_unlock(handle); }
};

void worker_state(const fs::path &file, SjUpdaterState &st, const SjUpdaterState *changes = nullptr)
{
    if (!sj_updater_worker_state_utf8(file.u8string().c_str(), &st, changes))
        throw std::runtime_error("cannot read or commit updater.state");
}

void reject_version(const fs::path &file, SjUpdaterState &st, bool client, const char *version)
{
    SjUpdaterState change{};
    std::snprintf(client ? change.rejected_client : change.rejected_server,
                  sizeof(change.rejected_client), "%s", version);
    worker_state(file, st, &change);
}

bool verify_manifest(const std::vector<uint8_t> &json, const std::string &signature,
                     const fs::path &file, SjUpdaterState &st, SjUpdaterManifest &manifest)
{
    if (signature.empty() || signature.find('\0') != std::string::npos) return false;
    int revoked = st.primary_revoked;
    bool ok = sj_updater_verify_and_parse_manifest(json.data(), json.size(), signature.c_str(),
                                                   &revoked, &manifest) != 0;
    if (revoked && !st.primary_revoked) {
        SjUpdaterState change{};
        change.primary_revoked = 1;
        worker_state(file, st, &change);
    }
    return ok;
}

std::string determine_root_version(const fs::path &starvejit_dir, const SjUpdaterState &st)
{
    std::vector<uint8_t> raw;
    if (read_file_capped(starvejit_dir / "reporter.version", 256, raw) && !raw.empty()) {
        std::string v = trim_ascii(std::string(reinterpret_cast<const char *>(raw.data()), raw.size()));
        if (v.find('\0') == std::string::npos && sj_semver_is_valid(v.c_str()))
            return v;
    }
    if (sj_semver_is_valid(st.active_version))
        return st.active_version;
    if (sj_semver_is_valid(SJ_RELEASE))
        return SJ_RELEASE;
    return "0.0.0";
}

fs::path root_engine_binary(const fs::path &bin_dir)
{
#ifdef _WIN32
    return bin_dir / L"dbghelp.dll";
#else
    return bin_dir / "libstarvejit_dst.so";
#endif
}

fs::path infer_game_root(const fs::path &dir)
{
    if (dir.empty()) return {};
    std::string leaf = lower_ascii(dir.filename().u8string());
    if (leaf == "bin64" || leaf == "bin" || leaf == "linux64")
        return dir.parent_path();
    return dir;
}

struct WorkshopLocations {
    std::vector<fs::path> mod_dirs;
    std::vector<fs::path> acf_files;
};

WorkshopLocations discover_workshop_locations(const fs::path &bin_dir,
                                              const fs::path &target_game_exe,
                                              const fs::path &ugc_dir,
                                              const std::string &cluster,
                                              const std::string &shard)
{
    WorkshopLocations loc;
    auto add_mod = [&](const fs::path &p) {
        if (p.empty()) return;
        for (const auto &cur : loc.mod_dirs) {
            if (cur == p) return;
        }
        loc.mod_dirs.push_back(p);
    };
    auto add_acf = [&](const fs::path &p) {
        if (p.empty()) return;
        for (const auto &cur : loc.acf_files) {
            if (cur == p) return;
        }
        loc.acf_files.push_back(p);
    };

#ifdef SJ_TEST_FIXTURES
    if (const char *test_ws = std::getenv("SJ_TEST_WORKSHOP_DIR")) {
        if (*test_ws) {
            fs::path tw = fs::u8path(test_ws);
            add_mod(tw / SJ_UPDATER_WORKSHOP_ITEM_ID);
            add_mod(tw / (std::string("workshop-") + SJ_UPDATER_WORKSHOP_ITEM_ID));
            add_mod(tw);
            add_acf(tw.parent_path().parent_path() / ("appworkshop_" SJ_UPDATER_STEAM_APP_ID ".acf"));
            add_acf(tw / ("appworkshop_" SJ_UPDATER_STEAM_APP_ID ".acf"));
        }
    }
#endif

    if (!ugc_dir.empty()) {
        add_mod(ugc_dir / "content" / SJ_UPDATER_STEAM_APP_ID / SJ_UPDATER_WORKSHOP_ITEM_ID);
        add_mod(ugc_dir / SJ_UPDATER_WORKSHOP_ITEM_ID);
        add_mod(ugc_dir / (std::string("workshop-") + SJ_UPDATER_WORKSHOP_ITEM_ID));
        add_acf(ugc_dir / ("appworkshop_" SJ_UPDATER_STEAM_APP_ID ".acf"));
    }

    std::vector<fs::path> base_dirs;
    if (!bin_dir.empty()) base_dirs.push_back(bin_dir);
    if (!target_game_exe.empty() && target_game_exe.has_parent_path())
        base_dirs.push_back(target_game_exe.parent_path());

    for (const auto &bd : base_dirs) {
        fs::path game_root = infer_game_root(bd);
        if (game_root.empty()) continue;

        add_mod(game_root / "mods" / (std::string("workshop-") + SJ_UPDATER_WORKSHOP_ITEM_ID));

        if (!cluster.empty() && !shard.empty()) {
            fs::path ugc_base = game_root / "ugc_mods" / fs::u8path(cluster) / fs::u8path(shard);
            add_mod(ugc_base / "content" / SJ_UPDATER_STEAM_APP_ID / SJ_UPDATER_WORKSHOP_ITEM_ID);
            add_acf(ugc_base / ("appworkshop_" SJ_UPDATER_STEAM_APP_ID ".acf"));
        } else {
            for (const char *sh : {"Master", "Caves"}) {
                fs::path ugc_base = game_root / "ugc_mods" / "Cluster_1" / sh;
                add_mod(ugc_base / "content" / SJ_UPDATER_STEAM_APP_ID / SJ_UPDATER_WORKSHOP_ITEM_ID);
                add_acf(ugc_base / ("appworkshop_" SJ_UPDATER_STEAM_APP_ID ".acf"));
            }
            std::error_code ec;
            fs::path ugc_mods = game_root / "ugc_mods";
            if (fs::is_directory(ugc_mods, ec)) {
                size_t scanned = 0;
                for (fs::directory_iterator cit(ugc_mods, ec), cend;
                     !ec && cit != cend && scanned < 16; cit.increment(ec), ++scanned) {
                    if (!cit->is_directory(ec)) continue;
                    for (fs::directory_iterator sit(cit->path(), ec), send;
                         !ec && sit != send && scanned < 16; sit.increment(ec)) {
                        if (!sit->is_directory(ec)) continue;
                        add_mod(sit->path() / "content" / SJ_UPDATER_STEAM_APP_ID / SJ_UPDATER_WORKSHOP_ITEM_ID);
                        add_acf(sit->path() / ("appworkshop_" SJ_UPDATER_STEAM_APP_ID ".acf"));
                    }
                }
            }
        }

        // Standard Steam library sibling: <steamapps>/common/Don't Starve Together -> <steamapps>/workshop/...
        fs::path common_dir = game_root.parent_path();
        fs::path steamapps_dir = common_dir.parent_path();
        if (!common_dir.empty()) {
            add_mod(common_dir / "workshop" / "content" / SJ_UPDATER_STEAM_APP_ID / SJ_UPDATER_WORKSHOP_ITEM_ID);
            add_acf(common_dir / ("appworkshop_" SJ_UPDATER_STEAM_APP_ID ".acf"));
            add_acf(common_dir / "workshop" / ("appworkshop_" SJ_UPDATER_STEAM_APP_ID ".acf"));
        }
        if (!steamapps_dir.empty()) {
            add_mod(steamapps_dir / "workshop" / "content" / SJ_UPDATER_STEAM_APP_ID / SJ_UPDATER_WORKSHOP_ITEM_ID);
            add_acf(steamapps_dir / ("appworkshop_" SJ_UPDATER_STEAM_APP_ID ".acf"));
            add_acf(steamapps_dir / "workshop" / ("appworkshop_" SJ_UPDATER_STEAM_APP_ID ".acf"));
        }
    }
    return loc;
}

bool is_confirmed_workshop_unsubscribed(const SjUpdaterState &st, const WorkshopLocations &loc)
{
    if (std::strcmp(st.install_source, "workshop") != 0)
        return false;

    std::error_code ec;
    for (const auto &mdir : loc.mod_dirs) {
        if (fs::is_directory(mdir, ec))
            return false;
    }

    bool confirmed = false;
    for (const auto &acf : loc.acf_files) {
        if (!fs::exists(acf, ec)) {
            if (ec) return false;
            continue;
        }
        std::vector<uint8_t> raw;
        if (!read_file_capped(acf, 4u * 1024u * 1024u, raw) ||
            !sj_updater_acf_unsubscribed(raw.data(), raw.size())) return false;
        confirmed = true;
    }
    return confirmed;
}

// --- Self-test execution (in-process CLI handler & child spawner) -----------

int cmd_self_test(const std::vector<fs::path> &args)
{
    if (args.size() < 3) return 2;
    fs::path engine_path = args[2];
    fs::path target_exe;
    bool require_match = false;
    for (size_t i = 3; i < args.size(); ++i) {
        std::string s = args[i].u8string();
        if (s == "--require-match")
            require_match = true;
        else if (target_exe.empty())
            target_exe = args[i];
    }

    std::error_code ec;
    if (!fs::is_regular_file(engine_path, ec))
        return 1;
    fs::path abs_engine = fs::absolute(engine_path, ec);
    if (ec || abs_engine.empty())
        abs_engine = engine_path;
    std::string target_u8 = target_exe.empty() ? std::string{} : target_exe.u8string();

#ifdef _WIN32
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    abs_engine.make_preferred();
    fs::path temp_copy;
    HMODULE mod = LoadLibraryExW(abs_engine.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!mod) mod = LoadLibraryW(abs_engine.c_str());
    FARPROC sym = mod ? GetProcAddress(mod, "starvejit_engine_self_test") : nullptr;
    if (!sym && _wcsicmp(abs_engine.filename().c_str(), L"dbghelp.dll") == 0) {
        // Under Wine/Proton without per-app DllOverrides on StarveJITReporter.exe,
        // LoadLibrary("...\dbghelp.dll") resolves to Wine's builtin system32\dbghelp.dll.
        // Loading via a non-dbghelp filename bypasses Wine's builtin override cleanly.
        if (mod) {
            FreeLibrary(mod);
            mod = nullptr;
        }
        wchar_t tmp_dir[MAX_PATH];
        DWORD tn = GetTempPathW(MAX_PATH, tmp_dir);
        if (tn > 0 && tn < MAX_PATH) {
            temp_copy = fs::path(tmp_dir) /
                (L"starvejit_selftest_" + std::to_wstring(GetCurrentProcessId()) + L".dll");
            if (CopyFileW(abs_engine.c_str(), temp_copy.c_str(), TRUE)) {
                mod = LoadLibraryExW(temp_copy.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
                if (!mod) mod = LoadLibraryW(temp_copy.c_str());
                if (mod) sym = GetProcAddress(mod, "starvejit_engine_self_test");
            } else {
                temp_copy.clear();
            }
        }
    }
    if (!mod) {
        if (!temp_copy.empty()) DeleteFileW(temp_copy.c_str());
        return 1;
    }
    if (!sym) {
        FreeLibrary(mod);
        if (!temp_copy.empty()) DeleteFileW(temp_copy.c_str());
        return 2;
    }
    using SelfTestFn = int (*)(const char *);
    SelfTestFn fn = nullptr;
    static_assert(sizeof(fn) == sizeof(sym));
    std::memcpy(&fn, &sym, sizeof(fn));
    int rc = fn(target_u8.empty() ? nullptr : target_u8.c_str());
    FreeLibrary(mod);
    if (!temp_copy.empty()) DeleteFileW(temp_copy.c_str());
#else
    void *vm_handle = nullptr;
    fs::path sibling_vm = abs_engine.parent_path() / "libstarvejit.so";
    if (fs::is_regular_file(sibling_vm, ec)) {
        vm_handle = dlopen(sibling_vm.c_str(), RTLD_NOW | RTLD_GLOBAL);
        if (!vm_handle)
            return 1;
    }
    void *mod = dlopen(abs_engine.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!mod) {
        if (vm_handle) dlclose(vm_handle);
        return 1;
    }
    void *sym = dlsym(mod, "starvejit_engine_self_test");
    if (!sym) {
        dlclose(mod);
        if (vm_handle) dlclose(vm_handle);
        return 2;
    }
    using SelfTestFn = int (*)(const char *);
    SelfTestFn fn = nullptr;
    static_assert(sizeof(fn) == sizeof(sym));
    std::memcpy(&fn, &sym, sizeof(fn));
    int rc = fn(target_u8.empty() ? nullptr : target_u8.c_str());
    dlclose(mod);
    if (vm_handle) dlclose(vm_handle);
#endif

    if (rc == 2) return 0;
    if (rc == 1) return require_match ? SJ_UPDATER_SELF_TEST_NO_MATCH : 0;
    return 1;
}

#ifdef _WIN32
std::wstring quote_win32_arg(const std::wstring &arg)
{
    if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == std::wstring::npos)
        return arg;
    std::wstring out = L"\"";
    for (auto it = arg.begin(); ; ++it) {
        size_t bs = 0;
        while (it != arg.end() && *it == L'\\') {
            ++it;
            ++bs;
        }
        if (it == arg.end()) {
            out.append(bs * 2, L'\\');
            break;
        } else if (*it == L'"') {
            out.append(bs * 2 + 1, L'\\');
            out.push_back(L'"');
        } else {
            out.append(bs, L'\\');
            out.push_back(*it);
        }
    }
    out.push_back(L'"');
    return out;
}
#endif

int run_child_self_test(const fs::path &engine_bin,
                        const fs::path &target_game_exe,
                        bool require_match)
{
    std::error_code ec;
    if (!fs::is_regular_file(engine_bin, ec))
        return 1;
    fs::path self_exe = self_executable_path();
    if (self_exe.empty() || !fs::is_regular_file(self_exe, ec))
        return 1;

#ifdef _WIN32
    std::wstring cmd = quote_win32_arg(self_exe.wstring()) + L" --self-test " +
                       quote_win32_arg(engine_bin.wstring());
    if (!target_game_exe.empty())
        cmd += L" " + quote_win32_arg(target_game_exe.wstring());
    if (require_match)
        cmd += L" --require-match";

    std::vector<wchar_t> cmd_buf(cmd.begin(), cmd.end());
    cmd_buf.push_back(L'\0');

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(self_exe.c_str(), cmd_buf.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi))
        return 1;

    DWORD wait_rc = WaitForSingleObject(pi.hProcess, kSelfTestTimeoutMs);
    if (wait_rc != WAIT_OBJECT_0) {
        TerminateProcess(pi.hProcess, 99);
        WaitForSingleObject(pi.hProcess, 1000);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return 1;
    }
    DWORD exit_code = 1;
    BOOL got_code = GetExitCodeProcess(pi.hProcess, &exit_code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return got_code ? static_cast<int>(exit_code) : 1;
#else
    std::string exe_s = self_exe.string();
    std::string eng_s = engine_bin.string();
    std::string tgt_s = target_game_exe.string();

    std::vector<std::string> env_store;
    std::vector<char *> envp;
    if (environ) {
        for (char **e = environ; *e; ++e) {
            if (std::strncmp(*e, "LD_PRELOAD=", 11) != 0)
                env_store.emplace_back(*e);
        }
    }
    for (auto &s : env_store)
        envp.push_back(s.data());
    envp.push_back(nullptr);

    pid_t pid = ::fork();
    if (pid < 0) return 1;
    if (pid == 0) {
        int devnull = ::open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            if (devnull != STDIN_FILENO)  ::dup2(devnull, STDIN_FILENO);
            if (devnull != STDOUT_FILENO) ::dup2(devnull, STDOUT_FILENO);
            if (devnull != STDERR_FILENO) ::dup2(devnull, STDERR_FILENO);
            if (devnull > STDERR_FILENO)  ::close(devnull);
        }
        char *argv[6];
        int argc = 0;
        argv[argc++] = const_cast<char *>(exe_s.c_str());
        argv[argc++] = const_cast<char *>("--self-test");
        argv[argc++] = const_cast<char *>(eng_s.c_str());
        if (!tgt_s.empty())
            argv[argc++] = const_cast<char *>(tgt_s.c_str());
        if (require_match)
            argv[argc++] = const_cast<char *>("--require-match");
        argv[argc] = nullptr;
        ::execve(exe_s.c_str(), argv, envp.data());
        ::_exit(127);
    }

    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(kSelfTestTimeoutMs);
    for (;;) {
        int status = 0;
        pid_t w = ::waitpid(pid, &status, WNOHANG);
        if (w == pid)
            return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
        if (w < 0 && errno != EINTR)
            return 1;
        if (std::chrono::steady_clock::now() >= deadline) {
            ::kill(pid, SIGKILL);
            while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
            return 1;
        }
        struct timespec ts{0, 10 * 1000 * 1000};
        ::nanosleep(&ts, nullptr);
    }
#endif
}

bool requires_target_match(const fs::path &bin_dir,
                           const fs::path &starvejit_dir,
                           const std::string &current_root_ver,
                           const std::string &current_best_ver,
                           const fs::path &target_game_exe)
{
    std::error_code ec;
    if (target_game_exe.empty() || !fs::is_regular_file(target_game_exe, ec))
        return false;
    // Only a healthy baseline can establish that the target was unsupported.
    // A failed probe still allows repair by a positively matching candidate.
    if (run_child_self_test(root_engine_binary(bin_dir), target_game_exe, true) !=
        SJ_UPDATER_SELF_TEST_NO_MATCH) return true;
    if (sj_semver_cmp(current_best_ver.c_str(), current_root_ver.c_str()) <= 0) return false;
    return run_child_self_test(root_engine_binary(starvejit_dir / "engines" / fs::u8path(current_best_ver)),
                               target_game_exe, true) != SJ_UPDATER_SELF_TEST_NO_MATCH;
}

// Infer the target for post-exit sync and launchers without an explicit path.
fs::path game_executable(const fs::path &bin_dir, bool client)
{
#ifdef _WIN32
    return bin_dir / (client ? L"dontstarve_steam_x64.exe" : L"dontstarve_dedicated_server_nullrenderer_x64.exe");
#else
    (void)client;
    return bin_dir / "dontstarve_dedicated_server_nullrenderer_x64";
#endif
}

// --- Manifest verification & staging helpers --------------------------------

const SjManifestPlatform &select_manifest_platform(const SjUpdaterManifest &m)
{
#ifdef _WIN32
    return m.win64;
#else
    return m.linux64;
#endif
}

bool verify_staged_files_on_disk(const fs::path &staging_dir, const SjManifestPlatform &plat)
{
    if (!plat.present || plat.file_count == 0 || plat.file_count > SJ_UPDATER_MAX_FILES)
        return false;
    bool engine = false;
#ifndef _WIN32
    bool vm = false;
#endif
    for (size_t i = 0; i < plat.file_count; ++i) {
        const SjManifestFile &mf = plat.files[i];
        if (root_engine_binary({}) == fs::u8path(mf.rel_path)) engine = true;
#ifndef _WIN32
        if (!std::strcmp(mf.rel_path, "libstarvejit.so")) vm = true;
#endif
        if (!sj_archive_path_is_safe(mf.rel_path) || mf.size > kMaxArchiveBytes)
            return false;
        std::vector<uint8_t> data;
        if (!read_file_capped(staging_dir / fs::u8path(mf.rel_path), static_cast<size_t>(mf.size), data))
            return false;
        if (data.size() != mf.size)
            return false;
        uint8_t digest[64];
        sj_sha512(data.data(), data.size(), digest);
        if (!sj_sha512_hex_eq(digest, mf.sha512))
            return false;
    }
#ifndef _WIN32
    std::error_code ec;
    if (!vm && (fs::exists(staging_dir / "libstarvejit.so", ec) || ec)) return false;
#endif
    return engine;
}

/* Before loading any staged module in a child, authenticate the version
   directory and exactly the files that would be copied into the root. */
std::vector<std::string> collect_promotable_rel_paths(const fs::path &dir, SjUpdaterState &st,
                                                      const fs::path &state_file)
{
    std::vector<uint8_t> json, sig;
    if (!read_file_capped(dir / "manifest.json", kMaxManifestBytes, json) ||
        !read_file_capped(dir / "manifest.json.minisig", kMaxMinisigBytes, sig)) return {};
    SjUpdaterManifest manifest{};
    if (!verify_manifest(json, std::string(sig.begin(), sig.end()), state_file, st, manifest) ||
        dir.filename().u8string() != manifest.version) return {};
    const auto &plat = select_manifest_platform(manifest);
    if (!verify_staged_files_on_disk(dir, plat)) return {};
    std::vector<std::string> files;
    for (size_t i = 0; i < plat.file_count; ++i) files.emplace_back(plat.files[i].rel_path);
    return files;
}

std::string find_best_staged_version(const fs::path &starvejit_dir,
                                     const std::string &floor_ver, const char *rejected_ver,
                                     SjUpdaterState &st, const fs::path &state_file)
{
    std::string best = floor_ver;
    std::error_code ec;
    for (fs::directory_iterator it(starvejit_dir / "engines", ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_directory(ec)) continue;
        std::string ver = it->path().filename().u8string();
        if (!sj_semver_is_valid(ver.c_str()) || sj_semver_cmp(ver.c_str(), floor_ver.c_str()) <= 0) continue;
        int revoked = st.primary_revoked;
        auto files = collect_promotable_rel_paths(it->path(), st, state_file);
        if (revoked != st.primary_revoked) best = floor_ver;
        if (files.empty() || ver == rejected_ver) continue;
        if (sj_semver_cmp(ver.c_str(), best.c_str()) > 0) best = ver;
    }
    return best;
}

bool finalize_and_promote_staging(const fs::path &starvejit_dir,
                                  const fs::path &staging_dir,
                                  const std::string &ver,
                                  const SjManifestPlatform &plat,
                                  const std::vector<uint8_t> &manifest_bytes,
                                  const std::string &minisig_text,
                                  const fs::path &target_game_exe,
                                  bool require_target_match,
                                  bool &out_self_test_failed)
{
    out_self_test_failed = false;
    std::error_code ec;
    if (!verify_staged_files_on_disk(staging_dir, plat)) {
        fs::remove_all(staging_dir, ec);
        return false;
    }

#ifdef _WIN32
    fs::path staged_dll = staging_dir / L"dbghelp.dll";
    fs::path chained_dll = staging_dir / L"starvejit_engine.dll";
    if (fs::is_regular_file(staged_dll, ec)) {
        if (!copy_file_atomic(staged_dll, chained_dll, true)) {
            fs::remove_all(staging_dir, ec);
            return false;
        }
    }
#endif

    if (!write_bytes_atomic(staging_dir / "manifest.json", manifest_bytes.data(), manifest_bytes.size()) ||
        !write_bytes_atomic(staging_dir / "manifest.json.minisig", minisig_text.data(), minisig_text.size())) {
        fs::remove_all(staging_dir, ec);
        return false;
    }

    fs::path test_bin = root_engine_binary(staging_dir);
    if (run_child_self_test(test_bin, target_game_exe, require_target_match) != 0) {
        out_self_test_failed = true;
        fs::remove_all(staging_dir, ec);
        return false;
    }

    fs::path engines_dir = starvejit_dir / "engines";
    fs::create_directories(engines_dir, ec);
    fs::path dest_dir = engines_dir / fs::u8path(ver);
    if (ec || fs::exists(dest_dir, ec) || ec) {
        fs::remove_all(staging_dir, ec);
        return false;
    }
#ifdef _WIN32
    for (unsigned attempt = 0; ; ++attempt) {
        if (MoveFileExW(staging_dir.c_str(), dest_dir.c_str(), MOVEFILE_WRITE_THROUGH)) return true;
        if (attempt == 5 || !transient_file_error(GetLastError())) {
            fs::remove_all(staging_dir, ec);
            return false;
        }
        Sleep(2u << attempt);
    }
#else
    fs::rename(staging_dir, dest_dir, ec);
    if (ec) {
        fs::remove_all(staging_dir, ec);
        return false;
    }
    return true;
#endif
}

struct FoundWorkshopRelease {
    fs::path mod_dir;
    SjUpdaterManifest manifest{};
    std::vector<uint8_t> json_bytes;
    std::string minisig_text;
};

bool find_newer_local_workshop_release(const WorkshopLocations &loc,
                                       const std::string &min_exclusive_ver,
                                       const char *rejected_ver,
                                       const fs::path &state_file,
                                       SjUpdaterState &st,
                                       FoundWorkshopRelease &out)
{
    bool found = false;
    std::string best_ver = min_exclusive_ver;
    std::error_code ec;

    for (const auto &mdir : loc.mod_dirs) {
        if (!fs::is_directory(mdir, ec)) continue;
        std::vector<uint8_t> jbytes, sbytes;
        if (!read_file_capped(mdir / "manifest.json", kMaxManifestBytes, jbytes) ||
            !read_file_capped(mdir / "manifest.json.minisig", kMaxMinisigBytes, sbytes))
            continue;
        std::string stext(sbytes.begin(), sbytes.end());
        bool was_revoked = st.primary_revoked;
        SjUpdaterManifest m{};
        bool ok = verify_manifest(jbytes, stext, state_file, st, m);
        if (!was_revoked && st.primary_revoked) {
            // Discard any earlier primary-signed choice, even if this spare
            // announcement is for a different platform or malformed JSON.
            best_ver = min_exclusive_ver;
            found = false;
        }
        if (!ok) continue;

        const SjManifestPlatform &plat = select_manifest_platform(m);
        if (!plat.present || plat.file_count == 0) continue;
        if (rejected_ver && rejected_ver[0] && std::strcmp(m.version, rejected_ver) == 0)
            continue;
        if (sj_semver_cmp(m.version, best_ver.c_str()) <= 0)
            continue;

        best_ver = m.version;
        out.mod_dir = mdir;
        out.manifest = m;
        out.json_bytes = std::move(jbytes);
        out.minisig_text = std::move(stext);
        found = true;
    }
    return found;
}

bool stage_from_local_workshop(const fs::path &starvejit_dir,
                               const FoundWorkshopRelease &ws,
                               const fs::path &target_game_exe,
                               bool require_target_match,
                               bool &out_self_test_failed)
{
    out_self_test_failed = false;
    const SjManifestPlatform &plat = select_manifest_platform(ws.manifest);
    std::string ver = ws.manifest.version;
    fs::path staging_dir = starvejit_dir / ".staging" / fs::u8path(ver);
    std::error_code ec;
    fs::remove_all(staging_dir, ec);
    if (ec || !fs::create_directories(staging_dir, ec)) return false;

#ifdef _WIN32
    const char *plat_subdir = "bin64";
#else
    const char *plat_subdir = "linux64";
#endif

    for (size_t i = 0; i < plat.file_count; ++i) {
        const SjManifestFile &mf = plat.files[i];
        if (!sj_archive_path_is_safe(mf.rel_path) || mf.size > kMaxArchiveBytes) {
            fs::remove_all(staging_dir, ec);
            return false;
        }
        fs::path src = ws.mod_dir / plat_subdir / fs::u8path(mf.rel_path);
        if (!fs::is_regular_file(src, ec))
            src = ws.mod_dir / fs::u8path(mf.rel_path);
        std::vector<uint8_t> data;
        if (!read_file_capped(src, static_cast<size_t>(mf.size), data) || data.size() != mf.size) {
            fs::remove_all(staging_dir, ec);
            return false;
        }
        uint8_t digest[64];
        sj_sha512(data.data(), data.size(), digest);
        if (!sj_sha512_hex_eq(digest, mf.sha512)) {
            fs::remove_all(staging_dir, ec);
            return false;
        }
        std::string rel_s(mf.rel_path);
        if (!write_bytes_atomic(staging_dir / fs::u8path(rel_s), data.data(), data.size(),
                                is_executable_rel_path(rel_s))) {
            fs::remove_all(staging_dir, ec);
            return false;
        }
    }

    return finalize_and_promote_staging(
        starvejit_dir, staging_dir, ver, plat,
        ws.json_bytes, ws.minisig_text,
        target_game_exe, require_target_match, out_self_test_failed);
}

// --- Archive extraction callback --------------------------------------------

struct ArchiveExtractCtx {
    fs::path staging_dir;
    const SjManifestPlatform *plat = nullptr;
    bool seen[SJ_UPDATER_MAX_FILES]{};
};

int on_archive_entry(const char *rel_path, const uint8_t *data, size_t size, void *ud)
{
    if (!rel_path || !sj_archive_path_is_safe(rel_path))
        return -1;
    auto *ctx = static_cast<ArchiveExtractCtx *>(ud);
    const SjManifestPlatform &plat = *ctx->plat;
    const char *stripped = sj_archive_strip_top_dir(rel_path);
    if (stripped && (!stripped[0] || !sj_archive_path_is_safe(stripped)))
        return -1;

    size_t idx = 0;
    for (; idx < plat.file_count; ++idx) {
        if (std::strcmp(rel_path, plat.files[idx].rel_path) == 0 ||
            (stripped && std::strcmp(stripped, plat.files[idx].rel_path) == 0)) break;
    }
    if (idx == plat.file_count) return 0; // Unmanifested documentation.

    if (ctx->seen[idx])
        return -2; // Reject duplicate manifested entry.
    const SjManifestFile &mf = plat.files[idx];
    if (size != mf.size)
        return -3;
    uint8_t digest[64];
    sj_sha512(data, size, digest);
    if (!sj_sha512_hex_eq(digest, mf.sha512))
        return -4;

    std::string rel_s(mf.rel_path);
    if (!write_bytes_atomic(ctx->staging_dir / fs::u8path(rel_s), data, size,
                            is_executable_rel_path(rel_s)))
        return -5;
    ctx->seen[idx] = true;
    return 0;
}

bool stage_from_archive_bytes(const fs::path &starvejit_dir,
                              const SjUpdaterManifest &manifest,
                              const std::vector<uint8_t> &archive_bytes,
                              const std::vector<uint8_t> &manifest_bytes,
                              const std::string &minisig_text,
                              const fs::path &target_game_exe,
                              bool require_target_match,
                              bool &out_self_test_failed)
{
    out_self_test_failed = false;
    const SjManifestPlatform &plat = select_manifest_platform(manifest);
    if (!plat.present || plat.file_count == 0 || archive_bytes.size() != plat.archive_size)
        return false;

    uint8_t arch_digest[64];
    sj_sha512(archive_bytes.data(), archive_bytes.size(), arch_digest);
    if (!sj_sha512_hex_eq(arch_digest, plat.archive_sha512))
        return false;

    std::string ver = manifest.version;
    fs::path staging_dir = starvejit_dir / ".staging" / fs::u8path(ver);
    std::error_code ec;
    fs::remove_all(staging_dir, ec);
    if (ec || !fs::create_directories(staging_dir, ec)) return false;

    ArchiveExtractCtx ctx;
    ctx.staging_dir = staging_dir;
    ctx.plat = &plat;

#ifdef _WIN32
    int arc_rc = sj_zip_iterate(archive_bytes.data(), archive_bytes.size(), on_archive_entry, &ctx);
#else
    int arc_rc = sj_targz_iterate(archive_bytes.data(), archive_bytes.size(), on_archive_entry, &ctx);
#endif
    if (arc_rc != 0) {
        fs::remove_all(staging_dir, ec);
        return false;
    }
    for (size_t i = 0; i < plat.file_count; ++i) {
        if (!ctx.seen[i]) {
            fs::remove_all(staging_dir, ec);
            return false;
        }
    }

    return finalize_and_promote_staging(
        starvejit_dir, staging_dir, ver, plat,
        manifest_bytes, minisig_text,
        target_game_exe, require_target_match, out_self_test_failed);
}

// --- HTTPS GET Transport (WinHTTP on _WIN32 / dynamic libcurl on Linux) -----

#ifdef _WIN32
struct WinHttpHandle {
    HINTERNET h = nullptr;
    ~WinHttpHandle() { if (h) WinHttpCloseHandle(h); }
};

bool http_request(const std::string &url, size_t max_bytes, bool allow_loopback_http,
                  std::vector<uint8_t> &out, long &out_status, std::string &redirect)
{
    out.clear();
    out_status = 0;
    int wlen = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, url.data(),
                                   static_cast<int>(url.size()), nullptr, 0);
    if (wlen <= 0) return false;
    std::wstring wurl(static_cast<size_t>(wlen), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, url.data(),
                        static_cast<int>(url.size()), wurl.data(), wlen);

    wchar_t host_buf[256]{};
    std::vector<wchar_t> path_buf(wurl.size() + 16, L'\0');
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    uc.lpszHostName = host_buf;
    uc.dwHostNameLength = static_cast<DWORD>(std::size(host_buf));
    uc.lpszUrlPath = path_buf.data();
    uc.dwUrlPathLength = static_cast<DWORD>(path_buf.size());
    if (!WinHttpCrackUrl(wurl.c_str(), static_cast<DWORD>(wurl.size()), 0, &uc))
        return false;

    std::wstring host(uc.lpszHostName, uc.dwHostNameLength);
    std::wstring path(uc.lpszUrlPath, uc.dwUrlPathLength);
    if (path.empty()) path = L"/";

    bool is_https = (uc.nScheme == INTERNET_SCHEME_HTTPS);
    bool is_loopback = (uc.nScheme == INTERNET_SCHEME_HTTP && host == L"127.0.0.1");
    if (!is_https && !(allow_loopback_http && is_loopback))
        return false;

    WinHttpHandle session{WinHttpOpen(
        L"starvejit-updater/" SJ_RELEASE,
        is_loopback ? WINHTTP_ACCESS_TYPE_NO_PROXY : WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0)};
    if (!session.h) {
        session.h = WinHttpOpen(L"starvejit-updater/" SJ_RELEASE,
                                WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    }
    if (!session.h || !WinHttpSetTimeouts(session.h, 10000, 10000, 10000, 10000))
        return false;

    WinHttpHandle conn{WinHttpConnect(session.h, host.c_str(), uc.nPort, 0)};
    if (!conn.h) return false;

    WinHttpHandle req{WinHttpOpenRequest(
        conn.h, L"GET", path.c_str(), nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
        is_https ? WINHTTP_FLAG_SECURE : 0)};
    if (!req.h) return false;

    DWORD policy = is_https ? WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP
                            : WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    DWORD max_redirs = kMaxRedirects;
    if (!WinHttpSetOption(req.h, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof(policy)))
        return false;
    if (!WinHttpSetOption(req.h, WINHTTP_OPTION_MAX_HTTP_AUTOMATIC_REDIRECTS, &max_redirs, sizeof(max_redirs)))
        return false;

    if (!WinHttpSendRequest(req.h, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                             WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(req.h, nullptr))
        return false;

    DWORD status = 0, sz = sizeof(status);
    if (!WinHttpQueryHeaders(req.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz, WINHTTP_NO_HEADER_INDEX))
        return false;
    out_status = static_cast<long>(status);
#ifdef SJ_TEST_FIXTURES
    if (is_loopback && status >= 300 && status < 400) {
        wchar_t loc[4096];
        sz = sizeof(loc);
        if (WinHttpQueryHeaders(req.h, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX,
                                loc, &sz, WINHTTP_NO_HEADER_INDEX))
            redirect = fs::path(loc).u8string();
    }
#else
    (void)redirect;
#endif
    if (status != 200)
        return false;

    uint8_t chunk[32768];
    for (;;) {
        DWORD got = 0;
        if (!WinHttpReadData(req.h, chunk, sizeof(chunk), &got))
            return false;
        if (got == 0)
            break;
        if (got > max_bytes || out.size() > max_bytes - got) {
            out.clear();
            return false;
        }
        out.insert(out.end(), chunk, chunk + got);
    }
    return true;
}
#else
struct CurlWriteSink {
    std::vector<uint8_t> *buf = nullptr;
    size_t max_bytes = 0;
    bool overflow = false;
};

size_t curl_write_cb(char *ptr, size_t size, size_t nmemb, void *userdata)
{
    if (!nmemb || !size) return 0;
    if (size > SIZE_MAX / nmemb) return 0;
    size_t total = size * nmemb;
    auto *sink = static_cast<CurlWriteSink *>(userdata);
    if (total > sink->max_bytes || sink->buf->size() > sink->max_bytes - total) {
        sink->overflow = true;
        return 0;
    }
    const auto *bytes = reinterpret_cast<const uint8_t *>(ptr);
    try {
        sink->buf->insert(sink->buf->end(), bytes, bytes + total);
    } catch (const std::bad_alloc &) {
        return 0; // Never propagate exceptions across libcurl's C stack.
    }
    return total;
}

struct DynamicCurl {
    void *lib = nullptr;
    CURL *(*init)() = nullptr;
    CURLcode (*perform)(CURL *) = nullptr;
    void (*cleanup)(CURL *) = nullptr;
    CURLcode (*setopt)(CURL *, int, ...) = nullptr;
    CURLcode (*getinfo)(CURL *, int, ...) = nullptr;
    bool ready = false;

    DynamicCurl()
    {
        for (const char *name : {"libcurl.so.4", "libcurl-gnutls.so.4"}) {
            lib = dlopen(name, RTLD_NOW | RTLD_LOCAL);
            if (lib) break;
        }
        if (!lib) return;
#define SJ_RESOLVE_CURL(fn, sym) \
        fn = reinterpret_cast<decltype(fn)>(dlsym(lib, sym)); \
        if (!fn) return
        SJ_RESOLVE_CURL(init, "curl_easy_init");
        SJ_RESOLVE_CURL(perform, "curl_easy_perform");
        SJ_RESOLVE_CURL(cleanup, "curl_easy_cleanup");
        SJ_RESOLVE_CURL(setopt, "curl_easy_setopt");
        SJ_RESOLVE_CURL(getinfo, "curl_easy_getinfo");
#undef SJ_RESOLVE_CURL
        ready = true;
    }

    ~DynamicCurl()
    {
        if (lib) dlclose(lib);
    }
};

bool http_request(const std::string &url, size_t max_bytes, bool allow_loopback_http,
                  std::vector<uint8_t> &out, long &out_status, std::string &redirect)
{
    out.clear();
    out_status = 0;
    static DynamicCurl curl;
    if (!curl.ready) return false;
    CURL *c = curl.init();
    if (!c) return false;

    constexpr int kCurlOptProtocols = 181;
    constexpr int kCurlOptRedirProtocols = 182;
    constexpr long kCurlProtoHttps = (1L << 1);
    constexpr long kCurlProtoHttp = 1L;
    CurlWriteSink sink{&out, max_bytes, false};
    long timeout_sec = (max_bytes > 1024u * 1024u) ? 120L : 20L;
    bool ok = !curl.setopt(c, CURLOPT_URL, url.c_str()) &&
              !curl.setopt(c, CURLOPT_NOSIGNAL, 1L) &&
              !curl.setopt(c, CURLOPT_CONNECTTIMEOUT, 10L) &&
              !curl.setopt(c, CURLOPT_TIMEOUT, timeout_sec) &&
              !curl.setopt(c, CURLOPT_LOW_SPEED_LIMIT, 1024L) &&
              !curl.setopt(c, CURLOPT_LOW_SPEED_TIME, 10L) &&
              (!allow_loopback_http || !curl.setopt(c, CURLOPT_NOPROXY, "*")) &&
              !curl.setopt(c, CURLOPT_FOLLOWLOCATION, allow_loopback_http ? 0L : 1L) &&
              !curl.setopt(c, CURLOPT_MAXREDIRS, static_cast<long>(kMaxRedirects)) &&
              !curl.setopt(c, kCurlOptProtocols, allow_loopback_http ? kCurlProtoHttp : kCurlProtoHttps) &&
              !curl.setopt(c, kCurlOptRedirProtocols, kCurlProtoHttps) &&
              !curl.setopt(c, CURLOPT_USERAGENT, "starvejit-updater/" SJ_RELEASE) &&
              !curl.setopt(c, CURLOPT_WRITEFUNCTION, curl_write_cb) &&
              !curl.setopt(c, CURLOPT_WRITEDATA, &sink) &&
              !curl.perform(c) &&
              !sink.overflow;
    if (ok) ok = !curl.getinfo(c, CURLINFO_RESPONSE_CODE, &out_status);
#ifdef SJ_TEST_FIXTURES
    if (ok && allow_loopback_http && out_status >= 300 && out_status < 400) {
        char *location = nullptr;
        if (!curl.getinfo(c, CURLINFO_REDIRECT_URL, &location) && location) redirect = location;
    }
#else
    (void)redirect;
#endif
    curl.cleanup(c);
    if (!ok || out_status != 200) {
        out.clear();
        return false;
    }
    return true;
}
#endif

bool http_get_bytes(const std::string &url, size_t max_bytes, bool allow_loopback_http,
                    std::vector<uint8_t> &out, long &status)
{
    std::string redirect;
#ifdef SJ_TEST_FIXTURES
    if (allow_loopback_http) {
        constexpr std::string_view prefix = "http://127.0.0.1:";
        std::string current = url;
        for (unsigned hop = 0; hop <= kMaxRedirects; ++hop) {
            if (current.compare(0, prefix.size(), prefix) != 0 ||
                current.find_first_of("\r\n\\") != std::string::npos) return false;
            size_t slash = current.find('/', prefix.size());
            if (slash == std::string::npos) return false;
            unsigned port = 0;
            auto result = std::from_chars(current.data() + prefix.size(), current.data() + slash, port);
            if (result.ec != std::errc() || result.ptr != current.data() + slash ||
                port == 0 || port > 65535u) return false;
            redirect.clear();
            if (http_request(current, max_bytes, true, out, status, redirect)) return true;
            if (redirect.empty() || (status != 301 && status != 302 && status != 303 &&
                                     status != 307 && status != 308)) return false;
            current = redirect.front() == '/' ? current.substr(0, slash) + redirect : redirect;
        }
        return false;
    }
#else
    (void)allow_loopback_http;
#endif
    return url.compare(0, 8, "https://") == 0 &&
           http_request(url, max_bytes, false, out, status, redirect);
}

// --- Status Output, Root Sync & Cleanup -------------------------------------

bool is_all_digits(const std::string &s)
{
    if (s.empty()) return false;
    for (char c : s) {
        if (c < '0' || c > '9') return false;
    }
    return true;
}

void publish_single_unsafedata_status(const fs::path &unsafedata_dir,
                                      const std::string &payload)
{
    if (unsafedata_dir.empty())
        return;
    std::error_code ec;
    fs::file_status st = fs::symlink_status(unsafedata_dir, ec);
    if (!ec && fs::is_symlink(st))
        return;
    if (!fs::exists(unsafedata_dir, ec)) {
        fs::path parent = unsafedata_dir.parent_path();
        if (parent.empty() || !fs::is_directory(parent, ec) ||
            fs::is_symlink(fs::symlink_status(parent, ec)))
            return;
        fs::create_directories(unsafedata_dir, ec);
        if (ec) return;
    }
    if (fs::is_directory(unsafedata_dir, ec)) {
        fs::path out_file = unsafedata_dir / "starvejit_updater_status.txt";
        fs::file_status fst = fs::symlink_status(out_file, ec);
        if (!fs::is_symlink(fst) && !write_bytes_atomic(out_file, payload.data(), payload.size()))
            std::fprintf(stderr, "StarveJIT could not publish client update status\n");
    }
}

template <typename Fn>
void for_each_klei_conf_unsafedata(const fs::path &klei_conf_dir, Fn &&fn)
{
    if (klei_conf_dir.empty())
        return;
    std::error_code ec;
    fs::file_status st = fs::symlink_status(klei_conf_dir, ec);
    if (ec || fs::is_symlink(st) || !fs::is_directory(st))
        return;

    auto visit_client_save = [&](const fs::path &cs) {
        std::error_code cs_ec;
        fs::file_status cs_st = fs::symlink_status(cs, cs_ec);
        if (!cs_ec && !fs::is_symlink(cs_st) && fs::is_directory(cs_st))
            fn(cs / "unsafedata");
    };

    visit_client_save(klei_conf_dir / "client_save");
    for (fs::directory_iterator it(klei_conf_dir, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code e2;
        fs::file_status dst = it->symlink_status(e2);
        if (e2 || fs::is_symlink(dst) || !fs::is_directory(dst))
            continue;
        if (is_all_digits(it->path().filename().u8string()))
            visit_client_save(it->path() / "client_save");
    }
}

void clear_klei_conf_status_files(const fs::path &klei_conf_dir)
{
    for_each_klei_conf_unsafedata(klei_conf_dir, [](const fs::path &ud) {
        std::error_code ec;
        fs::file_status ud_st = fs::symlink_status(ud, ec);
        if (ec || fs::is_symlink(ud_st) || !fs::is_directory(ud_st))
            return;
        fs::path f = ud / "starvejit_updater_status.txt";
        fs::file_status fst = fs::symlink_status(f, ec);
        if (!ec && !fs::is_symlink(fst) && fs::is_regular_file(fst))
            fs::remove(f, ec);
    });
}

void write_updater_status_files(const fs::path &starvejit_dir,
                                const fs::path &unsafedata_dir,
                                const fs::path &klei_conf_dir,
                                bool is_client,
                                const std::string &ready_version)
{
    if (!sj_semver_is_valid(ready_version.c_str()))
        return;
    std::string payload = "ready_version=" + ready_version + "\n";
    if (!write_bytes_atomic(starvejit_dir / "updater_status.txt", payload.data(), payload.size()))
        std::fprintf(stderr, "StarveJIT could not publish updater status\n");

    if (is_client) {
        if (!unsafedata_dir.empty())
            publish_single_unsafedata_status(unsafedata_dir, payload);
        if (!klei_conf_dir.empty()) {
            for_each_klei_conf_unsafedata(klei_conf_dir, [&](const fs::path &ud) {
                publish_single_unsafedata_status(ud, payload);
            });
        }
    }
}

void sweep_trash_and_superseded(const fs::path &starvejit_dir, const std::string &keep_min_ver)
{
    std::error_code ec;
    fs::path trash_dir = starvejit_dir / ".trash";
    if (fs::is_directory(trash_dir, ec)) {
        for (fs::directory_iterator it(trash_dir, ec), end; !ec && it != end; it.increment(ec)) {
            std::string name = it->path().filename().u8string();
            if (name.rfind("reporter.", 0) == 0 && ends_with_ci(name, ".old") && it->is_regular_file(ec))
                fs::remove(it->path(), ec);
        }
    }

    fs::path staging_root = starvejit_dir / ".staging";
    if (fs::is_directory(staging_root, ec)) {
        for (fs::directory_iterator it(staging_root, ec), end; !ec && it != end; it.increment(ec)) {
            std::string name = it->path().filename().u8string();
            auto dot = name.rfind('.');
            bool boot_stage = dot != std::string::npos && dot + 1 < name.size() &&
                              name.find_first_not_of("0123456789", dot + 1) == std::string::npos &&
                              sj_semver_is_valid(name.substr(0, dot).c_str());
            if (boot_stage || sj_semver_is_valid(name.c_str())) fs::remove_all(it->path(), ec);
        }
    }

    if (!sj_semver_is_valid(keep_min_ver.c_str()))
        return;
    SjUpdaterState state;
    worker_state(starvejit_dir / "updater.state", state);
    fs::path engines_dir = starvejit_dir / "engines";
    if (fs::is_directory(engines_dir, ec)) {
        for (fs::directory_iterator it(engines_dir, ec), end; !ec && it != end; it.increment(ec)) {
            std::string ver = it->path().filename().u8string();
            if (sj_semver_is_valid(ver.c_str()) &&
                ver != state.pending_server_ver && ver != state.pending_client_ver &&
                sj_semver_cmp(ver.c_str(), keep_min_ver.c_str()) < 0) {
                fs::remove_all(it->path(), ec);
            }
        }
    }
}

#ifdef _WIN32
bool wait_until_dbghelp_unlocked_win32(const fs::path &dll_path, unsigned retry_ms)
{
    unsigned waited = 0;
    for (;;) {
        DWORD attr = GetFileAttributesW(dll_path.c_str());
        if (attr == INVALID_FILE_ATTRIBUTES)
            return true;
        HANDLE h = CreateFileW(dll_path.c_str(),
                               GENERIC_READ | GENERIC_WRITE | DELETE,
                               0, nullptr, OPEN_EXISTING,
                               FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            CloseHandle(h);
            return true;
        }
        DWORD err = GetLastError();
        if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND)
            return true;
        if (waited >= retry_ms ||
            (err != ERROR_ACCESS_DENIED && err != ERROR_SHARING_VIOLATION))
            return false;
        Sleep(50);
        waited += 50;
    }
}
#endif

// The staging lock spans snapshot publication, all replacements and the
// conditional state commit. No allocation or file copying is needed to undo
// a replacement if, for example, the final state write runs out of space.
struct RootPromotion {
    struct File {
        fs::path live, incoming, restore;
        bool existed = false;
        bool reporter = false;
    };
    fs::path work, snapshot, previous;
    std::vector<File> files;
    std::vector<fs::path> created_dirs;
#ifdef _WIN32
    fs::path displaced_reporter;
#endif
    size_t changed = 0;
    bool committed = false, keep_work = false;
    RootPromotion(const RootPromotion &) = delete;
    RootPromotion &operator=(const RootPromotion &) = delete;

    explicit RootPromotion(const fs::path &dir)
        : work(make_temp_sibling(dir / ".staging" / "previous")),
          snapshot(work / "snapshot"), previous(dir / "previous")
    {
        fs::create_directories(work.parent_path());
        if (!fs::create_directory(work))
            throw std::runtime_error("updater backup staging directory already exists");
    }

    bool prepare(const fs::path &bin, const fs::path &engine, const std::vector<std::string> &paths,
                 const std::string &version)
    {
        std::error_code ec;
        if (!fs::create_directory(snapshot, ec)) return false;
        for (const auto &rel : paths) {
            const auto path = fs::u8path(rel);
            const auto id = std::to_string(files.size());
            File file{bin / path, work / ("new." + id), work / ("restore." + id)};
#ifdef _WIN32
            file.reporter = lower_ascii(rel) == "starvejit/starvejitreporter.exe";
#else
            file.reporter = rel == "StarveJIT/starvejit-reporter";
#endif
            bool exec = is_executable_rel_path(rel);
            auto status = fs::symlink_status(file.live, ec);
            if (ec && ec != std::errc::no_such_file_or_directory) return false;
            file.existed = fs::exists(status);
            if (file.existed) {
                auto backup = snapshot / path;
                if (!fs::is_regular_file(file.live, ec) ||
                    !copy_file_atomic(file.live, backup, exec)) return false;
#ifndef _WIN32
                auto original = fs::status(file.live, ec);
                if (ec) return false;
                fs::permissions(backup, original.permissions(), ec);
                if (ec) return false;
#endif
                if (file.reporter) {
                    auto alias = snapshot / path.filename();
                    fs::create_hard_link(backup, alias, ec);
                    if (ec && !fs::copy_file(backup, alias, ec)) return false;
                }
                // Keep previous/ independent of both the old and restored root.
                if (fs::is_symlink(status)) {
                    fs::copy_symlink(file.live, file.restore, ec);
                    if (ec) return false;
                } else if (!fs::copy_file(backup, file.restore, ec)) return false;
            }
            if (rel == "StarveJIT/reporter.version") {
                std::string line = version + "\n";
                if (!write_bytes_atomic(file.incoming, line.data(), line.size())) return false;
            } else if (!copy_file_atomic(engine / path, file.incoming, exec)) {
                return false;
            }
            files.push_back(std::move(file));
        }
        return true;
    }

    bool publish_snapshot()
    {
        std::error_code ec;
        if (!fs::exists(previous, ec)) {
            if (ec) return false;
            fs::rename(snapshot, previous, ec);
            return !ec;
        }
        if (!fs::is_directory(previous, ec)) return false;
#if defined(SYS_renameat2) && defined(RENAME_EXCHANGE)
        if (!syscall(SYS_renameat2, AT_FDCWD, snapshot.c_str(), AT_FDCWD,
                     previous.c_str(), RENAME_EXCHANGE)) return true;
        if (errno != ENOSYS && errno != EINVAL && errno != EOPNOTSUPP) return false;
#endif
        // Windows and filesystems without directory exchange need two renames.
        // Keep the old directory recoverable until the new name is in place.
        auto old = work / "old";
        fs::rename(previous, old, ec);
        if (ec) return false;
        fs::rename(snapshot, previous, ec);
        if (!ec) return true;
        fs::rename(old, previous, ec);
        if (ec) keep_work = true;
        return false;
    }

    bool replace_files(const fs::path &bin, unsigned retry_ms)
    {
        std::error_code ec;
        for (auto &file : files) {
            auto parent = bin;
            for (const auto &part : file.live.parent_path().lexically_relative(bin)) {
                if (part == ".") continue;
                parent /= part;
                if (fs::create_directory(parent, ec)) created_dirs.push_back(parent);
                if (ec) return false;
            }
#ifdef SJ_TEST_FIXTURES
            // Exercise a real late rename failure after earlier replacements.
            if (const char *fail = std::getenv("SJ_TEST_FAIL_PROMOTION_AT")) {
                if (file.live == bin / fs::u8path(fail)) fs::remove(file.incoming);
            }
#endif
#ifdef _WIN32
            if (!atomic_replace_from_temp(file.incoming, file.live, false, retry_ms)) {
                if (!file.reporter || !file.existed) return false;
                // A running reporter can be renamed but not overwritten.
                auto trash = previous.parent_path() / ".trash";
                fs::create_directories(trash, ec);
                if (ec) return false;
                auto old = make_temp_sibling(trash / "reporter");
                old += ".old";
                if (!MoveFileExW(file.live.c_str(), old.c_str(), MOVEFILE_WRITE_THROUGH))
                    return false;
                displaced_reporter = std::move(old);
                ++changed; // The live name is already gone, even if the next move fails.
                if (!atomic_replace_from_temp(file.incoming, file.live, false, retry_ms))
                    return false;
                continue;
            }
#else
            (void)retry_ms;
            if (::rename(file.incoming.c_str(), file.live.c_str())) return false;
#endif
            ++changed;
        }
        return true;
    }

    void rollback()
    {
        std::error_code ec;
        while (changed) {
            const auto &file = files[--changed];
            if (!file.existed) {
                fs::remove(file.live, ec);
                if (ec) keep_work = true;
            } else {
#ifdef _WIN32
                if (file.reporter && !displaced_reporter.empty() &&
                    atomic_replace_from_temp(displaced_reporter, file.live, false, 1000)) continue;
                if (!atomic_replace_from_temp(file.restore, file.live, false, 1000)) keep_work = true;
#else
                if (::rename(file.restore.c_str(), file.live.c_str())) keep_work = true;
#endif
            }
        }
        for (auto it = created_dirs.rbegin(); it != created_dirs.rend(); ++it) {
            fs::remove(*it, ec); // Only empty directories created by this operation.
            if (ec) keep_work = true;
        }
    }

    ~RootPromotion()
    {
        if (!committed) rollback();
        std::error_code ec;
        if (keep_work) {
            std::fprintf(stderr, "StarveJIT rollback incomplete; backup staging retained\n");
        } else {
            fs::remove_all(work, ec);
            if (ec) std::fprintf(stderr, "StarveJIT could not clean up backup staging\n");
        }
    }
};

bool sj_updater_try_promote_root(const fs::path &bin_dir,
                                 const std::string &v_new,
                                 SjUpdaterState &st,
                                 const fs::path &state_file,
                                 bool is_client, const fs::path &target_game_exe,
                                 const fs::path &unsafedata_dir,
                                 const fs::path &klei_conf_dir,
                                 bool just_tested,
                                 unsigned retry_ms)
{
    if (!sj_semver_is_valid(v_new.c_str()))
        return false;
    fs::path starvejit_dir = bin_dir / "StarveJIT";
    fs::path engine_ver_dir = starvejit_dir / "engines" / fs::u8path(v_new);
    std::error_code ec;
    if (!fs::is_directory(engine_ver_dir, ec))
        return false;

    std::vector<std::string> rel_paths = collect_promotable_rel_paths(engine_ver_dir, st, state_file);
    if (rel_paths.empty())
        return false;

    if (!just_tested) {
        auto root_ver = determine_root_version(starvejit_dir, st);
        bool require_match = requires_target_match(
            bin_dir, starvejit_dir, root_ver, root_ver, target_game_exe);
        if (run_child_self_test(root_engine_binary(engine_ver_dir), target_game_exe, require_match) != 0) {
            reject_version(state_file, st, is_client, v_new.c_str());
            return false;
        }
    }
    int verified_policy = st.primary_revoked;
    worker_state(state_file, st);
    if (st.primary_revoked != verified_policy ||
        v_new == (is_client ? st.rejected_client : st.rejected_server)) return false;
#ifdef _WIN32
    if (!wait_until_dbghelp_unlocked_win32(root_engine_binary(bin_dir), retry_ms)) {
        // While DST is running on Windows, bin64\dbghelp.dll stays mapped and locked,
        // whereas engines/<v_new>/starvejit_engine.dll is already verified and ready
        // for post-Loader-Lock AddressOfEntryPoint chain-loading on the next restart.
        if (fs::is_regular_file(engine_ver_dir / L"starvejit_engine.dll", ec))
            write_updater_status_files(starvejit_dir, unsafedata_dir, klei_conf_dir, is_client, v_new);
        return false;
    }
#endif
    // The engine is mandatory and goes first. Generate the version marker
    // exactly once, last, even for releases which omit it from the manifest.
    const auto engine = root_engine_binary({}).u8string();
    auto first = std::find(rel_paths.begin(), rel_paths.end(), engine);
    if (first == rel_paths.end()) return false;
    std::rotate(rel_paths.begin(), first, first + 1);
    rel_paths.erase(std::remove_if(rel_paths.begin(), rel_paths.end(), [](const auto &rel) {
#ifdef _WIN32
        return lower_ascii(rel) == "starvejit/reporter.version";
#else
        return rel == "StarveJIT/reporter.version";
#endif
    }), rel_paths.end());
    rel_paths.emplace_back("StarveJIT/reporter.version");

    RootPromotion promotion(starvejit_dir);
    if (!promotion.prepare(bin_dir, engine_ver_dir, rel_paths, v_new) ||
        !promotion.publish_snapshot() || !promotion.replace_files(bin_dir, retry_ms) ||
        !sj_updater_commit_root_utf8(state_file.u8string().c_str(), v_new.c_str(),
                                     is_client, verified_policy)) {
        std::fprintf(stderr, "StarveJIT root promotion failed\n");
        return false;
    }
    promotion.committed = true;
    write_updater_status_files(starvejit_dir, unsafedata_dir, klei_conf_dir, is_client, v_new);
    sweep_trash_and_superseded(starvejit_dir, v_new);
    return true;
}

// --- Subcommand: --apply-local <bin_dir> <role> [target_game_exe] -----------

int cmd_apply_local(const std::vector<fs::path> &args)
{
    // Always exit 0 quickly so server launch never aborts.
    if (args.size() < 4) return 0;
    fs::path bin_dir = args[2];
    std::string role = args[3].u8string();
    if (role != "client" && role != "server") return 0;
    bool is_client = (role == "client");

    fs::path target_game_exe;
    fs::path ugc_dir;
    std::string cluster, shard;
    for (size_t i = 4; i < args.size(); ++i) {
        std::string a = args[i].u8string();
        if (a == "--ugc-dir" && i + 1 < args.size()) {
            ugc_dir = args[++i];
        } else if (a == "--cluster" && i + 1 < args.size()) {
            cluster = args[++i].u8string();
        } else if (a == "--shard" && i + 1 < args.size()) {
            shard = args[++i].u8string();
        } else if (target_game_exe.empty() && (a.empty() || a[0] != '-')) {
            target_game_exe = args[i];
        }
    }

    fs::path starvejit_dir = bin_dir / "StarveJIT";
    if (!sj_updater_is_enabled_utf8(starvejit_dir.u8string().c_str()))
        return 0;

    UpdateLock lock(starvejit_dir);
    if (lock.handle == -1)
        return 0;

    fs::path state_file = starvejit_dir / "updater.state";
    SjUpdaterState st;
    worker_state(state_file, st);

    if (target_game_exe.empty()) target_game_exe = game_executable(bin_dir, is_client);
    WorkshopLocations ws_loc = discover_workshop_locations(bin_dir, target_game_exe, ugc_dir, cluster, shard);
    if (is_confirmed_workshop_unsubscribed(st, ws_loc))
        return 0;

    const char *rejected = is_client ? st.rejected_client : st.rejected_server;
    std::string root_ver = determine_root_version(starvejit_dir, st);
    std::string best_ver = find_best_staged_version(starvejit_dir, root_ver, rejected, st, state_file);

    bool just_tested = false;
    FoundWorkshopRelease ws_rel;
    if (find_newer_local_workshop_release(ws_loc, best_ver, rejected, state_file, st, ws_rel)) {
        bool require_match = requires_target_match(
            bin_dir, starvejit_dir, root_ver, best_ver, target_game_exe);
        bool self_test_failed = false;
        if (stage_from_local_workshop(starvejit_dir, ws_rel, target_game_exe, require_match, self_test_failed)) {
            best_ver = ws_rel.manifest.version;
            just_tested = true;
        } else if (self_test_failed) {
            reject_version(state_file, st, is_client, ws_rel.manifest.version);
        }
    }

    if (sj_semver_cmp(best_ver.c_str(), root_ver.c_str()) > 0) {
        sj_updater_try_promote_root(bin_dir, best_ver, st, state_file, is_client,
                                    target_game_exe, {}, {}, just_tested, 0);
    }
    return 0;
}

// --- Subcommand: --auto-update <bin_dir> <role> [watched_pid] [target_exe] --

bool fetch_remote_with_test_fallbacks(const std::vector<std::string> &candidate_urls,
                                      size_t max_bytes,
                                      bool allow_loopback_http,
                                      std::vector<uint8_t> &out)
{
    for (const auto &u : candidate_urls) {
        long status = 0;
        if (http_get_bytes(u, max_bytes, allow_loopback_http, out, status))
            return true;
        if (status != 404)
            break;
    }
    out.clear();
    return false;
}

int cmd_auto_update(const std::vector<fs::path> &args)
{
    if (args.size() < 4) return 2;
    fs::path bin_dir = args[2];
    std::string role = args[3].u8string();
    if (role != "client" && role != "server") return 2;
    bool is_client = (role == "client");

    uint32_t watched_pid = 0;
    bool saw_pid = false;
    fs::path target_game_exe;
    fs::path unsafedata_dir;
    fs::path klei_conf_dir;
    fs::path ugc_dir;
    std::string cluster, shard;
    bool force_check = false;

    for (size_t i = 4; i < args.size(); ++i) {
        std::string a = args[i].u8string();
        if (a == "--force-check") {
            force_check = true;
        } else if (a == "--unsafedata" && i + 1 < args.size()) {
            unsafedata_dir = args[++i];
        } else if (a == "--klei-conf" && i + 1 < args.size()) {
            klei_conf_dir = args[++i];
        } else if (a == "--ugc-dir" && i + 1 < args.size()) {
            ugc_dir = args[++i];
        } else if (a == "--cluster" && i + 1 < args.size()) {
            cluster = args[++i].u8string();
        } else if (a == "--shard" && i + 1 < args.size()) {
            shard = args[++i].u8string();
        } else if (!a.empty() && a[0] == '-') {
            continue;
        } else if (!saw_pid && is_all_digits(a)) {
            saw_pid = true;
            std::from_chars(a.data(), a.data() + a.size(), watched_pid);
        } else if (target_game_exe.empty()) {
            saw_pid = true;
            target_game_exe = args[i];
        }
    }
    (void)watched_pid;

    fs::path starvejit_dir = bin_dir / "StarveJIT";
    if (!sj_updater_is_enabled_utf8(starvejit_dir.u8string().c_str()))
        return 0;

    UpdateLock lock(starvejit_dir);
    if (lock.handle == -1)
        return 0; // Locked by sibling shard; exit 0 immediately.

    fs::path state_file = starvejit_dir / "updater.state";
    SjUpdaterState st;
    worker_state(state_file, st);

    if (target_game_exe.empty()) target_game_exe = game_executable(bin_dir, is_client);
    WorkshopLocations ws_loc = discover_workshop_locations(bin_dir, target_game_exe, ugc_dir, cluster, shard);
    if (is_confirmed_workshop_unsubscribed(st, ws_loc))
        return 0;

    const char *rejected = is_client ? st.rejected_client : st.rejected_server;
    std::string root_ver = determine_root_version(starvejit_dir, st);
    std::string current_best = find_best_staged_version(starvejit_dir, root_ver, rejected, st, state_file);
    bool require_match = requires_target_match(
        bin_dir, starvejit_dir, root_ver, current_best, target_game_exe);

    bool staged_new = false;

    // Tier 1: Local Workshop (3853257361)
    FoundWorkshopRelease ws_rel;
    if (find_newer_local_workshop_release(ws_loc, current_best, rejected, state_file, st, ws_rel)) {
        bool self_test_failed = false;
        if (stage_from_local_workshop(starvejit_dir, ws_rel, target_game_exe, require_match, self_test_failed)) {
            current_best = ws_rel.manifest.version;
            staged_new = true;
        } else if (self_test_failed) {
            reject_version(state_file, st, is_client, ws_rel.manifest.version);
            rejected = is_client ? st.rejected_client : st.rejected_server;
        }
    }

    // Tier 2: Direct GitHub Releases HTTPS Fallback when local Workshop had no newer version
    if (!staged_new) {
        uint64_t now_sec = epoch_now_sec();
        bool throttled = !force_check &&
                         st.last_remote_check_sec != 0 &&
                         now_sec >= st.last_remote_check_sec &&
                         (now_sec - st.last_remote_check_sec) < kRemoteThrottleSec;
        if (!throttled) {
            std::vector<std::string> manifest_urls;
            std::vector<std::string> minisig_urls;
            std::string custom_base;
            bool allow_loopback = false;

#ifdef SJ_TEST_FIXTURES
            if (const char *test_base = std::getenv("SJ_TEST_UPDATER_BASE_URL")) {
                if (*test_base) {
                    std::string b(test_base);
                    while (!b.empty() && b.back() == '/') b.pop_back();
                    if (b.compare(0, 17, "http://127.0.0.1:") != 0)
                        return 0;
                    custom_base = b;
                    allow_loopback = true;
                    manifest_urls.push_back(b + "/manifest.json");
                    manifest_urls.push_back(b + "/releases/latest/download/manifest.json");
                    manifest_urls.push_back(b + "/latest/download/manifest.json");
                    minisig_urls.push_back(b + "/manifest.json.minisig");
                    minisig_urls.push_back(b + "/releases/latest/download/manifest.json.minisig");
                    minisig_urls.push_back(b + "/latest/download/manifest.json.minisig");
                }
            }
#endif
            if (manifest_urls.empty()) {
#ifndef SJ_TEST_FIXTURES
                manifest_urls.emplace_back(SJ_UPDATER_DEFAULT_MANIFEST_URL);
                minisig_urls.emplace_back(SJ_UPDATER_DEFAULT_MINSIG_URL);
#endif
            }

            if (!manifest_urls.empty()) {
                SjUpdaterState change{};
                change.last_remote_check_sec = now_sec;
                worker_state(state_file, st, &change);
            }

            std::vector<uint8_t> jbytes, sbytes;
            if (fetch_remote_with_test_fallbacks(manifest_urls, kMaxManifestBytes, allow_loopback, jbytes) &&
                fetch_remote_with_test_fallbacks(minisig_urls, kMaxMinisigBytes, allow_loopback, sbytes)) {
                std::string stext(sbytes.begin(), sbytes.end());
                SjUpdaterManifest remote_m{};
                bool ok = verify_manifest(jbytes, stext, state_file, st, remote_m);
                bool revoked_at_download = st.primary_revoked;

                const SjManifestPlatform &plat = select_manifest_platform(remote_m);
                if (ok &&
                    plat.present &&
                    plat.file_count > 0 &&
                    sj_archive_path_is_safe(plat.archive) &&
                    plat.archive_size > 0 &&
                    plat.archive_size <= kMaxArchiveBytes &&
                    sj_semver_cmp(remote_m.version, current_best.c_str()) > 0 &&
                    (!rejected || !rejected[0] || std::strcmp(remote_m.version, rejected) != 0)) {

                    // Zero-Duplicate-Download Re-check: check local Workshop one more time
                    // in case Steam finished syncing while DST booted.
                    FoundWorkshopRelease ws_recheck;
                    if (find_newer_local_workshop_release(ws_loc, current_best, rejected,
                                                          state_file, st, ws_recheck) &&
                        sj_semver_cmp(ws_recheck.manifest.version, remote_m.version) >= 0) {
                        bool ws_failed = false;
                        if (stage_from_local_workshop(starvejit_dir, ws_recheck,
                                                      target_game_exe, require_match, ws_failed)) {
                            current_best = ws_recheck.manifest.version;
                            staged_new = true;
                        } else if (ws_failed) {
                            reject_version(state_file, st, is_client, ws_recheck.manifest.version);
                            rejected = is_client ? st.rejected_client : st.rejected_server;
                        }
                    }

                    if (!staged_new && revoked_at_download == bool(st.primary_revoked) &&
                        (!rejected || !rejected[0] || std::strcmp(remote_m.version, rejected) != 0)) {
                        std::string ver_tag = std::string("v") + remote_m.version;
                        std::vector<std::string> archive_urls;
                        if (!custom_base.empty()) {
                            archive_urls.push_back(custom_base + "/" + ver_tag + "/" + plat.archive);
                            archive_urls.push_back(custom_base + "/releases/download/" + ver_tag + "/" + plat.archive);
                            archive_urls.push_back(custom_base + "/" + plat.archive);
                        } else {
                            archive_urls.push_back(std::string(SJ_UPDATER_DEFAULT_RELEASE_BASE_URL) +
                                                   "/" + ver_tag + "/" + plat.archive);
                        }

                        std::vector<uint8_t> archive_bytes;
                        if (fetch_remote_with_test_fallbacks(archive_urls,
                                                             static_cast<size_t>(plat.archive_size),
                                                             allow_loopback, archive_bytes)) {
                            bool self_test_failed = false;
                            if (stage_from_archive_bytes(starvejit_dir, remote_m, archive_bytes,
                                                         jbytes, stext,
                                                         target_game_exe, require_match,
                                                         self_test_failed)) {
                                current_best = remote_m.version;
                                staged_new = true;
                            } else if (self_test_failed) {
                                reject_version(state_file, st, is_client, remote_m.version);
                            }
                        }
                    }
                }
            }
        }
    }

    // When StarveJIT is active (force_check == false), Lua reads status directly via
    // _G.starvejit.updater_ready_version() from StarveJIT/updater_status.txt; remove
    // any stale PersistUserStorage unsafedata copy left by a prior unmatched boot.
    if (is_client && !force_check && !klei_conf_dir.empty())
        clear_klei_conf_status_files(klei_conf_dir);
    const fs::path &fallback_klei_conf = (is_client && force_check) ? klei_conf_dir : fs::path{};

    // One-Way Status & Root Sync / Cleanup
    if (staged_new || sj_semver_cmp(current_best.c_str(), root_ver.c_str()) > 0) {
        sj_updater_try_promote_root(bin_dir, current_best, st, state_file, is_client,
                                    target_game_exe, unsafedata_dir, fallback_klei_conf,
                                    staged_new, 0);
    } else {
        sweep_trash_and_superseded(starvejit_dir, current_best);
    }
    return 0;
}

} // namespace

bool sj_updater_try_handle_cli(const std::vector<fs::path> &args, int &out_exit_code)
{
    if (args.size() < 2) return false;
    if (args[1] == "--self-test") {
        out_exit_code = cmd_self_test(args);
        return true;
    }
    if (args[1] == "--apply-local") {
        try {
            out_exit_code = cmd_apply_local(args);
        } catch (const std::exception &error) {
            std::fprintf(stderr, "StarveJIT local update failed (%s)\n", error.what());
            out_exit_code = 0; // The launcher must still start the installed game.
        }
        return true;
    }
    if (args[1] == "--auto-update") {
        out_exit_code = cmd_auto_update(args);
        return true;
    }
    return false;
}

void sj_updater_post_exit_sync(const fs::path &reporter_exe, bool is_client)
{
    if (reporter_exe.empty()) return;
    fs::path parent = reporter_exe.parent_path();
    if (parent.empty()) return;

    fs::path bin_dir;
    if (lower_ascii(parent.filename().u8string()) == "starvejit") {
        bin_dir = parent.parent_path();
    } else {
        std::error_code ec;
        if (fs::is_directory(parent / "StarveJIT", ec))
            bin_dir = parent;
    }
    if (bin_dir.empty()) return;

    fs::path starvejit_dir = bin_dir / "StarveJIT";
    std::error_code ec;
    if (!fs::is_directory(starvejit_dir / "engines", ec))
        return;
    if (!sj_updater_is_enabled_utf8(starvejit_dir.u8string().c_str()))
        return;

    UpdateLock lock(starvejit_dir);
    if (lock.handle == -1) return;

    fs::path state_file = starvejit_dir / "updater.state";
    SjUpdaterState st;
    worker_state(state_file, st);

    const char *rejected = is_client ? st.rejected_client : st.rejected_server;
    std::string root_ver = determine_root_version(starvejit_dir, st);
    std::string best_ver = find_best_staged_version(starvejit_dir, root_ver, rejected, st, state_file);
    if (sj_semver_cmp(best_ver.c_str(), root_ver.c_str()) > 0) {
        sj_updater_try_promote_root(bin_dir, best_ver, st, state_file, is_client,
                                    game_executable(bin_dir, is_client), {}, {}, false, 1000u);
    } else {
        sweep_trash_and_superseded(starvejit_dir, best_ver);
    }
}
