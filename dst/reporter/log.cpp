#include "report.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdio>
#include <regex>
#include <sstream>
#include <string_view>
#include <unordered_map>

using namespace std;

static string trim(string s)
{
    size_t a = 0;
    while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    size_t b = s.size();
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

// Keep the source, message and locals untouched. Only the grouping key
// removes run-specific values. A long Lua string must not exhaust the regex stack.
string normalize_for_fingerprint(const string &text)
{
    auto word = [](unsigned char c) { return isalnum(c) || c == '_'; };
    string out;
    for (size_t i = 0; i < text.size();) {
        if (text[i] == '0' && i+2 < text.size() && (text[i+1] == 'x' || text[i+1] == 'X') &&
            isxdigit(static_cast<unsigned char>(text[i+2]))) {
            i += 2;
            while (i < text.size() && isxdigit(static_cast<unsigned char>(text[i]))) ++i;
            out += "0x*";
        } else if (text[i] >= '0' && text[i] <= '9') {
            size_t start = i++;
            while (i < text.size() && text[i] >= '0' && text[i] <= '9') ++i;
            if (i-start >= 5 && (!start || !word(text[start-1])) && (i == text.size() || !word(text[i]))
                && !(start >= 9 && text.compare(start-9,9,"workshop-") == 0)) out += "<id>";
            else out.append(text,start,i-start);
        } else out += text[i++];
    }
    return out;
}

bool TelemetrySnapshot::classify_code_addr(uint64_t addr, string &region,
                                           string &label, string &range_desc,
                                           uint64_t &rel_off) const
{
    if ((!valid && !crash_recorded) || !addr) return false;
    for (const auto &r : ranges) {
        if (addr >= r.base && addr - r.base < r.size) {
            rel_off = addr - r.base;
            char buf[96];
            snprintf(buf, sizeof(buf), "0x%llx+0x%llx (size=0x%llx)",
                     static_cast<unsigned long long>(r.base),
                     static_cast<unsigned long long>(rel_off),
                     static_cast<unsigned long long>(r.size));
            range_desc = buf;
            switch (r.kind) {
            case SJ_RANGE_TRACE_MCODE:
                region = "jit_trace_mcode";
                label = "JIT:trace_mcode";
                return true;
            case SJ_RANGE_MJIT_ARENA:
                region = "jit_mjit";
                label = "JIT:mjit";
                return true;
            case SJ_RANGE_ESTUB:
                region = "jit_estub";
                label = "JIT:estub";
                return true;
            case SJ_RANGE_TRAMPOLINE:
                region = "trampoline";
                label = "StarveJIT:trampoline";
                return true;
            default:
                return false;
            }
        }
    }
    if (crash_recorded && addr == crash_rip && (crash_trace_no || !crash_trace_loc.empty())) {
        region = "jit_trace_mcode";
        label = "JIT:trace_mcode";
        rel_off = 0;
        range_desc = crash_trace_no ? ("trace#" + to_string(crash_trace_no)) : "JIT:trace_mcode";
        return true;
    }
    return false;
}

string LuaFault::reason() const
{
    return message.empty() ? "Lua runtime error" : message;
}

string LuaFault::fingerprint_key() const
{
    string key = normalize_for_fingerprint(message.empty() ? "Lua runtime error" : message);
    auto first = find_if(frames.begin(), frames.end(), [](const Frame &f) {
        return f.file != "[C]" && f.file != "(tail call)";
    });
    if (first != frames.end()) {
        key += " @ " + first->location();
        // If the crash site is in vanilla scripts/, include the first mod caller so
        // different mods triggering the same vanilla helper stay distinct.
        if (first->file.find("scripts/") == 0) {
            for (const auto &f : frames) {
                if (f.file.find("scripts/") != 0 && f.file != "[C]" && f.file != "(tail call)") {
                    key += " via " + f.location();
                    break;
                }
            }
        }
    }
    return key;
}

string FoldedLog::format_entry(const FoldedLine &e)
{
    string out;
    if (!e.first_stamp.empty()) {
        out += "[";
        out += e.first_stamp;
        out += "]: ";
    }
    out += e.body;
    if (e.count > 1) {
        out += "  [x" + to_string(e.count);
        if (!e.last_stamp.empty() && e.last_stamp != e.first_stamp)
            out += ", last " + e.last_stamp;
        out += "]";
    }
    return out;
}

void FoldedLog::append_entry(deque<FoldedLine> &buf, size_t &bytes,
                             const string &stamp, const string &body,
                             bool bounded)
{
    // Collapse immediate consecutive repeats.
    if (!buf.empty() && buf.back().body == body) {
        ++buf.back().count;
        if (!stamp.empty()) buf.back().last_stamp = stamp;
        return;
    }

    // Collapse repeating 2-line or 3-line cycles (common in DST per-tick mod spam).
    // If buf ends with [A, B, A] and incoming is B -> fold into [A, B] incrementing their counts.
    for (size_t period : {size_t(2), size_t(3)}) {
        if (buf.size() >= period * 2 - 1) {
            bool match = true;
            // Candidate second repetition spans indices [n - period + 1 .. n - 1] + incoming `body`.
            const size_t n = buf.size();
            const size_t base1 = n - (period * 2 - 1);
            const size_t base2 = n - (period - 1);
            for (size_t k = 0; k + 1 < period; ++k) {
                if (buf[base1 + k].body != buf[base2 + k].body) {
                    match = false;
                    break;
                }
            }
            if (match && buf[base1 + period - 1].body == body) {
                // Fold the partial second repetition back into the first repetition.
                for (size_t k = 0; k < period; ++k) {
                    unsigned add = (k + 1 < period) ? buf[base2 + k].count : 1u;
                    buf[base1 + k].count += add;
                    if (k + 1 < period && !buf[base2 + k].last_stamp.empty())
                        buf[base1 + k].last_stamp = buf[base2 + k].last_stamp;
                    else if (k + 1 == period && !stamp.empty())
                        buf[base1 + k].last_stamp = stamp;
                }
                for (size_t k = 0; k + 1 < period; ++k) {
                    bytes -= buf.back().body.size() + 32;
                    buf.pop_back();
                }
                return;
            }
        }
    }

    FoldedLine e{stamp, stamp, body, 1};
    bytes += body.size() + 32;
    buf.push_back(move(e));

    if (bounded) {
        while ((bytes > kMaxTailBytes || buf.size() > kMaxTailLines) && buf.size() > 1) {
            bytes -= buf.front().body.size() + 32;
            omitted_lines_ += buf.front().count;
            buf.pop_front();
        }
    }
}

void FoldedLog::push(const string &stamp, const string &raw_body)
{
    string body = raw_body;
    if (body.size() > kMaxTailBytes-64) body.resize(kMaxTailBytes-64);
    if (!split_) {
        append_entry(startup_, startup_bytes_, stamp, body, false);
        // A three-line cycle can still merge with the last five entries.
        // Keep that lookahead so line 80 does not split a spam burst.
        if (startup_.size() >= kStartupCap+5) {
            while (startup_.size()>kStartupCap) {
                size_t bytes=startup_.back().body.size()+32;
                startup_bytes_-=bytes;
                tail_bytes_+=bytes;
                tail_.push_front(move(startup_.back()));
                startup_.pop_back();
            }
            split_ = true;
        }
    } else {
        append_entry(tail_, tail_bytes_, stamp, body, true);
    }
}

void FoldedLog::reset()
{
    startup_.clear();
    tail_.clear();
    startup_bytes_ = 0;
    tail_bytes_ = 0;
    omitted_lines_ = 0;
    split_ = false;
}

string FoldedLog::render(size_t limit) const
{
    string header, recent;
    size_t n=0;
    for (const auto &entry : startup_)
        (n++ < kStartupCap ? header : recent) += format_entry(entry) + "\n";
    for (const auto &entry : tail_) recent += format_entry(entry) + "\n";
    if (recent.size()>kMaxTailBytes) recent.erase(0,recent.size()-kMaxTailBytes);
    if (omitted_lines_) header += "\n--- [ " + to_string(omitted_lines_) +
        " intermediate log lines omitted ] ---\n\n";
    string text = header + recent;
    if (limit && text.size()>limit) {
        size_t start = text.size()-limit;
        if (start > 0 && text[start - 1] == '\n') {
            text.erase(0, start);
        } else {
            auto nl = text.find('\n', start);
            text.erase(0, nl == string::npos || nl+1==text.size() ? start : nl+1);
        }
    }
    return text;
}

static bool ends_with_lua(string_view file)
{
    if (file.size() < 4) return false;
    const size_t n = file.size();
    return file[n - 4] == '.' &&
           tolower(static_cast<unsigned char>(file[n - 3])) == 'l' &&
           tolower(static_cast<unsigned char>(file[n - 2])) == 'u' &&
           tolower(static_cast<unsigned char>(file[n - 1])) == 'a';
}

static bool is_ident_chunkname(string_view s)
{
    if (s.size() < 2 || s.size() > 96) return false;
    unsigned char c0 = static_cast<unsigned char>(s[0]);
    if (!(isalpha(c0) || c0 == '_')) return false;
    bool has_digit_or_underscore = (c0 == '_');
    for (size_t i = 1; i < s.size(); ++i) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        if (!(isalnum(c) || c == '_' || c == '-' || c == '.')) return false;
        if (isdigit(c) || c == '_') has_digit_or_underscore = true;
    }
    return has_digit_or_underscore;
}

