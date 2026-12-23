/*
 * The run loop: YoutubeDL.download, process_ie_result, the playlist walk,
 * _match_entry, process_video_result and process_info, driving the
 * library's discovery, selection, download and post-processing.
 */
#include "run.hpp"

#include "extras.hpp"
#include "ffmpeg.hpp"
#include "fileutil.hpp"
#include "internal.hpp"
#include "listing.hpp"
#include "style.hpp"
#include "match_filter.hpp"
#include "metadata.hpp"
#include "outtmpl.hpp"
#include "process.hpp"
#include "pyregex.hpp"
#include "shlex.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <ctime>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <map>
#include <mutex>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace mmrl::cli {

/* ---- yt-dlp's number formatting ---- */

std::string format_bytes(std::optional<double> bytes) {
    if (!bytes || *bytes < 0 || std::isnan(*bytes)) return "N/A";
    static const char *const suffixes[] = {"", "Ki", "Mi", "Gi", "Ti", "Pi", "Ei", "Zi", "Yi"};
    const double num = *bytes;
    long exponent = 0;
    if (num != 0) {
        double l = std::log(num) / std::log(1024.0);
        exponent = std::min(static_cast<long>(std::trunc(l)), 8L);
    }
    /* Python indexes from the end for a negative exponent. */
    long index = exponent < 0 ? 9 + exponent : exponent;
    if (index < 0) index = 0;
    double converted = num / std::pow(1024.0, static_cast<double>(exponent));
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.2f%sB", converted, suffixes[index]);
    return buf;
}

namespace {

struct TimeTuple {
    double hours, minutes, seconds, milliseconds;
};

TimeTuple timetuple_from_msec(double msec) {
    double secs = std::floor(msec / 1000);
    msec = msec - secs * 1000;
    double mins = std::floor(secs / 60);
    secs -= mins * 60;
    double hrs = std::floor(mins / 60);
    mins -= hrs * 60;
    return {hrs, mins, secs, msec};
}

std::string right(const std::string &s, std::size_t width) {
    return s.size() >= width ? s : std::string(width - s.size(), ' ') + s;
}

std::string trim(const std::string &s) {
    std::size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}

}  // namespace

std::string format_seconds(std::optional<double> seconds) {
    if (!seconds) return " Unknown";
    TimeTuple t = timetuple_from_msec(*seconds * 1000);
    if (t.hours > 99) return "--:--:--";
    char buf[64];
    std::snprintf(buf, sizeof buf, "%02lld:%02lld:%02lld", static_cast<long long>(t.hours),
                  static_cast<long long>(t.minutes), static_cast<long long>(t.seconds));
    return buf;
}

std::string format_eta(std::optional<double> seconds) {
    std::string s = format_seconds(seconds);
    if (s.rfind("00:", 0) == 0) s = s.substr(3);
    return right(s, 8);
}

std::string format_speed(std::optional<double> speed) {
    if (!speed) return " Unknown B/s";
    return right(format_bytes(speed), 10) + "/s";
}

std::string format_percent(std::optional<double> percent) {
    if (!percent) return "  N/A%";
    char buf[64];
    std::snprintf(buf, sizeof buf, "%5.1f%%", *percent);
    return buf;
}

