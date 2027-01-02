// One independent observer per game process. The VM never performs network I/O.
#include "monitor.hpp"
#include "transport.hpp"
#include "../updater/sj_updater_worker.hpp"
#include <algorithm>
#include <charconv>
#include <chrono>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <stdexcept>
#ifndef _WIN32
#include <sys/stat.h>
#endif

using namespace std;

string hexadecimal(uint64_t number, int width)
{
    char out[40];
    snprintf(out, sizeof(out), "0x%0*llx", width, static_cast<unsigned long long>(number));
    return out;
}

bool reporting_enabled()
{
    auto var = getenv("STARVEJIT_REPORTS");
#ifdef SJ_TEST_FIXTURES
    // Simulate settings in the isolated loopback suite while keeping the
    // process-wide production opt-out set for every child.
    if (auto fixture_setting = getenv("SJ_TEST_REPORTS")) var = fixture_setting;
#endif
    if (var) {
        string setting = var;
        for (auto &ch : setting) ch = char(tolower(static_cast<unsigned char>(ch)));
        if (setting == "0" || setting == "off" || setting == "false" || setting == "no") return false;
        if (setting == "1" || setting == "on" || setting == "true" || setting == "yes") return true;
    }
    return !fs::exists(config_root() / "reporting.disabled");
}

int set_enabled(bool enabled)
{
    auto dir = config_root();
    auto marker = dir / "reporting.disabled";
    if (enabled) fs::remove(marker);
    else {
        fs::create_directories(dir);
        if (!(ofstream(marker) << "disabled\n")) return 1;
    }
    return 0;
}

static string decode_base64_token(string_view in)
{
    if (in.empty() || in.size() > 8192 || (in.size() % 4) != 0) return {};
    string out;
    out.reserve((in.size() / 4) * 3);
    auto sextet = [](unsigned char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };
    for (size_t i = 0; i < in.size(); i += 4) {
        int a = sextet(static_cast<unsigned char>(in[i]));
        int b = sextet(static_cast<unsigned char>(in[i + 1]));
        bool pad2 = (in[i + 2] == '=');
        bool pad3 = (in[i + 3] == '=');
        if (a < 0 || b < 0) return {};
        if (pad2 && (!pad3 || i + 4 != in.size())) return {};
        if (pad3 && i + 4 != in.size()) return {};
        int c = pad2 ? 0 : sextet(static_cast<unsigned char>(in[i + 2]));
        int d = pad3 ? 0 : sextet(static_cast<unsigned char>(in[i + 3]));
        // The discarded bits in the last sextet must be zero (RFC 4648).
        if (c < 0 || d < 0 || (pad2 && (b & 15)) || (pad3 && (c & 3))) return {};
        uint32_t triple = (uint32_t(a) << 18) | (uint32_t(b) << 12) | (uint32_t(c) << 6) | uint32_t(d);
        out.push_back(static_cast<char>((triple >> 16) & 0xffu));
        if (!pad2) out.push_back(static_cast<char>((triple >> 8) & 0xffu));
        if (!pad3) out.push_back(static_cast<char>(triple & 0xffu));
    }
    if (out.find('\0') != string::npos) return {};
    return out;
}

// Reject malformed hints before treating the log line as crash evidence,
// even on hosts where filesystem paths are arbitrary byte strings.
static bool valid_utf8(string_view text)
{
    for (size_t i = 0; i < text.size();) {
        unsigned char lead = text[i++];
        if (lead < 0x80) continue;
        if (lead < 0xc2 || lead > 0xf4) return false;
        size_t count = lead < 0xe0 ? 1 : lead < 0xf0 ? 2 : 3;
        if (text.size() - i < count) return false;
        unsigned char next = text[i];
        if ((lead == 0xe0 && next < 0xa0) || (lead == 0xed && next >= 0xa0) ||
            (lead == 0xf0 && next < 0x90) || (lead == 0xf4 && next >= 0x90)) return false;
        for (size_t j = 0; j < count; ++j)
            if ((text[i++] & 0xc0) != 0x80) return false;
    }
    return true;
}