static bool has_script_path_prefix(string_view s)
{
    if (s.rfind("scripts/", 0) == 0 || s.rfind("scripts\\", 0) == 0 ||
        s.rfind("../mods/", 0) == 0 || s.rfind("..\\mods\\", 0) == 0 ||
        s.rfind("mods/", 0) == 0 || s.rfind("mods\\", 0) == 0 ||
        s.rfind("scriptlibs/", 0) == 0 || s.rfind("scriptlibs\\", 0) == 0)
        return true;
    if (s.size() >= 3 && isalpha(static_cast<unsigned char>(s[0])) &&
        s[1] == ':' && (s[2] == '/' || s[2] == '\\'))
        return true;
    return false;
}

static bool looks_like_clean_script_path(string_view s)
{
    if (s.empty()) return false;
    for (unsigned char c : s) {
        if (c < 0x20) return false;
        switch (c) {
        case '=': case '(': case ')': case '{': case '}':
        case '"': case '\'': case ';': case '<': case '>': case '@':
            return false;
        default:
            break;
        }
    }
    for (string_view kw : {"local ", "return ", "for ", "while ", "if ", "function ", "do ", "cannot "}) {
        if (s.rfind(kw, 0) == 0) return false;
    }
    if (ends_with_lua(s)) {
        if (s.find(' ') != string_view::npos && s.find_first_of("/\\") == string_view::npos)
            return false;
        return true;
    }
    if (s.size() > 6 && s.substr(s.size() - 3) == "..." && has_script_path_prefix(s))
        return true;
    return false;
}

static bool is_inline_console_snippet(const Frame &f, bool from_string)
{
    if (!from_string) return false;
    if (f.file == "[C]" || f.file == "(tail call)") return false;
    if (looks_like_clean_script_path(f.file)) return false;
    return true;
}

static bool is_unquoted_inline_code_frame(const Frame &f)
{
    if (f.file.empty() || f.file == "[C]" || f.file == "(tail call)") return false;
    if (is_ident_chunkname(f.file) || looks_like_clean_script_path(f.file)) return false;
    return f.file.find_first_of("=(){}\";<>") != string::npos ||
           f.file.rfind("local ", 0) == 0 ||
           f.file.rfind("return ", 0) == 0 ||
           f.file.rfind("function ", 0) == 0;
}

static bool is_remote_execute_line(const string &tbody)
{
    static constexpr char kMarker[] = "] ReceiveRemoteExecute(";
    static constexpr size_t kMarkerLen = sizeof(kMarker) - 1;
    if (tbody.rfind("Remote execute:", 0) == 0) return true;
    if (tbody.rfind("RemoteCommandInput:", 0) == 0) return true;
    if (!tbody.empty() && tbody[0] == '[') {
        size_t rb = tbody.find(']');
        if (rb != string::npos &&
            tbody.compare(rb, kMarkerLen, kMarker) == 0)
            return true;
    }
    return false;
}

namespace {

enum class CrsmKind {
    kNone = 0,
    kOnDisplayError, // [CRSM] OnDisplayError (lets ERROR\t<real header> rescue truncated Pass 1, suppresses bare ERROR\t)
    kOpenDump,       // TRACEBACK\t, bare ERROR\t, Insight crash block
    kLuaErrorBlock,  // ----------Lua Error Start---------- .. ----------Lua Error End----------
    kLogUpload,      // ErrorTraceStart By LogUpLoad .. ErrorTraceEnd By LogUpLoad
};

struct LogParserExt {
    CrsmKind crsm_kind = CrsmKind::kNone;
    unsigned crsm_lines = 0;
    bool prev_was_error_banner = false;
    bool header_was_hash = false;
    bool collecting_hash_trace = false;
    bool trace_recovered = false;
    bool trace_had_explicit_header = false;
    bool trace_has_stacktrace_lua_format = false;
    bool trace_preceded_by_diag_label = false;
    bool merging_outer_trace = false;
    vector<Frame> outer_merge_frames;

    void reset_trace() {
        header_was_hash = false;
        collecting_hash_trace = false;
        trace_recovered = false;
        trace_had_explicit_header = false;
        trace_has_stacktrace_lua_format = false;
        trace_preceded_by_diag_label = false;
        merging_outer_trace = false;
        outer_merge_frames.clear();
    }
};

LogParserExt &ext_for(const Diagnostics *self)
{
    thread_local unordered_map<const Diagnostics *, LogParserExt> states;
    if (states.size() > 64 && states.find(self) == states.end())
        states.clear();
    return states[self];
}

bool same_frame(const Frame &a, const Frame &b)
{
    return a.file == b.file && (a.file == "[C]" ? a.function == b.function : a.line == b.line);
}

bool meaningful_frame(const Frame &f)
{
    return !f.file.empty() && f.file != "[C]" && f.file != "(tail call)" &&
           f.file != "scripts/stacktrace.lua";
}

// Passes start at the fault. Consume even frames without locals, so a later
// recursive activation cannot donate its locals to an earlier one.
void merge_frame_vars(vector<Frame> &longer, const vector<Frame> &shorter)
{
    size_t i = 0, j = 0;
    while (i < longer.size() && j < shorter.size()) {
        if (same_frame(longer[i], shorter[j])) {
            if (longer[i].vars.empty()) longer[i].vars = shorter[j].vars;
            ++i;
            ++j;
        } else if (!meaningful_frame(longer[i])) {
            ++i;
        } else if (!meaningful_frame(shorter[j])) {
            ++j;
        } else {
            break;
        }
    }
}

void merge_outer_frames_into_inner(vector<Frame> &inner, vector<Frame> &outer)
{
    if (outer.empty()) return;
    if (inner.empty()) {
        inner.swap(outer);
        return;
    }
    auto first = outer.begin();
    while (first != outer.end() && first->file == "[C]" &&
           (first->function.empty() || first->function == "?")) ++first;

    // Both traces run from fault to caller. Match the longest contiguous
    // suffix/prefix, never replace the tail at the first repeated SpawnPrefab.
    size_t count = min(inner.size(), size_t(outer.end() - first));
    while (count && !equal(inner.end() - count, inner.end(), first, same_frame)) --count;
    auto match = inner.end() - count;
    if (!count && first != outer.end()) {
        // A shorter re-dump may stop before the last recorded caller.
        match = find_end(inner.begin(), inner.end(), first, outer.end(), same_frame);
        if (match != inner.end()) count = size_t(outer.end() - first);
    }
    for (size_t i = 0; i < count; ++i)
        if (match[i].vars.empty()) match[i].vars = move(first[i].vars);
    for (auto it = first + count; it != outer.end(); ++it) inner.push_back(move(*it));
    outer.clear();
}

bool is_caught_pcall_spawnprefab(const vector<Frame> &frames)
{
    // Only a direct protected call is a probe. A mod/RPC frame between
    // SpawnPrefab and pcall can rethrow the error to the game.
    for (size_t i = 1; i < frames.size(); ++i) {
        if (frames[i].file != "[C]" ||
            (frames[i].function != "pcall" && frames[i].function != "xpcall")) continue;
        size_t j = i;
        while (j && frames[j-1].file == "(tail call)") --j;
        if (!j) continue;
        const auto &callee = frames[j-1];
        return (callee.file == "[C]" && callee.function == "SpawnPrefab") ||
               (callee.file == "scripts/mainfunctions.lua" &&
                (callee.line == 436 || callee.function == "SpawnPrefab"));
    }
    return false;
}

vector<string> meaningful_frame_locs(const vector<Frame> &frames)
{
    vector<string> out;
    for (const auto &f : frames) {
        if (!meaningful_frame(f)) continue;
        string loc = f.location();
        if (out.empty() || out.back() != loc)
            out.push_back(move(loc));
    }
    return out;
}

bool is_loc_prefix(const vector<string> &a, const vector<string> &b)
{
    if (a.empty() || b.empty()) return false;
    const auto &shorter = a.size() <= b.size() ? a : b;
    const auto &longer = a.size() <= b.size() ? b : a;
    for (size_t i = 0; i < shorter.size(); ++i) {
        if (shorter[i] != longer[i]) return false;
    }
    return true;
}

bool has_crash_error_context(const vector<Frame> &frames, const LogParserExt &ext)
{
    if (ext.trace_has_stacktrace_lua_format) return true;
    if (frames.empty()) return false;
    if (frames.front().file == "[C]" &&
        (frames.front().function == "error" || frames.front().function == "assert"))
        return true;
    if (!ext.trace_preceded_by_diag_label) {
        for (const auto &f : frames) {
            if (f.function == "ModSafeStartup" || f.function == "InitializeModMain" ||
                (f.file == "scripts/gamelogic.lua" && f.function == "main chunk"))
                return true;
        }
    }
    return false;
}

bool ends_with_sv(string_view s, string_view suffix)
{
    return s.size() >= suffix.size() &&
           s.substr(s.size() - suffix.size()) == suffix;
}

bool is_diagnostic_trace_label(string_view s)
{
    if (s.empty()) return false;
    if (s == "traceback") return true;
    // UTF-8 "调用栈：" and "调用栈:"
    if (ends_with_sv(s, "\xe8\xb0\x83\xe7\x94\xa8\xe6\xa0\x88\xef\xbc\x9a") ||
        ends_with_sv(s, "\xe8\xb0\x83\xe7\x94\xa8\xe6\xa0\x88:") ||
        ends_with_sv(s, "stack:") ||
        ends_with_sv(s, "traceback:"))
        return true;
    return false;
}

bool is_promotable_stamped_error_body(const string &s)
{
    if (s.empty() || s == "ERROR" || s == "TRACEBACK") return false;
    if (s.find('\t') != string::npos) return false;
    if (is_diagnostic_trace_label(s)) return false;
    if (s.front() == '[' &&
        s.rfind("[string \"", 0) != 0 &&
        s.rfind("[Error", 0) != 0)
        return false;
    for (string_view pfx : {
            "WARNING!", "Warning:", "Looking for default texture ",
            "Error Looking for default texture ", "Could not find anim ",
            "Could not load mod_config_data/", "FMOD Error:", "CURL ERROR:",
            "Stale Component Reference:", "Invalid RPC ", "SpawnSaveRecord [",
            "Disabling "}) {
        if (s.rfind(pfx, 0) == 0) return false;
    }
    return true;
}

bool is_klei_error_banner(string_view tbody)
{
    if (tbody.rfind("MOD ERROR:", 0) == 0) return true;
    if (tbody.find("Error loading mod") != string_view::npos) return true;
    if (tbody.rfind("error calling ", 0) == 0) return true;
    // Localized mod crash banners such as "[DST] 神话书说模组崩溃！"
    if (ends_with_sv(tbody, "\xe6\xa8\xa1\xe7\xbb\x84\xe5\xb4\xa9\xe6\xba\x83\xef\xbc\x81") ||
        ends_with_sv(tbody, "\xe6\xa8\xa1\xe7\xbb\x84\xe5\xb4\xa9\xe6\xba\x83!"))
        return true;
    return false;
}

bool is_crsm_hard_lifecycle_exit(string_view tbody)
{
    for (string_view step : {
            "Starting Up", "cGame::StartPlaying", "LOADING LUA",
            "Load FE", "Reset() returning", "Shutting down",
            "[CRSM] \xe7\xad\x89\xe5\xbe\x85\xe6\x81\xa2\xe5\xa4\x8d",
            "[CRSM] \xe6\x89\xa7\xe8\xa1\x8c\xe5\x85\xb3\xe9\x97\xad",
            "[CRSM] \xe6\x89\xa7\xe8\xa1\x8c\xe5\xad\x98\xe6\xa1\xa3"}) {
        if (tbody.rfind(step, 0) == 0) return true;
    }
    return false;
}

} // namespace