namespace {

/* An ExternalFD's "NAME exited with code N" error, which yt-dlp prints after a blank line. */
bool exited_with_code(const std::string &msg) {
    static const char *const kNames[] = {"ffmpeg", "aria2c", "curl", "wget", "axel", "httpie"};
    for (const char *n : kNames) {
        if (msg.rfind(std::string(n) + " exited with code ", 0) == 0) return true;
    }
    return false;
}

/* ---- Small helpers on settings and info ---- */

bool truthy(const Value *v) {
    if (!v) return false;
    switch (v->type()) {
        case Value::Type::Null: return false;
        case Value::Type::Bool: return v->as_bool();
        case Value::Type::Int: return v->as_int() != 0;
        case Value::Type::Double: return v->as_double() != 0;
        case Value::Type::String: return !v->as_string().empty();
        case Value::Type::Array: return !v->items().empty();
        case Value::Type::Object: return !v->members().empty();
    }
    return false;
}

/* Removes the DRM-protected formats from info's "formats", as yt-dlp's process_video_result does. */
void drop_drm_formats(Value &info) {
    const Value *formats = info.find("formats");
    if (!formats || !formats->is_array()) return;
    Value kept = Value::array();
    for (const Value &f : formats->items()) {
        const Value *drm = f.is_object() ? f.find("has_drm") : nullptr;
        if (drm && drm->type() == Value::Type::Bool && drm->as_bool()) continue;
        kept.push(f);
    }
    info.set("formats", std::move(kept));
}

/* Keeps a live stream's formats that download from its start with --live-from-start, and the others
   without it, as yt-dlp's process_video_result does. */
void keep_live_formats(Value &info, bool from_start) {
    const Value *formats = info.find("formats");
    if (!formats || !formats->is_array()) return;
    Value kept = Value::array();
    for (const Value &f : formats->items()) {
        const Value *start = f.is_object() ? f.find("is_from_start") : nullptr;
        const bool is_from_start = start && start->type() == Value::Type::Bool && start->as_bool();
        if (is_from_start == from_start) kept.push(f);
    }
    info.set("formats", std::move(kept));
}

bool present(const Value *v) { return v && !v->is_null(); }

std::string str_of(const Value *v, const std::string &fallback = "") {
    return v && v->is_string() ? v->as_string() : fallback;
}

std::optional<double> num_of(const Value *v) {
    if (v && v->is_number()) return v->as_double();
    if (v && v->is_bool()) return v->as_bool() ? 1.0 : 0.0;
    return std::nullopt;
}

/* info.setdefault(key, value) for each key of extra. */
void add_extra_info(Value &info, const Value &extra) {
    if (!info.is_object() || !extra.is_object()) return;
    for (const auto &[k, v] : extra.members()) {
        if (!info.find(k)) info.set(k, v);
    }
}

/* A copy of a with the keys of b that a lacks (collections.ChainMap(a, b)). */
Value chain(const Value &a, const Value &b) {
    Value out = a;
    add_extra_info(out, b);
    return out;
}

/* urlparse's scheme: letters first, then letters, digits, "+", "-" and ".", up to a colon. */
static std::size_t urlparse_scheme_end(const std::string &url) {
    std::size_t colon = url.find(':');
    if (colon == std::string::npos || colon == 0 || !std::isalpha(static_cast<unsigned char>(url[0]))) return std::string::npos;
    for (std::size_t i = 0; i < colon; ++i) {
        unsigned char c = static_cast<unsigned char>(url[i]);
        if (!std::isalnum(c) && c != '+' && c != '-' && c != '.') return std::string::npos;
    }
    return colon;
}

/* yt-dlp's url_basename: the last part of urlparse's path, with slashes at either end ignored. An app link
   such as "wistia:<id>" has its scheme taken off, as urlparse does. */
std::string url_basename(const std::string &url) {
    std::string path = url;
    std::size_t scheme = path.find("://");
    if (scheme == std::string::npos) {
        if (std::size_t colon = urlparse_scheme_end(path); colon != std::string::npos) path = path.substr(colon + 1);
    }
    std::size_t q = path.find_first_of("?#");
    if (q != std::string::npos) path = path.substr(0, q);
    if (scheme != std::string::npos) {
        std::size_t slash = path.find('/', scheme + 3);
        path = slash == std::string::npos ? "" : path.substr(slash);
    } else if (path.compare(0, 2, "//") == 0) {
        std::size_t slash = path.find('/', 2);
        path = slash == std::string::npos ? "" : path.substr(slash);
    }
    while (!path.empty() && path.back() == '/') path.pop_back();
    std::size_t slash = path.rfind('/');
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

/* yt-dlp's get_domain: the host without "www." for an http(s) URL. For anything else, such as an app link,
   its pattern (?:https?://)?(?:www\.)?(?P<domain>[^\n/]+\.[^\n/]+) matched at the start, or None. */
Value get_domain(const std::string &url) {
    if (std::optional<Url> u = parse_http_url(url)) {
        std::string host = u->host;
        if (host.rfind("www.", 0) == 0) host = host.substr(4);
        return Value::string(host);
    }
    std::string head = url;
    if (head.rfind("www.", 0) == 0) head = head.substr(4);
    head = head.substr(0, head.find_first_of("\n/"));
    std::size_t dot = head.find('.', 1);
    if (dot == std::string::npos || dot + 1 >= head.size()) return Value();
    return Value::string(head);
}

/* yt-dlp's format_tmpl in _forceprint: "title,id" and "{a,b}" shorthands. */
std::string format_tmpl(const std::string &tmpl) {
    std::string body = tmpl;
    bool eq = !body.empty() && body.back() == '=';
    if (eq) body.pop_back();
    if (body.empty()) return tmpl;
    auto word = [](unsigned char c) { return std::isalnum(c) || c == '_' || c >= 0x80 || c == '.' || c == ':' || c == ','; };
    bool has_dict = false;
    std::size_t i = 0;
    while (i < body.size()) {
        unsigned char c = static_cast<unsigned char>(body[i]);
        if (word(c)) {
            ++i;
        } else if (c == '-' && i + 1 < body.size() && std::isdigit(static_cast<unsigned char>(body[i + 1]))) {
            i += 2;
        } else if (c == '{') {
            std::size_t j = i + 1;
            std::size_t inner = 0;
            while (j < body.size()) {
                unsigned char d = static_cast<unsigned char>(body[j]);
                if (word(d)) {
                    ++j, ++inner;
                } else if (d == '-' && j + 1 < body.size() && std::isdigit(static_cast<unsigned char>(body[j + 1]))) {
                    j += 2, ++inner;
                } else {
                    break;
                }
            }
            if (inner == 0 || j >= body.size() || body[j] != '}') return tmpl;
            has_dict = true;
            i = j + 1;
        } else {
            return tmpl;
        }
    }
    std::string t = tmpl;
    std::string fmt_pre = "%(", fmt_post = ")s";
    bool equals_form = false;
    if (!t.empty() && t[0] == '{') {
        t = "." + t;
        fmt_post = ")j";
    }
    if (!t.empty() && t.back() == '=') {
        t.pop_back();
        equals_form = true;
    }
    auto fmt = [&](const std::string &x) { return equals_form ? x + " = %(" + x + ")#j" : fmt_pre + x + fmt_post; };
    if (has_dict) return fmt(t);
    std::string out;
    std::size_t start = 0;
    while (true) {
        std::size_t comma = t.find(',', start);
        if (!out.empty() || start > 0) out += '\n';
        out += fmt(t.substr(start, comma == std::string::npos ? std::string::npos : comma - start));
        if (comma == std::string::npos) break;
        start = comma + 1;
    }
    return out;
}

/* yt-dlp's formatSeconds. */
std::string format_seconds_short(double secs) {
    TimeTuple t = timetuple_from_msec(secs * 1000);
    char buf[64];
    if (t.hours) std::snprintf(buf, sizeof buf, "%lld:%02lld:%02lld", (long long)t.hours, (long long)t.minutes, (long long)t.seconds);
    else if (t.minutes) std::snprintf(buf, sizeof buf, "%lld:%02lld", (long long)t.minutes, (long long)t.seconds);
    else std::snprintf(buf, sizeof buf, "%lld", (long long)t.seconds);
    return buf;
}

const std::set<std::string> &format_fields() {
    static const std::set<std::string> fields = {
        "manifest_stream_number", "width", "height", "aspect_ratio", "tbr", "abr", "asr", "audio_channels", "vbr",
        "fps", "filesize", "filesize_approx", "preference", "language_preference", "quality", "source_preference",
        "stretched_ratio", "available_at", "rows", "columns", "url", "request_data", "manifest_url", "ext", "format",
        "format_id", "format_note", "resolution", "dynamic_range", "acodec", "vcodec", "container", "protocol",
        "fragment_base_url", "fragments", "hls_media_playlist_data", "is_from_start", "language", "http_headers",
        "no_resume", "has_drm", "extra_param_to_segment_url", "extra_param_to_key_url", "hls_aes", "impersonate",
        "downloader_options", "is_dash_periods", "player_url", "page_url", "app", "play_path", "tc_url",
        "flash_version", "rtmp_live", "rtmp_conn", "rtmp_protocol", "rtmp_real_time", "cookies"};
    return fields;
}

/* ---- What stops a run ---- */

/* trouble() without --ignore-errors: the run ends with status 1. */
struct DownloadError {
    std::string message;
};

/* CookieLoadError: the cookie file could not be loaded, and the run ends with status 1. The library has said why. */
struct CookieLoadFailed {};

/* DownloadCancelled and its kinds. */
struct Cancelled {
    enum class Kind { MaxDownloads, Existing, Rejected } kind;
    std::string message;
    static Cancelled max_downloads() {
        return {Kind::MaxDownloads, "Maximum number of downloads reached, stopping due to --max-downloads"};
    }
    static Cancelled existing() {
        return {Kind::Existing, "Encountered a video that is already in the archive, stopping due to --break-on-existing"};
    }
    static Cancelled rejected() {
        return {Kind::Rejected, "Encountered a video that did not match filter, stopping due to --break-match-filter"};
    }
};

/* What _match_entry is told about fields that are not known yet. */
struct Incomplete {
    bool any = false;
    MatchIncomplete keys;
    static Incomplete none() { return {}; }
    static Incomplete all() {
        Incomplete i;
        i.any = true;
        i.keys.all = true;
        return i;
    }
    static Incomplete formats() {
        Incomplete i;
        i.any = true;
        i.keys.keys = format_fields();
        return i;
    }
};

struct ResultDeleter {
    void operator()(mmrl_result *r) const { mmrl_result_free(r); }
};
struct SelectionDeleter {
    void operator()(mmrl_selection *s) const { mmrl_selection_free(s); }
};
struct DownloadDeleter {
    void operator()(mmrl_download *d) const { mmrl_download_free(d); }
};
using ResultPtr = std::unique_ptr<mmrl_result, ResultDeleter>;
using SelectionPtr = std::unique_ptr<mmrl_selection, SelectionDeleter>;
using DownloadPtr = std::unique_ptr<mmrl_download, DownloadDeleter>;

/* A playlist's entries across its pages, fetched as they are needed. */
class PlaylistPages {
public:
    PlaylistPages(mmrl_instance *instance, const mmrl_result &first, std::function<void(const std::string &)> on_error)
        : instance_(instance), last_(&first), on_error_(std::move(on_error)) {
        take(first);
        /* yt-dlp knows a list's length when the adapter gave it whole, and a generator's or paged list's only
           once a read has gone past its end. */
        past_end_ = exhausted_;
    }
    /* Entry i (from 0): its result, nullptr for an empty entry (yt-dlp's None), or nothing past the end. */
    std::optional<const mmrl_result *> get(std::size_t i) {
        const bool failed_before = failed_;
        while (entries_.size() <= i && more()) {
        }
        if (i < entries_.size()) {
            const mmrl_result *e = entries_[i];
            return mmrl_result_get_kind(e) == MMRL_RESULT_EMPTY ? nullptr : e;
        }
        /* yt-dlp reports a page that fails and gives an empty entry in the place it was reading, once; the
           list then ends, and that entry is not counted in its length. */
        if (!failed_before && failed_ && i == entries_.size()) return nullptr;
        past_end_ = true;
        return std::nullopt;
    }
    std::size_t size() {
        while (more()) {
        }
        past_end_ = true;
        return entries_.size();
    }
    bool exhausted() const { return exhausted_ && past_end_; }

private:
    void take(const mmrl_result &page) {
        for (std::size_t i = 0; i < mmrl_result_entry_count(&page); ++i) entries_.push_back(mmrl_result_entry(&page, i));
        exhausted_ = !mmrl_result_has_more(&page);
    }
    bool more() {
        if (exhausted_) return false;
        mmrl_result *next = nullptr;
        if (mmrl_discover_more(instance_, last_, &next) != MMRL_OK || !next) {
            exhausted_ = true;
            failed_ = true;
            on_error_(mmrl_last_error(instance_));
            return false;
        }
        pages_.emplace_back(next);
        last_ = next;
        take(*next);
        return true;
    }

    mmrl_instance *instance_;
    const mmrl_result *last_;
    std::function<void(const std::string &)> on_error_;
    std::vector<const mmrl_result *> entries_;
    std::vector<ResultPtr> pages_;
    bool exhausted_ = false;
    bool past_end_ = false;
    bool failed_ = false;
};

/* ---- The runner ---- */

class Runner {
public:
    Runner(const ParsedOptions &opts, RunContext &ctx) : opts_(opts), params_(opts.ydl_opts), ctx_(ctx) {}
    ~Runner() {
        if (instance_) mmrl_destroy(instance_);
    }

    int run();
    /* What yt-dlp reports as its YoutubeDL starts: the warnings from reading the options. */
    void startup_messages();

private:
    /* Settings. */
    const Value *param(const char *key) const { return params_.find(key); }
    bool flag(const char *key) const { return truthy(param(key)); }
    std::string sparam(const char *key, const std::string &fallback = "") const { return str_of(param(key), fallback); }

    /* Output, as YoutubeDL's to_screen, to_stdout and the reports. */
    /* What goes to the standard streams, in the --encoding. */
    void raw_out(const std::string &s) { ctx_.io.out(encoding_ ? encode_text(s, *encoding_) : s); }
    void raw_err(const std::string &s) { ctx_.io.err(encoding_ ? encode_text(s, *encoding_) : s); }
    void write_out(const std::string &s) {
        if (flag("logtostderr")) raw_err(s);
        else raw_out(s);
    }
    void to_stdout(const std::string &msg) { write_out(bidi(msg) + "\n"); }
    /* --bidi-workaround: the message as bidiv or fribidi lays it out. */
    std::string bidi(const std::string &msg) { return bidi_ ? bidi_(msg) : msg; }
    /* yt-dlp's __list_table. */
    void list_table(const std::string &id, const std::string &name, const std::optional<std::string> &table) {
        if (!table) {
            to_screen(id + " has no " + name);
            return;
        }
        to_screen("[info] Available " + name + " for " + id + ":");
        to_stdout(*table);
    }
    bool formats_as_table() const {
        const Value *t = param("listformats_table");
        if (t && t->is_bool() && !t->as_bool()) return false;
        return !compat("list-formats");
    }
    bool compat(const char *name) const {
        if (const Value *list = param("compat_opts"); list && list->is_array())
            for (const Value &c : list->items())
                if (c.is_string() && c.as_string() == name) return true;
        return false;
    }
    void to_screen(const std::string &msg, bool skip_eol = false, bool only_once = false) {
        if (flag("quiet") && !flag("verbose")) return;
        if (only_once && !printed_.insert(msg).second) return;
        const std::string line = skip_eol ? bidi(msg) : bidi(msg) + "\n";
        if (flag("quiet")) raw_err(line);
        else write_out(line);
    }
    void to_stderr(const std::string &msg, bool only_once = false) {
        if (only_once && !printed_.insert(msg).second) return;
        raw_err(bidi(msg) + "\n");
    }
    void report_warning(const std::string &msg, bool only_once = false) {
        if (flag("no_warnings")) {
            if (flag("verbose")) to_stderr("[debug] WARNING: " + msg, only_once);
            return;
        }
        to_stderr(err_style_("WARNING:", styles::warning) + " " + msg, only_once);
    }
    void deprecated_feature(const std::string &msg) {
        to_stderr(err_style_("Deprecated Feature:", styles::error) + " " + msg, true);
    }
    void write_debug(const std::string &msg) {
        if (flag("verbose")) to_stderr("[debug] " + msg);
    }
    void report_error(const std::string &msg, bool is_error = true) {
        to_stderr(err_style_("ERROR:", styles::error) + " " + msg);
        if (!is_error) return;
        if (!flag("ignoreerrors")) throw DownloadError{msg};
        retcode_ = 1;
    }
    void library_log(mmrl_log_level level, const std::string &msg) {
        if (level == MMRL_LOG_INFO) to_screen(msg);
        else if (level == MMRL_LOG_WARNING) report_warning(msg);
        else if (level == MMRL_LOG_ERROR) {
            /* An error the download goes on after, as yt-dlp's downloader reports it. */
            to_stderr(err_style_("ERROR:", styles::error) + " " + std::string(msg.rfind(MMRL_DOWNLOAD_GOT_ERROR, 0) == 0 ? "\r" : "") +
                      msg);
            retcode_ = 1;
        }
        else write_debug(msg);
    }
    /* With -N the library logs from its fragment threads, so output is taken one at a time. */
    static void log_cb(void *user, mmrl_log_level level, const char *msg) {
        auto *self = static_cast<Runner *>(user);
        std::lock_guard<std::mutex> lock(self->output_mutex_);
        self->library_log(level, msg ? msg : "");
    }
    /* getpass.getpass, for a two-factor code that -2 didn't give. */
    static mmrl_status prompt_cb(void *user, const char *prompt, char *answer, size_t answer_size) {
        auto *self = static_cast<Runner *>(user);
        std::string typed;
        {
            std::lock_guard<std::mutex> lock(self->output_mutex_);
            typed = self->ctx_.io.get_password(prompt ? prompt : "");
        }
        if (typed.size() >= answer_size) return MMRL_ERR_INVALID_ARGUMENT;
        std::memcpy(answer, typed.c_str(), typed.size() + 1);
        return MMRL_OK;
    }
    /* --print-traffic: http.client prints straight to stdout. */
    static void traffic_cb(void *user, const char *line) {
        auto *self = static_cast<Runner *>(user);
        std::lock_guard<std::mutex> lock(self->output_mutex_);
        self->raw_out(std::string(line ? line : "") + "\n");
    }

    /* Setting up. */
    void set_up_output();
    bool create_instance();
    bool remove_cache();
    int download_urls(const std::vector<std::string> &urls);
    void build_options();
    void load_archive();
    const char *keep(const std::string &s) { return store_.emplace_back(s).c_str(); }
    std::string adapter_for(const std::string &url) const;

    /* The steps of a run. */
    std::optional<Value> extract_info(const std::string &url, const Value &extra, const mmrl_result *entry = nullptr);
    std::optional<Value> process_result(const mmrl_result &result, const Value &extra);
    std::optional<Value> process_playlist(const mmrl_result &result, const Value &extra);
    std::optional<Value> process_entry(const mmrl_result &entry, const Value &extra);
    template <class F>
    auto reextracting(F &&step) -> decltype(step());
    std::optional<Value> extract_info_once(const std::string &url, const Value &extra, const mmrl_result *entry);
    void wait_for_video(const mmrl_result &result);
    double clock_now() const;
    std::optional<Value> process_video(const mmrl_result &result, const Value &extra);
    std::optional<Value> process_video_result(const mmrl_result &result, const Value &extra,
                                              std::optional<std::string> &pending);
    enum class Archive { No, Yes, Ignore };
    Archive process_info(mmrl_selection &selection, std::size_t index, Value &processed);
    /* yt-dlp's download_range_func: the sections of info to download ({} for all of it). */
    std::vector<Value> requested_ranges(const Value &info, const std::string &id);

    std::optional<std::string> match_entry(const Value &info, const Incomplete &incomplete, bool silent = false);
    std::optional<std::string> check_filter(const Value &info, const Incomplete &incomplete);
    std::optional<std::string> run_match_filter(const Value &info, const Incomplete &incomplete);

    /* Printing. */
    void prepare_for_template(Value &info);
    std::string prepare_filename(const Value &info, const std::string *outtmpl = nullptr);
    std::string evaluate(const std::string &tmpl, const Value &info);
    Value forceprint(const std::string &key, const Value &info);
    void forced_printings(Value &info, const std::string &filename, bool incomplete);
    Value sanitize(const Value &info) const;

    /* The download archive. */
    std::optional<std::string> archive_id(const Value &info) const;
    bool in_archive(const Value &info) const;
    void record_archive(const Value &info);

    void run_metadata(const std::string &when, Value &info, bool log);

    /* --exec (yt-dlp's ExecPP). */
    bool check_exec_commands();
    std::optional<std::string> run_exec(const std::string &when, const Value &info);
    /* A preprocessing stage: a failure is reported now and again by raise_pending. */
    void exec_preprocess(const std::string &when, const Value &info, std::optional<std::string> &pending);
    void raise_pending(std::optional<std::string> &pending) {
        if (!pending) return;
        std::string msg = *pending;
        pending.reset();
        report_error(msg);
    }
    /* ignoreerrors is True, not only_download: a failed command is reported and the run goes on. */
    bool ignore_all_errors() const {
        const Value *v = param("ignoreerrors");
        return v && v->is_bool() && v->as_bool();
    }

    /* Progress lines. */
    static int progress_cb(void *user, const mmrl_progress *p) {
        auto *self = static_cast<Runner *>(user);
        std::lock_guard<std::mutex> lock(self->output_mutex_);
        self->on_progress(*p);
        return 0;
    }
    void on_progress(const mmrl_progress &p);
    void progress_line(const std::string &text);
    void progress_end();
    /* The progress line, or with key "download-title" the console title, from --progress-template. */
    std::string progress_text(const mmrl_progress &p, const std::string &default_template, const char *key = "download",
                              const std::string &prefix = "[download] ");
    /* A progress field colored as yt-dlp colors it (its ProgressStyles). */
    std::string progress_style(const std::string &text, const char *format) const {
        return progress_colors_ ? format_text(text, format) : text;
    }

    const ParsedOptions &opts_;
    Value params_; /* A copy: the run settles simulate for listing. */
    RunContext &ctx_;
    mmrl_instance *instance_ = nullptr;

    std::set<std::string> archive_;
    std::set<std::string> printed_;
    long long num_downloads_ = 0;
    long long num_videos_ = 0;
    /* Set while a playlist's own (not url) entry is processed: yt-dlp gives it no default extra info, so the
       playlist's webpage_url_basename and webpage_url_domain fill it. */
    bool inline_entry_ = false;
    int retcode_ = 0;
    int playlist_level_ = 0;
    std::set<std::string> playlist_urls_;

    OutputNaming naming_;
    std::vector<MetadataAction> actions_;
    std::deque<std::string> store_;
    std::vector<const char *> output_templates_, output_paths_, ppa_, sb_mark_, sb_remove_, remove_chapters_;
    std::vector<mmrl_metadata_action> c_actions_;
    std::vector<mmrl_downloader_choice> downloaders_;
    std::deque<std::vector<const char *>> downloader_arg_lists_; /* A deque, so the lists do not move. */
    std::vector<mmrl_downloader_args> downloader_args_;
    std::map<std::string, std::vector<std::string>> exec_;
    std::optional<std::string> pending_format_error_;
    std::optional<bool> concat_playlist_; /* --concat-playlist: whether only multi_video playlists are joined. */
    mmrl_select_options select_{};
    mmrl_download_options download_{};
    mmrl_postprocess_options pp_{};

    /* The file progress is being shown for. */
    std::string progress_file_;
    std::size_t progress_stream_ = 0;
    bool progress_open_ = false;
    std::size_t progress_lastlength_ = 0;
    bool progress_printed_ = false;
    std::chrono::steady_clock::time_point progress_next_{};
    const Value *progress_info_ = nullptr;
    std::mutex output_mutex_;

    /* How each stream is colored (yt-dlp's _allow_colors), set up by set_up_output. */
    TextStyle out_style_, err_style_, screen_style_;
    std::optional<OutputEncoding> encoding_; /* --encoding, when it isn't UTF-8 and mmrl can write it. */
    std::function<std::string(const std::string &)> bidi_;
    bool output_set_up_ = false;
    /* Progress lines redraw with ESC[K (yt-dlp's _HAVE_FULLCAP) and are colored. */
    bool progress_fullcap_ = false;
    bool progress_colors_ = false;
    /* --console-title: the stream the title codes go to, if either takes them. */
    std::function<void(const std::string &)> console_;
    bool console_title_saved_ = false;
    ListStyle list_style() const { return {out_style_, formats_as_table()}; }
    /* Console title codes (yt-dlp's to_console_title, save_ and restore_console_title). */
    void console_title(const std::optional<std::string> &message, int progress_state, std::optional<double> percent = std::nullopt);
};

/* ---- Setting up ---- */

void Runner::set_up_output() {
    if (output_set_up_) return;
    output_set_up_ = true;
    auto env = [&](const char *name) -> std::optional<std::string> {
        return ctx_.io.getenv ? ctx_.io.getenv(name) : std::nullopt;
    };
    const std::optional<std::string> term = env("TERM");
    const std::optional<std::string> nc = env("NO_COLOR");
    const bool no_color = nc && !nc->empty();
    const Value *color = param("color");
    auto policy = [&](const char *stream) {
        if (color && color->is_object())
            if (const Value *p = color->find(stream); p && p->is_string() && !p->as_string().empty()) return p->as_string();
        if (color && color->is_string() && !color->as_string().empty()) return color->as_string();
        return std::string("auto");
    };
    /* With logtostderr the output stream is standard error, so its policy is stderr's. */
    const bool out_is_err = flag("logtostderr");
    const ColorAllow out = color_allow(policy(out_is_err ? "stderr" : "stdout"), out_is_err ? ctx_.io.err_tty : ctx_.io.out_tty, term,
                                       no_color);
    const ColorAllow err = color_allow(policy("stderr"), ctx_.io.err_tty, term, no_color);
    OutputEncoding encoding = OutputEncoding::Utf8;
    if (const Value *enc = param("encoding"); enc && enc->is_string() && !enc->as_string().empty())
        if (std::optional<OutputEncoding> e = output_encoding(enc->as_string())) encoding = *e;
    if (encoding != OutputEncoding::Utf8) encoding_ = encoding;
    out_style_ = {out, encoding};
    err_style_ = {err, encoding};
    screen_style_ = flag("quiet") ? err_style_ : out_style_;
    progress_fullcap_ = out != ColorAllow::Off;
    progress_colors_ = out == ColorAllow::On;
    /* yt-dlp's console: the first of standard error and standard output that takes terminal codes. */
    if (ctx_.io.err_tty) console_ = [this](const std::string &s) { raw_err(s); };
    else if (ctx_.io.out_tty) console_ = [this](const std::string &s) { raw_out(s); };
}

void Runner::startup_messages() {
    set_up_output();
    if (flag("bidi_workaround")) {
        if (ctx_.io.start_bidi) bidi_ = ctx_.io.start_bidi();
        if (!bidi_)
            report_warning("Could not find fribidi executable, ignoring --bidi-workaround. "
                           "Make sure that  fribidi  is an executable file in one of the directories in your $PATH.");
    }
    if (const Value *useid = param("useid"); useid && !useid->is_null())
        report_warning("--id is deprecated. Use -o \"%(id)s.%(ext)s\" instead");
    for (const std::string &w : opts_.warnings) report_warning(w);
    for (const std::string &d : opts_.deprecations) deprecated_feature(d);
}

std::string Runner::adapter_for(const std::string &url) const {
    if (std::optional<Url> u = parse_http_url(url)) {
        if (const Adapter *a = find_adapter(instance_->adapters, url, u->host)) return a->name();
        return "generic";
    }
    if (std::optional<Url> app = parse_target_url(instance_->adapters, url); app && app->host.empty()) {
        if (const Adapter *a = find_adapter(instance_->adapters, url, "")) return a->name();
    }
    std::size_t colon = url.find(':');
    if (colon != std::string::npos) {
        std::string prefix = url.substr(0, colon);
        for (const auto &a : instance_->adapters) {
            const std::string &sp = a->search_prefix();
            if (!sp.empty() && prefix.rfind(sp, 0) == 0) return a->name();
        }
    }
    return "generic";
}

bool Runner::create_instance() {
    mmrl_config config;
    mmrl_config_init(&config);
    config.adapter_dir = ctx_.adapter_dir.c_str();
    config.fetch = ctx_.fetch;
    config.fetch_user_data = ctx_.fetch_user_data;
    config.disable_builtin_transport = ctx_.disable_builtin_transport ? 1 : 0;
    config.disable_generic = ctx_.disable_generic ? 1 : 0;
    if (ctx_.io.clock) {
        config.clock = [](void *self) { return static_cast<const Runner *>(self)->clock_now(); };
        config.clock_user_data = this;
    }
    /* YoutubeDL.__init__: HTTPHeaderDict(std_headers, params['http_headers']). yt-dlp picks a recent Chrome
       at random for its User-Agent; MMRL names one. */
    std::vector<std::pair<std::string, std::string>> headers = {
        {"User-Agent", "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/156.0.0.0 Safari/537.36"},
        {"Accept", "text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8"},
        {"Accept-Language", "en-us,en;q=0.5"},
        {"Sec-Fetch-Mode", "navigate"},
    };
    auto same = [](const std::string &a, const std::string &b) {
        return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
                   return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
               });
    };
    if (const Value *given = param("http_headers"); given && given->is_object()) {
        for (const auto &member : given->members()) {
            const std::string &k = member.first;
            const Value &v = member.second;
            if (!v.is_string()) continue;
            if (same(k, "Cookie")) {
                /* yt-dlp takes cookies given as a header into its jar (deprecated); MMRL takes them from --cookies. */
                to_stderr("WARNING: MMRL does not take cookies as a header yet; use --cookies instead");
                continue;
            }
            auto at = std::find_if(headers.begin(), headers.end(), [&](const auto &h) { return same(h.first, k); });
            if (at != headers.end()) at->second = v.as_string();
            else headers.emplace_back(k, v.as_string());
        }
    }
    config.user_agent = keep(headers.front().second);
    if (const Value *proxy = param("proxy"); proxy && proxy->is_string()) config.proxy = keep(proxy->as_string());
    if (std::optional<double> t = num_of(param("socket_timeout")); t && *t > 0) {
        config.timeout_ms = static_cast<unsigned long>(*t * 1000);
    }
    if (flag("nocheckcertificate")) config.no_check_certificate = 1;
    if (flag("enable_file_urls")) config.enable_file_urls = 1;
    for (auto [key, field] : {std::pair<const char *, const char **>{"source_address", &config.source_address},
                              {"client_certificate", &config.client_certificate},
                              {"client_certificate_key", &config.client_certificate_key},
                              {"client_certificate_password", &config.client_certificate_password}}) {
        if (const Value *v = param(key); v && v->is_string()) *field = keep(v->as_string());
    }
    if (const Value *d = param("dynamic_mpd"); d && !d->is_null() && !truthy(d)) config.ignore_dynamic_mpd = 1;
    if (const Value *s = param("hls_split_discontinuity"); s && truthy(s)) config.hls_split_discontinuity = 1;
    config.keep_videos_without_media = 1; /* yt-dlp reports a video with no formats itself, or waits for it. */
    /* yt-dlp's raise_no_formats only warns with --ignore-no-formats-error or --wait-for-video. */
    if (const Value *w = param("wait_for_video"); flag("ignore_no_formats_error") || (w && truthy(w))) {
        config.ignore_no_formats_error = 1;
    }
    if (flag("noplaylist")) config.no_playlist = 1;
    if (flag("writesubtitles") || flag("listsubtitles")) config.want_subtitles = 1;
    if (const Value *check = param("check_formats"); check && check->is_bool() && !check->as_bool()) config.no_check_formats = 1;
    if (flag("live_from_start")) config.live_from_start = 1;
    if (const Value *ea = param("extractor_args"); ea && ea->is_object() && !ea->members().empty()) {
        std::string json;
        write_json(*ea, json);
        config.extractor_args = keep(json);
    }
    if (std::optional<double> r = num_of(param("extractor_retries"))) {
        config.extractor_retries = std::isinf(*r) ? -1 : static_cast<int>(std::min(*r, 1e9));
    }
    {
        /* --retry-sleep extractor:EXPR, as args.cpp parsed it. */
        const Value *all = param("retry_sleep_functions");
        const Value *f = all && all->type() == Value::Type::Object ? all->find("extractor") : nullptr;
        if (f && f->type() == Value::Type::Object) {
            mmrl_retry_sleep &out = config.retry_sleep_extractor;
            out.kind = str_of(f->find("kind")) == "exp" ? MMRL_RETRY_SLEEP_EXP : MMRL_RETRY_SLEEP_LINEAR;
            out.start = num_of(f->find("start")).value_or(0);
            out.step = num_of(f->find("step")).value_or(0);
            double limit = num_of(f->find("limit")).value_or(-1);
            out.limit = std::isinf(limit) ? -1 : limit;
        }
    }
    if (std::optional<double> age = num_of(param("age_limit")); age && *age >= 0 && *age < 1000) {
        config.age_limit = static_cast<int>(*age);
    }
    if (flag("debug_printtraffic")) {
        config.traffic = traffic_cb;
        config.traffic_user_data = this;
    }
    if (mmrl_create(&config, &instance_) != MMRL_OK) {
        to_stderr(std::string("ERROR: ") + mmrl_last_create_error());
        return false;
    }
    /* The adapters' messages, such as a sign-in's. */
    mmrl_set_log(instance_, log_cb, this);
    {
        std::vector<const char *> pairs;
        for (const auto &[k, v] : headers) {
            pairs.push_back(keep(k));
            pairs.push_back(keep(v));
        }
        if (mmrl_set_http_headers(instance_, pairs.data(), headers.size()) != MMRL_OK) {
            to_stderr(std::string("ERROR: ") + mmrl_last_error(instance_));
            return false;
        }
    }
    /* Signing in: -u/-p, -2, --netrc, --netrc-location, --netrc-cmd and --video-password. */
    mmrl_login_options login;
    mmrl_login_options_init(&login);
    auto text = [&](const char *key) -> const char * {
        const Value *v = param(key);
        return v && v->is_string() ? keep(v->as_string()) : nullptr;
    };
    login.username = text("username");
    login.password = text("password");
    login.twofactor = text("twofactor");
    login.video_password = text("videopassword");
    login.use_netrc = flag("usenetrc") ? 1 : 0;
    login.netrc_location = text("netrc_location");
    login.netrc_command = text("netrc_cmd");
    if (ctx_.io.get_password) {
        login.prompt = &Runner::prompt_cb;
        login.prompt_user_data = this;
    }
    if (mmrl_set_login(instance_, &login) != MMRL_OK) {
        to_stderr(std::string("ERROR: ") + mmrl_last_error(instance_));
        return false;
    }
    /* yt-dlp reads the file when its cookiejar is first used. */
    if (opts_.cookies_from_browser) {
        const auto &b = *opts_.cookies_from_browser;
        auto c = [](const std::optional<std::string> &v) { return v ? v->c_str() : nullptr; };
        if (mmrl_set_browser_cookies(instance_, b.browser.c_str(), c(b.profile), c(b.keyring), c(b.container), log_cb, this) != MMRL_OK) {
            to_stderr(std::string("ERROR: ") + mmrl_last_error(instance_));
            return false;
        }
    }
    if (opts_.cookie_file) mmrl_set_cookie_file(instance_, opts_.cookie_file->c_str(), log_cb, this);
    if (opts_.cache_dir && mmrl_set_cache_dir(instance_, opts_.cache_dir->c_str()) != MMRL_OK) {
        to_stderr(std::string("ERROR: ") + mmrl_last_error(instance_));
        return false;
    }
    return true;
}