string sj_extract_crash_reporter_dump_path(string_view text)
{
    string found;
    size_t pos = 0;
    while (pos < text.size()) {
        auto cr = text.find("CrashReporter launched:", pos);
        if (cr == string_view::npos) break;
        size_t line_end = text.find('\n', cr);
        if (line_end == string_view::npos) line_end = text.size();
        string_view line = text.substr(cr, line_end - cr);
        auto d = line.find(" -d ");
        if (d != string_view::npos) {
            d += 4;
            while (d < line.size() && (line[d] == ' ' || line[d] == '\t')) ++d;
            size_t tok_end = d;
            while (tok_end < line.size() && line[tok_end] != ' ' && line[tok_end] != '\t' &&
                   line[tok_end] != '\r' && line[tok_end] != '\n')
                ++tok_end;
            string decoded = decode_base64_token(line.substr(d, tok_end - d));
            if (decoded.size() >= 5 && valid_utf8(decoded) &&
                decoded[decoded.size()-5] != '/' && decoded[decoded.size()-5] != '\\') {
                string_view ext(decoded.data() + decoded.size() - 4, 4);
                if (ext[0] == '.' &&
                    tolower(static_cast<unsigned char>(ext[1])) == 'd' &&
                    tolower(static_cast<unsigned char>(ext[2])) == 'm' &&
                    tolower(static_cast<unsigned char>(ext[3])) == 'p') {
                    found = move(decoded);
                }
            }
        }
        pos = line_end < text.size() ? line_end + 1 : text.size();
    }
    return found;
}

static void note_crash_reporter_dump(Diagnostics &s, string_view line)
{
    if (line.find("CrashReporter launched:") == string_view::npos) return;
    string cr_dump = sj_extract_crash_reporter_dump_path(line);
    if (!cr_dump.empty()) {
        s.dump_written = true;
        if (s.dump_path.empty()) s.dump_path = move(cr_dump);
    }
}

void LogTail::consume(Diagnostics &s, const char *buf, size_t size)
{
    offset += size;
    for (size_t i=0; i<size; ++i) {
        if (buf[i] == '\n') {
            if (!discard_line) {
                s.parse(partial);
                note_crash_reporter_dump(s, partial);
            }
            partial.clear();
            discard_line = false;
        } else if (!discard_line && buf[i] != '\r') {
            if (partial.size() < FoldedLog::kMaxTailBytes) partial += buf[i];
            else {
                // An unbroken line larger than the whole retained log cannot
                // evict its startup header or be parsed as a new log record.
                s.log.push("", partial);
                partial.clear();
                discard_line = true;
            }
        }
    }
}

void LogTail::end(Diagnostics &s)
{
    if (!partial.empty()) {
        s.parse(partial);
        note_crash_reporter_dump(s, partial);
    }
    partial.clear();
}

bool Process::valid_page() const
{
    return page && page->magic == SJ_TELEMETRY_MAGIC && page->version == SJ_TELEMETRY_VERSION
        && page->pid == pid && page->is_client == unsigned(client);
}

template<size_t N> static string field(const char (&buf)[N])
{
    return string(buf, find(buf, buf + N, '\0'));
}

static string format_pe_code_id(uint32_t timestamp, uint32_t image_size)
{
    char code[24];
    snprintf(code, sizeof(code), "%08X%x", unsigned(timestamp), unsigned(image_size));
    return code;
}