void Diagnostics::finish_trace()
{
    auto &ext = ext_for(this);
    if (log.empty() && !collecting && !header_pending && pending.empty()) {
        ext = {};
    }
    if (collecting && !ext.outer_merge_frames.empty()) {
        merge_outer_frames_into_inner(current.frames, ext.outer_merge_frames);
    }

    auto clear_all = [&]() {
        current = {};
        collecting = false;
        first_frame_seen = false;
        speculative_message = false;
        in_panic_var = false;
        header_pending = false;
        header_stamp.clear();
        header_from_string = false;
        header_wrapped = false;
        ext.reset_trace();
    };

    bool suppress_error = false;
    if (!collecting && header_pending && !header_wrapped && !current.frames.empty()) {
        // DST's ExecuteConsoleCommand() runs pcall(fn) and calls nolineprint(r)
        // with no "LUA ERROR stack traceback:" block. Never suppress any error
        // that has a traceback (collecting == true) or a crash-logger wrapper.
        if (!last_remote_exec_stamp.empty() &&
            !header_stamp.empty() &&
            header_stamp == last_remote_exec_stamp) {
            suppress_error = true;
            last_remote_exec_stamp.clear();
        } else if (current.frames.size() == 1 &&
                   (is_inline_console_snippet(current.frames[0], header_from_string) ||
                    current.frames[0].file == "scripts/consolecommands.lua")) {
            suppress_error = true;
        }
    } else if (collecting) {
        if (ext.trace_recovered && is_caught_pcall_spawnprefab(current.frames)) {
            suppress_error = true;
        } else if (!ext.trace_had_explicit_header) {
            if (!current.frames.empty() && is_unquoted_inline_code_frame(current.frames.front())) {
                suppress_error = true;
            } else if (current.message.empty()) {
                const auto locs = meaningful_frame_locs(current.frames);
                if (locs.empty() || !has_crash_error_context(current.frames, ext)) {
                    suppress_error = true;
                }
            }
        }
    }

    if (!suppress_error && (collecting || (header_pending && (!current.frames.empty() || header_wrapped)))) {
        if (!current.frames.empty() || !current.message.empty()) {
            const auto key = current.fingerprint_key();
            if (sent_lua_keys.count(key)) {
                clear_all();
                return;
            }
            // Suppress a delayed headless re-dump whose crash site was already sent in this session.
            if (current.message.empty()) {
                static constexpr string_view kHeadlessPrefix = "Lua runtime error";
                if (key.size() > kHeadlessPrefix.size() &&
                    key.compare(0, kHeadlessPrefix.size(), kHeadlessPrefix) == 0) {
                    string_view suffix(key.data() + kHeadlessPrefix.size(),
                                       key.size() - kHeadlessPrefix.size());
                    const bool has_via = suffix.find(" via ") != string_view::npos;
                    for (const auto &sk : sent_lua_keys) {
                        if (ends_with_sv(sk, suffix)) {
                            clear_all();
                            return;
                        }
                        if (!has_via) {
                            string prefix_via = string(suffix) + " via ";
                            if (sk.find(prefix_via) != string::npos) {
                                clear_all();
                                return;
                            }
                        }
                    }
                }
            }
            const string norm_msg = normalize_for_fingerprint(current.reason());
            const string top_loc = current.frames.empty() ? "" : current.frames.front().location();
            const auto cur_locs = meaningful_frame_locs(current.frames);
            auto found = find_if(pending.begin(), pending.end(), [&](const LuaFault &other) {
                if (other.fingerprint_key() == key) return true;
                const string other_norm = normalize_for_fingerprint(other.reason());
                // Merge a truncated Pass-1 copy (1..N frames) with a full Pass-2 stack
                // of the exact same normalized error message in the same batch.
                if (other_norm == norm_msg) {
                    if ((other.frames.size() <= 1 || current.frames.size() <= 1) &&
                        !top_loc.empty() && !other.frames.empty() &&
                        other.frames.front().location() == top_loc)
                        return true;
                    if (!cur_locs.empty() && is_loc_prefix(cur_locs, meaningful_frame_locs(other.frames)))
                        return true;
                }
                // Merge a headless "Lua runtime error" duplicate with a titled fault
                // sharing the same crash-site frame prefix in the same batch.
                if (current.message.empty() != other.message.empty() &&
                    !cur_locs.empty() &&
                    is_loc_prefix(cur_locs, meaningful_frame_locs(other.frames))) {
                    return true;
                }
                return false;
            });
            if (found != pending.end()) {
                ++found->occurrences;
                const auto found_locs = meaningful_frame_locs(found->frames);
                if (cur_locs.size() > found_locs.size() ||
                    (cur_locs.size() == found_locs.size() && current.frames.size() > found->frames.size())) {
                    merge_frame_vars(current.frames, found->frames);
                    found->frames = move(current.frames);
                } else {
                    merge_frame_vars(found->frames, current.frames);
                }
                if (found->message.empty() && !current.message.empty())
                    found->message = move(current.message);
            } else if (pending.size() < 12) {
                pending.push_back(move(current));
            }
        }
    }
    clear_all();
}

static bool is_valid_header_file_prefix(string_view file)
{
    if (file.empty() || file.size() > 260) return false;
    if (file.front() == '#' || file.front() == '[' || file.front() == '{')
        return false;
    if (file.find(": ") != string_view::npos) return false;
    // Reject full-width Chinese colon "：" (\xef\xbc\x9a) in caught mod log tags.
    if (file.find("\xef\xbc\x9a") != string_view::npos) return false;
    for (char c : file) {
        if (c == '"' || c == '{' || c == '}' || c == '\t' || c == '[' || c == ']')
            return false;
    }
    return true;
}