/* yt-dlp's Cache.remove, for --rm-cache-dir. False when it raised, as an uncaught exception ends yt-dlp. */
bool Runner::remove_cache() {
    if (!opts_.cache_dir) {
        to_screen("Cache is disabled (Did you combine --no-cache-dir and --rm-cache-dir?)");
        return true;
    }
    int existed = 0;
    const mmrl_status status = mmrl_remove_cache(instance_, &existed);
    if (status == MMRL_ERR_INVALID_ARGUMENT) {
        to_stderr(std::string("Exception: ") + mmrl_last_error(instance_));
        return false;
    }
    to_screen("Removing cache dir " + *opts_.cache_dir + " .", true);
    if (existed) to_screen(".", true);
    if (status != MMRL_OK) {
        const std::string why = mmrl_last_error(instance_);
        /* shutil.rmtree's OSError, by its class name. */
        const char *kind = why.rfind("[Errno 13]", 0) == 0 || why.rfind("[Errno 1]", 0) == 0 ? "PermissionError"
                           : why.rfind("[Errno 2]", 0) == 0                                  ? "FileNotFoundError"
                                                                                             : "OSError";
        to_stderr(std::string(kind) + ": " + why);
        return false;
    }
    to_screen(".");
    return true;
}

unsigned int retries_of(const Value *v, unsigned int fallback) {
    if (!v || !v->is_number()) return fallback;
    double d = v->as_double();
    if (std::isinf(d) || d > static_cast<double>(UINT_MAX)) return UINT_MAX;
    return d < 0 ? 0 : static_cast<unsigned int>(d);
}

unsigned long long bytes_of(const Value *v) {
    if (!v || !v->is_number()) return 0;
    double d = v->as_double();
    return d <= 0 ? 0 : static_cast<unsigned long long>(d);
}

/* The postprocessor of a kind in the settings, or nullptr. */
const Value *find_pp(const Value &params, const std::string &key) {
    const Value *list = params.find("postprocessors");
    if (!list || !list->is_array()) return nullptr;
    for (const Value &pp : list->items()) {
        if (str_of(pp.find("key")) == key) return &pp;
    }
    return nullptr;
}

std::string escape_colons(const std::string &s) {
    std::string out;
    for (char c : s) {
        if (c == ':') out += '\\';
        out += c;
    }
    return out;
}

std::string number_text(const Value &v) {
    if (v.is_string()) return v.as_string();
    if (v.is_int()) return std::to_string(v.as_int());
    double d = v.as_double();
    if (std::isinf(d)) return "inf";
    if (d == std::floor(d) && std::fabs(d) < 1e15) return std::to_string(static_cast<long long>(d));
    return python_float(d);
}