static string format_pe_debug_id(const uint8_t g[16], uint32_t age)
{
    uint32_t d1 = uint32_t(g[0]) | (uint32_t(g[1]) << 8) | (uint32_t(g[2]) << 16) | (uint32_t(g[3]) << 24);
    uint16_t d2 = uint16_t(g[4]) | (uint16_t(g[5]) << 8);
    uint16_t d3 = uint16_t(g[6]) | (uint16_t(g[7]) << 8);
    char buf[64];
    snprintf(buf, sizeof(buf),
             "%08X-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X-%lx",
             unsigned(d1), unsigned(d2), unsigned(d3),
             unsigned(g[8]), unsigned(g[9]),
             unsigned(g[10]), unsigned(g[11]), unsigned(g[12]),
             unsigned(g[13]), unsigned(g[14]), unsigned(g[15]),
             static_cast<unsigned long>(age));
    return buf;
}

void Process::snapshot(Diagnostics &s) const
{
    if (!valid_page()) return;
    const auto &p = *page;
    SJSharedTelemetry snap{};
    bool consistent = false;
    for (int attempt = 0; attempt < 8; ++attempt) {
        uint32_t seq1 = sj_telem_load_acquire_u32(&p.seq);
        if (seq1 & 1u) {
            sj_telem_cpu_pause();
            continue;
        }
        memcpy(static_cast<void *>(&snap), static_cast<const void *>(&p), sizeof(snap));
        sj_telem_fence_acquire();
        uint32_t seq2 = sj_telem_load_acquire_u32(&p.seq);
        if (seq1 == seq2) {
            consistent = true;
            break;
        }
        sj_telem_cpu_pause();
    }
    auto &t = s.telemetry;
    if (!consistent) {
        // Never import torn live VM telemetry; wait for the next poll unless
        // a fatal crash was recorded (target may have faulted mid-write).
        if (!sj_telem_load_acquire_u32(&p.crash_recorded))
            return;
        memcpy(static_cast<void *>(&snap), static_cast<const void *>(&p), sizeof(snap));
    }
#define COPY(key) t.key = snap.key
    if (consistent || !t.valid) {
        // Immutable init metadata (populated once before the reporter starts).
        COPY(pid); COPY(is_client); COPY(jit_requested); COPY(own_alloc); COPY(auto_gc);
        COPY(exe_base); COPY(self_base);
        t.engine_version = field(snap.engine_version);
        t.dst_build = field(snap.dst_build);
        t.active_patches = field(snap.active_patches);
        t.starvejit_log_path = field(snap.starvejit_log_path);
    }
    if (consistent) {
        t.valid = true;
        COPY(mjit_enabled); COPY(mjit_active); COPY(tick_count);
        COPY(lua_states_created); COPY(gc_total_bytes); COPY(mcode_total_bytes); COPY(mcode_free_bytes);
        COPY(traces_compiled); COPY(traces_aborted); COPY(traces_flushed); COPY(live_traces);
        COPY(jit_flags); COPY(last_trace_no); COPY(last_abort_code); COPY(mjit_compiled_funcs);
        COPY(mjit_failed_funcs); COPY(mjit_mcode_bytes); COPY(mjit_arenas);
        t.last_trace_loc = field(snap.last_trace_loc);
        t.panic_msg = field(snap.panic_msg);
        const uint32_t n = snap.num_ranges;
        t.ranges.assign(snap.ranges, snap.ranges + min(n, SJ_TELEMETRY_MAX_RANGES));
    }
#ifdef _WIN32
    uint32_t eff_exit = exit_code();
#ifdef SJ_TEST_FIXTURES
    if (eff_exit == 1u) {
        if (const char *forced = getenv("SJ_TEST_EXIT_CODE"))
            eff_exit = static_cast<uint32_t>(strtoul(forced, nullptr, 0));
    }
#endif
#endif
    if (snap.crash_recorded
#ifdef _WIN32
        && eff_exit && snap.crash_signal == eff_exit
#endif
    ) {
        t.crash_recorded = true;
        if (!consistent && t.ranges.empty() && snap.num_ranges <= SJ_TELEMETRY_MAX_RANGES) {
            t.ranges.reserve(snap.num_ranges);
            for (uint32_t i = 0; i < snap.num_ranges; ++i) {
                if (snap.ranges[i].base && snap.ranges[i].size)
                    t.ranges.push_back(snap.ranges[i]);
            }
        }
        COPY(crash_signal); COPY(crash_si_code); COPY(crash_fault_addr);
        COPY(crash_rip); COPY(crash_rsp); COPY(crash_rbp);
        t.crash_bt.assign(snap.crash_bt, snap.crash_bt + min(snap.crash_bt_len, SJ_TELEMETRY_MAX_BT));
        t.crash_has_regs = snap.crash_has_regs != 0;
        if (t.crash_has_regs)
            copy(snap.crash_regs, snap.crash_regs + SJ_TELEMETRY_NUM_REGS, t.crash_regs);
        uint32_t mlen = min(snap.crash_mcode_len, SJ_TELEMETRY_MAX_MCODE);
        t.crash_mcode.assign(snap.crash_mcode, snap.crash_mcode + mlen);
        t.crash_mcode_off = snap.crash_mcode_off;
        COPY(crash_trace_no);
        t.crash_trace_loc = field(snap.crash_trace_loc);
        t.crash_images.clear();
        uint32_t nimgs = min(snap.crash_img_count, SJ_TELEMETRY_MAX_CRASH_IMGS);
        for (uint32_t i = 0; i < nimgs; ++i) {
            const auto &ci = snap.crash_imgs[i];
            if (!ci.image_addr || !ci.image_size) continue;
            string cfile = field(ci.code_file);
            if (cfile.empty()) continue;
            string did = ci.has_cv ? format_pe_debug_id(ci.cv_guid, ci.cv_age) : string{};
            string dfile = field(ci.debug_file);
            if (dfile.empty() && !did.empty())
                dfile = fs::u8path(cfile).stem().u8string() + ".pdb";
            t.crash_images.push_back(DebugImage{
                "pe", move(cfile), move(did), move(dfile),
                format_pe_code_id(ci.timestamp, ci.image_size),
                ci.image_addr, ci.image_size
            });
        }
    }
#undef COPY
}