static bool find_traceback_paren_loc(string_view text, size_t &open_out,
                                     size_t &close_out, int &line_out)
{
    size_t pos = 0;
    while ((pos = text.find('(', pos)) != string_view::npos) {
        if (pos > 0) {
            int ln = 0;
            const char *p0 = text.data() + pos + 1;
            const char *pe = text.data() + text.size();
            auto r1 = from_chars(p0, pe, ln);
            if (r1.ec == errc() && r1.ptr > p0 && ln > 0 && r1.ptr < pe && *r1.ptr == ',') {
                int col = 0;
                const char *p1 = r1.ptr + 1;
                auto r2 = from_chars(p1, pe, col);
                if (r2.ec == errc() && r2.ptr > p1 && col >= 0 && r2.ptr < pe && *r2.ptr == ')') {
                    size_t close_idx = static_cast<size_t>(r2.ptr - text.data());
                    string_view after = text.substr(close_idx + 1);
                    if (after.substr(0, 4) == " in " ||
                        (after.find_first_not_of(" \t\r") == string_view::npos &&
                         is_ident_chunkname(text.substr(0, pos)))) {
                        open_out = pos;
                        close_out = close_idx;
                        line_out = ln;
                        return true;
                    }
                }
            }
        }
        ++pos;
    }
    return false;
}

static bool find_traceback_colon_loc(string_view text, size_t &colon_out,
                                     size_t &after_line_out, int &line_out)
{
    size_t pos = 0;
    while ((pos = text.find(':', pos)) != string_view::npos) {
        if (pos > 0) {
            // Skip Windows drive letter "C:/" or "C:\"
            if (pos == 1 && isalpha(static_cast<unsigned char>(text[0])) &&
                pos + 1 < text.size() && (text[pos + 1] == '/' || text[pos + 1] == '\\')) {
                pos += 2;
                continue;
            }
            int ln = 0;
            const char *p0 = text.data() + pos + 1;
            const char *pe = text.data() + text.size();
            auto r1 = from_chars(p0, pe, ln);
            if (r1.ec == errc() && r1.ptr > p0) {
                size_t next_idx = static_cast<size_t>(r1.ptr - text.data());
                string_view after = text.substr(next_idx);
                if (after.empty() || after.front() == ':' ||
                    after.front() == ' ' || after.front() == '\t' || after.front() == '\r') {
                    colon_out = pos;
                    after_line_out = next_idx;
                    line_out = ln;
                    return true;
                }
            }
        }
        ++pos;
    }
    return false;
}

// Recognize quoted chunks and paths with spaces, drive letters or UTF-8.
// Supports file.lua:line, DST ModSafeStartup file.lua(line,col), encrypted
// extensionless p2716271252:line / p2716271252(line,col), and inline chunks.
// Leave the message/function text outside the location parser.
static bool location(string_view &text, Frame &frame, bool traceback,
                     bool *from_string = nullptr)
{
    if (from_string) *from_string = false;
    auto start = text.find_first_not_of(" \t");
    if (start == string_view::npos) return false;
    text.remove_prefix(start);
    if (traceback && !text.empty() && (text.front() == '@' || text.front() == '#')) {
        text.remove_prefix(1);
        auto s2 = text.find_first_not_of(" \t");
        if (s2 == string_view::npos) return false;
        text.remove_prefix(s2);
    }
    bool paren_loc = false;
    if (text.substr(0,9) == "[string \"") {
        auto end = text.find("\"]:",9);
        if (end == string_view::npos) return false;
        frame.file = text.substr(9,end-9);
        text.remove_prefix(end+2);
        if (from_string) *from_string = true;
    } else if (traceback && (text.substr(0,4) == "=[C]" || text.substr(0,12) == "=(tail call)")) {
        size_t len = text[1] == '[' ? 4 : 12;
        frame.file = text.substr(1,len-1);
        text.remove_prefix(len);
        if (!text.empty() && text.front() == ':') {
            auto after = text.substr(1);
            int ln = 0;
            auto parsed = from_chars(after.data(), after.data() + after.size(), ln);
            if (parsed.ec == errc()) {
                frame.line = ln;
                text = after.substr(size_t(parsed.ptr - after.data()));
            }
            return true;
        }
        if (text.empty() || text.front() == ' ' || text.front() == '\t') return true;
    } else if (traceback && text.substr(0,4) == "[C]:") {
        frame.file = "[C]";
        text.remove_prefix(3);
        return true;
    } else if (traceback && text.substr(0,12) == "(tail call):") {
        frame.file = "(tail call)";
        text.remove_prefix(11);
        return true;
    } else {
        auto end = text.find(".lua:");
        if (end != string_view::npos) {
            end += 4;
            auto file = text.substr(0, end);
            if (!traceback && !is_valid_header_file_prefix(file)) return false;
            frame.file = file;
            text.remove_prefix(end);
        } else if (traceback) {
            auto pend = text.find(".lua(");
            if (pend != string_view::npos) {
                end = pend + 4;
                paren_loc = true;
                frame.file = text.substr(0, end);
                text.remove_prefix(end);
            } else {
                size_t open_p = 0, close_p = 0;
                int ln = 0;
                if (find_traceback_paren_loc(text, open_p, close_p, ln)) {
                    frame.file = text.substr(0, open_p);
                    frame.line = ln;
                    text.remove_prefix(close_p + 1);
                    return true;
                }
                size_t colon_p = 0, after_ln = 0;
                if (find_traceback_colon_loc(text, colon_p, after_ln, ln)) {
                    frame.file = text.substr(0, colon_p);
                    frame.line = ln;
                    text.remove_prefix(after_ln);
                    return true;
                }
                return false;
            }
        } else {
            auto colon = text.find(':');
            if (colon == string_view::npos || !is_ident_chunkname(text.substr(0, colon)))
                return false;
            frame.file = text.substr(0, colon);
            text.remove_prefix(colon);
        }
    }
    if (paren_loc) {
        if (text.empty() || text.front() != '(') return false;
        text.remove_prefix(1);
        auto parsed = from_chars(text.data(), text.data()+text.size(), frame.line);
        if (parsed.ec != errc()) return false;
        text.remove_prefix(size_t(parsed.ptr - text.data()));
        if (!text.empty() && text.front() == ',') {
            text.remove_prefix(1);
            int col = 0;
            auto cp = from_chars(text.data(), text.data()+text.size(), col);
            if (cp.ec != errc()) return false;
            text.remove_prefix(size_t(cp.ptr - text.data()));
        }
        if (text.empty() || text.front() != ')') return false;
        text.remove_prefix(1);
        return true;
    }
    if (text.empty() || text.front() != ':') return false;
    text.remove_prefix(1);
    auto parsed = from_chars(text.data(), text.data()+text.size(), frame.line);
    if (parsed.ec != errc()) return false;
    if (!traceback && frame.line <= 0) return false;
    text.remove_prefix(size_t(parsed.ptr - text.data()));
    return true;
}

static bool is_require_continuation_line(string_view body)
{
    auto p = body.find_first_not_of(" \t");
    if (p == string_view::npos || p == 0) return false;
    auto t = body.substr(p);
    return t.substr(0, 9) == "no field " ||
           t.substr(0, 8) == "no file " ||
           t.substr(0, 10) == "no module ";
}

static bool parse_traceback_frame(string_view body, Frame &frame,
                                  bool *stacktrace_lua_fmt = nullptr);

static bool is_locationless_lua_error_header(string_view s, bool wrapped)
{
    if (s.empty()) return false;
    if (s.substr(0, 8) == "module '" && s.find("' not found:") != string_view::npos)
        return true;
    if (s.substr(0, 22) == "error loading module '")
        return true;
    if (s.substr(0, 38) == "loop or previous error loading module '")
        return true;
    if (s.substr(0, 19) == "Error loading file ")
        return true;
    if (s == "C stack overflow" || s == "stack overflow" || s == "not enough memory" ||
        s == "cannot resume non-suspended coroutine" || s == "cannot resume dead coroutine" ||
        s == "assertion failed!")
        return true;
    if (s.substr(0, 11) == "attempt to ")
        return true;
    if (s.substr(0, 15) == "table index is ")
        return true;
    if (s.substr(0, 10) == "variable '" && s.find("is not declared") != string_view::npos)
        return true;
    if (s.substr(0, 21) == "assign to undeclared ")
        return true;
    if (s.substr(0, 14) == "bad argument #" && s.find(" to '") != string_view::npos)
        return true;
    if (s.substr(0, 9) == "calling '" && s.find("' on bad self") != string_view::npos)
        return true;
    if (wrapped && s != "nil" && s != "false" && s != "stack traceback:" &&
        s.substr(0, 26) != "LUA ERROR stack traceback:" &&
        s.front() != '#' && s.front() != '@') {
        Frame probe;
        if (!parse_traceback_frame(s, probe)) return true;
    }
    return false;
}