void Runner::build_options() {
    const bool windows_build =
#ifdef _WIN32
        true;
#else
        false;
#endif
    /* Output names. */
    const Value *outtmpl = param("outtmpl");
    std::string default_tmpl = "%(title)s [%(id)s].%(ext)s";
    if (outtmpl && outtmpl->is_object()) {
        for (const auto &[k, v] : outtmpl->members()) {
            if (!v.is_string()) continue;
            if (k == "default") default_tmpl = v.as_string();
            else naming_.templates[k] = v.as_string();
        }
    }
    naming_.templates["default"] = default_tmpl;
    const Value *paths = param("paths");
    if (paths && paths->is_object()) {
        for (const auto &[k, v] : paths->members()) {
            if (!v.is_string()) continue;
            if (k == "home") naming_.home = v.as_string();
            else naming_.paths[k] = v.as_string();
        }
    }
    TemplateOptions &to = naming_.template_options;
    to.restrict_filenames = flag("restrictfilenames");
    const Value *winnames = param("windowsfilenames");
    to.windows_filenames = windows_build || (winnames && winnames->is_bool() && winnames->as_bool());
    to.no_windows_filenames = winnames && winnames->is_bool() && !winnames->as_bool();
    to.na_placeholder = sparam("outtmpl_na_placeholder", "NA");
    if (std::optional<double> n = num_of(param("autonumber_size")); n && *n > 0) to.autonumber_size = static_cast<int>(*n);
    naming_.windows = to.windows_filenames;
    if (std::optional<double> n = num_of(param("trim_file_name")); n && *n > 0) naming_.trim_file_name = static_cast<unsigned int>(*n);

    /* Metadata actions. */
    std::vector<std::pair<std::string, const Value *>> parsers;
    if (const Value *list = param("postprocessors"); list && list->is_array()) {
        for (const Value &pp : list->items()) {
            if (str_of(pp.find("key")) != "MetadataParser") continue;
            const std::string when = str_of(pp.find("when"), "pre_process");
            const Value *acts = pp.find("actions");
            if (!acts || !acts->is_array()) continue;
            for (const Value &a : acts->items()) {
                if (!a.is_array() || a.items().empty()) continue;
                const auto &parts = a.items();
                const std::string kind = str_of(&parts[0]);
                mmrl_metadata_action c{};
                if (kind == "interpretter" && parts.size() >= 3) {
                    std::string spec = when + ":" + escape_colons(str_of(&parts[1])) + ":" + str_of(&parts[2]);
                    c.parse = keep(spec);
                    actions_.push_back(parse_metadata_option(spec));
                } else if (kind == "replacer" && parts.size() >= 4) {
                    c.fields = keep(when + ":" + str_of(&parts[1]));
                    c.regex = keep(str_of(&parts[2]));
                    c.replace = keep(str_of(&parts[3]));
                    for (MetadataAction &m : replace_in_metadata_option(c.fields, c.regex, c.replace)) actions_.push_back(m);
                } else {
                    continue;
                }
                c_actions_.push_back(c);
            }
        }
    }

    /* --exec commands by stage, in the order given. */
    if (const Value *list = param("postprocessors"); list && list->is_array()) {
        for (const Value &pp : list->items()) {
            if (str_of(pp.find("key")) != "Exec") continue;
            std::vector<std::string> &cmds = exec_[str_of(pp.find("when"), "post_process")];
            if (const Value *c = pp.find("exec_cmd"); c && c->is_array()) {
                for (const Value &one : c->items()) cmds.push_back(python_str(one));
            } else if (c && !c->is_null()) {
                cmds.push_back(python_str(*c));
            }
        }
    }

    /* YoutubeDL.__init__: listing alone only simulates. */
    if (const Value *sim = param("simulate"); (!sim || sim->is_null()) &&
        (flag("list_thumbnails") || flag("listformats") || flag("listsubtitles"))) {
        params_.set("simulate", Value::string("list_only"));
    }

    /* Selection. */
    mmrl_select_options_init(&select_);
    if (const Value *f = param("format"); f && f->is_string() && !f->as_string().empty()) select_.format = keep(f->as_string());
    if (const Value *s = param("format_sort"); s && s->is_array() && !s->items().empty()) {
        std::string joined;
        for (const Value &item : s->items()) {
            if (!joined.empty()) joined += ',';
            joined += str_of(&item);
        }
        select_.format_sort = keep(joined);
    }
    if (const Value *m = param("merge_output_format"); m && m->is_string()) select_.merge_output_format = keep(m->as_string());
    unsigned int sf = 0;
    bool can_merge = true;
    if (ctx_.ffmpeg_available) {
        can_merge = ctx_.ffmpeg_available();
    } else {
        std::optional<std::string> location;
        if (const Value *l = param("ffmpeg_location"); l && l->is_string()) location = l->as_string();
        pp::Runner runner = [](const std::vector<std::string> &argv) { return run_process(argv); };
        can_merge = pp::find_tools(location, runner, [](pp::Level, const std::string &) {}).available();
    }
    if (!can_merge) sf |= MMRL_SELECT_NO_MERGE;
    if (flag("prefer_free_formats")) sf |= MMRL_SELECT_PREFER_FREE;
    if (flag("format_sort_force")) sf |= MMRL_SELECT_SORT_FORCE;
    if (flag("allow_multiple_video_streams")) sf |= MMRL_SELECT_VIDEO_MULTISTREAMS;
    if (flag("allow_multiple_audio_streams")) sf |= MMRL_SELECT_AUDIO_MULTISTREAMS;
    if (flag("live_from_start")) sf |= MMRL_SELECT_LIVE_FROM_START;
    if (flag("writesubtitles")) sf |= MMRL_SELECT_WRITE_SUBS;
    if (flag("writeautomaticsub")) sf |= MMRL_SELECT_WRITE_AUTO_SUBS;
    if (flag("allsubtitles")) sf |= MMRL_SELECT_ALL_SUBS;
    if (flag("getcomments")) sf |= MMRL_SELECT_GET_COMMENTS;
    select_.flags = sf;
    if (const Value *check = param("check_formats")) {
        if (check->is_string() && check->as_string() == "selected") select_.check_formats = MMRL_CHECK_FORMATS_SELECTED;
        else if (check->is_bool()) select_.check_formats = check->as_bool() ? MMRL_CHECK_FORMATS_ALL : MMRL_CHECK_FORMATS_NONE;
    }
    {
        /* yt-dlp's get_output_path('temp'): the home path joined with the temp path. */
        auto temp = naming_.paths.find("temp");
        std::string dir = join_path(naming_.home, temp == naming_.paths.end() ? std::string() : temp->second, windows_build);
        if (!dir.empty()) select_.check_formats_dir = keep(dir);
    }
    if (const Value *l = param("subtitleslangs"); l && l->is_array() && !l->items().empty()) {
        std::string joined;
        for (const Value &item : l->items()) {
            if (!joined.empty()) joined += ',';
            joined += str_of(&item);
        }
        select_.sub_langs = keep(joined);
    }
    if (const Value *s = param("subtitlesformat"); s && s->is_string()) select_.sub_format = keep(s->as_string());
    select_.log = &Runner::log_cb;
    select_.log_user_data = this;
    select_.metadata_actions = c_actions_.empty() ? nullptr : c_actions_.data();
    select_.metadata_action_count = c_actions_.size();
    if (const Value *sb = find_pp(params_, "SponsorBlock")) {
        if (const Value *cats = sb->find("categories"); cats && cats->is_array()) {
            for (const Value &c : cats->items()) sb_mark_.push_back(keep(str_of(&c)));
        }
        if (const Value *api = sb->find("api"); api && api->is_string()) select_.sponsorblock_api = keep(api->as_string());
    }
    const Value *modify = find_pp(params_, "ModifyChapters");
    if (modify) {
        if (const Value *rm = modify->find("remove_sponsor_segments"); rm && rm->is_array()) {
            for (const Value &c : rm->items()) sb_remove_.push_back(keep(str_of(&c)));
        }
    }
    select_.sponsorblock_mark = sb_mark_.empty() ? nullptr : sb_mark_.data();
    select_.sponsorblock_mark_count = sb_mark_.size();
    select_.sponsorblock_remove = sb_remove_.empty() ? nullptr : sb_remove_.data();
    select_.sponsorblock_remove_count = sb_remove_.size();

    /* Downloads. */
    mmrl_download_options_init(&download_);
    download_.output_template = keep(default_tmpl);
    download_.trim_file_name = naming_.trim_file_name;
    download_.sleep_subtitles = num_of(param("sleep_interval_subtitles")).value_or(0);
    {
        /* --retry-sleep, as args.cpp parsed it: {kind, start, step, limit} for each TYPE. */
        auto sleep_of = [this](const char *type, mmrl_retry_sleep &out) {
            const Value *all = param("retry_sleep_functions");
            const Value *f = all && all->type() == Value::Type::Object ? all->find(type) : nullptr;
            if (!f || f->type() != Value::Type::Object) return;
            out.kind = str_of(f->find("kind")) == "exp" ? MMRL_RETRY_SLEEP_EXP : MMRL_RETRY_SLEEP_LINEAR;
            out.start = num_of(f->find("start")).value_or(0);
            out.step = num_of(f->find("step")).value_or(0);
            double limit = num_of(f->find("limit")).value_or(-1);
            out.limit = std::isinf(limit) ? -1 : limit;
        };
        sleep_of("http", download_.retry_sleep_http);
        sleep_of("fragment", download_.retry_sleep_fragment);
        sleep_of("file_access", download_.retry_sleep_file_access);
    }
    for (const auto &[k, v] : naming_.templates) {
        if (k != "default" && is_output_type(k)) output_templates_.push_back(keep(k + ":" + v));
    }
    download_.output_templates = output_templates_.empty() ? nullptr : output_templates_.data();
    download_.output_template_count = output_templates_.size();
    if (!naming_.home.empty()) download_.output_dir = keep(naming_.home);
    for (const auto &[k, v] : naming_.paths) {
        if (is_output_type(k)) output_paths_.push_back(keep(k + ":" + v));
    }
    download_.output_paths = output_paths_.empty() ? nullptr : output_paths_.data();
    download_.output_path_count = output_paths_.size();
    download_.na_placeholder = keep(to.na_placeholder);
    unsigned int df = 0;
    if (flag("nopart")) df |= MMRL_DOWNLOAD_NO_PART;
    if (const Value *c = param("continuedl"); c && c->is_bool() && !c->as_bool()) df |= MMRL_DOWNLOAD_NO_CONTINUE;
    if (to.restrict_filenames) df |= MMRL_DOWNLOAD_RESTRICT_FILENAMES;
    if (winnames && winnames->is_bool()) df |= winnames->as_bool() ? MMRL_DOWNLOAD_WINDOWS_FILENAMES : MMRL_DOWNLOAD_NO_WINDOWS_FILENAMES;
    if (const Value *o = param("overwrites"); o && o->is_bool()) df |= o->as_bool() ? MMRL_DOWNLOAD_FORCE_OVERWRITES : MMRL_DOWNLOAD_NO_OVERWRITES;
    if (const Value *s = param("skip_unavailable_fragments"); s && s->is_bool() && !s->as_bool()) {
        df |= MMRL_DOWNLOAD_ABORT_ON_UNAVAILABLE_FRAGMENT;
    }
    if (flag("skip_download")) df |= MMRL_DOWNLOAD_SKIP_DOWNLOAD;
    if (flag("writedescription")) df |= MMRL_DOWNLOAD_WRITE_DESCRIPTION;
    if (flag("writeinfojson")) df |= MMRL_DOWNLOAD_WRITE_INFO_JSON;
    if (const Value *c = param("clean_infojson"); c && c->is_bool() && !c->as_bool()) df |= MMRL_DOWNLOAD_NO_CLEAN_INFO_JSON;
    if (flag("writethumbnail")) df |= MMRL_DOWNLOAD_WRITE_THUMBNAIL;
    if (flag("write_all_thumbnails")) df |= MMRL_DOWNLOAD_WRITE_ALL_THUMBNAILS;
    if (flag("writeurllink")) df |= MMRL_DOWNLOAD_WRITE_URL_LINK;
    if (flag("writewebloclink")) df |= MMRL_DOWNLOAD_WRITE_WEBLOC_LINK;
    if (flag("writedesktoplink")) df |= MMRL_DOWNLOAD_WRITE_DESKTOP_LINK;
    if (flag("writelink")) df |= MMRL_DOWNLOAD_WRITE_LINK;
    if (flag("keepvideo")) df |= MMRL_DOWNLOAD_KEEP_VIDEO;
    if (flag("updatetime")) df |= MMRL_DOWNLOAD_UPDATE_TIME;
    if (flag("keep_fragments")) df |= MMRL_DOWNLOAD_KEEP_FRAGMENTS;
    if (flag("test")) df |= MMRL_DOWNLOAD_TEST;
    download_.flags = df;
    download_.retries = retries_of(param("retries"), 10);
    download_.fragment_retries = retries_of(param("fragment_retries"), 10);
    download_.file_access_retries = retries_of(param("file_access_retries"), 3);
    download_.throttled_rate = bytes_of(param("throttledratelimit"));
    if (const Value *m = param("hls_use_mpegts"); m && !m->is_null()) download_.hls_use_mpegts = truthy(m) ? 1 : 0;
    download_.ffmpeg_log_level = flag("quiet") ? 1 : flag("verbose") ? 2 : 0;
    download_.force_keyframes_at_cuts = flag("force_keyframes_at_cuts") ? 1 : 0;
    if (const Value *h = param("hls_prefer_native"); h && h->is_bool()) download_.hls_prefer_native = h->as_bool() ? 1 : 0;
    if (const Value *np = param("noprogress"); np && np->is_bool()) download_.no_progress = np->as_bool() ? 1 : 0;
    if (const Value *ut = param("updatetime"); ut && ut->is_bool()) download_.update_time = ut->as_bool() ? 1 : 0;
    if (const Value *eds = param("external_downloader"); eds && eds->is_object()) {
        for (const auto &[proto, path] : eds->members()) {
            if (path.is_string()) downloaders_.push_back({keep(proto), keep(path.as_string())});
        }
    }
    download_.downloaders = downloaders_.empty() ? nullptr : downloaders_.data();
    download_.downloader_count = downloaders_.size();
    if (const Value *ea = param("external_downloader_args"); ea && ea->is_object()) {
        for (const auto &[name, list] : ea->members()) {
            std::vector<const char *> &args = downloader_arg_lists_.emplace_back();
            if (list.is_array()) {
                for (const Value &v : list.items()) {
                    if (v.is_string()) args.push_back(keep(v.as_string()));
                }
            }
            downloader_args_.push_back({keep(name), args.empty() ? nullptr : args.data(), args.size()});
        }
    }
    download_.downloader_args = downloader_args_.empty() ? nullptr : downloader_args_.data();
    download_.downloader_args_count = downloader_args_.size();
    if (std::optional<double> n = num_of(param("concurrent_fragment_downloads")); n && *n >= 1) {
        download_.concurrent_fragments = static_cast<unsigned int>(std::min(*n, 1024.0));
    }
    download_.rate_limit = bytes_of(param("ratelimit"));
    download_.http_chunk_size = bytes_of(param("http_chunk_size"));
    download_.min_filesize = bytes_of(param("min_filesize"));
    download_.max_filesize = bytes_of(param("max_filesize"));
    download_.progress = &Runner::progress_cb;
    download_.progress_user_data = this;
    download_.log = &Runner::log_cb;
    download_.log_user_data = this;
    if (const Value *c = find_pp(params_, "FFmpegSubtitlesConvertor")) download_.convert_subs = keep(str_of(c->find("format")));
    if (const Value *c = find_pp(params_, "FFmpegThumbnailsConvertor")) download_.convert_thumbnails = keep(str_of(c->find("format")));
    const char *ffmpeg_location = nullptr;
    if (const Value *l = param("ffmpeg_location"); l && l->is_string()) ffmpeg_location = keep(l->as_string());
    download_.ffmpeg_location = ffmpeg_location;
    if (const Value *args = param("postprocessor_args"); args && args->is_object()) {
        for (const auto &[k, v] : args->members()) {
            std::string joined;
            if (v.is_array()) {
                for (const Value &a : v.items()) {
                    if (!joined.empty()) joined += ' ';
                    joined += shlex_quote(str_of(&a));
                }
            }
            ppa_.push_back(keep(k == "default" ? joined : k + ":" + joined));
        }
    }
    download_.postprocessor_args = ppa_.empty() ? nullptr : ppa_.data();
    download_.postprocessor_args_count = ppa_.size();

    /* Post-processing. */
    mmrl_postprocess_options_init(&pp_);
    pp_.ffmpeg_location = ffmpeg_location;
    unsigned int pf = 0;
    if (const Value *x = find_pp(params_, "FFmpegExtractAudio")) {
        pf |= MMRL_PP_EXTRACT_AUDIO;
        if (const Value *c = x->find("preferredcodec"); c && c->is_string()) pp_.audio_format = keep(c->as_string());
        if (const Value *q = x->find("preferredquality"); present(q)) pp_.audio_quality = keep(number_text(*q));
        if (truthy(x->find("nopostoverwrites"))) pf |= MMRL_PP_NO_POST_OVERWRITES;
    }
    if (flag("keepvideo")) pf |= MMRL_PP_KEEP_VIDEO;
    if (const Value *r = find_pp(params_, "FFmpegVideoRemuxer")) pp_.remux_video = keep(str_of(r->find("preferedformat")));
    if (const Value *c = find_pp(params_, "FFmpegConcat")) {
        const Value *only = c->find("only_multi_video");
        concat_playlist_ = only && truthy(only);
    }
    if (const Value *r = find_pp(params_, "FFmpegVideoConvertor")) pp_.recode_video = keep(str_of(r->find("preferedformat")));
    if (const Value *e = find_pp(params_, "FFmpegEmbedSubtitle")) {
        pf |= MMRL_PP_EMBED_SUBS;
        if (truthy(e->find("already_have_subtitle"))) pf |= MMRL_PP_KEEP_SUBS;
    }
    if (const Value *m = find_pp(params_, "FFmpegMetadata")) {
        if (truthy(m->find("add_metadata"))) pf |= MMRL_PP_EMBED_METADATA;
        if (truthy(m->find("add_chapters"))) pf |= MMRL_PP_EMBED_CHAPTERS;
        const Value *j = m->find("add_infojson");
        if (j && j->is_bool() && j->as_bool()) pf |= MMRL_PP_EMBED_INFO_JSON;
        else if (!j || j->is_null() || (j->is_bool() && !j->as_bool())) pf |= MMRL_PP_NO_EMBED_INFO_JSON;
    }
    if (const Value *t = find_pp(params_, "EmbedThumbnail")) {
        pf |= MMRL_PP_EMBED_THUMBNAIL;
        if (truthy(t->find("already_have_thumbnail"))) pf |= MMRL_PP_KEEP_THUMBNAIL;
    }
    if (const Value *s = find_pp(params_, "FFmpegSplitChapters")) {
        pf |= MMRL_PP_SPLIT_CHAPTERS;
        if (truthy(s->find("force_keyframes"))) pf |= MMRL_PP_FORCE_KEYFRAMES_AT_CUTS;
    }
    if (modify) {
        if (truthy(modify->find("force_keyframes"))) pf |= MMRL_PP_FORCE_KEYFRAMES_AT_CUTS;
        if (const Value *p = modify->find("remove_chapters_patterns"); p && p->is_array()) {
            for (const Value &x : p->items()) remove_chapters_.push_back(keep(str_of(&x)));
        }
        if (const Value *r = modify->find("remove_ranges"); r && r->is_array()) {
            for (const Value &range : r->items()) {
                if (!range.is_array() || range.items().size() != 2) continue;
                remove_chapters_.push_back(keep("*" + number_text(range.items()[0]) + "-" + number_text(range.items()[1])));
            }
        }
        if (const Value *t = modify->find("sponsorblock_chapter_title"); t && t->is_string()) {
            pp_.sponsorblock_chapter_title = keep(t->as_string());
        }
    }
    pp_.remove_chapters = remove_chapters_.empty() ? nullptr : remove_chapters_.data();
    pp_.remove_chapters_count = remove_chapters_.size();
    if (find_pp(params_, "XAttrMetadata")) pf |= MMRL_PP_XATTRS;
    pp_.flags = pf;
    const std::string fixup = sparam("fixup");
    pp_.fixup = fixup == "never" || fixup == "ignore" ? MMRL_FIXUP_NEVER
                : fixup == "warn"                     ? MMRL_FIXUP_WARN
                : fixup == "force"                    ? MMRL_FIXUP_FORCE
                                                      : MMRL_FIXUP_DETECT_OR_WARN;
    if (const Value *m = param("hls_use_mpegts"); m && !m->is_null()) pp_.hls_use_mpegts = truthy(m) ? 1 : 0;
    pp_.postprocessor_args = download_.postprocessor_args;
    pp_.postprocessor_args_count = download_.postprocessor_args_count;
    pp_.log = &Runner::log_cb;
    pp_.log_user_data = this;
}

void Runner::load_archive() {
    const Value *fn = param("download_archive");
    if (!fn || !fn->is_string()) return;
    write_debug("Loading archive file " + python_repr(*fn));
    std::ifstream in(path_from_utf8(fn->as_string()), std::ios::binary);
    std::string line;
    while (std::getline(in, line)) archive_.insert(trim(line));
}

/* ---- The download archive ---- */

std::optional<std::string> Runner::archive_id(const Value &info) const {
    const Value *id = info.find("id");
    if (!truthy(id)) return std::nullopt;
    std::string extractor = str_of(info.find("extractor_key"));
    if (extractor.empty()) extractor = str_of(info.find("ie_key"));
    if (extractor.empty()) extractor = str_of(info.find("extractor"));
    if (extractor.empty()) return std::nullopt;
    std::transform(extractor.begin(), extractor.end(), extractor.begin(), [](unsigned char c) { return std::tolower(c); });
    return extractor + " " + python_str(*id);
}

bool Runner::in_archive(const Value &info) const {
    if (!param("download_archive") || !param("download_archive")->is_string()) return false;
    if (std::optional<std::string> id = archive_id(info); id && archive_.count(*id)) return true;
    if (const Value *old = info.find("_old_archive_ids"); old && old->is_array()) {
        for (const Value &o : old->items()) {
            if (o.is_string() && archive_.count(o.as_string())) return true;
        }
    }
    return false;
}

void Runner::record_archive(const Value &info) {
    const Value *fn = param("download_archive");
    if (!fn || !fn->is_string()) return;
    std::optional<std::string> id = archive_id(info);
    if (!id) return;
    write_debug("Adding to archive: " + *id);
    std::ofstream out(path_from_utf8(fn->as_string()), std::ios::binary | std::ios::app);
    out << *id << "\n";
    archive_.insert(*id);
}

/* ---- Templates and printing ---- */

void Runner::prepare_for_template(Value &info) {
    if (!info.is_object()) return;
    if (!info.find("epoch")) info.set("epoch", Value::integer(ctx_.io.now ? ctx_.io.now() : static_cast<long long>(std::time(nullptr))));
    long long start = 1;
    if (std::optional<double> s = num_of(param("autonumber_start"))) start = static_cast<long long>(*s);
    info.set("autonumber", Value::integer(start - 1 + num_downloads_));
    info.set("video_autonumber", Value::integer(num_videos_));
}

std::string Runner::prepare_filename(const Value &info, const std::string *outtmpl) {
    Value copy = info;
    prepare_for_template(copy);
    if (!outtmpl) {
        std::string name = prepare_output_filename(copy, "", naming_);
        /* final_ext: the name says what post-processing will make of it. */
        const std::string final_ext = sparam("final_ext");
        const std::string ext = str_of(copy.find("ext"));
        if (!final_ext.empty() && !ext.empty() && final_ext != ext && name.size() > final_ext.size() + 1 &&
            name.compare(name.size() - final_ext.size() - 1, std::string::npos, "." + final_ext) == 0) {
            name = name.substr(0, name.size() - final_ext.size()) + ext;
        }
        return name;
    }
    OutputNaming naming = naming_;
    naming.templates.clear();
    naming.templates["default"] = *outtmpl;
    return prepare_output_filename(copy, "", naming);
}

std::string Runner::evaluate(const std::string &tmpl, const Value &info) {
    TemplateOptions o = naming_.template_options;
    o.sanitize = false;
    return evaluate_template(tmpl, info, o);
}

namespace {

/* process_video_result lists no "formats" for a video that is its own one format, in a playlist's
   entries too. True when it changed something. */
bool drop_single_formats(Value &info) {
    if (!info.is_object()) return false;
    bool changed = false;
    if (const Value *single = info.find("__single_format"); single && single->is_bool() && single->as_bool()) {
        info.erase("formats");
        info.erase("__single_format");
        changed = true;
    }
    if (Value *entries = info.find("entries"); entries && entries->is_array()) {
        for (Value &entry : entries->items()) changed = drop_single_formats(entry) || changed;
    }
    return changed;
}

bool has_single_formats(const Value &info) {
    if (!info.is_object()) return false;
    if (info.find("__single_format")) return true;
    if (const Value *entries = info.find("entries"); entries && entries->is_array()) {
        for (const Value &entry : entries->items()) {
            if (has_single_formats(entry)) return true;
        }
    }
    return false;
}

} // namespace

Value Runner::sanitize(const Value &info) const {
    long long epoch = ctx_.io.now ? ctx_.io.now() : static_cast<long long>(std::time(nullptr));
    if (has_single_formats(info)) {
        Value copy = info;
        drop_single_formats(copy);
        return sanitize_info(std::move(copy), false, epoch, mmrl_version());
    }
    return sanitize_info(info, false, epoch, mmrl_version());
}