static string injector_log(const TelemetrySnapshot &t)
{
    if (t.starvejit_log_path.empty()) return {};
    auto path = fs::u8path(t.starvejit_log_path);
    error_code ec;
    if (!fs::is_regular_file(path,ec)) return {};
    ifstream f(path, ios::binary);
    if (!f) return {};
    string prefix = "[StarveJIT pid=" + to_string(t.pid) + "]";
    string line;
    FoldedLog lines;
    while (getline(f, line)) {
        if (line.compare(0,prefix.size(),prefix)) continue;
        if (line.back() == '\r') line.pop_back();
        lines.push("", line);
    }
    return lines.render(64 * 1024);
}

static uint64_t now_ms()
{
    return chrono::duration_cast<chrono::milliseconds>(chrono::steady_clock::now().time_since_epoch()).count();
}

// Non-0x symbolic/prefixed exit code tokens so Sentry's server-side hex
// scrubber never collapses distinct no-dump exit codes into "<hex>".
static string exit_fingerprint_token(uint32_t code)
{
    switch (code) {
    case 0x80000003u: return "STATUS_BREAKPOINT";
    case 0xc0000005u: return "STATUS_ACCESS_VIOLATION";
    case 0xc0000006u: return "STATUS_IN_PAGE_ERROR";
    case 0xc000001du: return "STATUS_ILLEGAL_INSTRUCTION";
    case 0xc0000094u: return "STATUS_INTEGER_DIVIDE_BY_ZERO";
    case 0xc0000096u: return "STATUS_PRIVILEGED_INSTRUCTION";
    case 0xc00000fdu: return "STATUS_STACK_OVERFLOW";
    case 0xc0000374u: return "STATUS_HEAP_CORRUPTION";
    case 0xc0000409u: return "STATUS_STACK_BUFFER_OVERRUN";
    case 0xc0000417u: return "STATUS_INVALID_CRUNTIME_PARAMETER";
    case 0xcfffffffu: return "STATUS_APPLICATION_HANG";
    case 0xe04f4f4du: return "KLEI_OUT_OF_MEMORY";
    case 0xe24c4a04u: return "LUA_ERRMEM";
    default: break;
    }
    char out[24];
    snprintf(out, sizeof(out), "exit-%08x", unsigned(code));
    return out;
}