static bool parse_lua_error_header(string_view body, Frame &frame, string &msg,
                                   bool *from_string = nullptr,
                                   bool *wrapped_error = nullptr,
                                   bool *hash_prefixed = nullptr)
{
    if (from_string) *from_string = false;
    if (wrapped_error) *wrapped_error = false;
    if (hash_prefixed) *hash_prefixed = false;
    frame = {};
    bool wrapped = false;
    bool saw_hash = false;
    if (body.substr(0, 6) == "ERROR\t") {
        body.remove_prefix(6);
        wrapped = true;
    }
    // Strip mod crash-logger wrappers such as:
    //   "[workshop-2189004162 (Insight)]:\t\tText:\t[string \"...\"]:364: ..."
    if (!body.empty() && body.front() == '[') {
        auto close = body.find("]:");
        if (close != string_view::npos) {
            string_view rest = body.substr(close + 2);
            auto p = rest.find_first_not_of(" \t");
            if (p != string_view::npos && rest.substr(p, 5) == "Text:") {
                rest.remove_prefix(p + 5);
                auto q = rest.find_first_not_of(" \t");
                if (q != string_view::npos) {
                    body = rest.substr(q);
                    wrapped = true;
                }
            }
        }
    }
    for (int pass = 0; pass < 3; ++pass) {
        if (body.substr(0, 17) == "DoLuaFile Error: ") {
            body.remove_prefix(17);
            continue;
        }
        static constexpr string_view kZhCrashFull = "\xe5\xb4\xa9\xe6\xba\x83\xe4\xbf\xa1\xe6\x81\xaf\xef\xbc\x9a";
        static constexpr string_view kZhCrashAscii = "\xe5\xb4\xa9\xe6\xba\x83\xe4\xbf\xa1\xe6\x81\xaf:";
        if (body.substr(0, kZhCrashFull.size()) == kZhCrashFull ||
            body.substr(0, kZhCrashAscii.size()) == kZhCrashAscii) {
            size_t plen = body.substr(0, kZhCrashFull.size()) == kZhCrashFull
                              ? kZhCrashFull.size()
                              : kZhCrashAscii.size();
            string_view after = body.substr(plen);
            while (!after.empty() && (after.front() == ' ' || after.front() == '\t'))
                after.remove_prefix(1);
            if (after.substr(0, 9) == "[string \"" || (!after.empty() && after.front() == '#')) {
                body = after;
                continue;
            }
        }
        if (!body.empty() && body.front() == '#' &&
            (body.size() < 2 || body[1] != '#') &&
            body.substr(0, 27) != "#LUA ERROR stack traceback:") {
            body.remove_prefix(1);
            saw_hash = true;
            continue;
        }
        break;
    }
    const bool indented = !body.empty() && (body.front() == ' ' || body.front() == '\t');
    string_view loc_body = body;
    if (!location(loc_body, frame, false, from_string) || loc_body.empty() || loc_body.front() != ':') {
        frame = {};
        if (from_string) *from_string = false;
        if (indented && !wrapped) return false;
        string_view plain = body;
        while (!plain.empty() && (plain.front() == ' ' || plain.front() == '\t')) plain.remove_prefix(1);
        while (!plain.empty() && (plain.back() == ' ' || plain.back() == '\t' || plain.back() == '\r'))
            plain.remove_suffix(1);
        if (!is_locationless_lua_error_header(plain, wrapped)) return false;
        msg = string(plain);
        if (wrapped_error) *wrapped_error = wrapped;
        if (hash_prefixed) *hash_prefixed = saw_hash;
        return true;
    }
    auto message_after_colon = [](string_view rest, bool indented) -> string_view {
        rest.remove_prefix(1);
        if (!rest.empty() && rest.front() == ' ') rest.remove_prefix(1);
        while (!rest.empty() && (rest.back() == ' ' || rest.back() == '\t' || rest.back() == '\r'))
            rest.remove_suffix(1);
        auto desc = rest;
        while (!desc.empty() && (desc.front() == ' ' || desc.front() == '\t')) desc.remove_prefix(1);
        if ((indented && desc.substr(0, 3) == "in ") || desc.substr(0, 12) == "in function " ||
            desc == "in main chunk" || desc == "in ?" || desc.substr(0, 4) == "in (")
            return {};
        return rest;
    };
    body = message_after_colon(loc_body, indented);
    if (body.empty()) return false;
    // DisplayBadMods can repeatedly rethrow the same quoted error. Advance a
    // view and keep the last complete header if the inner one is truncated.
    while (frame.file == "scripts/mods.lua" && body.substr(0, 9) == "[string \"") {
        Frame inner;
        auto rest = body;
        if (!location(rest, inner, false) || inner.file.empty() ||
            rest.empty() || rest.front() != ':') break;
        rest = message_after_colon(rest, false);
        if (rest.empty()) break;
        frame = move(inner);
        body = rest;
        if (from_string) *from_string = true;
    }
    msg = body;
    if (wrapped_error) *wrapped_error = wrapped;
    if (hash_prefixed) *hash_prefixed = saw_hash;
    return true;
}

static bool parse_traceback_frame(string_view body, Frame &frame,
                                  bool *stacktrace_lua_fmt)
{
    if (stacktrace_lua_fmt) *stacktrace_lua_fmt = false;
    if (!location(body,frame,true)) return false;
    bool is_st_lua = (frame.file == "scripts/stacktrace.lua");
    if (body.empty()) {
        if (stacktrace_lua_fmt) *stacktrace_lua_fmt = is_st_lua;
        return true;
    }
    if (body.front() == ':') body.remove_prefix(1);
    string desc = trim(string(body));
    if (desc.empty()) {
        if (stacktrace_lua_fmt) *stacktrace_lua_fmt = is_st_lua;
        return true;
    }
    if (desc == "?" && (frame.file == "(tail call)" || frame.file == "[C]")) {
        if (frame.file == "(tail call)") {
            frame.scope = "tail call";
            frame.function = "(tail call)";
        }
        if (stacktrace_lua_fmt) *stacktrace_lua_fmt = is_st_lua;
        return true;
    }
    if (desc.compare(0,3,"in ")) return false;
    desc = trim(desc.substr(3));
    if (!desc.empty() && desc.front() == '(') {
        auto end = desc.find(')');
        if (end == string::npos) return false;
        frame.scope = desc.substr(1,end-1);
        desc = trim(desc.substr(end+1));
        is_st_lua = true;
    } else if (desc.compare(0, 9, "function ") == 0) {
        frame.scope = "function";
        desc = trim(desc.substr(9));
        if (desc.size() >= 2 && desc.front() == '\'' && desc.back() == '\'')
            desc = desc.substr(1, desc.size() - 2);
        else if (desc.size() >= 2 && desc.front() == '\'')
            desc.erase(0, 1);
    } else if (desc == "main chunk") {
        frame.scope = "main";
        frame.function = "main chunk";
        if (stacktrace_lua_fmt) *stacktrace_lua_fmt = is_st_lua;
        return true;
    }
    auto range = desc.rfind(" <");
    if (range != string::npos && desc.back() == '>' &&
        desc.find_first_not_of("0123456789->",range+2) == string::npos) {
        desc.resize(range);
        is_st_lua = true;
    }
    for (string suffix : {" (Lua)"," (C)"," (main)"," (tail call)"," (tail)"}) {
        if (desc.size() >= suffix.size() && desc.compare(desc.size()-suffix.size(),suffix.size(),suffix) == 0) {
            desc.resize(desc.size()-suffix.size());
            is_st_lua = true;
            break;
        }
    }
    frame.function = trim(desc);
    if (frame.function == "(tail call)" && frame.scope.empty()) frame.scope = "tail call";
    if (stacktrace_lua_fmt) *stacktrace_lua_fmt = is_st_lua;
    return true;
}