Value Runner::forceprint(const std::string &key, const Value &info) {
    Value copy = info;
    prepare_for_template(copy);
    if (!copy.find("filename")) {
        try {
            copy.set("filename", Value::string(prepare_filename(info)));
        } catch (const Error &) {
        }
    }
    if (const Value *requested = info.find("requested_formats"); requested && requested->is_array()) {
        std::string urls;
        for (const Value &f : requested->items()) {
            if (!urls.empty()) urls += '\n';
            urls += str_of(f.find("url")) + str_of(f.find("play_path"));
        }
        copy.set("urls", Value::string(urls));
    } else if (truthy(info.find("url"))) {
        copy.set("urls", Value::string(str_of(info.find("url")) + str_of(info.find("play_path"))));
    }
    const Value *fp = param("forceprint");
    const Value *ptf_all = param("print_to_file");
    auto has = [&key](const Value *p) {
        const Value *list = p ? p->find(key) : nullptr;
        return list && list->is_array() && !list->items().empty();
    };
    if (has(fp) || has(ptf_all)) {
        /* The tables -F, --list-thumbnails and --list-subs show, as fields for --print. */
        auto table = [](const std::optional<std::string> &t) { return t ? Value::string(*t) : Value(); };
        const ListStyle style = list_style();
        copy.set("formats_table", table(render_formats_table(info, style)));
        copy.set("thumbnails_table", table(render_thumbnails_table(info, style)));
        copy.set("subtitles_table", table(render_subtitles_table(info.find("subtitles"), style)));
        copy.set("automatic_captions_table", table(render_subtitles_table(info.find("automatic_captions"), style)));
    }
    if (const Value *list = fp ? fp->find(key) : nullptr; list && list->is_array()) {
        for (const Value &t : list->items()) {
            try {
                to_stdout(evaluate(format_tmpl(str_of(&t)), copy));
            } catch (const Error &e) {
                report_error(std::string("Error in output template: ") + e.what());
            }
        }
    }
    const Value *ptf = param("print_to_file");
    if (const Value *list = ptf ? ptf->find(key) : nullptr; list && list->is_array()) {
        for (const Value &pair : list->items()) {
            if (!pair.is_array() || pair.items().size() != 2) continue;
            const std::string file_tmpl = str_of(&pair.items()[1]);
            const std::string tmpl = format_tmpl(str_of(&pair.items()[0]));
            try {
                const std::string filename = prepare_filename(info, &file_tmpl);
                to_screen("[info] Writing " + python_repr(Value::string(tmpl)) + " to: " + filename);
                std::error_code ec;
                std::filesystem::path p = path_from_utf8(filename);
                if (p.has_parent_path()) std::filesystem::create_directories(p.parent_path(), ec);
                if (ec) {
                    report_error("Unable to create directory: " + ec.message());
                    continue;
                }
                std::ofstream out(p, std::ios::binary | std::ios::app);
                /* yt-dlp opens this file with newline='', so lines end in \n everywhere. */
                out << evaluate(tmpl, copy) << "\n";
            } catch (const Error &e) {
                report_error(std::string("Error in output template: ") + e.what());
            }
        }
    }
    return copy;
}

void Runner::forced_printings(Value &info, const std::string &filename, bool incomplete) {
    if (!filename.empty()) info.set("filename", Value::string(filename));
    Value copy = forceprint("video", info);
    auto print_field = [&](const std::string &field, const std::string &actual, bool optional) {
        if (!flag(("force" + field).c_str())) return;
        const Value *v = copy.find(actual);
        if (present(copy.find(field)) || (!optional && !incomplete)) to_stdout(v ? python_str(*v) : "NA");
    };
    print_field("title", "title", false);
    print_field("id", "id", false);
    print_field("url", "urls", false);
    print_field("thumbnail", "thumbnail", true);
    print_field("description", "description", true);
    print_field("filename", "filename", false);
    if (flag("forceduration")) {
        if (std::optional<double> d = num_of(copy.find("duration"))) to_stdout(format_seconds_short(*d));
    }
    print_field("format", "format", false);
    if (flag("forcejson")) {
        to_stdout(python_json(sanitize(info)));
    }
}

void Runner::run_metadata(const std::string &when, Value &info, bool log) {
    if (actions_.empty()) return;
    MetadataLogger logger;
    if (log) {
        logger = [this](MetadataLog level, const std::string &msg) {
            library_log(level == MetadataLog::Info ? MMRL_LOG_INFO : level == MetadataLog::Warning ? MMRL_LOG_WARNING : MMRL_LOG_DEBUG, msg);
        };
    }
    try {
        run_metadata_actions(actions_, when, info, logger, naming_.template_options.na_placeholder);
    } catch (const Error &e) {
        if (log) report_error(std::string("Preprocessing: ") + e.what(), false);
    }
}

/* ---- Filters ---- */

std::optional<std::string> Runner::run_match_filter(const Value &info, const Incomplete &incomplete) {
    const Value *mf = param("match_filter");
    if (!mf || !mf->is_object()) return std::nullopt;
    auto list_of = [](const Value *v) {
        std::vector<std::string> out;
        if (v && v->is_array()) {
            for (const Value &x : v->items()) {
                if (!x.is_string()) continue;
                if (std::find(out.begin(), out.end(), x.as_string()) == out.end()) out.push_back(x.as_string());
            }
        } else if (v && v->is_string()) {
            out.push_back(v->as_string());
        }
        return out;
    };
    const std::string video_title = [&] {
        for (const char *k : {"title", "id"}) {
            if (truthy(info.find(k))) return python_str(*info.find(k));
        }
        return std::string("entry");
    }();
    auto fails = [&](const std::vector<std::string> &filters) -> std::optional<std::string> {
        if (filters.empty()) return std::nullopt;
        for (const std::string &f : filters) {
            if (match_str(f, info, incomplete.keys)) return std::nullopt;
        }
        std::string joined;
        for (const std::string &f : filters) {
            if (!joined.empty()) joined += ") | (";
            joined += trim(f);
        }
        return video_title + " does not pass filter (" + joined + "), skipping ..";
    };
    std::vector<std::string> breaking = list_of(mf->find("breaking"));
    std::vector<std::string> filters = list_of(mf->find("filters"));
    bool interactive = false;
    if (auto it = std::find(filters.begin(), filters.end(), "-"); it != filters.end()) {
        interactive = true;
        filters.erase(it);
    }
    if (std::optional<std::string> msg = fails(breaking)) throw Cancelled{Cancelled::Kind::Rejected, *msg};
    std::optional<std::string> msg = fails(filters);
    if (msg) return msg;
    if (interactive && !incomplete.any) {
        while (true) {
            std::string filename;
            try {
                filename = prepare_filename(info);
            } catch (const Error &) {
            }
            to_screen(screen_style_("Download \"" + screen_style_(filename, styles::filename) + "\"? (Y/n): ", styles::emphasis), true);
            std::optional<std::string> reply = ctx_.io.read_line ? ctx_.io.read_line() : std::nullopt;
            if (!reply) throw DownloadError{"EOF when reading a line"};
            std::string r = trim(*reply);
            std::transform(r.begin(), r.end(), r.begin(), [](unsigned char c) { return std::tolower(c); });
            if (r == "y" || r.empty()) return std::nullopt;
            if (r == "n") return "Skipping " + video_title;
        }
    }
    return std::nullopt;
}

std::optional<std::string> Runner::check_filter(const Value &info, const Incomplete &incomplete) {
    const std::string type = str_of(info.find("_type"), "video");
    if (type == "playlist" || type == "multi_video") return std::nullopt;
    /* MMRL cannot tell whether a URL entry is a single video, as yt-dlp's is_single_video can't for most sites. */
    if (type == "url" || type == "url_transparent") return std::nullopt;

    std::string video_title = "entry";
    if (const Value *t = info.find("title")) video_title = python_str(*t);
    else if (const Value *id = info.find("id")) video_title = python_str(*id);

    if (const Value *title = info.find("title"); title && title->is_string()) {
        if (const Value *m = param("matchtitle"); truthy(m)) {
            if (!PyRegex("(?i)" + m->as_string()).search(title->as_string())) {
                return "\"" + title->as_string() + "\" title did not match pattern \"" + m->as_string() + "\"";
            }
        }
        if (const Value *r = param("rejecttitle"); truthy(r)) {
            if (PyRegex("(?i)" + r->as_string()).search(title->as_string())) {
                return "\"" + title->as_string() + "\" title matched reject pattern \"" + r->as_string() + "\"";
            }
        }
    }
    if (const Value *date = info.find("upload_date"); present(date) && date->is_string() && date->as_string().size() == 8) {
        const std::string &d = date->as_string();
        const std::string iso = d.substr(0, 4) + "-" + d.substr(4, 2) + "-" + d.substr(6, 2);
        const Value *range = param("daterange");
        if (range && range->is_array() && range->items().size() == 2) {
            const std::string start = str_of(&range->items()[0]), end = str_of(&range->items()[1]);
            if (iso < start || iso > end) return iso + " upload date is not in range " + start + " to " + end;
        }
    }
    if (std::optional<double> views = num_of(info.find("view_count")); views && !info.find("view_count")->is_bool()) {
        auto d = [](double x) { return std::to_string(static_cast<long long>(x)); };
        if (std::optional<double> mn = num_of(param("min_views")); mn && *views < *mn) {
            return "Skipping " + video_title + ", because it has not reached minimum view count (" + d(*views) + "/" + d(*mn) + ")";
        }
        if (std::optional<double> mx = num_of(param("max_views")); mx && *views > *mx) {
            return "Skipping " + video_title + ", because it has exceeded the maximum view count (" + d(*views) + "/" + d(*mx) + ")";
        }
    }
    if (std::optional<double> limit = num_of(param("age_limit"))) {
        if (std::optional<double> content = num_of(info.find("age_limit")); content && *limit < *content) {
            return "Skipping \"" + video_title + "\" because it is age restricted";
        }
    }
    try {
        return run_match_filter(info, incomplete);
    } catch (const MatchTypeError &e) {
        /* yt-dlp retries without incomplete=, which fails the same way. */
        if (incomplete.any) return std::nullopt;
        report_error(e.what());
        return std::string("Skipping ") + video_title;
    } catch (const Cancelled &) {
        throw;
    } catch (const Error &e) {
        report_error(e.what());
        return std::string("Skipping ") + video_title;
    }
}

std::optional<std::string> Runner::match_entry(const Value &info, const Incomplete &incomplete, bool silent) {
    std::optional<std::string> reason;
    Cancelled::Kind kind;
    bool breaking = false;
    if (in_archive(info)) {
        std::string r;
        if (truthy(info.find("id"))) r += screen_style_(python_str(*info.find("id")), styles::id) + ": ";
        if (truthy(info.find("title"))) r += screen_style_(python_str(*info.find("title")), styles::emphasis) + " ";
        reason = r + "has already been recorded in the archive";
        kind = Cancelled::Kind::Existing;
        breaking = flag("break_on_existing");
    } else {
        try {
            reason = check_filter(info, incomplete);
            kind = Cancelled::Kind::Rejected;
            breaking = flag("break_on_reject");
        } catch (const Cancelled &c) {
            reason = c.message;
            kind = c.kind;
            breaking = truthy(param("match_filter"));
        }
    }
    if (reason) {
        if (!silent) to_screen("[download] " + *reason);
        if (breaking) throw kind == Cancelled::Kind::Existing ? Cancelled::existing() : Cancelled::rejected();
    }
    return reason;
}

/* ---- Progress ---- */

void Runner::progress_line(const std::string &text) {
    if (flag("noprogress")) return;
    if (flag("progress_with_newline")) {
        write_out(text + "\n");
        return;
    }
    if (progress_fullcap_) {
        write_out("\r\x1b[K" + text);
        progress_printed_ = true;
        return;
    }
    std::string padded = text;
    if (progress_lastlength_ > text.size()) padded += std::string(progress_lastlength_ - text.size(), ' ');
    progress_lastlength_ = text.size();
    write_out("\r" + padded);
    progress_printed_ = true;
}

void Runner::progress_end() {
    if (!progress_open_) return;
    progress_open_ = false;
    if (flag("noprogress") || flag("progress_with_newline")) return;
    if (!flag("quiet")) {
        write_out("\n");
    } else if (progress_fullcap_) {
        write_out("\r\x1b[K");
    } else {
        write_out("\r" + std::string(progress_lastlength_, ' ') + "\r");
    }
    progress_lastlength_ = 0;
}

std::string Runner::progress_text(const mmrl_progress &p, const std::string &default_template, const char *key,
                                  const std::string &prefix) {
    const Value *templates = param("progress_template");
    const Value *custom = templates && templates->is_object() ? templates->find(key) : nullptr;
    if (!custom || !custom->is_string() || custom->as_string().empty()) return prefix + default_template;
    Value progress = Value::object();
    progress.set("status", Value::string(p.status == MMRL_PROGRESS_DOWNLOADING ? "downloading" : "finished"));
    progress.set("filename", Value::string(p.filename ? p.filename : ""));
    progress.set("downloaded_bytes", Value::integer(static_cast<std::int64_t>(p.downloaded_bytes)));
    if (p.total_bytes) progress.set("total_bytes", Value::integer(static_cast<std::int64_t>(p.total_bytes)));
    if (p.total_bytes_estimate) progress.set("total_bytes_estimate", Value::integer(static_cast<std::int64_t>(p.total_bytes_estimate)));
    progress.set("elapsed", Value::number(p.elapsed));
    progress.set("speed", p.speed >= 0 ? Value::number(p.speed) : Value());
    progress.set("eta", p.eta >= 0 ? Value::number(p.eta) : Value());
    if (p.fragment_index || p.fragment_count) {
        progress.set("fragment_index", Value::integer(static_cast<std::int64_t>(p.fragment_index)));
        if (p.fragment_count) progress.set("fragment_count", Value::integer(static_cast<std::int64_t>(p.fragment_count)));
    }
    progress.set("_default_template", Value::string(default_template));
    Value root = Value::object();
    root.set("info", progress_info_ ? *progress_info_ : Value::object());
    root.set("progress", std::move(progress));
    try {
        return evaluate(custom->as_string(), root);
    } catch (const Error &) {
        return prefix + default_template;
    }
}

void Runner::on_progress(const mmrl_progress &p) {
    const std::string file = p.filename ? p.filename : "";
    const bool same = progress_open_ && file == progress_file_ && p.stream_index == progress_stream_;
    auto open = [&] {
        progress_end();
        progress_open_ = true;
        progress_file_ = file;
        progress_stream_ = p.stream_index;
        progress_lastlength_ = 0;
        progress_next_ = std::chrono::steady_clock::now();
    };
    auto finished_line = [&](bool with_time) {
        if (flag("noprogress")) to_screen("[download] Download completed");
        std::optional<double> total;
        if (p.total_bytes || p.status == MMRL_PROGRESS_ALREADY_DOWNLOADED) total = static_cast<double>(p.total_bytes);
        std::string t = "100%";
        if (total) t += " of " + right(format_bytes(total), 10);
        if (with_time) {
            t += " in " + progress_style(format_seconds(p.elapsed), "bold white");
            if (total && p.elapsed > 0) t += " at " + progress_style(trim(format_speed(*total / p.elapsed)), "green");
        }
        progress_line(progress_text(p, t));
        console_title(progress_text(p, t, "download-title", "mmrl "), 3, 100.0);
        progress_end();
    };
    if (p.status == MMRL_PROGRESS_ALREADY_DOWNLOADED) {
        progress_end();
        to_screen("[download] " + file + " has already been downloaded");
        open();
        finished_line(false);
        return;
    }
    if (!same) {
        open();
        to_screen("[download] Destination: " + file);
    }
    if (p.status == MMRL_PROGRESS_STARTED) return;
    if (p.status == MMRL_PROGRESS_DOWNLOADING && p.external) return; /* yt-dlp shows nothing while ffmpeg runs. */
    if (p.status == MMRL_PROGRESS_FINISHED) {
        finished_line(true);
        return;
    }
    if (std::optional<double> delta = num_of(param("progress_delta")); delta && *delta > 0) {
        auto now = std::chrono::steady_clock::now();
        if (now < progress_next_) return;
        progress_next_ += std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(*delta));
    }
    std::optional<double> percent;
    if (p.total_bytes) percent = 100.0 * static_cast<double>(p.downloaded_bytes) / static_cast<double>(p.total_bytes);
    else if (p.total_bytes_estimate) percent = 100.0 * static_cast<double>(p.downloaded_bytes) / static_cast<double>(p.total_bytes_estimate);
    else if (p.downloaded_bytes == 0) percent = 0;
    const std::optional<double> speed = p.speed >= 0 ? std::optional<double>(p.speed) : std::nullopt;
    const std::optional<double> eta = p.eta >= 0 ? std::optional<double>(p.eta) : std::nullopt;
    const std::string percent_str = progress_style(format_percent(percent), "light blue");
    const std::string speed_str = progress_style(format_speed(speed), "green");
    const std::string eta_str = progress_style(trim(format_eta(eta)), "yellow");
    std::string t;
    if (p.total_bytes) {
        t = percent_str + " of " + right(format_bytes(static_cast<double>(p.total_bytes)), 10) + " at " + speed_str + " ETA " + eta_str;
    } else if (p.total_bytes_estimate) {
        t = percent_str + " of ~" + right(format_bytes(static_cast<double>(p.total_bytes_estimate)), 10) + " at " + speed_str +
            " ETA " + eta_str;
    } else {
        t = progress_style(right(format_bytes(static_cast<double>(p.downloaded_bytes)), 10), "light blue") + " at " + speed_str +
            " (" + progress_style(format_seconds(p.elapsed), "bold white") + ")";
    }
    if (p.fragment_index && p.fragment_count) {
        t += " (frag " + std::to_string(p.fragment_index) + "/" + std::to_string(p.fragment_count) + ")";
    } else if (p.fragment_index) {
        t += " (frag " + std::to_string(p.fragment_index) + ")";
    }
    progress_line(progress_text(p, t));
    /* yt-dlp's _ProgressState: VISIBLE with a percentage, INDETERMINATE without one. */
    console_title(progress_text(p, t, "download-title", "mmrl "), percent ? 1 : 3, percent);
}