static bool is_external_termination_code(uint32_t code)
{
    return code == 0xc000013au || // STATUS_CONTROL_C_EXIT
           code == 0xffffffffu || // External TerminateProcess(h, -1)
           code == 0x40010004u || // DBG_TERMINATE_PROCESS
           code == 0x40010005u || // DBG_CONTROL_C
           code == 0x40010008u;   // DBG_CONTROL_BREAK
}

static bool is_fatal_native_exit_code(uint32_t code)
{
    return (((code & 0xc0000000u) == 0xc0000000u) || code == 0x80000003u) &&
           code != 0xc000013au && code != 0xcfffffffu && code != 0xffffffffu;
}

static bool is_starvejit_region(const string &region)
{
    return region == "starvejit" ||
           region == "jit_trace_mcode" ||
           region == "jit_mjit" ||
           region == "jit_estub" ||
           region == "trampoline";
}

static bool has_starvejit_crash(const Diagnostics &s)
{
    const auto &site = s.native;
    if (is_starvejit_region(site.region)) return true;
    for (const auto &f : site.frames) {
        if (is_starvejit_region(f.region)) return true;
    }
    // A minidump can describe only a secondary exception. Keep the matching
    // VEH observation independent of the dump's stack and exception PC.
    const auto &t = s.telemetry;
    if (!t.crash_recorded) return false;
    auto in_starvejit = [&](uint64_t pc) {
        string region, label, range;
        uint64_t offset;
        if (t.classify_code_addr(pc, region, label, range, offset)) return true;
        auto in_self = [&](const DebugImage &img) {
            return t.self_base && img.image_addr == t.self_base &&
                   pc >= img.image_addr && pc - img.image_addr < img.image_size;
        };
        return any_of(t.crash_images.begin(), t.crash_images.end(), in_self) ||
               any_of(site.images.begin(), site.images.end(), in_self);
    };
    return in_starvejit(t.crash_rip) || any_of(t.crash_bt.begin(), t.crash_bt.end(), in_starvejit);
}

static bool is_suppressed_host_oom(uint32_t code, const Diagnostics &s)
{
    const auto &site = s.native;
    if (has_starvejit_crash(s)) return false;
    const bool klei_oom =
        code == 0xe04f4f4du ||
        site.reason == "0xe04f4f4d" ||
        (s.telemetry.crash_recorded && s.telemetry.crash_signal == 0xe04f4f4du);
    if (klei_oom) return true;
    const bool lua_errmem =
        code == 0xe24c4a04u ||
        site.reason == "0xe24c4a04" ||
        (s.telemetry.crash_recorded && s.telemetry.crash_signal == 0xe24c4a04u);
    if (!lua_errmem) return false;
    const bool low_lua_gc =
        s.telemetry.valid && s.telemetry.gc_total_bytes > 0 &&
        s.telemetry.gc_total_bytes < (1024ULL << 20);
    if (low_lua_gc) return true;
    if (!s.log.empty()) {
        const string recent = s.log.render(32768);
        if (recent.find("SaveDataBuffer::InitSaveString - malloc") != string::npos ||
            recent.find("Out of memory") != string::npos ||
            recent.find("GL_OUT_OF_MEMORY") != string::npos)
            return true;
    }
    return false;
}