void Diagnostics::parse(const string &line)
{
    auto &ext = ext_for(this);
    if (log.empty()) {
        ext = {};
    }
    if (line.empty()) {
        log.push("", "");
        prev_stamped_body.clear();
        prev_stamp.clear();
        ext.prev_was_error_banner = false;
        return;
    }
    static const regex prefix(R"(^\[([0-9]{2,4}:[0-9]{2}:[0-9]{2})\]: ?)");
    static const regex version(R"(^Version: ([0-9]{4,9})\s{0,32}$)");
    static const regex app(R"(^Steam AppBuildID: ([0-9]{1,12})\s{0,32}$)");
    static const regex active(R"(^\[StarveJIT\] Active: StarveJIT ([0-9.a-zA-Z_-]{1,32}) \([^)]{0,256}JIT=(ON|OFF))");
    static const regex companion_ver(R"(companion=([0-9.a-zA-Z_-]{1,32})\))");
    static const regex assertion_site_re(R"(([a-zA-Z0-9_./\\-]{1,160}\.(?:cpp|cc|c|h|hpp))\(([0-9]{1,7})\))");


    smatch m;
    const bool stamped = regex_search(line, m, prefix);
    // Hours have 2..4 digits, so compare lengths before the fixed-width fields.
    const bool later_stamp = stamped && collecting && ext.collecting_hash_trace && !stamp.empty() &&
        (size_t(m[1].length()) > stamp.size() ||
         (size_t(m[1].length()) == stamp.size() && m[1] > stamp));
    if (stamped) stamp = m[1].str();
    const string body = stamped ? m.suffix().str() : line;

    const auto version_at = body.rfind(") Version:");
    const auto name_at = body.find(" (", 13);

    // Record every real log line into the repeat-folded real log tail.
    log.push(stamped ? stamp : "", body);

    const string tbody = trim(body);

    // A protected call alone is not evidence that the error was caught. Only
    // suppress a probe when the line ending its trace confirms normal play.
    if (stamped && collecting && ext.collecting_hash_trace && !shutting_down) {
        ext.trace_recovered = tbody.rfind("Sim unpaused", 0) == 0 ||
            (later_stamp && (tbody.rfind("[Join Announcement]", 0) == 0 ||
                             tbody.rfind("[Say]", 0) == 0 ||
                             tbody.rfind("Movement prediction enabled", 0) == 0));
    }

    // Ignore CRSM (crash_recovery mod), Insight, and LogUpLoad formatted dump
    // blocks so non-fatal traces or re-dumps never emit bogus/duplicate issues.
    auto end_summary = [&] {
        in_crsm_summary = false;
        ext.crsm_kind = CrsmKind::kNone;
        ext.crsm_lines = 0;
        crsm_stamp.clear();
    };
    if (in_crsm_summary && stamped && is_crsm_hard_lifecycle_exit(tbody)) {
        end_summary();  // Process the lifecycle line normally, even when indented.
    } else if (in_crsm_summary && (ext.crsm_kind == CrsmKind::kLuaErrorBlock ||
                                  ext.crsm_kind == CrsmKind::kLogUpload)) {
        // Delimiters own their contents, including nested TRACEBACK and
        // OnDisplayError lines. An end marker releases the very next line.
        if (ext.crsm_kind == CrsmKind::kLuaErrorBlock
                ? tbody == "----------Lua Error End----------"
                : tbody.find("ErrorTraceEnd By LogUpLoad") != string::npos) {
            end_summary();
        }
        return;
    }

    const bool logupload_start = stamped && tbody.find("ErrorTraceStart By LogUpLoad") != string::npos;
    const bool crsm_block_start = stamped && tbody == "----------Lua Error Start----------";
    const bool crsm_display_start = stamped && tbody == "[CRSM] OnDisplayError";
    const bool crsm_traceback_start = stamped &&
        (tbody == "TRACEBACK" || body.rfind("TRACEBACK\t", 0) == 0 || tbody.rfind("TRACEBACK\t", 0) == 0);
    const bool insight_start = stamped &&
        (tbody.find("A crash has occured (THIS DOES NOT MEAN IT WAS INSIGHT") != string::npos ||
         tbody.find("A crash has occurred (THIS DOES NOT MEAN IT WAS INSIGHT") != string::npos);
    if (logupload_start || crsm_block_start || crsm_display_start || crsm_traceback_start || insight_start) {
        if (collecting || header_pending) finish_trace();
        in_crsm_summary = true;
        ext.crsm_lines = 0;
        crsm_stamp = stamp;
        if (logupload_start) ext.crsm_kind = CrsmKind::kLogUpload;
        else if (crsm_block_start) ext.crsm_kind = CrsmKind::kLuaErrorBlock;
        else if (crsm_display_start) ext.crsm_kind = CrsmKind::kOnDisplayError;
        else ext.crsm_kind = CrsmKind::kOpenDump;
        prev_stamped_body.clear();
        prev_stamp.clear();
        prev_was_lifecycle = true;
        ext.prev_was_error_banner = false;
        return;
    }
    if (in_crsm_summary) {
        ++ext.crsm_lines;
        // kOnDisplayError: if followed by "ERROR\t<valid non-empty Lua error header>",
        // allow normal parsing so it deduplicates/rescues truncated Pass-1 stacks
        // (STARVEJIT-1D..1H / SW), while bare "ERROR\t" / "TRACEBACK\t" / diagnostic
        // re-dumps stay suppressed inside in_crsm_summary (STARVEJIT-X6 / XB).
        bool allow_rescue_error = false;
        if (ext.crsm_kind == CrsmKind::kOnDisplayError && stamped && body.rfind("ERROR\t", 0) == 0) {
            Frame probe_f;
            string probe_msg;
            if (parse_lua_error_header(body, probe_f, probe_msg) && !probe_msg.empty()) {
                allow_rescue_error = true;
            } else {
                ext.crsm_kind = CrsmKind::kOpenDump;
            }
        }
        if (!allow_rescue_error) {
            bool crsm_line = !stamped ||
                (!body.empty() && (body[0] == ' ' || body[0] == '\t' || body[0] == '#' || body[0] == '@'));
            if (!crsm_line && stamp == crsm_stamp) {
                Frame crsm_f;
                string crsm_msg;
                crsm_line = tbody.empty() ||
                    body.find("[string \"") == 0 ||
                    body.find("scripts/") == 0 ||
                    tbody.find("LUA ERROR stack traceback:") == 0 ||
                    tbody.find("#LUA ERROR stack traceback:") == 0 ||
                    tbody == "ERROR" ||
                    body.find("ERROR\t") == 0 ||
                    tbody == "TRACEBACK" ||
                    body.find("TRACEBACK\t") == 0 ||
                    body.find("----------") == 0 ||
                    tbody.find("[涉及") == 0 ||
                    body.find(" (Insight)]:") != string::npos ||
                    parse_lua_error_header(body, crsm_f, crsm_msg);
            }
            if (crsm_line && ext.crsm_lines <= 2000) {
                prev_was_lifecycle = true;
                return;
            }
        }
        end_summary();
    }

    const bool plain_trace = (tbody == "stack traceback:");
    const bool is_hash_trace_banner = (body.rfind("#LUA ERROR stack traceback:", 0) == 0 ||
                                       tbody.rfind("#LUA ERROR stack traceback:", 0) == 0);
    const bool is_lua_trace_banner = is_hash_trace_banner ||
                                     (body.rfind("LUA ERROR stack traceback:", 0) == 0);

    // Ignore multiline embedded debug.traceback() printed inside stacktrace.lua's
    // "inCaseOfPanic = ..." or DisplayBadMods's "errormsg = ..." local variable.
    if (collecting && !stamped && in_panic_var) {
        const bool embedded_indented = !body.empty() &&
            (body[0] == '\t' || (ext.collecting_hash_trace && body[0] == ' '));
        if ((is_lua_trace_banner && !is_hash_trace_banner) ||
            plain_trace ||
            embedded_indented) {
            return;
        }
        in_panic_var = false;
    }

    // Handle plain Lua 5.1 "stack traceback:" explicitly: attach to an active
    // error header, or suppress standalone diagnostic print(debug.traceback())
    // blocks so indented frames never turn into fake LuaErrors.
    if (plain_trace) {
        if (stamped && collecting) finish_trace();
        if (collecting) return;
        if (header_pending && (!stamped || header_stamp.empty() || header_stamp == stamp)) {
            collecting = true;
            first_frame_seen = false;
            speculative_message = false;
            in_panic_var = false;
            ext.collecting_hash_trace = ext.header_was_hash;
            ext.trace_had_explicit_header = true;
            ext.trace_has_stacktrace_lua_format = false;
            ext.trace_preceded_by_diag_label = false;
            ext.merging_outer_trace = false;
            ext.outer_merge_frames.clear();
            header_pending = false;
            header_stamp.clear();
            header_from_string = false;
            header_wrapped = false;
            return;
        }
        if (header_pending) finish_trace();
        prev_stamped_body.clear();
        prev_stamp.clear();
        prev_was_lifecycle = true;
        ext.prev_was_error_banner = false;
        return;
    }

    if (is_lua_trace_banner) {
        // When an unstamped outer "LUA ERROR stack traceback:" (or nested second
        // "#LUA ERROR stack traceback:") immediately follows a #-prefixed inner
        // StackTrace/DoStackTrace dump, merge it onto the active inner error so
        // the inner error headline & frames are preserved rather than splitting
        // into a separate blank "Lua runtime error".
        if (!stamped && collecting && ext.collecting_hash_trace) {
            if (!ext.outer_merge_frames.empty()) {
                merge_outer_frames_into_inner(current.frames, ext.outer_merge_frames);
            }
            ext.merging_outer_trace = !is_hash_trace_banner;
            in_panic_var = false;
            return;
        }
        if (collecting) finish_trace();
        const bool diag_label_before = !header_pending &&
            is_diagnostic_trace_label(prev_stamped_body);
        collecting = true;
        first_frame_seen = false;
        speculative_message = false;
        in_panic_var = false;
        ext.collecting_hash_trace = is_hash_trace_banner || ext.header_was_hash;
        ext.trace_had_explicit_header = header_pending;
        ext.trace_has_stacktrace_lua_format = false;
        ext.trace_preceded_by_diag_label = diag_label_before;
        ext.merging_outer_trace = false;
        ext.outer_merge_frames.clear();
        if (!header_pending && current.message.empty() && !prev_stamped_body.empty() &&
            !prev_was_lifecycle && !stamp.empty() && prev_stamp == stamp &&
            is_promotable_stamped_error_body(prev_stamped_body)) {
            current.message = prev_stamped_body;
            speculative_message = true;
        }
        header_pending = false;
        header_stamp.clear();
        header_from_string = false;
        header_wrapped = false;
        ext.prev_was_error_banner = false;
        return;
    }

    if (stamped && collecting) {
        finish_trace();
    }

    if (collecting) {
        auto &active_frames = ext.merging_outer_trace ? ext.outer_merge_frames : current.frames;
        // Check local variable lines printed indented under a stack frame:
        //   "    inst = 100042 - wilson (valid:true)"
        if (!body.empty() && (body[0] == ' ' || body[0] == '\t') && !active_frames.empty()) {
            auto first = body.find_first_not_of(" \t");
            string t = first == string::npos ? "" : body.substr(first);
            auto eq = t.find(" = ");
            if (eq != string::npos && eq > 0) {
                string var_name = t.substr(0, eq);
                auto &vars = active_frames.back().vars;
                vars.emplace_back(var_name, t.substr(eq+3));
                in_panic_var = (var_name == "inCaseOfPanic" || var_name == "errormsg");
                return;
            }
        }
        Frame f;
        bool st_lua_fmt = false;
        if (parse_traceback_frame(body, f, &st_lua_fmt)) {
            if (st_lua_fmt) ext.trace_has_stacktrace_lua_format = true;
            if (ext.merging_outer_trace && !body.empty() && body[0] == '@') {
                // Resumed @-frames after an embedded traceback inside a #-block.
                merge_outer_frames_into_inner(current.frames, ext.outer_merge_frames);
                ext.merging_outer_trace = false;
                current.frames.push_back(move(f));
            } else if (!ext.merging_outer_trace &&
                       current.frames.size()==1 && !first_frame_seen &&
                       current.frames.back().location() == f.location()) {
                if (current.frames.back().function.empty()) current.frames.back().function = f.function;
                if (current.frames.back().scope.empty()) current.frames.back().scope = f.scope;
            } else {
                active_frames.push_back(move(f));
            }
            first_frame_seen = true;
            speculative_message = false;
            return;
        }
        // Capture an error message printed immediately after "LUA ERROR stack traceback:"
        // before any stack frames, overriding any speculative same-second fallback.
        if (!ext.merging_outer_trace && !first_frame_seen && current.frames.empty() && !tbody.empty() &&
            tbody != "stack traceback:" && tbody != "..." &&
            tbody.find(" in function ") == string::npos &&
            tbody.find(" in main chunk") == string::npos &&
            tbody.rfind("=[", 0) != 0 &&
            !is_require_continuation_line(body) &&
            (current.message.empty() || speculative_message)) {
            string msg;
            bool from_str = false, wrapped = false, hash_hdr = false;
            if (parse_lua_error_header(body, f, msg, &from_str, &wrapped, &hash_hdr)) {
                current.message = move(msg);
                if (!f.file.empty()) current.frames.push_back(move(f));
                if (hash_hdr) {
                    ext.collecting_hash_trace = true;
                }
            } else {
                current.message = tbody;
            }
            ext.trace_had_explicit_header = true;
            speculative_message = false;
            return;
        }
        // If a genuine new non-indented unstamped error header arrives after we
        // already saw traceback frames, commit the finished trace and start the
        // new header instead of silently dropping it.
        if (first_frame_seen && !body.empty() && body[0] != ' ' && body[0] != '\t') {
            string msg;
            bool from_str = false;
            bool wrapped = false;
            bool hash_hdr = false;
            if (parse_lua_error_header(body, f, msg, &from_str, &wrapped, &hash_hdr)) {
                finish_trace();
                current = {};
                current.message = move(msg);
                if (!f.file.empty()) current.frames.push_back(move(f));
                header_pending = true;
                header_stamp.clear();
                header_from_string = from_str;
                header_wrapped = wrapped;
                ext.header_was_hash = hash_hdr;
                prev_was_lifecycle = false;
                ext.prev_was_error_banner = false;
                prev_stamped_body.clear();
                prev_stamp.clear();
                return;
            }
        }
        return;
    }

    // Recognize unstamped [string "..."] or plain-text error headers (e.g.
    // immediately after "MOD ERROR: ..." / "error calling ...:" or nested
    // inside a modimport error header) before dropping unstamped non-error lines.
    if (!stamped) {
        Frame f;
        string msg;
        bool from_str = false;
        bool wrapped = false;
        bool hash_hdr = false;
        if (parse_lua_error_header(body, f, msg, &from_str, &wrapped, &hash_hdr)) {
            // Chain consecutive outer modimport header -> inner error header
            // rather than emitting the outer wrapper as a separate 1-frame error;
            // commit any other pending header so consecutive unstamped errors
            // are never silently dropped.
            bool chain_nested = header_pending &&
                current.message.find("Error in modimport") != string::npos;
            if (header_pending && !chain_nested) {
                finish_trace();
            }
            current = {};
            current.message = move(msg);
            if (!f.file.empty()) current.frames.push_back(move(f));
            header_pending = true;
            header_stamp.clear();
            header_from_string = from_str;
            header_wrapped = wrapped || (chain_nested && header_wrapped);
            ext.header_was_hash = hash_hdr;
            prev_was_lifecycle = false;
            ext.prev_was_error_banner = false;
        } else if (ext.prev_was_error_banner && !tbody.empty() &&
                   body[0] != ' ' && body[0] != '\t' &&
                   body[0] != '#' && body[0] != '@' &&
                   !is_require_continuation_line(body) &&
                   !parse_traceback_frame(body, f)) {
            // Retain unstamped locationless plain-text error headlines ("Tile ... is already defined",
            // "Could not find an asset matching ...") printed directly under a Klei error banner.
            if (header_pending) finish_trace();
            current = {};
            current.message = tbody;
            header_pending = true;
            header_stamp.clear();
            header_from_string = false;
            header_wrapped = false;
            ext.header_was_hash = false;
            prev_was_lifecycle = false;
            ext.prev_was_error_banner = false;
        } else if (!tbody.empty()) {
            ext.prev_was_error_banner = false;
        }
        if (!is_require_continuation_line(body)) {
            prev_stamped_body.clear();
            prev_stamp.clear();
        }
        return;
    }

    // Stamped blank line ("[00:03:00]: ") clears prev_stamped_body so an earlier
    // diagnostic tag never bleeds across a blank line into debugstack().
    if (tbody.empty()) {
        if (header_pending &&
            !(header_stamp == stamp && current.message.rfind("Error loading file ", 0) == 0)) {
            finish_trace();
        }
        prev_stamped_body.clear();
        prev_stamp.clear();
        prev_was_lifecycle = true;
        ext.prev_was_error_banner = false;
        return;
    }

    // Track remote console commands so same-second header-only pcall errors
    // from ExecuteConsoleCommand() (with no stack traceback) are suppressed.
    if (is_remote_execute_line(tbody)) {
        if (header_pending) finish_trace();
        if (tbody.rfind("RemoteCommandInput:", 0) == 0 &&
            tbody.find("c_shutdown(") != string::npos) {
            shutting_down = true;
        }
        last_remote_exec_stamp = stamp;
        prev_stamped_body.clear();
        prev_stamp.clear();
        prev_was_lifecycle = true;
        ext.prev_was_error_banner = false;
        return;
    }

    // Check if this stamped line is a Lua error header (usually immediately before traceback).
    {
        Frame f;
        string msg;
        bool from_str = false;
        bool wrapped = false;
        bool hash_hdr = false;
        if (parse_lua_error_header(body, f, msg, &from_str, &wrapped, &hash_hdr)) {
            // Chain consecutive outer modimport header -> inner error header
            // rather than emitting the outer wrapper as a separate 1-frame error.
            bool chain_nested = header_pending &&
                current.message.find("Error in modimport") != string::npos;
            if (header_pending && !chain_nested) {
                finish_trace();
            }
            current = {};
            current.message = move(msg);
            if (!f.file.empty()) current.frames.push_back(move(f));
            header_pending = true;
            header_stamp = stamp;
            header_from_string = from_str;
            header_wrapped = wrapped || (chain_nested && header_wrapped);
            ext.header_was_hash = hash_hdr;
            prev_stamped_body.clear();
            prev_stamp.clear();
            prev_was_lifecycle = true;
            ext.prev_was_error_banner = false;
            return;
        }
    }

    // Bare CRSM "ERROR\t" (or "ERROR\tfalse" / "ERROR\tnil") without a valid
    // error header enters in_crsm_summary and never poisons prev_stamped_body.
    if (tbody == "ERROR" || body.rfind("ERROR\t", 0) == 0) {
        if (header_pending) finish_trace();
        in_crsm_summary = true;
        ext.crsm_kind = CrsmKind::kOpenDump;
        ext.crsm_lines = 0;
        crsm_stamp = stamp;
        prev_stamped_body.clear();
        prev_stamp.clear();
        prev_was_lifecycle = true;
        ext.prev_was_error_banner = false;
        return;
    }

    // Keep an active require() / LoadPrefabFile header pending across stamped
    // loader search-path continuation lines ("[ts]: \tno field ..." / "[ts]: \tno file ...").
    if (header_pending && header_stamp == stamp && is_require_continuation_line(body)) {
        prev_was_lifecycle = true;
        return;
    }

    // If a previous stamped line looked like a Lua error header without a following
    // traceback, commit it now before parsing the next stamped line.
    if (header_pending) {
        finish_trace();
    }

    const bool error_banner = is_klei_error_banner(tbody);
    ext.prev_was_error_banner = error_banner;

    // Never let CRSM wrappers, Klei error banners, #-/@-prefixed dumps, or indented
    // local-variable continuations ("   waiting2hm = table: ...") poison prev_stamped_body.
    bool non_error_dump = error_banner ||
        tbody == "[CRSM] OnDisplayError" ||
        tbody == "ERROR" ||
        tbody == "TRACEBACK" ||
        (!body.empty() && (body[0] == ' ' || body[0] == '\t' || body[0] == '#' || body[0] == '@'));
    if (non_error_dump) {
        prev_stamped_body.clear();
        prev_stamp.clear();
        prev_was_lifecycle = true;
    } else {
        prev_stamp = stamp;
        prev_stamped_body = tbody;
        prev_was_lifecycle = false;
    }

    if (regex_match(body, m, version)) {
        build = m[1].str();
        mods.clear();
        companion = "unknown";
        prev_was_lifecycle = true;
    } else if (regex_match(body, m, app)) {
        steam_build = m[1].str();
        prev_was_lifecycle = true;
    } else if (!body.compare(0,13,"Loading mod: ") && name_at != string::npos &&
               version_at != string::npos && version_at >= name_at+2) {
        string id = trim(body.substr(13,name_at-13));
        string name = trim(body.substr(name_at+2,version_at-name_at-2));
        string ver = trim(body.substr(version_at+10));
        if (ver.empty()) ver = "unknown";
        prev_was_lifecycle = true;
        if (id == "workshop-3853257361" || name == "StarveJIT") {
            companion = ver;
            return;
        }
        if (mods.size() < 512 || mods.count(id)) {
            mods[id] = {ver, name};
        }
    } else if (regex_search(body, m, active)) {
        engine = m[1].str();
        jit = m[2].str();
        if (regex_search(body, m, companion_ver)) companion = m[1].str();
        prev_was_lifecycle = true;
    } else if (body.find("Threaded Renderer: ") == 0) {
        threaded_renderer = body.find("ENABLED") != string::npos ? "on" : "off";
        prev_was_lifecycle = true;
    } else if (body.find("GL_RENDERER: ") == 0) {
        gl_renderer = trim(body.substr(13));
        prev_was_lifecycle = true;
    } else if (body.find("Assert failure") == 0) {
        // Keep the full verbatim assertion message (trimming trailing ": Trace follows...").
        string full = body;
        auto tail_pos = full.find(": Trace follows");
        if (tail_pos != string::npos) full.resize(tail_pos);
        assertion = trim(full);
        if (regex_search(body, m, assertion_site_re)) {
            string path = m[1].str();
            auto slash = path.find_last_of("/\\");
            string leaf = slash == string::npos ? path : path.substr(slash + 1);
            assertion_site = leaf + ":" + m[2].str();
        } else {
            assertion_site = "unknown";
        }
    } else if (auto end = body.rfind(".dmp written"); end != string::npos) {
        dump_written = true;
        // DST logs either a basename or a path, sometimes after a label.
        // Keep drive letters and spaces intact.
        auto label = body.rfind(": ",end);
        size_t start = label == string::npos ? 0 : label+2;
        dump_path = trim(body.substr(start,end+4-start));
    } else {
        for (string_view prefix : {"AnimationFile::LoadFile Failed to open ",
                                   "Error: Could not find file: ", "Could not load atlas "}) {
            if (body.compare(0,prefix.size(),prefix)==0) {
                last_asset = trim(body.substr(prefix.size()));
                return;
            }
        }
        if (tbody.find("Reset() returning") == 0 || tbody.find("LOAD BE: done") == 0 ||
            tbody.find("Online Server Started on port:") == 0 || tbody.find("Lan Server Started on port:") == 0 ||
            tbody.find("Sim unpaused") == 0) ready = true;
        if (tbody.find("Online Server Started on port:") == 0 ||
            tbody.find("Lan Server Started on port:") == 0)
            session = role == "client" ? "self-hosted" : "dedicated";
        if (tbody.find("[Connect] Init client connection") == 0) {
            session = "joining";
            phase = "Connecting";
            prev_was_lifecycle = true;
        }
        if (tbody.find("Load FE") == 0 && role == "client") {
            session = "menu";
            lua_closed = false;
            teardown_done = false;
            shutting_down = false;
        }
        if (tbody.find("Reset() returning") == 0 ||
            tbody.find("Starting Up") == 0 ||
            tbody.find("cGame::StartPlaying") == 0) {
            lua_closed = false;
            teardown_done = false;
            shutting_down = false;
        }
        if (tbody == "~ShardLuaProxy()" || tbody == "~NetworkLuaProxy()" ||
            tbody == "~SimLuaProxy()") {
            prev_was_lifecycle = true;
        }
        if (tbody.find("[Shard] Stopping shard mode") == 0) {
            prev_was_lifecycle = true;
            shutting_down = true;
        }
        if (tbody.find("lua_close took ") == 0) {
            lua_closed = true;
            prev_was_lifecycle = true;
            // Full-process teardown (~cDontStarveGame) logs ~ShardLuaProxy(),
            // ~NetworkLuaProxy(), or "[Shard] Stopping shard mode" right before
            // lua_close, unlike mid-session Reset() which only logs ~SimLuaProxy().
            const string recent = log.render(4096);
            size_t end = recent.size();
            while (end > 0 && recent[end - 1] == '\n') --end;
            bool skipped_current = false;
            for (int scanned = 0; end > 0 && scanned < 40;) {
                size_t nl = recent.rfind('\n', end - 1);
                size_t start = (nl == string::npos) ? 0 : nl + 1;
                string_view l(recent.data() + start, end - start);
                end = (nl == string::npos) ? 0 : nl;
                if (l.size() >= 11 && l[0] == '[') {
                    auto close = l.find("]:");
                    if (close != string_view::npos && close <= 11) {
                        l.remove_prefix(close + 2);
                        if (!l.empty() && l.front() == ' ') l.remove_prefix(1);
                    }
                }
                while (!l.empty() && (l.front() == ' ' || l.front() == '\t')) l.remove_prefix(1);
                while (!l.empty() && (l.back() == ' ' || l.back() == '\t' || l.back() == '\r')) l.remove_suffix(1);
                if (!skipped_current) {
                    skipped_current = true;
                    if (l.rfind("lua_close took ", 0) == 0) continue;
                }
                ++scanned;
                if (l.rfind("Reset() returning", 0) == 0 ||
                    l.rfind("Load FE", 0) == 0 ||
                    l.rfind("Starting Up", 0) == 0 ||
                    l.rfind("lua_close took ", 0) == 0)
                    break;
                if (l == "~ShardLuaProxy()" ||
                    l == "~NetworkLuaProxy()" ||
                    l.rfind("[Shard] Stopping shard mode", 0) == 0 ||
                    l.rfind("~ShardLuaProxy()  [x", 0) == 0 ||
                    l.rfind("~NetworkLuaProxy()  [x", 0) == 0) {
                    teardown_done = true;
                    break;
                }
            }
        }
        if (lua_closed && tbody.find("[Steam] Auth ticket cancelled") == 0) {
            teardown_done = true;
            prev_was_lifecycle = true;
        }
        if (tbody.find("Shutting down") == 0 ||
            tbody.find("Parent process is dead, exiting") == 0 ||
            tbody.find("!!!! Your Server Will Not Start !!!!") == 0) shutting_down = true;
        if (tbody.find("Sim paused") == 0) paused = true;
        if (tbody.find("Sim unpaused") == 0) paused = false;
        for (auto step : {"Starting Up", "LOADING LUA SUCCESS", "LOADING LUA", "Load FE: done", "Load FE",
                          "Loading world", "LOAD BE: done", "LOAD BE", "Reset() returning",
                          "Starting Dedicated Server Game", "Begin Session", "Loading Nav Grid",
                          "MiniMapComponent::AddAtlas", "Deserializing tile data",
                          "WorldSim::SimThread::Main() complete", "Movement prediction enabled",
                          "Sim paused", "Sim unpaused", "Shutting down"}) {
            if (tbody.find(step) == 0) {
                phase = step;
                prev_was_lifecycle = true;
                break;
            }
        }
    }
}