void Runner::console_title(const std::optional<std::string> &message, int progress_state, std::optional<double> percent) {
    if (!flag("consoletitle")) return;
    if (message) {
        const std::string title = remove_terminal_sequences(*message);
        if (console_) console_("\x1b]0;" + title + "\x07");
        else if (ctx_.io.set_console_title) ctx_.io.set_console_title(title);
    }
    if (progress_state >= 0 && console_) {
        const long long pc = percent ? static_cast<long long>(*percent) : 0;
        console_("\x1b]9;4;" + std::to_string(progress_state) + ";" + std::to_string(pc) + "\x07");
    }
}

/* ---- The steps ---- */

/*
 * yt-dlp's ReExtractInfo: the download asked for the media to be discovered
 * again (--throttled-rate). Not a std::exception, so that nothing on the way
 * reports it as an error.
 */
struct ReExtract {
    std::string msg;
    bool expected;
};

/* _handle_extraction_exceptions: on ReExtract, say so and run the step again. */
template <class F>
auto Runner::reextracting(F &&step) -> decltype(step()) {
    for (;;) {
        try {
            return step();
        } catch (const ReExtract &e) {
            if (e.expected) {
                to_screen(e.msg + "; Re-extracting data");
            } else {
                to_stderr("\r");
                report_warning(e.msg + "; Re-extracting data");
            }
        }
    }
}

/* entry: the playlist entry url came from, whose url_transparent fields go over the page's. */
/* yt-dlp's truncate_string(s, left, right): a text over left + right characters keeps its first left - 3, then
   "..." and its last right. Characters are counted as Python counts them, one to a code point. */
static std::string truncate_string(const std::string &s, std::size_t left, std::size_t right) {
    std::vector<std::size_t> starts; /* Where each code point starts. */
    for (std::size_t i = 0; i < s.size(); ++i) {
        if ((static_cast<unsigned char>(s[i]) & 0xC0) != 0x80) starts.push_back(i);
    }
    if (starts.size() <= left + right) return s;
    std::string out = s.substr(0, starts[left - 3]) + "...";
    if (right) out += s.substr(starts[starts.size() - right]);
    return out;
}

std::optional<Value> Runner::extract_info(const std::string &url, const Value &extra, const mmrl_result *entry) {
    return reextracting([&] { return extract_info_once(url, extra, entry); });
}

std::optional<Value> Runner::extract_info_once(const std::string &url, const Value &extra, const mmrl_result *entry) {
    const std::string adapter = adapter_for(url);
    /* InfoExtractor.extract: initialize (signing in) comes before "Extracting URL". */
    if (mmrl_initialize(instance_, url.c_str()) != MMRL_OK) {
        std::string msg = mmrl_last_error(instance_);
        if (!instance_->last_error_bare && (msg.empty() || msg[0] != '[')) msg = "[" + adapter + "] " + msg;
        report_error(msg);
        return std::nullopt;
    }
    to_screen("[" + adapter + "] Extracting URL: " + (flag("verbose") ? url : truncate_string(url, 100, 20)));
    mmrl_result *raw = nullptr;
    const mmrl_status discovered = entry ? mmrl_discover_entry(instance_, entry, &raw) : mmrl_discover(instance_, url.c_str(), &raw);
    if (discovered == MMRL_ERR_COOKIES) throw CookieLoadFailed{};
    if (discovered == MMRL_ERR_NOTHING) {
        /* __extract_info: an extractor that returns None is a warning, and the run goes on with no error. */
        report_warning(mmrl_last_error(instance_));
        return std::nullopt;
    }
    if (discovered != MMRL_OK || !raw) {
        std::string msg = mmrl_last_error(instance_);
        /* yt-dlp's UnsupportedError, raised by an extractor, names no extractor. */
        const bool unsupported = discovered == MMRL_ERR_UNSUPPORTED && msg.rfind("Unsupported URL: ", 0) == 0;
        if (!unsupported && !instance_->last_error_bare && (msg.empty() || msg[0] != '[')) msg = "[" + adapter + "] " + msg;
        report_error(msg);
        return std::nullopt;
    }
    ResultPtr result(raw);
    /* process_video_result's _calc_headers asks the cookiejar for each format's cookies. */
    if (mmrl_load_cookies(instance_, nullptr, nullptr, nullptr) == MMRL_ERR_COOKIES) throw CookieLoadFailed{};
    wait_for_video(*result);
    return process_result(*result, extra);
}

double Runner::clock_now() const {
    if (ctx_.io.clock) return ctx_.io.clock();
    if (ctx_.io.now) return static_cast<double>(ctx_.io.now());
    return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
}

/*
 * yt-dlp's _wait_for_video: --wait-for-video waits for a video that has no
 * formats yet, such as a live stream that hasn't started, then has it
 * discovered again.
 */
void Runner::wait_for_video(const mmrl_result &result) {
    const Value *range = param("wait_for_video");
    if (!range || !range->is_array() || range->items().size() != 2) return;
    if (mmrl_result_get_kind(&result) != MMRL_RESULT_VIDEO || mmrl_result_media_count(&result) > 0) return;
    const Value info = result_info_json(result);
    const std::optional<double> min_wait = num_of(&range->items()[0]), max_wait = num_of(&range->items()[1]);
    auto format_dur = [](double seconds) {
        const long long secs = static_cast<long long>(std::floor(seconds * 1000)) / 1000;
        char buf[64];
        std::snprintf(buf, sizeof buf, "%02lld:%02lld:%02lld", secs / 3600, secs / 60 % 60, secs % 60);
        return std::string(buf);
    };
    std::string last_msg;
    auto progress = [&](const std::string &msg) {
        std::string full = msg + "\n";
        if (!flag("noprogress")) {
            full = msg + std::string(last_msg.size() > msg.size() ? last_msg.size() - msg.size() : 0, ' ') + "\r";
        } else if (!last_msg.empty()) {
            return;
        }
        to_screen(full, true);
        last_msg = msg;
    };

    std::optional<double> diff;
    if (std::optional<double> release = num_of(info.find("release_timestamp"))) diff = *release - clock_now();
    const bool have_min = min_wait && *min_wait != 0, have_max = max_wait && *max_wait != 0;
    if (!diff && str_of(info.find("live_status")) == "is_upcoming") {
        double pick = have_max && have_min ? *min_wait + (ctx_.io.random ? ctx_.io.random() : 0) * (*max_wait - *min_wait)
                                           : (have_max ? *max_wait : min_wait.value_or(0));
        diff = std::nearbyint(pick); /* Python's round(), halves to even. */
        report_warning("Release time of video is not known");
    } else if (diff.value_or(0) <= 0) {
        report_warning("Video should already be available according to extracted info");
    }
    double wait = std::max(diff.value_or(0), min_wait.value_or(0));
    if (have_max) wait = std::min(wait, *max_wait);
    to_screen("[wait] Waiting for " + format_dur(wait) + " - Press Ctrl+C to try now");

    const double wait_till = clock_now() + wait;
    for (;;) {
        const double left = wait_till - clock_now();
        if (left <= 0) {
            progress("");
            throw ReExtract{"[wait] Wait period ended", true};
        }
        progress("[wait] Remaining time until next attempt: " + screen_style_(format_dur(left), styles::emphasis));
        bool interrupted = false;
        if (ctx_.io.wait) {
            interrupted = ctx_.io.wait(1);
        } else if (ctx_.io.sleep) {
            ctx_.io.sleep(1);
        }
        if (interrupted) {
            progress("");
            throw ReExtract{"[wait] Interrupted by user", true};
        }
    }
}

std::optional<Value> Runner::process_result(const mmrl_result &result, const Value &extra) {
    switch (mmrl_result_get_kind(&result)) {
        case MMRL_RESULT_PLAYLIST: return process_playlist(result, extra);
        case MMRL_RESULT_URL: return process_entry(result, extra);
        case MMRL_RESULT_VIDEO:
        default: return process_video(result, extra);
    }
}

std::optional<Value> Runner::process_entry(const mmrl_result &entry, const Value &extra) {
    if (mmrl_result_get_kind(&entry) != MMRL_RESULT_URL) {
        inline_entry_ = true;
        std::optional<Value> out = process_result(entry, extra);
        inline_entry_ = false;
        return out;
    }
    const char *url = mmrl_result_url(&entry);
    if (!url) return std::nullopt;
    const Value *flat = param("extract_flat");
    const bool is_flat = (flat && flat->is_bool() && flat->as_bool()) ||
                         (flat && flat->is_string() && flat->as_string() == "in_playlist" && extra.find("playlist"));
    if (is_flat) {
        /* yt-dlp's add_default_extra_info, ahead of the playlist's own fields: the entry's own page, and the
           adapter its ie_key names. */
        Value info = result_info_json(entry);
        Value defaults = Value::object();
        defaults.set("webpage_url", Value::string(url));
        defaults.set("original_url", Value::string(url));
        add_extra_info(info, defaults);
        if (const std::string wp = str_of(info.find("webpage_url")); !wp.empty()) {
            Value parts = Value::object();
            parts.set("webpage_url_basename", Value::string(url_basename(wp)));
            parts.set("webpage_url_domain", get_domain(wp));
            add_extra_info(info, parts);
        }
        if (const std::string key = str_of(info.find("ie_key")); !key.empty() && mmrl_result_adapter(&entry)) {
            Value ie = Value::object();
            ie.set("extractor", Value::string(mmrl_result_adapter(&entry)));
            ie.set("extractor_key", Value::string(key));
            add_extra_info(info, ie);
            /* yt-dlp's process_ie_result: the id the named extractor reads from the URL. */
            if (!truthy(info.find("id")))
                if (const char *temp = mmrl_result_temp_id(&entry)) info.set("id", Value::string(temp));
        }
        add_extra_info(info, extra);
        run_metadata("pre_process", info, true);
        fill_common_fields(info);
        if (!truthy(info.find("release_year"))) {
            const Value *date = info.find("release_date");
            if (date && date->is_string() && date->as_string().size() >= 4 &&
                std::all_of(date->as_string().begin(), date->as_string().begin() + 4, [](char c) { return c >= '0' && c <= '9'; }))
                info.set("release_year", Value::integer(std::stoll(date->as_string().substr(0, 4))));
            else
                info.set("release_year", Value());
        }
        forced_printings(info, "", true);
        if (flag("force_write_download_archive")) record_archive(info);
        return result_info_json(entry);
    }
    return extract_info(url, extra, &entry);
}

Value playlist_infodict(const Value &info, bool strict, const Value &more = Value::object()) {
    auto get = [&](const char *k) { return info.find(k) ? *info.find(k) : Value(); };
    Value out = Value::object();
    out.set("playlist_count", get("playlist_count"));
    Value title = get("title");
    out.set("playlist", truthy(&title) ? title : get("id"));
    out.set("playlist_id", get("id"));
    out.set("playlist_title", title);
    out.set("playlist_uploader", get("uploader"));
    out.set("playlist_uploader_id", get("uploader_id"));
    out.set("playlist_channel", get("channel"));
    out.set("playlist_channel_id", get("channel_id"));
    out.set("playlist_webpage_url", get("webpage_url"));
    for (const auto &[k, v] : more.members()) out.set(k, v);
    if (strict) return out;
    if (const std::string wp = str_of(info.find("webpage_url")); !wp.empty()) {
        out.set("webpage_url", Value::string(wp));
        out.set("webpage_url_basename", Value::string(url_basename(wp)));
        out.set("webpage_url_domain", get_domain(wp));
    }
    out.set("playlist_index", Value::integer(0));
    long long last = 0;
    if (const Value *req = info.find("requested_entries"); req && req->is_array()) {
        for (const Value &r : req->items()) last = std::max<long long>(last, r.as_int());
    }
    out.set("__last_playlist_index", Value::integer(last));
    out.set("extractor", get("extractor"));
    out.set("extractor_key", get("extractor_key"));
    return out;
}

std::optional<Value> Runner::process_playlist(const mmrl_result &result, const Value &extra) {
    (void)extra;
    Value ie = result_info_json(result);
    if (!ie.find("_type")) ie.set("_type", Value::string("playlist"));
    const std::string webpage_url = str_of(ie.find("webpage_url"));
    if (!webpage_url.empty() && playlist_urls_.count(webpage_url)) {
        const Value *t = truthy(ie.find("title")) ? ie.find("title") : ie.find("id");
        to_screen("[download] Skipping already downloaded playlist: " + (t ? python_str(*t) : std::string("None")));
        return std::nullopt;
    }
    struct Level {
        Runner &r;
        explicit Level(Runner &runner, const std::string &url) : r(runner) {
            ++r.playlist_level_;
            r.playlist_urls_.insert(url);
        }
        ~Level() {
            if (--r.playlist_level_ == 0) r.playlist_urls_.clear();
        }
    } level(*this, webpage_url);

    const Value common = playlist_infodict(ie, true);
    const std::string title = truthy(common.find("playlist")) ? python_str(*common.find("playlist")) : "<Untitled>";
    if (match_entry(common, Incomplete::all())) return std::nullopt;
    to_screen("[download] Downloading " + str_of(ie.find("_type"), "playlist") + ": " + title);

    PlaylistPages pages(instance_, result, [this](const std::string &msg) { report_error(msg); });

    /* PlaylistEntries.get_requested_items */
    std::string spec = sparam("playlist_items");
    long long pstart = 1;
    if (std::optional<double> s = num_of(param("playliststart"))) pstart = static_cast<long long>(*s);
    std::optional<long long> pend;
    if (std::optional<double> e = num_of(param("playlistend")); e && *e != -1) pend = static_cast<long long>(*e);
    if (spec.empty()) {
        spec = std::to_string(pstart) + ":" + (pend ? std::to_string(*pend) : std::string());
    } else if (pstart != 1 || pend) {
        report_warning("Ignoring playliststart and playlistend because playlistitems was given", true);
    }
    std::vector<PlaylistItem> items;
    try {
        items = parse_playlist_items(spec);
    } catch (const std::exception &e) {
        report_error(e.what());
        return std::nullopt;
    }
    std::vector<std::pair<long long, const mmrl_result *>> entries;
    std::set<long long> seen;
    bool stop = false;
    for (const PlaylistItem &item : items) {
        if (stop) break;
        long long step = 1, start = 0;
        double end = 0;
        std::optional<long long> istart = item.is_slice ? item.start : std::optional<long long>(item.index);
        std::optional<double> iend = item.is_slice ? item.end : std::optional<double>(static_cast<double>(item.index));
        if (item.is_slice && item.step) step = *item.step;
        auto len = [&] { return static_cast<long long>(pages.size()); };
        if (!istart) start = step > 0 ? 0 : len() - 1;
        else start = *istart >= 0 ? *istart - 1 : len() + *istart;
        if (!iend) end = step < 0 ? 0 : std::numeric_limits<double>::infinity();
        else end = *iend >= 0 ? *iend - 1 : static_cast<double>(len()) + *iend;
        end += step > 0 ? 1 : -1;
        for (long long i = start; step > 0 ? static_cast<double>(i) < end : static_cast<double>(i) > end; i += step) {
            if (i < 0) {
                if (step < 0) break;
                continue;
            }
            std::optional<const mmrl_result *> got = pages.get(static_cast<std::size_t>(i));
            if (!got) {
                if (step > 0) break;
                continue;
            }
            const mmrl_result *e = *got;
            if (!seen.insert(i + 1).second) continue;
            entries.emplace_back(i + 1, e);
            if (!e) continue; /* An empty entry keeps its place, and nothing is matched against it. */
            try {
                if (!flag("lazy_playlist")) match_entry(result_info_json(*e), Incomplete::all(), true);
            } catch (const Cancelled &c) {
                if (c.kind != Cancelled::Kind::MaxDownloads) {
                    stop = true;
                    break;
                }
                throw;
            }
        }
    }
    const long long n_entries = static_cast<long long>(entries.size());
    /* --lazy-playlist: yt-dlp doesn't count the entries first, so it says N/A. */
    const bool lazy = flag("lazy_playlist");
    const std::string n_entries_text = lazy ? "N/A" : std::to_string(n_entries);
    Value requested = Value::array();
    for (const auto &e : entries) requested.push(Value::integer(e.first));
    ie.set("requested_entries", lazy ? Value() : requested);
    if (!truthy(ie.find("playlist_count")) && pages.exhausted()) {
        ie.set("playlist_count", Value::integer(static_cast<std::int64_t>(pages.size())));
    }
    Value more = Value::object();
    more.set("n_entries", lazy ? Value() : Value::integer(n_entries));
    const Value pl_extra = playlist_infodict(ie, false, more);

    const Value *playlist_files = param("allow_playlist_files");
    const bool write_playlist_files = !playlist_files || truthy(playlist_files);
    if (write_playlist_files && flag("list_thumbnails")) {
        const Value *pid = ie.find("id");
        list_table(pid ? python_str(*pid) : "None", "thumbnails", render_thumbnails_table(ie, list_style()));
    }
    /* The playlist's info JSON, description and thumbnails, before the entries. */
    bool infojson_written = false;
    std::string ie_copy_json;
    if (write_playlist_files && !flag("simulate")) {
        Value written = ie;
        Value raw_entries = Value::array();
        for (const auto &e : entries) raw_entries.push(e.second ? result_info_json(*e.second) : Value());
        written.set("entries", lazy ? Value() : raw_entries);
        std::string json;
        write_json(written, json);
        Value fields = chain(ie, pl_extra);
        prepare_for_template(fields);
        write_json(fields, ie_copy_json);
        int wrote = 0;
        if (mmrl_write_playlist_files(instance_, json.c_str(), ie_copy_json.c_str(), &download_, 0, &wrote) != MMRL_OK) {
            report_error(mmrl_last_error(instance_));
            return std::nullopt;
        }
        infojson_written = wrote != 0;
    }

    if (lazy) {
        if (flag("playlistreverse") || flag("playlistrandom"))
            report_warning("playlistreverse and playlistrandom are not supported with lazy_playlist", true);
    } else if (flag("playlistreverse")) {
        std::reverse(entries.begin(), entries.end());
    } else if (flag("playlistrandom")) {
        for (std::size_t i = entries.size(); i > 1; --i) {
            double r = ctx_.io.random ? ctx_.io.random() : 0;
            std::size_t j = static_cast<std::size_t>(r * static_cast<double>(i));
            std::swap(entries[i - 1], entries[std::min(j, i - 1)]);
        }
    }
    std::string count_note;
    if (present(ie.find("playlist_count"))) count_note = " of " + python_str(*ie.find("playlist_count"));
    to_screen("[" + str_of(ie.find("extractor"), mmrl_result_adapter(&result) ? mmrl_result_adapter(&result) : "generic") +
              "] Playlist " + title + ": Downloading " + n_entries_text + " items" + count_note);

    long long failures = 0;
    double max_failures = std::numeric_limits<double>::infinity();
    if (std::optional<double> m = num_of(param("skip_playlist_after_errors")); m && *m > 0) max_failures = *m;
    Value processed = Value::array();
    Value processed_index = Value::array();
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const auto &[index, entry] = entries[i];
        if (!entry) {
            /* yt-dlp skips an empty entry, which stays in the playlist's entries as null. */
            processed.push(Value());
            processed_index.push(Value::integer(index));
            continue;
        }
        Value pos = Value::object();
        pos.set("n_entries", lazy ? Value() : Value::integer(n_entries));
        pos.set("playlist_index", Value::integer(index));
        pos.set("playlist_autonumber", Value::integer(static_cast<std::int64_t>(i + 1)));
        Value entry_copy = chain(result_info_json(*entry), chain(pos, common));
        if (match_entry(entry_copy, Incomplete::all())) continue;
        to_screen("[download] Downloading item " + screen_style_(std::to_string(i + 1), styles::id) + " of " +
                  screen_style_(n_entries_text, styles::emphasis));
        Value entry_extra = Value::object();
        entry_extra.set("playlist_index", Value::integer(index));
        entry_extra.set("playlist_autonumber", Value::integer(static_cast<std::int64_t>(i + 1)));
        entry_extra = chain(entry_extra, pl_extra);
        const mmrl_result *item = entry; /* A lambda can't capture a structured binding in C++17. */
        std::optional<Value> r = reextracting([&] { return process_entry(*item, entry_extra); });
        if (!r) ++failures;
        if (static_cast<double>(failures) >= max_failures) {
            report_error("Skipping the remaining entries in playlist \"" + title + "\" since " + std::to_string(failures) +
                         " items failed extraction");
            break;
        }
        /* yt-dlp gives "_type": "video" only to the info it prints (sanitize_info), not to a playlist's entries. */
        if (r) {
            if (const Value *t = r->find("_type"); t && t->is_string() && t->as_string() == "video") r->erase("_type");
        }
        processed.push(r ? *r : Value());
        processed_index.push(Value::integer(index));
    }
    ie.set("entries", processed);
    ie.set("requested_entries", processed_index);
    if (const Value *count = ie.find("playlist_count"); count && count->is_number()) {
        bool full = static_cast<long long>(processed_index.items().size()) == count->as_int();
        for (std::size_t i = 0; full && i < processed_index.items().size(); ++i) {
            full = processed_index.items()[i].as_int() == static_cast<long long>(i + 1);
        }
        if (full) ie.erase("requested_entries");
    }
    if (infojson_written) {
        std::string json;
        write_json(ie, json);
        if (mmrl_write_playlist_files(instance_, json.c_str(), ie_copy_json.c_str(), &download_, 1, nullptr) != MMRL_OK) {
            report_error(mmrl_last_error(instance_));
            return std::nullopt;
        }
    }
    forceprint("playlist", ie);
    if (concat_playlist_ && !flag("simulate") && !flag("skip_download")) {
        /* FFmpegConcat runs before Exec, which is always the last postprocessor of a stage. */
        std::string json;
        write_json(ie, json);
        Value template_fields = Value::object();
        prepare_for_template(template_fields);
        std::string template_json;
        write_json(template_fields, template_json);
        char *out = nullptr;
        mmrl_status st = mmrl_concat_playlist(instance_, json.c_str(), template_json.c_str(), &download_, &pp_,
                                              *concat_playlist_ ? 1 : 0, &out);
        if (st == MMRL_OK) {
            if (out) {
                Value updated;
                if (read_json(out, updated) && updated.is_object()) ie = std::move(updated);
                mmrl_free_string(out);
            }
        } else {
            /* run_pp: with -i the error is reported and the playlist goes on. */
            report_error(mmrl_last_error(instance_));
            if (!ignore_all_errors()) return std::nullopt;
        }
    }
    if (std::optional<std::string> err = run_exec("playlist", ie)) {
        report_error(*err);
        return std::nullopt;
    }
    to_screen("[download] Finished downloading playlist: " + title);
    return ie;
}