static string native_key(const NativeSite &site, const TelemetrySnapshot &t,
                         const string &role, uint32_t code, const string &fallback)
{
    if (site.region == "jit_trace_mcode" || site.region == "jit_mjit" || site.region == "jit_estub") {
        if (!t.crash_trace_loc.empty()) return site.region + ":" + t.crash_trace_loc;
        return site.region + ":" + role;
    }
    if (!site.region.empty() && site.region != "unknown" &&
        (site.dump.empty() || site.region != "external_module"))
        return site.region + ":" + site.image + "+" + hexadecimal(site.offset);
    if (!site.dump.empty()) return "{{ default }}";
    if (site.pc) {
        char low[24];
        snprintf(low, sizeof(low), ":unmapped-%04llx",
                 static_cast<unsigned long long>(site.pc & 0xffffu));
        if (code) return role + ":" + exit_fingerprint_token(code) + low;
        return role + ":unknown-crash" + low;
    }
    if (code) return role + ":" + exit_fingerprint_token(code);
    if (!fallback.empty() && fallback.rfind("0x", 0) != 0) return role + ":" + fallback;
    return role + ":unknown-crash";
}

static int monitor(Process &process, const fs::path &telemetry)
{
    if (!reporting_enabled()) return 0;
    Diagnostics s;
    s.role = process.client ? "client" : "server";
    if (process.log.filename() != s.role + "_log.txt") return 2;
    s.jit = process.jit ? "ON" : "OFF";
    if (!process.client) {
        s.session = "dedicated";
        auto shard = process.log.parent_path().filename();
        if (shard == "Master" || shard == "Caves") s.shard = shard.string();
    }
    if (!process.open(telemetry, s)) return 2;
    const bool development = getenv("SENTRY_ENVIRONMENT") &&
        string_view(getenv("SENTRY_ENVIRONMENT")) == "development";
    string dsn;
    auto env_dsn = getenv("SENTRY_DSN");
    auto file = executable().parent_path() / "dsn.txt";
    if (development && env_dsn && *env_dsn) dsn = env_dsn;
    else if (fs::exists(file)) ifstream(file) >> dsn;
    else if (env_dsn && *env_dsn) dsn = env_dsn;
    auto cache = cache_root() / (development ? "development" : "production") / "cache";
#ifdef SJ_TEST_FIXTURES
    if (getenv("SJ_TEST_REPORTS") && (!process.fixture || !development ||
        dsn.rfind("http://abc@127.0.0.1:", 0) != 0)) {
        process.cleanup();
        return 3;
    }
#endif
    if (!init_reporting(dsn, cache, development)) {
        process.cleanup();
        return 3;
    }

    Delivery delivery;
    const auto begin = now_ms();
    const unsigned grace = process.fixture ? 800 : 3000;
    uint64_t lua_since = 0, last_lua_flush_ms = 0, terminal_since = 0, stalled_since = 0, last_log_offset = 0;
    set<pair<string,string>> sent;
    auto emit = [&](const string &kind, const string &msg, const string &key, const LuaFault *lua=nullptr) {
        if ((lua && s.sent_lua_keys.size() >= 6) || sent.size() >= 8 ||
            sent.count({kind,key}) || !reporting_enabled()) return;
        process.snapshot(s);
        s.starvejit_log = injector_log(s.telemetry);
        if (!delivery.send(s, kind, msg, key, unsigned((now_ms()-begin)/1000), lua)) return;
        sent.emplace(kind,key);
        if (lua) s.sent_lua_keys.insert(key);
    };
    auto flush_lua = [&]() -> bool {
        s.finish_trace();
        const size_t before = s.sent_lua_keys.size();
        for (const auto &fault : s.pending)
            emit("LuaError", fault.reason(), fault.fingerprint_key(), &fault);
        // Keep quota overflow for a later terminal event. It has never
        // been sent, and finish_trace already bounds and merges this list.
        s.pending.erase(remove_if(s.pending.begin(),s.pending.end(),[&](const LuaFault &fault) {
            return s.sent_lua_keys.count(fault.fingerprint_key());
        }),s.pending.end());
        lua_since = 0;
        const bool sent_any = s.sent_lua_keys.size() > before;
        if (sent_any) last_lua_flush_ms = now_ms();
        return sent_any;
    };

    for (;;) {
        bool exited = process.wait(process.fixture ? 50 : 1000);
        if (!reporting_enabled()) {
            // Keep no queued data moving after opt-out. Only wait for cleanup.
            while (!exited) exited = process.wait(1000);
            break;
        }
        process.read_log(s, exited);
        uint64_t cur_log_offset = process.log_offset();
        bool log_grew = cur_log_offset != last_log_offset;
        last_log_offset = cur_log_offset;
        process.snapshot(s);
        process.sample(s, exited);
        auto now = now_ms();
        if (exited || s.dump_written || !s.assertion.empty() || s.telemetry.crash_recorded) {
            if (!terminal_since) terminal_since = now;
            if (!exited && now-terminal_since < grace) continue;
            uint32_t code = process.exit_code();
#ifdef SJ_TEST_FIXTURES
            if (exited && code == 1u) {
                if (const char *forced = getenv("SJ_TEST_EXIT_CODE"))
                    code = static_cast<uint32_t>(strtoul(forced, nullptr, 0));
            }
#endif
            if (code) s.exit_code = hexadecimal(code,8);
            process.diagnose(s, false, exited);
            auto &site = s.native;
#ifdef _WIN32
            if (!exited && s.assertion.empty() &&
                (s.dump_written || s.telemetry.crash_recorded) &&
                site.dump.empty() && site.status != "too-large" &&
                now - terminal_since < (process.fixture ? 4000u : 30000u)) {
                site = {};
                continue;
            }
#endif
            s.finish_trace();
            const bool server_exit_six = !process.client && code == 6u &&
                site.dump.empty() && site.pc == 0 && !s.telemetry.crash_recorded &&
                (site.reason.empty() || site.reason == "0x00000006" || site.reason == "0x00000000");
            const bool is_hang_exit = code == 0xcfffffffu && site.dump.empty() &&
                !s.dump_written && !s.telemetry.crash_recorded;
            const bool is_native_crash = !is_hang_exit &&
                ((!site.reason.empty() && !server_exit_six) ||
                 (s.dump_written && !server_exit_six) ||
                 s.telemetry.crash_recorded ||
                 is_fatal_native_exit_code(code));
            if (!s.assertion.empty()) {
                string key = s.assertion_site == "unknown" ? normalize_for_fingerprint(s.assertion) : s.assertion_site;
                if (!s.last_asset.empty()) key += " " + s.last_asset;
                emit("DSTAssertion",s.assertion,key);
            } else if (is_hang_exit) {
                emit("GameHang","Application hang terminated (0xcfffffff)",s.role+":STATUS_APPLICATION_HANG");
            } else {
                const bool had_pending_lua = !s.pending.empty() && s.sent_lua_keys.size() < 6;
                bool flushed_pending_lua = false;
                if (had_pending_lua) {
                    NativeSite saved_site = move(site);
                    site = {};
                    flushed_pending_lua = flush_lua();
                    if (!server_exit_six) site = move(saved_site);
                }
                const bool recent_server_lua = !process.client &&
                    (flushed_pending_lua ||
                     (last_lua_flush_ms && now >= last_lua_flush_ms &&
                      now - last_lua_flush_ms <= (process.fixture ? 2500u : 10000u)));
                const bool suppress_server_teardown_crash =
                    recent_server_lua && site.dump.empty() && !has_starvejit_crash(s);
                if (is_native_crash) {
                    if (!suppress_server_teardown_crash && !is_suppressed_host_oom(code, s)) {
                        string msg = !site.reason.empty() ? site.reason : code ? s.exit_code : "DST crash dump";
                        emit("NativeCrash",msg,native_key(site,s.telemetry,s.role,code,msg));
                    }
                } else if (!had_pending_lua && !s.shutting_down && !(s.teardown_done && code == 1u) &&
                           !(!process.client && code == 6u && (!s.sent_lua_keys.empty() || !s.pending.empty())) &&
                           code && !is_external_termination_code(code) && !is_suppressed_host_oom(code, s)) {
                    if (server_exit_six) site = {};
                    bool active = s.ready ||
                        (s.log.empty() && s.telemetry.valid &&
                         (s.telemetry.tick_count > 10 || s.telemetry.traces_compiled > 100));
                    string msg = string(active ? "In game " : "At startup ") + s.exit_code;
                    string key = s.role + ":" + (active ? "in-game:" : "startup:") + exit_fingerprint_token(code);
                    emit("UnexpectedExit",msg,key);
                }
            }
            if (!exited) while (!process.wait(1000)) {}
            break;
        }
        if (s.has_lua() && s.sent_lua_keys.size()<6) {
            if (!lua_since) lua_since = now;
            if (now-lua_since >= grace) flush_lua();
        }
        bool loading_phase = s.phase == "Loading world" || s.phase == "LOAD BE" || s.phase == "LOADING LUA";
        unsigned cur_hang_limit = process.fixture ? 800u :
            (process.client ? (loading_phase ? 180000u : 60000u) : 90000u);
        if (log_grew) {
            stalled_since = 0;
        } else if (!sent.count({"GameHang","unresponsive"}) &&
                   (!process.client || now-begin >= (process.fixture ? 100u : 90000u)) &&
                   process.stalled(s)) {
            if (!stalled_since) stalled_since = now;
            if (now-stalled_since >= cur_hang_limit) {
                s.hang_seconds = unsigned((now-stalled_since+999)/1000);
                process.diagnose(s, true, false);
                emit("GameHang",process.client ? "Window stopped responding" : "Server ticks stopped","unresponsive");
                s.native = {}; // never reuse a hang dump for a later crash
            }
        } else stalled_since = 0;
    }
    process.cleanup();
    try {
        sj_updater_post_exit_sync(executable(), process.client);
    } catch (const exception &error) {
        fprintf(stderr, "StarveJIT post-exit update failed (%s)\n", error.what());
    }
    return 0;
}