std::optional<Value> Runner::process_video(const mmrl_result &result, const Value &extra) {
    /* process_ie_result raises what preprocessing left pending once the video is done. */
    std::optional<std::string> pending;
    std::optional<Value> info = process_video_result(result, extra, pending);
    raise_pending(pending);
    return info;
}

std::optional<Value> Runner::process_video_result(const mmrl_result &extracted, const Value &extra_in,
                                                  std::optional<std::string> &pending) {
    ++num_videos_;
    /* --check-all-formats: thumbnails and formats are tested before anything else is done with the video. */
    ResultPtr checked;
    if (select_.check_formats == MMRL_CHECK_FORMATS_ALL) {
        mmrl_result *raw = nullptr;
        const int saved = retcode_; /* yt-dlp keeps its return code over the test downloads. */
        if (mmrl_check_all_formats(instance_, &extracted, &select_, &raw) == MMRL_OK) checked.reset(raw);
        retcode_ = saved;
    }
    const mmrl_result &result = checked ? *checked : extracted;
    /* yt-dlp drops DRM-protected formats here (MMRL has no --allow-unplayable-formats), and a video
       left with none is "DRM protected". */
    std::size_t usable = 0;
    bool any_drm = false;
    for (std::size_t i = 0, n = mmrl_result_media_count(&result); i < n; ++i) {
        const mmrl_media *m = mmrl_result_media(&result, i);
        if (m && m->has_drm) any_drm = true;
        else ++usable;
    }
    /* A live stream keeps only the formats that download from its start with --live-from-start, and only
       the others without it. With --live-from-start and none of them, raise_no_formats says why. */
    bool from_start_missing = false;
    const bool live_video = [&] {
        const Value *live = result.info.find("is_live");
        if (live && live->type() == Value::Type::Bool && live->as_bool()) return true;
        const Value *status = result.info.find("live_status");
        return status && status->is_string() && status->as_string() == "is_live";
    }();
    if (live_video && usable > 0) {
        const bool from_start = flag("live_from_start");
        std::size_t kept = 0;
        for (const MediaCandidate &c : result.candidates)
            if (!c.has_drm && c.is_from_start == from_start) ++kept;
        if (kept == 0) {
            usable = 0;
            from_start_missing = from_start;
        }
    }
    if (usable == 0) {
        /* raise_no_formats: an error, or with --ignore-no-formats-error a warning. */
        const std::string why = from_start_missing
                                    ? "--live-from-start is passed, but there are no formats that can be downloaded from the "
                                      "start. If you want to download from the current time, use --no-live-from-start"
                                    : any_drm ? "This video is DRM protected" : "No video formats found!";
        if (!flag("ignore_no_formats_error")) {
            const Value raw = result_info_json(result);
            const char *adapter = mmrl_result_adapter(&result);
            /* A DRM error is an expected one, so it has no bug-report note. */
            report_error("[" + str_of(raw.find("extractor"), adapter ? adapter : "generic") + "] " +
                         python_str(raw.find("id") ? *raw.find("id") : Value()) + ": " + why +
                         (any_drm || from_start_missing ? std::string() : report_note()));
            return std::nullopt;
        }
        report_warning(why);
        /* yt-dlp warns about the formats left from the start, then again that none are left. */
        if (from_start_missing) report_warning("No video formats found!");
    } else if (flag("verbose")) {
        /* sort_formats: yt-dlp's FormatSorter prints its order when it is made. */
        SortOptions sort;
        if (select_.format_sort && *select_.format_sort) sort.fields = split_sort_string(select_.format_sort);
        sort.prefer_free = (select_.flags & MMRL_SELECT_PREFER_FREE) != 0;
        sort.force = (select_.flags & MMRL_SELECT_SORT_FORCE) != 0;
        if (const Value *fields = result.info.find("_format_sort_fields"); fields && fields->is_array())
            for (const Value &f : fields->items())
                if (f.is_string()) sort.extractor_fields.push_back(f.as_string());
        try {
            for (const std::string &line : sort_debug_lines(sort)) write_debug(line);
        } catch (const Error &) {
            /* A bad -S item is reported when the formats are sorted. */
        }
    }
    /* process_video_result: a video outside any playlist says so. */
    Value extra = extra_in;
    if (!extra.find("playlist")) {
        extra.set("playlist", Value());
        extra.set("playlist_index", Value());
    }
    Value own = result_info_json(result);
    Value inline_parts = Value::object();
    if (inline_entry_) {
        inline_entry_ = false;
        for (const char *key : {"webpage_url_basename", "webpage_url_domain"})
            if (const Value *v = extra.find(key)) inline_parts.set(key, *v);
    }
    for (const auto &[k, v] : inline_parts.members()) own.set(k, v);
    Value info = chain(own, extra);
    /* yt-dlp's process_video_result sorts the formats into info_dict before the pre_process stage, so
       templates and the formats table see them there. */
    if (usable > 0 && !info.find("formats")) {
        char *json = nullptr;
        if (mmrl_sorted_formats_json(instance_, &result, &select_, &json) == MMRL_OK && json) {
            Value formats;
            if (read_json(json, formats) && formats.is_array()) info.set("formats", std::move(formats));
        }
        mmrl_free_string(json);
    }
    if (any_drm) drop_drm_formats(info);
    if (live_video) keep_live_formats(info, flag("live_from_start"));
    /* yt-dlp sets info_dict['formats'] before the filters, so a video without formats prints "formats": []. */
    if (usable == 0 && !info.find("formats")) info.set("formats", Value::array());
    /* A live video that isn't downloaded from its start gets the time in its title. */
    std::string live_stamp;
    const Value *live_status = info.find("live_status");
    const bool is_live = live_status && live_status->is_string() ? live_status->as_string() == "is_live" : truthy(info.find("is_live"));
    if (is_live && !flag("live_from_start")) {
        const std::time_t t = static_cast<std::time_t>(ctx_.io.now ? ctx_.io.now() : static_cast<long long>(std::time(nullptr)));
        std::tm tm{};
#ifdef _WIN32
        localtime_s(&tm, &t);
#else
        localtime_r(&t, &tm);
#endif
        char stamp[32];
        std::strftime(stamp, sizeof stamp, "%Y-%m-%d %H:%M", &tm);
        live_stamp = stamp;
    }
    const auto add_live_stamp = [&live_stamp](Value &v) {
        if (live_stamp.empty()) return;
        const Value *title = v.find("title");
        v.set("title", Value::string((title && title->is_string() ? title->as_string() : python_str(title ? *title : Value())) + " " + live_stamp));
    };
    add_live_stamp(info);
    run_metadata("pre_process", info, false);
    forceprint("pre_process", info);
    exec_preprocess("pre_process", info, pending);
    if (match_entry(info, Incomplete::formats())) return info;
    run_metadata("after_filter", info, false);
    forceprint("after_filter", info);
    exec_preprocess("after_filter", info, pending);

    const std::string id = python_str(info.find("id") ? *info.find("id") : Value());
    const std::string extractor = str_of(info.find("extractor"), mmrl_result_adapter(&result) ? mmrl_result_adapter(&result) : "generic");
    if (flag("list_thumbnails")) list_table(id, "thumbnails", render_thumbnails_table(info, list_style()));
    if (flag("listsubtitles")) {
        if (const Value *autos = info.find("automatic_captions"))
            list_table(id, "automatic captions", render_subtitles_table(autos, list_style()));
        list_table(id, "subtitles", render_subtitles_table(info.find("subtitles"), list_style()));
    }
    if (flag("listformats")) {
        Value listed = info;
        char *json = nullptr;
        if (mmrl_sorted_formats_json(instance_, &result, &select_, &json) == MMRL_OK && json) {
            Value formats;
            if (read_json(json, formats)) listed.set("formats", std::move(formats));
            mmrl_free_string(json);
            if (any_drm) drop_drm_formats(listed);
        }
        list_table(id, "formats", render_formats_table(listed, list_style()));
    }
    if (sparam("simulate") == "list_only") {
        forced_printings(info, "", true);
        return info;
    }

    mmrl_selection *raw = nullptr;
    const int saved_retcode = retcode_; /* As above, for --check-formats' test downloads. */
    mmrl_status st = mmrl_select_formats(instance_, &result, &select_, &raw);
    if (select_.check_formats != MMRL_CHECK_FORMATS_NONE) retcode_ = saved_retcode;
    if (st == MMRL_ERR_NO_FORMAT) {
        if (flag("ignore_no_formats_error")) {
            /* yt-dlp goes on with no format: printing works, downloading fails. */
            report_warning("Requested format is not available");
            if (match_entry(info, Incomplete::none())) return info;
            ++num_downloads_;
            std::string filename;
            try {
                filename = prepare_filename(info);
            } catch (const Error &) {
            }
            info.set("_filename", Value::string(filename));
            forced_printings(info, filename, true);
            if (flag("simulate")) {
                /* process_info ran on a copy of the video's fields with no format over them, so the file names
                   are only in requested_downloads. */
                info.erase("_filename");
                info.erase("filename");
                Value download = Value::object();
                download.set("_filename", Value::string(filename));
                download.set("filename", Value::string(filename));
                Value downloads = Value::array();
                downloads.push(std::move(download));
                info.set("requested_downloads", std::move(downloads));
                return info;
            }
            report_error("[" + extractor + "] " + id + ": No video formats found!");
            return std::nullopt;
        }
        report_error("[" + extractor + "] " + id + ": Requested format is not available. Use --list-formats for a list of available formats");
        return std::nullopt;
    }
    if (st != MMRL_OK || !raw) {
        report_error(mmrl_last_error(instance_));
        return std::nullopt;
    }
    SelectionPtr selection(raw);
    Value final_info;
    if (!read_json(selection->json, final_info) || !final_info.is_object()) {
        final_info = info;
    } else {
        add_live_stamp(final_info);
        if (any_drm) drop_drm_formats(final_info);
    }
    for (const auto &[k, v] : inline_parts.members()) {
        final_info.set(k, v);
        for (auto &d : selection->downloads) d.info.set(k, v);
    }
    add_extra_info(final_info, extra);
    /* yt-dlp keeps one epoch for a video once a template has used it. */
    const long long epoch = ctx_.io.now ? ctx_.io.now() : static_cast<long long>(std::time(nullptr));
    if (!final_info.find("epoch")) final_info.set("epoch", Value::integer(epoch));
    for (auto &d : selection->downloads) {
        add_live_stamp(d.info);
        if (any_drm) drop_drm_formats(d.info);
        add_extra_info(d.info, extra);
        if (!d.info.find("epoch")) d.info.set("epoch", Value::integer(epoch));
    }
    /* The 'video' stage runs here, once, so that what is printed matches what is downloaded. */
    if (selection->metadata_actions) {
        auto rest = std::make_shared<std::vector<MetadataAction>>();
        for (const MetadataAction &a : *selection->metadata_actions) {
            if (a.when != "video") rest->push_back(a);
        }
        selection->metadata_actions = rest;
    }

    const std::vector<Value> ranges = requested_ranges(info, id);
    if (!ranges.empty()) {
        std::string ids;
        for (const auto &d : selection->downloads) ids += (ids.empty() ? "" : ", ") + d.format_id;
        to_screen("[info] " + id + ": Downloading " + std::to_string(selection->downloads.size()) + " format(s): " + ids);
        if (!(ranges.size() == 1 && ranges[0].members().empty())) {
            std::string list;
            for (const Value &r : ranges) {
                auto one = [&r](const char *key) {
                    const Value *v = r.find(key);
                    char buf[64];
                    std::snprintf(buf, sizeof buf, "%.1f", v && v->is_number() ? v->as_double() : 0.0);
                    return std::string(buf);
                };
                list += (list.empty() ? "" : ", ") + one("start_time") + "-" + one("end_time");
            }
            to_screen("[info] " + id + ": Downloading " + std::to_string(ranges.size()) + " time ranges: " + list);
        }
    }

    /* The sections: offset + each range's start, as process_video_result works them out. */
    struct Num {
        double v = 0;
        bool integer = true;
        Value value() const { return integer ? Value::integer(static_cast<long long>(v)) : Value::number(v); }
    };
    auto num = [](const Value *v, Num fallback) {
        if (!v || !v->is_number() || v->as_double() == 0) return fallback;
        return Num{v->as_double(), v->is_int()};
    };
    auto add = [](Num a, Num b) { return Num{a.v + b.v, a.integer && b.integer}; };
    const Num offset = num(info.find("section_start"), Num{});
    const Num duration = num(info.find("duration"), Num{HUGE_VAL, false});
    auto section_fields = [&](const Value &chapter) {
        Value fields = Value::object();
        const Value *end = chapter.find("end_time");
        Num chosen = end && end->is_number() ? Num{end->as_double(), end->is_int()} : duration;
        if (duration.v < chosen.v) chosen = duration; /* min(), which keeps the first of two equal values. */
        const Num end_time = add(offset, chosen);
        const bool none = std::isinf(end_time.v) || end_time.v > offset.v + duration.v + 1;
        if (chapter.members().empty() && offset.v == 0) return fields;
        const Value *start = chapter.find("start_time");
        fields.set("section_start", add(offset, start && start->is_number() ? Num{start->as_double(), start->is_int()} : Num{}).value());
        fields.set("section_end", none ? Value() : end_time.value());
        const Value *title = chapter.find("title");
        fields.set("section_title", title ? *title : Value());
        const Value *index = chapter.find("index");
        fields.set("section_number", index ? *index : Value());
        return fields;
    };

    bool max_reached = false;
    std::set<Archive> archive_flags;
    const std::size_t formats = selection->downloads.size();
    std::vector<Value> processed(formats * ranges.size());
    std::vector<std::size_t> processed_format(processed.size());
    std::size_t attempted = 0; /* yt-dlp lists each download before it runs it. */
    for (std::size_t i = 0; i < formats && !max_reached; ++i) {
        const Value original = selection->downloads[i].info;
        for (std::size_t r = 0; r < ranges.size(); ++r) {
            const std::size_t k = i * ranges.size() + r;
            processed_format[k] = i;
            Value with_section = original;
            const Value fields = section_fields(ranges[r]);
            for (const auto &[key, v] : fields.members()) with_section.set(key, v);
            selection->downloads[i].info = with_section;
            attempted = k + 1;
            try {
                archive_flags.insert(process_info(*selection, i, processed[k]));
            } catch (const Cancelled &c) {
                if (c.kind != Cancelled::Kind::MaxDownloads) throw;
                archive_flags.insert(Archive::Yes);
                max_reached = true;
                raise_pending(pending_format_error_);
                break;
            }
            raise_pending(pending_format_error_);
        }
        selection->downloads[i].info = original;
    }
    if (archive_flags.count(Archive::Yes) && !archive_flags.count(Archive::No)) record_archive(final_info);

    /* requested_downloads: one for each format and section, with what each download added. */
    if (Value *req = final_info.find("requested_downloads"); req && req->is_array()) {
        Value rebuilt = Value::array();
        for (std::size_t k = 0; k < attempted; ++k) {
            const std::size_t i = processed_format[k];
            if (i >= req->items().size()) continue;
            Value item = req->items()[i];
            if (const Value *single = final_info.find("__single_format"); single && single->is_bool() && single->as_bool() &&
                                                                        item.is_object()) {
                /* The video is its own format, so the format's fields are the video's too: "Remove copied
                   info" takes them all out of the download. */
                Value kept = Value::object();
                for (const auto &[key, v] : item.members()) {
                    const Value *top = key == "__write_download_archive" ? nullptr : final_info.find(key);
                    std::string a, b;
                    if (top) write_json(*top, a);
                    write_json(v, b);
                    if (!top || a != b) kept.set(key, v);
                }
                item = std::move(kept);
            }
            if (processed[k].is_object()) {
                for (const auto &[key, v] : processed[k].members()) {
                    const Value *top = final_info.find(key);
                    std::string a, b;
                    if (top) write_json(*top, a);
                    write_json(v, b);
                    if (!top || a != b) item.set(key, v);
                }
            }
            rebuilt.push(std::move(item));
        }
        *req = std::move(rebuilt);
    }
    forceprint("after_video", final_info);
    if (std::optional<std::string> err = run_exec("after_video", final_info)) {
        report_error(*err);
        return std::nullopt;
    }
    if (max_reached) throw Cancelled::max_downloads();
    return final_info;
}