static int run(const vector<fs::path> &args)
{
    int updater_rc = 0;
    if (sj_updater_try_handle_cli(args, updater_rc))
        return updater_rc;
#ifdef _WIN32
    if (args.size()==1) return configure();
#endif
    if (args.size()==2) {
        if (args[1]=="--enable") return set_enabled(true);
        if (args[1]=="--disable") return set_enabled(false);
        if (args[1]=="--status") {
            puts(reporting_enabled() ? "enabled" : "disabled");
            return 0;
        }
    }
    if ((args.size()!=6 && args.size()!=7) || args[1]!="--watch" ||
        (args[4]!="client" && args[4]!="server") || (args[5]!="on" && args[5]!="off")) return 2;
    uint32_t pid = 0;
    auto value = args[2].string();
    auto parsed = from_chars(value.data(),value.data()+value.size(),pid);
    if (!pid || parsed.ec != errc() || parsed.ptr != value.data()+value.size()) return 2;
    auto p = make_process(pid,args[4]=="client",args[3]);
    p->jit = args[5]=="on";
    return monitor(*p,args.size()==7 ? args[6] : fs::path{});
}

#ifdef _WIN32
int wmain(int argc, wchar_t **argv)
#else
int main(int argc, char **argv)
#endif
try {
#ifndef _WIN32
    umask(0077);
#endif
    return run(vector<fs::path>(argv,argv+argc));
} catch (const exception &error) {
    fprintf(stderr,"StarveJIT reporter: %s\n",error.what());
    return 5;
}