std::vector<Value> Runner::requested_ranges(const Value &info, const std::string &id) {
    const Value *spec = param("download_ranges");
    if (!spec || !spec->is_object()) return {Value::object()};
    const Value *patterns = spec->find("chapters");
    const Value *ranges = spec->find("ranges");
    const bool from_url = truthy(spec->find("from_url"));
    const bool any_patterns = patterns && patterns->is_array() && !patterns->items().empty();
    const bool any_ranges = ranges && ranges->is_array() && !ranges->items().empty();
    std::vector<Value> out;

    const Value *chapters = info.find("chapters");
    const bool have_chapters = chapters && chapters->is_array() && !chapters->items().empty();
    bool matched = false;
    if (any_patterns) {
        for (const Value &p : patterns->items()) {
            PyRegex regex(p.as_string());
            if (!have_chapters) continue;
            for (std::size_t i = 0; i < chapters->items().size(); ++i) {
                const Value &chapter = chapters->items()[i];
                const Value *title = chapter.find("title");
                if (!regex.search(title && title->is_string() ? title->as_string() : python_str(title ? *title : Value()))) continue;
                matched = true;
                Value c = chapter;
                c.set("index", Value::integer(static_cast<long long>(i)));
                out.push_back(std::move(c));
            }
        }
        if (!matched) {
            to_screen("[info] " + id + ": " + (have_chapters ? "There are no chapters matching the regex"
                                                             : "Cannot match chapters since chapter information is unavailable"));
        }
    }
    /* _handle_negative_timestamp */
    const Value *duration = info.find("duration");
    auto from_end = [duration](const Value &t) {
        if (duration && duration->is_number() && duration->as_double() != 0 && t.is_number() && t.as_double() < 0) {
            double d = duration->as_double() + t.as_double();
            if (d < 0) return Value::integer(0);
            return duration->is_int() && t.is_int() ? Value::integer(static_cast<long long>(d)) : Value::number(d);
        }
        return t;
    };
    if (any_ranges) {
        for (const Value &pair : ranges->items()) {
            if (!pair.is_array() || pair.items().size() != 2) continue;
            Value r = Value::object();
            r.set("start_time", from_end(pair.items()[0]));
            r.set("end_time", from_end(pair.items()[1]));
            out.push_back(std::move(r));
        }
    }
    const Value *start = info.find("start_time");
    const Value *end = info.find("end_time");
    if (from_url && (truthy(start) || truthy(end))) {
        Value r = Value::object();
        r.set("start_time", truthy(start) ? *start : Value::integer(0));
        r.set("end_time", truthy(end) ? *end : Value::number(HUGE_VAL));
        out.push_back(std::move(r));
    } else if (!any_ranges && !any_patterns) {
        out.push_back(Value::object());
    }
    return out;
}

Runner::Archive Runner::process_info(mmrl_selection &selection, std::size_t index, Value &processed) {
    Value info = selection.downloads[index].info;
    if (!info.find("format") && info.find("ext")) info.set("format", *info.find("ext"));
    pending_format_error_.reset();
    if (match_entry(info, Incomplete::none())) return Archive::Ignore;
    run_metadata("video", info, true);
    exec_preprocess("video", info, pending_format_error_);
    ++num_downloads_;
    std::string full_filename;
    try {
        full_filename = prepare_filename(info);
    } catch (const Error &e) {
        report_error(std::string("Error in output template: ") + e.what());
        return Archive::No;
    }
    if (!naming_.paths.empty() || !naming_.home.empty()) {
        if (std::filesystem::path(path_from_utf8(full_filename)).is_absolute() &&
            truthy(param("paths"))) {
            report_warning("--paths is ignored since an absolute path is given in output template", true);
        }
    }
    info.set("_filename", Value::string(full_filename));
    forced_printings(info, full_filename, !info.find("format"));
    processed = info;
    auto check_max = [&] {
        if (std::optional<double> m = num_of(param("max_downloads")); m && static_cast<double>(num_downloads_) >= *m) {
            throw Cancelled::max_downloads();
        }
    };
    const Archive forced = flag("force_write_download_archive") ? Archive::Yes : Archive::No;
    if (flag("simulate")) {
        check_max();
        return forced;
    }
    /* The library names the file from these fields too; yt-dlp keeps them out of the info itself. */
    exec_preprocess("before_dl", info, pending_format_error_);
    Value for_download = info;
    prepare_for_template(for_download);
    selection.downloads[index].info = for_download;
    progress_info_ = &selection.downloads[index].info;

    if (!flag("skip_download")) {
        double lo = num_of(param("sleep_interval")).value_or(0), hi = num_of(param("max_sleep_interval")).value_or(0);
        double interval = hi > 0 ? lo + (ctx_.io.random ? ctx_.io.random() : 0) * (hi - lo) : lo;
        if (interval > 0) {
            char buf[64];
            std::snprintf(buf, sizeof buf, "%.2f", interval);
            to_screen(std::string("[download] Sleeping ") + buf + " seconds ...");
            if (ctx_.io.sleep) ctx_.io.sleep(interval);
        }
    }
    mmrl_download *raw = nullptr;
    mmrl_status st = mmrl_download_selection(instance_, &selection, index, &download_, &raw);
    if (st == MMRL_ERR_COOKIES) throw CookieLoadFailed{};
    std::string msg = st != MMRL_OK || !raw ? mmrl_last_error(instance_) : "";
    if (st == MMRL_ERR_IO && msg.rfind("unable to open for writing: ", 0) == 0 && !progress_open_) {
        /* HttpFD returned before its first progress line: FileDownloader still ends the status line. */
        progress_open_ = true;
        progress_lastlength_ = 0;
    } else if ((st == MMRL_ERR_IO && msg.rfind("Unable to download video: ", 0) == 0) || st == MMRL_ERR_THROTTLED) {
        /* An exception out of the downloader skips the status line's end. */
        progress_open_ = false;
        progress_lastlength_ = 0;
    }
    progress_end();
    progress_info_ = nullptr;
    if (st == MMRL_ERR_THROTTLED) throw ReExtract{msg, false};
    if (st != MMRL_OK || !raw) {
        if (st == MMRL_ERR_DOWNLOAD) {
            if (msg.rfind(MMRL_DOWNLOAD_GOT_ERROR, 0) == 0) msg = "\r" + msg; /* As the downloader's report_error. */
            else if (exited_with_code(msg)) to_stderr("\n"); /* As ExternalFD. */
        } else if (st == MMRL_ERR_FETCH || st == MMRL_ERR_LIMIT) msg = "unable to download video data: " + msg;
        report_error(msg);
        return Archive::No;
    }
    DownloadPtr download(raw);
    for (const char *key : {"autonumber", "video_autonumber"}) {
        if (!info.find(key)) download->info.erase(key);
    }
    raise_pending(pending_format_error_);
    Archive result = forced;
    if (download->skipped || download->aborted) {
        processed = download->info;
    } else {
        Value before = download->info;
        if (!before.find("filepath")) before.set("filepath", Value::string(download->filename));
        forceprint("post_process", before);
        st = mmrl_postprocess(instance_, download.get(), &pp_);
        if (st != MMRL_OK) {
            std::string msg = mmrl_last_error(instance_);
            report_error(st == MMRL_ERR_POSTPROCESS ? "Postprocessing: " + msg : msg);
            processed = download->info;
            return Archive::No;
        }
        /* The post_process commands run once the library has moved the file (yt-dlp runs them just before). */
        std::optional<std::string> err = run_exec("post_process", before);
        Value after = download->info;
        if (!after.find("filepath")) after.set("filepath", Value::string(download->filename));
        if (!err) {
            forceprint("after_move", after);
            err = run_exec("after_move", after);
        }
        if (err) {
            report_error("Postprocessing: " + *err);
            processed = after;
            return Archive::No;
        }
        processed = after;
        result = Archive::Yes;
    }
    check_max();
    return result;
}

bool Runner::check_exec_commands() {
    if (compat("allow-unsafe-exec-expansion")) return true;
    TemplateOptions o = naming_.template_options;
    o.sanitize = false;
    o.exec_check = true;
    Value empty = Value::object();
    empty.set("autonumber", Value::integer(0));
    for (const auto &[when, cmds] : exec_) {
        for (const std::string &cmd : cmds) {
            try {
                evaluate_template(cmd, empty, o);
            } catch (const Error &e) {
                const std::string msg = e.what();
                if (msg.rfind("Unsafe ", 0) != 0) continue; /* Only the safety check stops the run. */
                to_stderr("ERROR: " + msg);
                return false;
            }
        }
    }
    return true;
}

std::optional<std::string> Runner::run_exec(const std::string &when, const Value &info) {
    auto it = exec_.find(when);
    if (it == exec_.end()) return std::nullopt;
    for (const std::string &tmpl : it->second) {
        std::string cmd = tmpl;
        if (template_has_fields(tmpl)) {
            try {
                cmd = evaluate(tmpl, info);
            } catch (const Error &e) {
                return std::string(e.what());
            }
        } else {
            const Value *fp = info.find("filepath");
            if (!fp) fp = info.find("_filename");
            if (fp && truthy(fp)) {
                if (cmd.find("{}") == std::string::npos) cmd += " {}";
                const std::string quoted = shell_quote_arg(python_str(*fp));
                for (std::size_t p = 0; (p = cmd.find("{}", p)) != std::string::npos; p += quoted.size()) {
                    cmd.replace(p, 2, quoted);
                }
            }
        }
        to_screen("[Exec] Executing command: " + cmd);
        const int code = ctx_.io.shell ? ctx_.io.shell(cmd) : 0;
        if (code != 0) {
            const std::string msg = "Command returned error code " + std::to_string(code);
            /* run_pp: only ignoreerrors=True reports here; anything else goes to the stage. */
            if (!ignore_all_errors()) return msg;
            report_error(msg);
            return std::nullopt;
        }
    }
    return std::nullopt;
}

void Runner::exec_preprocess(const std::string &when, const Value &info, std::optional<std::string> &pending) {
    if (std::optional<std::string> err = run_exec(when, info)) {
        const std::string msg = "Preprocessing: " + *err;
        if (!pending) pending = msg;
        report_error(msg, false);
    }
}

int Runner::run() {
    const std::vector<std::string> &urls = opts_.urls;
    startup_messages();
    build_options();
    /* yt-dlp's __enter__ and __exit__: the console title is kept and given back, and the progress state cleared. */
    if (!flag("simulate")) {
        if (flag("consoletitle") && console_) console_("\x1b[22;0t");
        console_title_saved_ = true;
    }
    console_title(std::nullopt, 3);
    struct Restore {
        Runner &r;
        ~Restore() {
            if (r.console_title_saved_ && r.flag("consoletitle") && r.console_) r.console_("\x1b[23;0t");
            r.console_title(std::nullopt, 0);
        }
    } restore{*this};
    if (!check_exec_commands()) return 1;
    const std::string outtmpl = naming_.templates["default"];
    std::optional<double> max_downloads = num_of(param("max_downloads"));
    if (urls.size() > 1 && outtmpl != "-" && outtmpl.find('%') == std::string::npos && !(max_downloads && *max_downloads == 1)) {
        to_stderr("ERROR: Fixed output name but more than one file to download: " + outtmpl);
        return 1;
    }
    if (!create_instance()) return 1;
    if (opts_.rm_cache_dir && !remove_cache()) return 1;
    /* yt-dlp's pre_process: --rm-cache-dir alone needs no URL. */
    if (urls.empty()) return retcode_;
    const int code = download_urls(urls);
    /* yt-dlp's close: the cookies go back to the --cookies file, through the cookiejar again. */
    if (opts_.cookie_file) {
        const mmrl_status saved = mmrl_save_cookies(instance_, opts_.cookie_file->c_str());
        if (saved == MMRL_ERR_COOKIES) return 1;
        if (saved != MMRL_OK) {
            to_stderr(err_style_("ERROR:", styles::error) + " " + mmrl_last_error(instance_));
            return 1;
        }
    }
    return code;
}

int Runner::download_urls(const std::vector<std::string> &urls) {
    load_archive();
    try {
        for (const std::string &url : urls) {
            try {
                std::optional<Value> res = extract_info(url, Value::object());
                /* yt-dlp writes the result even when there is none, as "null". */
                if (flag("dump_single_json")) to_stdout(res ? python_json(sanitize(*res)) : std::string("null"));
            } catch (const Cancelled &c) {
                to_screen("[info] " + c.message);
                if (!flag("break_per_url")) throw;
                num_downloads_ = 0;
            }
        }
    } catch (const Cancelled &) {
        to_screen("Aborting remaining downloads");
        return 101;
    } catch (const DownloadError &) {
        return 1;
    } catch (const CookieLoadFailed &) {
        return 1;
    }
    return retcode_;
}

}  // namespace

int run_downloads(const ParsedOptions &opts, RunContext &context) {
    Runner runner(opts, context);
    return runner.run();
}

void report_startup_messages(const ParsedOptions &opts, RunContext &context) {
    Runner runner(opts, context);
    runner.startup_messages();
}

}  // namespace mmrl::cli
