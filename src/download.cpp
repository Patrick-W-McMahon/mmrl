/*
 * Downloading (mmrl_download_selection): plain HTTP with resume, retries,
 * chunks and a rate limit, and the fragmented protocols, HLS (with
 * AES-128), DASH and Smooth Streaming, the way yt-dlp's HttpFD, HlsFD,
 * DashSegmentsFD and IsmFD do it. Nothing here touches DRM: protected
 * formats are refused before any request.
 */
#include <algorithm>
#include <cctype>
#include <climits>
#include <cstddef>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <mutex>
#include <random>
#include <new>
#include <optional>
#include <sstream>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#include "aes.hpp"
#include "cookies.hpp"
#include "extras.hpp"
#include "ffmpeg.hpp"
#include "fileutil.hpp"
#include "internal.hpp"
#include "manifest.hpp"
#include "outtmpl.hpp"
#include "piff.hpp"

namespace mmrl {
namespace {

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

constexpr const char *kDefaultTemplate = "%(title)s [%(id)s].%(ext)s";
constexpr const char *kChapterTemplate = "%(title)s - %(section_number)03d %(section_title)s [%(id)s].%(ext)s";
constexpr std::size_t kMaxFragmentBytes = std::size_t(1) << 30;     /* One fragment is held in memory. */
constexpr std::size_t kMaxPlaylistBytes = 16u * 1024 * 1024;
constexpr std::size_t kMaxKeyBytes = 4096;
constexpr int kLiveIdleReloads = 10; /* A live playlist that stops growing for this many reloads is done. */

fs::path path_from_utf8(const std::string &utf8) {
#if defined(__cpp_char8_t)
    return fs::path(std::u8string(utf8.begin(), utf8.end()));
#else
    return fs::u8path(utf8);
#endif
}

std::string lower(std::string s) {
    for (char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

/* yt-dlp's get_external_downloader: which downloader a name or path is ("ffmpeg", "aria2c", ...), or empty. */
std::string external_downloader_name(const std::string &path) {
    std::size_t cut = path.find_last_of("/\\");
    std::string base = cut == std::string::npos ? path : path.substr(cut + 1);
    std::size_t dot = base.rfind('.');
    std::size_t lead = base.find_first_not_of('.');
    if (dot != std::string::npos && lead != std::string::npos && dot > lead) base = base.substr(0, dot);
    static const std::pair<const char *, const char *> kKinds[] = {
        {"curl", "curl"}, {"axel", "axel"}, {"wget", "wget"}, {"aria2c", "aria2c"}, {"httpie", "http"}, {"ffmpeg", "ffmpeg"}};
    for (const auto &[name, exe] : kKinds) {
        if (base == name) return name;
    }
    for (const auto &[name, exe] : kKinds) {
        if (base.find(exe) != std::string::npos) return name;
    }
    return {};
}

/* An external downloader that was found: yt-dlp's ExternalFD subclass and the program it runs. */
struct ExternalTool {
    std::string name; /* get_basename(): "aria2c", "curl", "wget", "axel" or "httpie". */
    std::string exe;  /* What runs: the name's program, or the path given. */
    std::vector<int> version; /* curl's, from curl -V. */
};

/* yt-dlp's get_external_downloader(ed) and its class's available(ed); nothing when the program can't be run. */
std::optional<ExternalTool> find_external_tool(const std::string &ed) {
    ExternalTool tool;
    tool.name = external_downloader_name(ed);
    if (tool.name.empty() || tool.name == "ffmpeg") return std::nullopt;
    const std::string exe_name = tool.name == "httpie" ? "http" : tool.name;
    tool.exe = ed == tool.name ? exe_name : ed;
    static const std::map<std::string, std::string> kAvailableOpt = {
        {"curl", "-V"}, {"axel", "-V"}, {"wget", "--version"}, {"aria2c", "-v"}, {"httpie", "--version"}};
    const ProcessResult r = run_process({tool.exe, kAvailableOpt.at(tool.name)}, {}, 64 * 1024);
    if (!r.started) return std::nullopt;
    if (tool.name == "curl") {
        /* _get_exe_version_output: curl must succeed and name its version second. */
        if (r.exit_code != 0) return std::nullopt;
        std::istringstream words(r.out);
        std::string first, second, third;
        if (!(words >> first >> second >> third)) return std::nullopt;
        std::size_t at = 0;
        while (at < second.size()) {
            std::size_t end = at;
            while (end < second.size() && std::isdigit(static_cast<unsigned char>(second[end]))) ++end;
            if (end == at) break;
            tool.version.push_back(std::stoi(second.substr(at, end - at)));
            if (end >= second.size() || second[end] != '.') break;
            at = end + 1;
        }
    }
    return tool;
}

/* The last value of a response header (redirects can leave earlier ones). */
std::optional<std::string> header(const mmrl_fetch_sink &sink, const char *name) {
    std::optional<std::string> found;
    for (const auto &h : sink.headers) {
        if (lower(h.first) == name) found = h.second;
    }
    return found;
}

std::optional<unsigned long long> parse_ull(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
    if (s.empty() || s.size() > 19) return std::nullopt;
    unsigned long long v = 0;
    for (char c : s) {
        if (c < '0' || c > '9') return std::nullopt;
        v = v * 10 + static_cast<unsigned long long>(c - '0');
    }
    return v;
}

/* Content-Range: "bytes 100-199/1000", or a star in place of the range when it does not fit. */
struct ContentRange {
    std::optional<unsigned long long> start, end, total;
};

ContentRange parse_content_range(const std::string &value) {
    ContentRange out;
    std::string_view v = value;
    if (lower(std::string(v.substr(0, 6))) != "bytes ") return out;
    v.remove_prefix(6);
    std::size_t slash = v.find('/');
    if (slash == std::string_view::npos) return out;
    std::string_view range = v.substr(0, slash), total = v.substr(slash + 1);
    if (total != "*") out.total = parse_ull(total);
    std::size_t dash = range.find('-');
    if (range != "*" && dash != std::string_view::npos) {
        out.start = parse_ull(range.substr(0, dash));
        out.end = parse_ull(range.substr(dash + 1));
    }
    return out;
}

struct Options {
    std::string output_template = kDefaultTemplate;
    std::string output_dir;
    std::string na_placeholder = "NA";
    unsigned int flags = 0;
    unsigned int retries = 10;
    unsigned int fragment_retries = 10;
    unsigned long long rate_limit = 0;
    unsigned long long chunk_size = 0;
    unsigned long long min_filesize = 0;
    unsigned long long max_filesize = 0;
    unsigned long stall_timeout_ms = 20000;
    mmrl_progress_fn progress = nullptr;
    void *progress_user_data = nullptr;
    std::map<std::string, std::string> templates; /* -o TYPE:TEMPLATE */
    std::map<std::string, std::string> paths;     /* -P TYPE:PATH */
    mmrl_log_fn log = nullptr;
    void *log_user_data = nullptr;
    std::string convert_subs;                         /* --convert-subs */
    std::string convert_thumbnails;                   /* --convert-thumbnails */
    std::optional<std::string> ffmpeg_location;       /* --ffmpeg-location */
    std::map<std::string, std::vector<std::string>> pp_args; /* --postprocessor-args */
    unsigned int trim_file_name = 0;                  /* --trim-filenames */
    double sleep_subtitles = 0;                       /* --sleep-subtitles */
    mmrl_retry_sleep retry_sleep_http{};              /* --retry-sleep */
    mmrl_retry_sleep retry_sleep_fragment{};
    unsigned int file_access_retries = 3;             /* --file-access-retries */
    mmrl_retry_sleep retry_sleep_file_access{};
    unsigned int concurrent_fragments = 1;            /* -N */
    unsigned long long throttled_rate = 0;            /* --throttled-rate */
    int hls_use_mpegts = -1;                          /* --hls-use-mpegts, for ffmpeg */
    int ffmpeg_log_level = 0;                         /* -q / -v, for ffmpeg */
    bool force_keyframes_at_cuts = false;             /* --force-keyframes-at-cuts */
    std::map<std::string, std::string> downloaders;   /* --downloader: short protocol name (or "default") to its value */
    std::map<std::string, std::vector<std::string>> downloader_args; /* --downloader-args, names in lower case */
    int hls_prefer_native = -1;                       /* --hls-prefer-native / --hls-prefer-ffmpeg */
    int no_progress = -1;                             /* For external downloaders: --no-progress / --progress */
    int update_time = -1;                             /* For external downloaders: --mtime / --no-mtime */
};

/* Splits "TYPE:VALUE" (or "TYPE,TYPE:VALUE") as yt-dlp's -o and -P do; types not known make it untyped. */
std::pair<std::vector<std::string>, std::string> split_typed(const std::string &entry, bool paths) {
    std::size_t colon = entry.find(':');
    if (colon != std::string::npos) {
        std::vector<std::string> keys;
        bool ok = true;
        std::size_t pos = 0;
        while (ok && pos <= colon) {
            std::size_t comma = entry.find(',', pos);
            if (comma == std::string::npos || comma > colon) comma = colon;
            std::string key = entry.substr(pos, comma - pos);
            while (!key.empty() && key.back() == ' ') key.pop_back();
            while (!key.empty() && key.front() == ' ') key.erase(key.begin());
            bool known = is_output_type(key) && (paths ? key != "default" : key != "home" && key != "temp");
            ok = known;
            keys.push_back(key);
            pos = comma + 1;
        }
        if (ok) return {keys, entry.substr(colon + 1)};
    }
    return {{paths ? "home" : "default"}, entry};
}

Options read_options(const mmrl_download_options *in) {
    Options o;
    if (!in) return o;
    if (in->struct_size < offsetof(mmrl_download_options, output_templates)) {
        throw Error(MMRL_ERR_INVALID_ARGUMENT, "options.struct_size is too small: call mmrl_download_options_init");
    }
    mmrl_download_options full;
    mmrl_download_options_init(&full);
    std::memcpy(&full, in, std::min(in->struct_size, sizeof full));
    in = &full;
    if (in->output_template) {
        if (!*in->output_template) throw Error(MMRL_ERR_INVALID_ARGUMENT, "output_template is empty");
        o.output_template = in->output_template;
    }
    if (in->output_dir) o.output_dir = in->output_dir;
    if (in->na_placeholder) o.na_placeholder = in->na_placeholder;
    for (const std::string *s : {&o.output_template, &o.output_dir, &o.na_placeholder}) {
        if (!is_valid_utf8(*s)) throw Error(MMRL_ERR_INVALID_ARGUMENT, "download options must be UTF-8");
    }
    o.flags = in->flags;
    o.retries = in->retries;
    o.fragment_retries = in->fragment_retries;
    o.rate_limit = in->rate_limit;
    o.chunk_size = in->http_chunk_size;
    o.min_filesize = in->min_filesize;
    o.max_filesize = in->max_filesize;
    o.stall_timeout_ms = in->stall_timeout_ms;
    o.progress = in->progress;
    o.progress_user_data = in->progress_user_data;
    o.log = in->log;
    o.log_user_data = in->log_user_data;
    o.trim_file_name = in->trim_file_name;
    if (in->sleep_subtitles > 0) o.sleep_subtitles = in->sleep_subtitles;
    o.retry_sleep_http = in->retry_sleep_http;
    o.retry_sleep_fragment = in->retry_sleep_fragment;
    o.file_access_retries = in->file_access_retries;
    o.retry_sleep_file_access = in->retry_sleep_file_access;
    o.concurrent_fragments = std::max(1u, in->concurrent_fragments);
    o.throttled_rate = in->throttled_rate;
    if (in->hls_use_mpegts < -1 || in->hls_use_mpegts > 1) throw Error(MMRL_ERR_INVALID_ARGUMENT, "hls_use_mpegts must be -1, 0 or 1");
    if (in->ffmpeg_log_level < 0 || in->ffmpeg_log_level > 2) throw Error(MMRL_ERR_INVALID_ARGUMENT, "ffmpeg_log_level must be 0, 1 or 2");
    o.hls_use_mpegts = in->hls_use_mpegts;
    o.ffmpeg_log_level = in->ffmpeg_log_level;
    o.force_keyframes_at_cuts = in->force_keyframes_at_cuts != 0;
    if (in->hls_prefer_native < -1 || in->hls_prefer_native > 1) throw Error(MMRL_ERR_INVALID_ARGUMENT, "hls_prefer_native must be -1, 0 or 1");
    o.hls_prefer_native = in->hls_prefer_native;
    if (in->no_progress < -1 || in->no_progress > 1) throw Error(MMRL_ERR_INVALID_ARGUMENT, "no_progress must be -1, 0 or 1");
    if (in->update_time < -1 || in->update_time > 1) throw Error(MMRL_ERR_INVALID_ARGUMENT, "update_time must be -1, 0 or 1");
    o.no_progress = in->no_progress;
    o.update_time = in->update_time;
    if (in->downloader_count && !in->downloaders) throw Error(MMRL_ERR_INVALID_ARGUMENT, "downloaders is NULL but downloader_count is not 0");
    for (std::size_t i = 0; i < in->downloader_count; ++i) {
        const mmrl_downloader_choice &c = in->downloaders[i];
        if (!c.protocol || !c.downloader || !is_valid_utf8(c.protocol) || !is_valid_utf8(c.downloader) || !*c.downloader) {
            throw Error(MMRL_ERR_INVALID_ARGUMENT, "each downloaders entry needs a protocol and a downloader, in UTF-8");
        }
        static const char *const kProtocols[] = {"default", "http", "ftp", "m3u8", "dash", "rtsp", "rtmp", "mms"};
        const std::string proto = lower(c.protocol);
        if (std::find(std::begin(kProtocols), std::end(kProtocols), proto) == std::end(kProtocols)) {
            throw Error(MMRL_ERR_INVALID_ARGUMENT, std::string("unknown downloaders protocol \"") + c.protocol + "\"");
        }
        if (lower(c.downloader) != "native" && external_downloader_name(c.downloader).empty()) {
            throw Error(MMRL_ERR_INVALID_ARGUMENT, std::string("No such external downloader \"") + c.downloader + "\"");
        }
        o.downloaders[proto] = c.downloader;
    }
    if (in->downloader_args_count && !in->downloader_args) {
        throw Error(MMRL_ERR_INVALID_ARGUMENT, "downloader_args is NULL but downloader_args_count is not 0");
    }
    for (std::size_t i = 0; i < in->downloader_args_count; ++i) {
        const mmrl_downloader_args &a = in->downloader_args[i];
        if (!a.name || !is_valid_utf8(a.name) || (a.arg_count && !a.args)) {
            throw Error(MMRL_ERR_INVALID_ARGUMENT, "each downloader_args entry needs a name and its arguments");
        }
        std::vector<std::string> list;
        for (std::size_t k = 0; k < a.arg_count; ++k) {
            if (!a.args[k] || !is_valid_utf8(a.args[k])) throw Error(MMRL_ERR_INVALID_ARGUMENT, "downloader_args arguments must be UTF-8 strings");
            list.emplace_back(a.args[k]);
        }
        o.downloader_args[lower(a.name)] = std::move(list);
    }
    auto read_list = [](const char *const *items, std::size_t count, const char *what) {
        std::vector<std::string> out;
        if (count && !items) throw Error(MMRL_ERR_INVALID_ARGUMENT, std::string(what) + " is NULL but its count is not 0");
        for (std::size_t i = 0; i < count; ++i) {
            if (!items[i] || !is_valid_utf8(items[i])) {
                throw Error(MMRL_ERR_INVALID_ARGUMENT, std::string(what) + " entries must be UTF-8 strings");
            }
            out.emplace_back(items[i]);
        }
        return out;
    };
    for (const std::string &t : read_list(in->output_templates, in->output_template_count, "output_templates")) {
        auto [keys, value] = split_typed(t, false);
        for (const std::string &k : keys) o.templates[k] = value;
    }
    if (auto it = o.templates.find("default"); it != o.templates.end()) {
        if (it->second.empty()) throw Error(MMRL_ERR_INVALID_ARGUMENT, "the default output template is empty");
        o.output_template = it->second;
    }
    {
        /* _parse_outtmpl: yt-dlp's default templates fill the gaps, without spaces for --restrict-filenames. */
        const bool restrict = (o.flags & MMRL_DOWNLOAD_RESTRICT_FILENAMES) != 0;
        auto defaulted = [restrict](std::string t) {
            if (!restrict) return t;
            for (std::size_t p; (p = t.find(" - ")) != std::string::npos;) t.replace(p, 3, " ");
            std::replace(t.begin(), t.end(), ' ', '-');
            return t;
        };
        if (!in->output_template && o.templates.find("default") == o.templates.end()) o.output_template = defaulted(kDefaultTemplate);
        if (o.templates.find("chapter") == o.templates.end()) o.templates["chapter"] = defaulted(kChapterTemplate);
    }
    for (const std::string &p : read_list(in->output_paths, in->output_path_count, "output_paths")) {
        auto [keys, value] = split_typed(p, true);
        for (const std::string &k : keys) {
            if (k == "home") o.output_dir = value;
            else o.paths[k] = value;
        }
    }
    if (in->convert_subs && std::strcmp(in->convert_subs, "none") != 0) {
        o.convert_subs = in->convert_subs;
        if (!pp::valid_subtitle_format(o.convert_subs)) {
            throw Error(MMRL_ERR_INVALID_ARGUMENT, "invalid subtitle format \"" + o.convert_subs + "\" given");
        }
    }
    if (in->convert_thumbnails && std::strcmp(in->convert_thumbnails, "none") != 0) {
        o.convert_thumbnails = in->convert_thumbnails;
        if (!pp::valid_thumbnail_format(o.convert_thumbnails)) {
            throw Error(MMRL_ERR_INVALID_ARGUMENT, "invalid thumbnail format \"" + o.convert_thumbnails + "\" given");
        }
    }
    if (in->ffmpeg_location) o.ffmpeg_location = in->ffmpeg_location;
    for (const std::string &a : read_list(in->postprocessor_args, in->postprocessor_args_count, "postprocessor_args")) {
        pp::add_postprocessor_args(o.pp_args, a);
    }
    pp::finish_postprocessor_args(o.pp_args);
    return o;
}

TemplateOptions template_options(const Options &o) {
    TemplateOptions t;
    t.restrict_filenames = (o.flags & MMRL_DOWNLOAD_RESTRICT_FILENAMES) != 0;
    t.windows_filenames = (o.flags & MMRL_DOWNLOAD_WINDOWS_FILENAMES) != 0;
    t.no_windows_filenames = (o.flags & MMRL_DOWNLOAD_NO_WINDOWS_FILENAMES) != 0;
    t.na_placeholder = o.na_placeholder;
    return t;
}

bool windows_names(const Options &o) {
#ifdef _WIN32
    (void)o;
    return true;
#else
    return (o.flags & MMRL_DOWNLOAD_WINDOWS_FILENAMES) != 0;
#endif
}

OutputNaming naming_of(const Options &o) {
    OutputNaming n;
    n.templates = o.templates;
    n.templates["default"] = o.output_template;
    n.home = o.output_dir;
    n.paths = o.paths;
    n.template_options = template_options(o);
    n.windows = windows_names(o);
    n.trim_file_name = o.trim_file_name;
    return n;
}

/* yt-dlp's prepare_filename for the video ("") or its temporary file ("temp"). */
std::string prepare_filename(const Value &info, const Options &o, const std::string &type = "") {
    std::string name = prepare_output_filename(info, type, naming_of(o));
    if (name.empty()) throw Error(MMRL_ERR_INVALID_ARGUMENT, "the output template gave an empty file name");
    if (name == "-") throw Error(MMRL_ERR_INVALID_ARGUMENT, "MMRL cannot download to standard output");
    return name;
}

/* os.path.splitext on the last path part. */
std::pair<std::string, std::string> split_ext(const std::string &path) {
    std::size_t sep = path.find_last_of("/\\");
    std::size_t base = sep == std::string::npos ? 0 : sep + 1;
    std::size_t dot = path.rfind('.');
    if (dot == std::string::npos || dot <= base) return {path, ""};
    /* A leading dot (".bashrc") is not an extension, nor are dots before it. */
    bool all_dots = true;
    for (std::size_t i = base; i < dot; ++i) all_dots = all_dots && path[i] == '.';
    if (all_dots) return {path, ""};
    return {path.substr(0, dot), path.substr(dot)};
}

/* yt-dlp names each stream of a merge "<name>.f<format_id>.<ext>". */
std::string stream_filename(const std::string &final_name, const std::string &merged_ext, const std::string &stream_ext,
                            const std::string &format_id) {
    /* correct_ext: swap the extension for the stream's when it is the merged one. */
    auto [stem, ext] = split_ext(final_name);
    std::string corrected = (ext.size() > 1 && ext.substr(1) == merged_ext ? stem : final_name) + "." + stream_ext;
    /* prepend_extension(name, "f" + id, stream_ext). */
    auto [stem2, ext2] = split_ext(corrected);
    if (ext2.size() > 1 && ext2.substr(1) == stream_ext) return stem2 + ".f" + format_id + ext2;
    return corrected + ".f" + format_id;
}

/* ---- One download job ---- */

struct Cancelled {};

/* How yt-dlp's downloader starts a failed request's message; the command prints it as yt-dlp does. */
const std::string kGotError = MMRL_DOWNLOAD_GOT_ERROR;
/* yt-dlp's _TEST_FILE_SIZE: what --test downloads of a file. */
constexpr unsigned long long kTestFileSize = 10241;

std::string http_error(int status);
bool retryable_status(int status);

std::optional<FileError> replace_file(const fs::path &from, const fs::path &to, const std::string &from_name,
                                      const std::string &to_name);

class Job {
public:
    Job(mmrl_instance &instance, const Options &options) : inst_(instance), opt_(options) {
        if (instance.fetcher.builtin) {
            transport_ = instance.transport;
            transport_.timeout_ms = 0;
            transport_.stall_timeout_ms = options.stall_timeout_ms;
        }
    }

    void download_stream(const MediaCandidate &media, const std::string &filename, std::size_t stream, std::size_t streams,
                         bool live, std::vector<std::string> &files);

    void begin(const std::string &filename, std::size_t stream, std::size_t streams);
    /* Reports a file that is already there. */
    void found(const std::string &filename);
    bool real_download() const { return real_download_; }
    /* A file was given up on for --min-filesize or --max-filesize. */
    bool aborted() const { return aborted_; }
    /* A subtitle or thumbnail, held in memory. */
    ExtraResponse fetch_extra(const std::string &url, const Value *http_headers);
    /* A HEAD request, as yt-dlp's urlopen(HEADRequest(url)): nothing when it answered, else the error's text. */
    std::optional<std::string> head_error(const std::string &url);
    /* A subtitle, written to filename as yt-dlp's downloader writes it, with progress. */
    ExtraResponse download_subtitle(const std::string &url, const Value *http_headers, const std::string &filename);

private:
    struct Response {
        int status = 0;
        std::string final_url;
        std::vector<std::pair<std::string, std::string>> headers;
        std::string body;
    };

    mmrl_status fetch(const std::string &url, const std::vector<std::pair<std::string, std::string>> &request_headers,
                      mmrl_fetch_sink &sink);
    /* status, when given, gets the HTTP status, or 0 when no response came. throttle: a fragment, which
       --throttled-rate checks on its own as yt-dlp's fragment downloader does. */
    std::string fetch_body(const std::string &url, std::size_t max_bytes,
                           std::optional<std::pair<long long, long long>> range = std::nullopt,
                           std::optional<std::string> *last_modified = nullptr, int *status = nullptr,
                           bool throttle = false);
    /* try_utime: gives the file the Last-Modified time; the time, or nothing when there is none. */
    std::optional<long long> update_time(const std::string &filename, const std::optional<std::string> &last_modified);

    void http(const std::string &url, const std::string &filename,
              const std::vector<std::pair<std::string, std::string>> &request_headers = {});
    void fragments(const MediaCandidate &media, const std::string &filename, bool live);
    const Value *info_ = nullptr; /* The download's info, for an mhtml document's title and origin. */

public:
    void set_info(const Value *info) { info_ = info; }

private:

public:
    /* yt-dlp's FFmpegFD: inputs in one ffmpeg run (several are merged), cut to info's section if it has one.
       stream and streams are for the progress reports. */
    void ffmpeg_download(const std::vector<const MediaCandidate *> &inputs, const Value &info, const std::string &filename,
                         bool live, std::size_t stream = 0, std::size_t streams = 1);
    void warn(const std::string &line) const { say(line, MMRL_LOG_WARNING); }
    /* yt-dlp's ExternalFD for aria2c, curl, wget, axel and httpie: one plain HTTP format. */
    void external_download(const ExternalTool &tool, const MediaCandidate &media, const Value &info,
                           const std::string &filename, std::size_t stream, std::size_t streams);

private:

    void report(mmrl_progress_status status, bool force);
    /*
     * yt-dlp's RetryManager.report_retry for the downloader: attempt count
     * (from 1) failed with e. Says so and waits when another try is left;
     * past the last one, a fatal failure throws and any other returns false.
     */
    bool report_retry(const std::string &e, unsigned int count, unsigned int retries, const mmrl_retry_sleep &sleep,
                      const std::string &suffix = "", bool fatal = true) const;
    /* A fragment over HTTP, retried as yt-dlp's HttpFD retries it; nothing when those retries ran out. */
    std::optional<std::string> fragment_body(const std::string &url, std::size_t max_bytes,
                                             std::optional<std::pair<long long, long long>> range,
                                             std::optional<std::string> *last_modified);
    /*
     * yt-dlp's wrap_file_access: op is tried again, saying so, while it fails
     * with EACCES or EINVAL and --file-access-retries are left. Nothing when it
     * worked; else the error, which says how many retries it gave up after
     * when the operation is not fatal.
     */
    std::optional<std::string> file_access(const char *action, bool fatal,
                                           const std::function<std::optional<FileError>()> &op) const;
    /* try_rename: a rename the system keeps refusing is an error. */
    void move_into_place(const fs::path &from, const fs::path &to, const std::string &from_name,
                         const std::string &to_name) const;
    void say(const std::string &line, mmrl_log_level level = MMRL_LOG_INFO) const {
        if (!opt_.log) return;
        std::lock_guard<std::mutex> lock(log_mutex_); /* Fragments fetched at once (-N) all report. */
        opt_.log(opt_.log_user_data, level, line.c_str());
    }

    mmrl_instance &inst_;
    bool real_download_ = false;
    const Options &opt_;
    TransportConfig transport_;
    mutable std::mutex log_mutex_;
    bool aborted_ = false;

    /* Progress for the file being written. */
    mmrl_progress progress_{};
    std::string progress_name_;
    Clock::time_point started_{};
    Clock::time_point last_report_{};
    unsigned long long session_bytes_ = 0; /* Fetched in this call, for speed and the rate limit. */
    std::optional<Clock::time_point> throttle_start_; /* --throttled-rate: since when the speed is below it. */
    const HeaderList *stream_headers_ = nullptr;       /* The http_headers of the format being downloaded. */
};

mmrl_status Job::fetch(const std::string &url, const std::vector<std::pair<std::string, std::string>> &request_headers,
                       mmrl_fetch_sink &sink) {
    if (!inst_.fetcher.fetch) {
        throw Error(MMRL_ERR_FETCH, "no fetch callback was given and this build has no built-in transport");
    }
    std::optional<Url> parsed = parse_media_url(url);
    if (!parsed) throw Error(MMRL_ERR_FETCH, "cannot download from " + url + ": not an http(s), file: or data: URL");
    parsed->has_fragment = false;
    parsed->fragment.clear();
    std::string target = wire_url(parsed->str());
    /* HttpFD and the fragment downloaders: HTTPHeaderDict({'Accept-Encoding': 'identity'}, info['http_headers']),
       then the request's own (a Range, say). */
    HeaderList headers{{"Accept-Encoding", "identity"}};
    if (stream_headers_) header_update(headers, *stream_headers_);
    header_update(headers, request_headers);
    std::sort(headers.begin(), headers.end());
    sink.request_headers = std::move(headers);
    void *user_data = inst_.fetcher.builtin ? static_cast<void *>(&transport_) : inst_.fetcher.user_data;
    return perform_fetch(inst_.fetcher, user_data, target, sink);
}

/* A small response held in memory: a playlist, a key or a fragment. Throws Error on failure. */
std::optional<long long> Job::update_time(const std::string &filename, const std::optional<std::string> &last_modified) {
    if (!(opt_.flags & MMRL_DOWNLOAD_UPDATE_TIME) || !last_modified) return std::nullopt;
    std::error_code ec;
    if (!fs::is_regular_file(path_from_utf8(filename), ec)) return std::nullopt;
    std::optional<long long> when = parse_rfc2822_time(*last_modified);
    if (!when || *when == 0) return std::nullopt;
    set_file_mtime(filename, static_cast<double>(*when), ec);
    return when;
}

std::string Job::fetch_body(const std::string &url, std::size_t max_bytes, std::optional<std::pair<long long, long long>> range,
                            std::optional<std::string> *last_modified, int *http_status, bool throttle) {
    mmrl_fetch_sink sink;
    sink.max_bytes = max_bytes;
    std::vector<std::pair<std::string, std::string>> headers;
    if (range) headers.emplace_back("Range", "bytes=" + std::to_string(range->first) + "-" + std::to_string(range->second - 1));
    if (http_status) *http_status = 0;
    bool throttled = false;
    const Clock::time_point start = Clock::now();
    std::optional<Clock::time_point> slow_since;
    if (throttle && opt_.throttled_rate) {
        /* HttpFD's check, for this one response: below the limit for 3 seconds stops it. */
        sink.writer = [&](const void *data, std::size_t size) -> mmrl_status {
            if (size > max_bytes - sink.body.size()) {
                sink.body.append(static_cast<const char *>(data), max_bytes - sink.body.size());
                sink.overflow = true;
                return MMRL_ERR_LIMIT;
            }
            sink.body.append(static_cast<const char *>(data), size);
            std::optional<std::string> cl = sink.status >= 200 && sink.status <= 299 ? header(sink, "content-length") : std::nullopt;
            std::optional<unsigned long long> total = cl ? parse_ull(*cl) : std::nullopt;
            if (total && sink.body.size() >= *total) return MMRL_OK;
            const Clock::time_point now = Clock::now();
            const double took = std::chrono::duration<double>(now - start).count();
            const double speed = took > 0 ? static_cast<double>(sink.body.size()) / took : 0;
            if (speed > 0 && speed < static_cast<double>(opt_.throttled_rate)) {
                if (!slow_since) {
                    slow_since = now;
                } else if (now - *slow_since > std::chrono::seconds(3)) {
                    throttled = true;
                    return MMRL_ERR_LIMIT;
                }
            } else if (speed > 0) {
                slow_since.reset();
            }
            return MMRL_OK;
        };
    }
    mmrl_status status = fetch(url, headers, sink);
    if (throttled) throw Error(MMRL_ERR_THROTTLED, "The download speed is below throttle limit");
    if (sink.overflow) throw Error(MMRL_ERR_LIMIT, "the response from " + url + " is too large");
    if (status == MMRL_OK && http_status) *http_status = sink.status;
    if (status != MMRL_OK) {
        throw Error(MMRL_ERR_FETCH, "fetching " + url + " failed" + (sink.error.empty() ? "" : ": " + sink.error));
    }
    if (sink.status < 200 || sink.status > 299) {
        throw Error(MMRL_ERR_FETCH, http_error(sink.status));
    }
    if (last_modified) *last_modified = header(sink, "last-modified");
    if (range && sink.status == 200) {
        /* The server sent the whole file: cut out the range, as a client must. */
        if (static_cast<unsigned long long>(range->second) > sink.body.size()) {
            throw Error(MMRL_ERR_FETCH, "the server ignored the byte range for " + url);
        }
        return sink.body.substr(static_cast<std::size_t>(range->first), static_cast<std::size_t>(range->second - range->first));
    }
    return std::move(sink.body);
}

std::vector<std::pair<std::string, std::string>> header_list(const Value *http_headers) {
    std::vector<std::pair<std::string, std::string>> headers;
    if (http_headers && http_headers->type() == Value::Type::Object) {
        for (const auto &h : http_headers->members()) {
            if (h.second.is_string()) headers.emplace_back(h.first, h.second.as_string());
        }
    }
    return headers;
}

double retry_delay(const mmrl_retry_sleep &s, unsigned int n) {
    double d;
    switch (s.kind) {
    case MMRL_RETRY_SLEEP_LINEAR: d = s.start + s.step * n; break;
    case MMRL_RETRY_SLEEP_EXP: d = s.start * std::pow(s.step, static_cast<double>(n)); break;
    default: return 0;
    }
    return s.limit >= 0 ? std::min(d, s.limit) : d;
}

bool Job::report_retry(const std::string &e, unsigned int count, unsigned int retries, const mmrl_retry_sleep &sleep,
                       const std::string &suffix, bool fatal) const {
    if (count > retries) {
        if (!fatal) return false;
        throw Error(MMRL_ERR_DOWNLOAD, kGotError + (count > 1 ? e + ". Giving up after " + std::to_string(count - 1) + " retries" : e));
    }
    say(kGotError + e + ". Retrying" + (suffix.empty() ? "" : " " + suffix) + " (" + std::to_string(count) + "/" +
        std::to_string(retries) + ")...");
    double delay = retry_delay(sleep, count - 1);
    if (delay != 0) {
        char buf[64];
        std::snprintf(buf, sizeof buf, "%.2f", delay);
        say(std::string("Sleeping ") + buf + " seconds ...");
        if (delay > 0) std::this_thread::sleep_for(std::chrono::duration<double>(delay));
    }
    return true;
}

std::optional<std::string> Job::file_access(const char *action, bool fatal,
                                            const std::function<std::optional<FileError>()> &op) const {
    for (unsigned int count = 1;; ++count) {
        std::optional<FileError> e = op();
        if (!e) return std::nullopt;
        const bool again = e->err == EACCES || e->err == EINVAL;
        const unsigned int retries = again ? opt_.file_access_retries : 0;
        const unsigned int n = again ? count : 1;
        if (n > retries) {
            if (fatal || n == 1) return e->text;
            return e->text + ". Giving up after " + std::to_string(n - 1) + " retries";
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        say(std::string("[download] Unable to ") + action + " file: " + e->text + ". Retrying (" + std::to_string(n) + "/" +
            std::to_string(retries) + ")...");
        double delay = retry_delay(opt_.retry_sleep_file_access, n - 1);
        if (delay != 0) {
            char buf[64];
            std::snprintf(buf, sizeof buf, "%.2f", delay);
            say(std::string("Sleeping ") + buf + " seconds ...");
            if (delay > 0) std::this_thread::sleep_for(std::chrono::duration<double>(delay));
        }
    }
}

void Job::move_into_place(const fs::path &from, const fs::path &to, const std::string &from_name,
                          const std::string &to_name) const {
    if (from == to) return;
    if (std::optional<std::string> err =
            file_access("rename", false, [&] { return replace_file(from, to, from_name, to_name); })) {
        throw Error(MMRL_ERR_IO, "Unable to rename file: " + *err);
    }
}

std::optional<std::string> Job::fragment_body(const std::string &url, std::size_t max_bytes,
                                              std::optional<std::pair<long long, long long>> range,
                                              std::optional<std::string> *last_modified) {
    for (unsigned int count = 1;; ++count) {
        int status = 0;
        try {
            return fetch_body(url, max_bytes, range, last_modified, &status, true);
        } catch (const Error &e) {
            if (e.status() == MMRL_ERR_LIMIT || e.status() == MMRL_ERR_THROTTLED) throw;
            /* HttpFD retries server errors and failed connections; any other error goes to the fragment's retries. */
            if (status != 0 && !retryable_status(status)) throw;
            if (count > opt_.retries) {
                std::string msg = e.what();
                if (count > 1) msg += ". Giving up after " + std::to_string(count - 1) + " retries";
                say(kGotError + msg, MMRL_LOG_ERROR);
                return std::nullopt;
            }
            report_retry(e.what(), count, opt_.retries, opt_.retry_sleep_http);
        }
    }
}

ExtraResponse Job::download_subtitle(const std::string &url, const Value *http_headers, const std::string &filename) {
    ExtraResponse r;
    begin(filename, 0, 1);
    try {
        http(url, filename, header_list(http_headers));
        r.status = 200;
        r.written = true;
    } catch (const Error &e) {
        r.error = e.what();
    }
    return r;
}

ExtraResponse Job::fetch_extra(const std::string &url, const Value *http_headers) {
    ExtraResponse r;
    std::vector<std::pair<std::string, std::string>> headers = header_list(http_headers);
    mmrl_fetch_sink sink;
    sink.max_bytes = 256u * 1024u * 1024u;
    try {
        mmrl_status status = fetch(url, headers, sink);
        if (sink.overflow) {
            r.error = "the response from " + url + " is too large";
        } else if (status != MMRL_OK) {
            r.error = sink.error.empty() ? "the request failed" : sink.error;
        } else {
            r.status = sink.status;
            r.body = std::move(sink.body);
        }
    } catch (const Error &e) {
        r.error = e.what();
    }
    return r;
}

std::optional<std::string> Job::head_error(const std::string &url) {
    mmrl_fetch_sink sink;
    sink.method = "HEAD";
    sink.max_bytes = 64u * 1024u;
    mmrl_status status;
    try {
        status = fetch(url, {}, sink);
    } catch (const Error &e) {
        return std::string(e.what());
    }
    if (status != MMRL_OK) return sink.error.empty() ? std::string("the request failed") : sink.error;
    if (sink.status >= 400) return http_error(sink.status);
    return std::nullopt;
}

void Job::begin(const std::string &filename, std::size_t stream, std::size_t streams) {
    progress_ = mmrl_progress{};
    progress_.struct_size = sizeof progress_;
    progress_name_ = filename;
    progress_.filename = progress_name_.c_str();
    progress_.stream_index = stream;
    progress_.stream_count = streams;
    progress_.speed = -1;
    progress_.eta = -1;
    started_ = Clock::now();
    last_report_ = Clock::time_point{};
    session_bytes_ = 0;
    throttle_start_.reset();
}

void Job::report(mmrl_progress_status status, bool force) {
    Clock::time_point now = Clock::now();
    if (!force && now - last_report_ < std::chrono::milliseconds(100)) return;
    last_report_ = now;
    progress_.status = status;
    progress_.elapsed = std::chrono::duration<double>(now - started_).count();
    progress_.speed = progress_.elapsed > 0.05 ? static_cast<double>(session_bytes_) / progress_.elapsed : -1;
    unsigned long long total = progress_.total_bytes ? progress_.total_bytes : progress_.total_bytes_estimate;
    progress_.eta = (progress_.speed > 0 && total >= progress_.downloaded_bytes)
                        ? static_cast<double>(total - progress_.downloaded_bytes) / progress_.speed
                        : -1;
    if (status != MMRL_PROGRESS_DOWNLOADING) progress_.eta = 0;
    if (opt_.progress && opt_.progress(opt_.progress_user_data, &progress_) != 0) throw Cancelled{};
}

/* ---- Files ---- */

unsigned long long file_size_or_zero(const fs::path &p) {
    std::error_code ec;
    auto size = fs::file_size(p, ec);
    return ec ? 0 : static_cast<unsigned long long>(size);
}

void remove_quietly(const fs::path &p) {
    std::error_code ec;
    fs::remove(p, ec);
}

/* Opens out, keeping the errno the system gave when it can't. */
std::optional<FileError> open_out(std::ofstream &out, const fs::path &path, std::ios::openmode mode, const std::string &name) {
    if (out.is_open()) out.close();
    out.clear();
    errno = 0;
    out.open(path, mode);
    if (out) return std::nullopt;
    return os_error(errno ? errno : EIO, name);
}

/* rename, or on Windows, where rename won't replace a file, remove and rename. */
std::optional<FileError> replace_file(const fs::path &from, const fs::path &to, const std::string &from_name,
                                      const std::string &to_name) {
    std::error_code ec;
    fs::rename(from, to, ec);
    if (ec) {
        std::error_code ignored;
        fs::remove(to, ignored);
        fs::rename(from, to, ec);
    }
    if (!ec) return std::nullopt;
    return os_error(errno_of(ec), from_name, &to_name);
}

/* The folder for filename, made as yt-dlp's _ensure_dir_exists makes it. */
void ensure_parent(const std::string &filename) {
    if (std::optional<std::string> err = make_parent_dirs(filename)) throw Error(MMRL_ERR_IO, "Unable to create directory: " + *err);
}

/* ---- HTTP ---- */

bool retryable_status(int status) { return status >= 500 && status <= 599; } /* As yt-dlp's HttpFD. */

/* yt-dlp's HTTPError text: "HTTP Error 404: Not Found", with Python's reason phrases. */
std::string http_error(int status) {
    static const std::pair<int, const char *> phrases[] = {
        {400, "Bad Request"}, {401, "Unauthorized"}, {402, "Payment Required"}, {403, "Forbidden"},
        {404, "Not Found"}, {405, "Method Not Allowed"}, {406, "Not Acceptable"}, {407, "Proxy Authentication Required"},
        {408, "Request Timeout"}, {409, "Conflict"}, {410, "Gone"}, {411, "Length Required"},
        {412, "Precondition Failed"}, {413, "Content Too Large"}, {414, "URI Too Long"}, {415, "Unsupported Media Type"},
        {416, "Range Not Satisfiable"}, {417, "Expectation Failed"}, {418, "I'm a Teapot"}, {421, "Misdirected Request"},
        {422, "Unprocessable Content"}, {423, "Locked"}, {424, "Failed Dependency"}, {425, "Too Early"},
        {426, "Upgrade Required"}, {428, "Precondition Required"}, {429, "Too Many Requests"},
        {431, "Request Header Fields Too Large"}, {451, "Unavailable For Legal Reasons"},
        {500, "Internal Server Error"}, {501, "Not Implemented"}, {502, "Bad Gateway"}, {503, "Service Unavailable"},
        {504, "Gateway Timeout"}, {505, "HTTP Version Not Supported"}, {506, "Variant Also Negotiates"},
        {507, "Insufficient Storage"}, {508, "Loop Detected"}, {510, "Not Extended"},
        {511, "Network Authentication Required"},
    };
    std::string text = "HTTP Error " + std::to_string(status) + ":";
    for (const auto &p : phrases) {
        if (p.first == status) return text + " " + p.second;
    }
    return text;
}

void Job::http(const std::string &url, const std::string &filename,
               const std::vector<std::pair<std::string, std::string>> &request_headers) {
    const bool use_part = !(opt_.flags & MMRL_DOWNLOAD_NO_PART);
    const fs::path final_path = path_from_utf8(filename);
    const fs::path part_path = use_part ? path_from_utf8(filename + ".part") : final_path;
    const std::string part_name = use_part ? filename + ".part" : filename;
    ensure_parent(filename);
    if (opt_.flags & MMRL_DOWNLOAD_NO_CONTINUE) remove_quietly(part_path);

    unsigned long long resume = file_size_or_zero(part_path);
    if (resume > 0) say("[download] Resuming download at byte " + std::to_string(resume));
    std::optional<unsigned long long> total;
    unsigned int failures = 0;
    /* --test: one request for the next 10241 bytes, as yt-dlp's _TEST_FILE_SIZE. */
    const bool test = (opt_.flags & MMRL_DOWNLOAD_TEST) != 0;
    const unsigned long long chunk_size = test ? kTestFileSize : opt_.chunk_size;
    bool chunking = chunk_size > 0;
    std::optional<std::string> last_modified;

    for (;;) {
        progress_.downloaded_bytes = resume;
        if (total && resume >= *total) break;

        /* What to ask for: everything from resume, or the next chunk. */
        std::optional<unsigned long long> range_end;
        if (chunking) range_end = resume + chunk_size - 1;
        if (total && range_end && *range_end >= *total) range_end = *total - 1;
        bool ranged = resume > 0 || range_end.has_value();

        std::vector<std::pair<std::string, std::string>> headers = request_headers;
        if (ranged) {
            headers.emplace_back("Range", "bytes=" + std::to_string(resume) + "-" + (range_end ? std::to_string(*range_end) : ""));
        }

        mmrl_fetch_sink sink;
        std::ofstream out;
        bool started = false;      /* The response was accepted and the file opened. */
        bool restart = false;      /* The server sent the whole file: write it from the start. */
        bool range_done = false;   /* 416 for a file that is already complete. */
        bool mismatch = false;     /* 206 for another range than asked: the partial file can't be trusted. */
        bool test_full = false;    /* --test: the server ignored the range and the test size is in. */
        bool throttled = false;    /* --throttled-rate: the speed stayed below it for 3 seconds. */
        std::string size_abort;    /* --min-filesize or --max-filesize: yt-dlp's message. */
        const unsigned long long test_end = resume + kTestFileSize;
        unsigned long long got = 0;
        std::optional<unsigned long long> response_total;
        std::string reject; /* Why the response was not used. */

        sink.writer = [&](const void *data, std::size_t size) -> mmrl_status {
            if (!started) {
                started = true;
                int status = sink.status;
                if (status == 206 && ranged) {
                    std::optional<std::string> cr = header(sink, "content-range");
                    ContentRange range = cr ? parse_content_range(*cr) : ContentRange{};
                    if (!range.start || *range.start != resume) {
                        mismatch = true;
                        reject = "the server sent a different byte range";
                        return MMRL_ERR_FETCH;
                    }
                    if (range.total) response_total = range.total;
                } else if (status >= 200 && status <= 299) {
                    if (ranged && resume > 0) restart = true;
                    if (ranged) chunking = false; /* The server ignores ranges: take it in one go. */
                    if (std::optional<std::string> cl = header(sink, "content-length")) response_total = parse_ull(*cl);
                } else {
                    reject = http_error(status);
                    return MMRL_ERR_FETCH;
                }
                if (restart) resume = 0;
                last_modified = header(sink, "last-modified");
                if (test) {
                    /* yt-dlp counts the test size as the file's, also when the server sends more. */
                    unsigned long long left = response_total && sink.status != 206 ? *response_total : 0;
                    if (sink.status == 206) left = response_total ? *response_total - std::min(*response_total, resume) : 0;
                    response_total = resume + (left && left < kTestFileSize ? left : kTestFileSize);
                }
                if (response_total) {
                    /* yt-dlp's downloader gives up on the file, with no error, before writing anything. */
                    const std::string n = std::to_string(*response_total);
                    if (opt_.min_filesize && *response_total < opt_.min_filesize) {
                        size_abort = "\r[download] File is smaller than min-filesize (" + n + " bytes < " +
                                     std::to_string(opt_.min_filesize) + " bytes). Aborting.";
                        return MMRL_ERR_LIMIT;
                    }
                    if (opt_.max_filesize && *response_total > opt_.max_filesize) {
                        size_abort = "\r[download] File is larger than max-filesize (" + n + " bytes > " +
                                     std::to_string(opt_.max_filesize) + " bytes). Aborting.";
                        return MMRL_ERR_LIMIT;
                    }
                    progress_.total_bytes = *response_total;
                }
                const std::ios::openmode mode = std::ios::binary | (restart || resume == 0 ? std::ios::trunc : std::ios::app);
                if (std::optional<std::string> err = file_access("open", true, [&] { return open_out(out, part_path, mode, part_name); })) {
                    reject = "unable to open for writing: " + *err;
                    return MMRL_ERR_IO;
                }
                progress_.downloaded_bytes = resume;
            }
            if (test && resume + got + size >= test_end) {
                size = static_cast<std::size_t>(test_end - resume - got);
                test_full = true;
            }
            out.write(static_cast<const char *>(data), static_cast<std::streamsize>(size));
            if (!out) {
                reject = "cannot write " + filename;
                return MMRL_ERR_IO;
            }
            got += size;
            if (test_full) {
                progress_.downloaded_bytes = resume + got;
                return MMRL_ERR_LIMIT; /* Enough: stop the transfer. */
            }
            session_bytes_ += size;
            progress_.downloaded_bytes = resume + got;
            try {
                report(MMRL_PROGRESS_DOWNLOADING, false);
            } catch (const Cancelled &) {
                return MMRL_ERR_CANCELLED;
            }
            if (opt_.rate_limit) {
                double should = static_cast<double>(session_bytes_) / static_cast<double>(opt_.rate_limit);
                double took = std::chrono::duration<double>(Clock::now() - started_).count();
                if (should > took) std::this_thread::sleep_for(std::chrono::duration<double>(std::min(should - took, 5.0)));
            }
            if (opt_.throttled_rate && !(response_total && resume + got >= *response_total)) {
                /* As yt-dlp: the average speed since the start must stay below the limit for 3 seconds. */
                const Clock::time_point now = Clock::now();
                const double took = std::chrono::duration<double>(now - started_).count();
                const double speed = took > 0 ? static_cast<double>(session_bytes_) / took : 0;
                if (speed > 0 && speed < static_cast<double>(opt_.throttled_rate)) {
                    if (!throttle_start_) {
                        throttle_start_ = now;
                    } else if (now - *throttle_start_ > std::chrono::seconds(3)) {
                        throttled = true;
                        return MMRL_ERR_LIMIT; /* Stop the transfer. */
                    }
                } else if (speed > 0) {
                    throttle_start_.reset();
                }
            }
            return MMRL_OK;
        };

        mmrl_status status = fetch(url, headers, sink);
        out.close();
        if (throttled) throw Error(MMRL_ERR_THROTTLED, "The download speed is below throttle limit");
        if (test_full) {
            resume += got;
            total = resume;
            break;
        }
        if (!size_abort.empty()) {
            say(size_abort);
            aborted_ = true;
            return;
        }
        if (status == MMRL_ERR_CANCELLED || sink.write_status == MMRL_ERR_CANCELLED) throw Cancelled{};
        if (sink.write_status == MMRL_ERR_LIMIT) throw Error(MMRL_ERR_LIMIT, reject + ": " + url);
        if (sink.write_status == MMRL_ERR_IO) throw Error(MMRL_ERR_IO, reject);
        if (mismatch) {
            report_retry(reject, ++failures, opt_.retries, opt_.retry_sleep_http);
            remove_quietly(part_path);
            resume = 0;
            total.reset();
            chunking = false;
            continue;
        }

        if (status == MMRL_OK && !started) {
            /* No body: an empty file, a 416 or an error status. */
            if (sink.status == 416 && resume > 0) {
                std::optional<std::string> cr = header(sink, "content-range");
                ContentRange range = cr ? parse_content_range(*cr) : ContentRange{};
                if (range.total && *range.total == resume) {
                    range_done = true;
                } else {
                    /* The partial file doesn't fit the server's: start over. */
                    remove_quietly(part_path);
                    resume = 0;
                    total.reset();
                    continue;
                }
            } else if (sink.status >= 200 && sink.status <= 299) {
                /* An empty body: an empty file, or nothing left to fetch. */
                std::ofstream touch(part_path, std::ios::binary | std::ios::app);
                if (!touch) throw Error(MMRL_ERR_IO, "cannot write " + filename);
                total = resume;
                break;
            } else {
                reject = http_error(sink.status);
            }
        }

        if (range_done) break;
        if (started && sink.write_status == MMRL_OK) {
            resume += got;
            if (response_total) total = *response_total;
            if (status == MMRL_OK) {
                failures = 0;
                if (!total) break;                    /* No size given: whatever came is the file. */
                if (resume >= *total) break;
                if (test) {
                    total = resume; /* --test: the first request is all. */
                    break;
                }
                if (chunking) continue;               /* Next chunk. */
                /* Short body: fall through and retry from where it stopped. */
                reject = "the connection closed early";
            }
        }
        bool can_retry = reject.empty() || reject.rfind("HTTP ", 0) != 0 || retryable_status(sink.status);
        std::string why = !reject.empty() ? reject : !sink.error.empty() ? sink.error : mmrl_status_string(status);
        if (!can_retry) {
            /* An HTTP error reads as yt-dlp's does; anything else says which URL failed. */
            if (reject.rfind("HTTP Error ", 0) == 0) throw Error(MMRL_ERR_FETCH, reject);
            throw Error(MMRL_ERR_FETCH, "downloading " + url + " failed: " + why);
        }
        report_retry(why, ++failures, opt_.retries, opt_.retry_sleep_http);
        resume = file_size_or_zero(part_path);
    }

    if (total && file_size_or_zero(part_path) != *total) {
        throw Error(MMRL_ERR_FETCH, "the download of " + url + " has the wrong size");
    }
    progress_.downloaded_bytes = file_size_or_zero(part_path);
    if (!progress_.total_bytes) progress_.total_bytes = progress_.downloaded_bytes;
    move_into_place(part_path, final_path, part_name, filename);
    update_time(filename, last_modified); /* yt-dlp keeps the time on the downloader's copy of the info only. */
    report(MMRL_PROGRESS_FINISHED, true);
}

/* ---- Fragments ---- */

struct FragmentSpec {
    std::string url;
    std::optional<std::pair<long long, long long>> range;
    std::string method = "NONE"; /* HLS: "AES-128" to decrypt. */
    std::string key_uri;
    std::optional<std::string> iv;
    long long media_sequence = 0;
    bool is_init = false;
    std::optional<double> duration;
};

/* The .ytdl file beside a .part: how many fragments are in it (yt-dlp's own format). */
struct FragmentState {
    long long index = 0;
    unsigned long long part_size = 0;
    std::string mime_boundary; /* mhtml: the boundary of the parts written so far (yt-dlp's extra_state). */
};

std::optional<FragmentState> read_state(const fs::path &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return std::nullopt;
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    Value root;
    if (!read_json(text, root) || !root.is_object()) return std::nullopt;
    const Value *dl = root.find("downloader");
    if (!dl || !dl->is_object()) return std::nullopt;
    const Value *current = dl->find("current_fragment");
    const Value *index = current && current->is_object() ? current->find("index") : nullptr;
    if (!index || !index->is_number()) return std::nullopt;
    FragmentState s;
    s.index = static_cast<long long>(index->as_double());
    if (s.index < 0) return std::nullopt;
    if (const Value *extra = dl->find("extra_state"); extra && extra->is_object()) {
        if (const Value *b = extra->find("mime_boundary"); b && b->is_string()) s.mime_boundary = b->as_string();
    }
    return s;
}

std::optional<FileError> write_state(const fs::path &path, const FragmentState &s, const std::string &name) {
    /* json.dumps of yt-dlp's _write_ytdl_file, so either program can resume the other's download. */
    std::string extra = s.mime_boundary.empty()
                            ? std::string("{}")
                            : "{\"header_written\": true, \"mime_boundary\": \"" + s.mime_boundary + "\"}";
    std::string text = "{\"downloader\": {\"current_fragment\": {\"index\": " + std::to_string(s.index) +
                       "}, \"extra_state\": " + extra + "}}";
    std::ofstream out;
    if (std::optional<FileError> e = open_out(out, path, std::ios::binary | std::ios::trunc, name)) return e;
    out << text;
    if (!out) return os_error(errno ? errno : EIO, name);
    return std::nullopt;
}

std::string iv_for(const FragmentSpec &f) {
    if (f.iv) return *f.iv;
    /* struct.pack('>8xq', media_sequence) */
    std::string iv(16, '\0');
    auto seq = static_cast<unsigned long long>(f.media_sequence);
    for (int i = 0; i < 8; ++i) iv[static_cast<std::size_t>(15 - i)] = static_cast<char>((seq >> (8 * i)) & 0xFF);
    return iv;
}

/*
 * Fetches fragments on a few threads, as yt-dlp's -N does, and hands the
 * results back in order. Workers run at most `window` fragments ahead of
 * the one being taken, so only that many are held in memory.
 */
template <typename Result>
class FragmentPool {
public:
    FragmentPool(unsigned int threads, std::size_t count, std::size_t window, std::function<Result(std::size_t)> work)
        : count_(count), window_(window), work_(std::move(work)), results_(count) {
        for (unsigned int i = 0; i < threads && i < count; ++i) threads_.emplace_back([this] { run(); });
    }
    ~FragmentPool() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stop_ = true;
        }
        wake_.notify_all();
        for (std::thread &t : threads_) t.join();
    }
    FragmentPool(const FragmentPool &) = delete;
    FragmentPool &operator=(const FragmentPool &) = delete;

    /* The i-th result, in order; waits for it. */
    Result take(std::size_t i) {
        std::unique_lock<std::mutex> lock(mutex_);
        done_.wait(lock, [&] { return results_[i].has_value(); });
        Result r = std::move(*results_[i]);
        results_[i].reset();
        taken_ = i + 1;
        lock.unlock();
        wake_.notify_all();
        return r;
    }

private:
    void run() {
        for (;;) {
            std::size_t i;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                wake_.wait(lock, [&] { return stop_ || next_ >= count_ || next_ < taken_ + window_; });
                if (stop_ || next_ >= count_) return;
                i = next_++;
            }
            Result r = work_(i);
            {
                std::lock_guard<std::mutex> lock(mutex_);
                results_[i] = std::move(r);
            }
            done_.notify_all();
        }
    }

    std::size_t count_;
    std::size_t window_;
    std::function<Result(std::size_t)> work_;
    std::vector<std::optional<Result>> results_;
    std::vector<std::thread> threads_;
    std::mutex mutex_;
    std::condition_variable wake_; /* For the workers. */
    std::condition_variable done_; /* For the one taking results. */
    std::size_t next_ = 0;
    std::size_t taken_ = 0;
    bool stop_ = false;
};

/* ---- yt-dlp's MhtmlFD: a storyboard's images in one MHTML document ---- */

std::string mhtml_escape_html(const std::string &text) {
    std::string out;
    for (char c : text) {
        switch (c) {
        case '&': out += "&amp;"; break;
        case '<': out += "&lt;"; break;
        case '>': out += "&gt;"; break;
        case '"': out += "&quot;"; break;
        case '\'': out += "&#39;"; break;
        default: out += c;
        }
    }
    return out;
}

struct TimeTuple {
    double hours, minutes, seconds, milliseconds;
};

/* yt-dlp's timetuple_from_msec, with Python's divmod on floats. */
TimeTuple timetuple_from_msec(double msec) {
    auto divmod = [](double a, double b) {
        double r = std::fmod(a, b);
        if (r != 0 && ((r < 0) != (b < 0))) r += b;
        return std::make_pair(std::floor((a - r) / b + 0.5), r);
    };
    auto [secs, ms] = divmod(msec, 1000);
    auto [mins, s2] = divmod(secs, 60);
    auto [hrs, m2] = divmod(mins, 60);
    return {hrs, m2, s2, ms};
}

/* Python's "%d" of a float: truncated toward zero. */
long long pd(double v) { return static_cast<long long>(v); }

std::string srt_timecode(double seconds) {
    TimeTuple t = timetuple_from_msec(seconds * 1000);
    char buf[64];
    std::snprintf(buf, sizeof buf, "%02lld:%02lld:%02lld,%03lld", pd(t.hours), pd(t.minutes), pd(t.seconds), pd(t.milliseconds));
    return buf;
}

/* yt-dlp's formatSeconds(secs, msec=True). */
std::string format_seconds_msec(double secs) {
    TimeTuple t = timetuple_from_msec(secs * 1000);
    char buf[64];
    if (pd(t.hours)) std::snprintf(buf, sizeof buf, "%lld:%02lld:%02lld", pd(t.hours), pd(t.minutes), pd(t.seconds));
    else if (pd(t.minutes)) std::snprintf(buf, sizeof buf, "%lld:%02lld", pd(t.minutes), pd(t.seconds));
    else std::snprintf(buf, sizeof buf, "%lld", pd(t.seconds));
    char out[96];
    std::snprintf(out, sizeof out, "%s.%03lld", buf, pd(t.milliseconds));
    return out;
}

/* MhtmlFD._escape_mime: an RFC 2047 encoded word from Python's quopri.encodestring(header=True)
   (binascii.b2a_qp), with its soft line breaks escaped too. */
std::string mhtml_escape_mime(const std::string &text) {
    static const char hex[] = "0123456789ABCDEF";
    const std::size_t n = text.size();
    const int max_line = 76;
    std::string qp;
    int line = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const auto c = static_cast<unsigned char>(text[i]);
        const bool last = i + 1 == n;
        const unsigned char next = last ? 0 : static_cast<unsigned char>(text[i + 1]);
        const bool quote = c > 126 || c == '=' || c == '_' ||
                           (c == '.' && line == 0 && (last || next == '\n' || next == '\r' || next == 0)) ||
                           ((c == '\t' || c == ' ') && last) ||
                           (c < 33 && c != '\r' && c != '\n' && c != '\t' && c != ' ');
        if (quote) {
            if (line + 3 >= max_line) {
                qp += "=\n";
                line = 0;
            }
            qp += '=';
            qp += hex[c >> 4];
            qp += hex[c & 15];
            line += 3;
        } else if (c == '\n' || (c == '\r' && next == '\n')) {
            /* Not in a one-line title. */
            qp += static_cast<char>(c);
            line = 0;
        } else {
            if (!last && next != '\n' && line + 1 >= max_line) {
                qp += "=\n";
                line = 0;
            }
            ++line;
            qp += c == ' ' ? '_' : static_cast<char>(c);
        }
    }
    std::string out = "=?utf-8?Q?";
    for (unsigned char c : qp) {
        if (c >= 0x20) {
            out += static_cast<char>(c);
        } else {
            char buf[4];
            std::snprintf(buf, sizeof buf, "=%02X", c);
            out += buf;
        }
    }
    return out + "?=";
}

/* yt-dlp's compat imghdr.what: the image type a fragment starts with. */
std::string mhtml_image_type(const std::string &data) {
    if (data.compare(0, 4, "RIFF") == 0 && data.size() >= 12 && data.compare(8, 4, "WEBP") == 0) return "webp";
    if (data.compare(0, 4, "\x89PNG") == 0) return "png";
    if (data.compare(0, 3, "\xFF\xD8\xFF") == 0) return "jpeg";
    if (data.compare(0, 3, "GIF") == 0) return "gif";
    return "jpeg";
}

std::string mhtml_cid(std::size_t i, const std::string &boundary) {
    return std::to_string(i) + "." + boundary + "@mmrl.invalid";
}

const char kMhtmlStylesheet[] =
    "html,body{margin:0;padding:0;height:100vh;}html{overflow-y:scroll;scroll-snap-type:y mandatory;}"
    "body{scroll-snap-type:y mandatory;display:flex;flex-flow:column;}body>figure{max-width:100vw;max-height:100vh;"
    "scroll-snap-align:center;}body>figure>figcaption{text-align:center;height:2.5em;}body>figure>img{display:block;"
    "margin:auto;max-width:100%;max-height:calc(100vh - 5em);}";

/* MhtmlFD._gen_stub: the HTML part, one figure for each image. */
std::string mhtml_stub(const std::vector<FragmentSpec> &fragments, const std::string &boundary, const std::string &title) {
    std::string out = "<!DOCTYPE html><html><head><meta name=\"generator\" content=\"mmrl " +
                      mhtml_escape_html(mmrl_version()) + "\"><title>" + mhtml_escape_html(title) + "</title><style>" +
                      kMhtmlStylesheet + "</style><body>";
    std::optional<double> t0 = 0.0;
    for (std::size_t i = 0; i < fragments.size(); ++i) {
        out += "<figure>";
        const std::optional<double> &d = fragments[i].duration;
        if (t0 && d) {
            const double t1 = *t0 + *d;
            out += "<figcaption>Slide #" + std::to_string(i + 1) + ": " + srt_timecode(*t0) + " \xE2\x80\x93 " +
                   srt_timecode(t1) + " (duration: " + format_seconds_msec(*d) + ")</figcaption>";
            t0 = t1;
        } else {
            out += "<figcaption>Slide #" + std::to_string(i + 1) + "</figcaption>";
            t0.reset();
        }
        out += "<img src=\"cid:" + mhtml_cid(i, boundary) + "\">";
        out += "</figure>";
    }
    return out;
}

std::string random_mime_boundary() {
    static const char hex[] = "0123456789abcdef";
    std::random_device random;
    std::string out;
    for (int i = 0; i < 32; ++i) out += hex[random() % 16];
    return out;
}

void Job::fragments(const MediaCandidate &media, const std::string &filename, bool live) {
    const std::string &protocol = media.protocol;
    std::vector<FragmentSpec> list;
    std::optional<long long> last_sequence; /* HLS: the newest segment taken, to follow a live playlist. */
    bool growing = false;
    double target_duration = 0;
    long long media_frags = 0; /* HLS: the playlist's media segments, all of them, as yt-dlp's total_frags. */

    auto read_hls = [&](long long skip) {
        std::string doc = utf8_ignore(fetch_body(media.url, kMaxPlaylistBytes));
        if (doc.find("#EXT-X-STREAM-INF") != std::string::npos) {
            throw Error(MMRL_ERR_UNSUPPORTED, "the HLS format points at a master playlist, not a media playlist");
        }
        HlsMediaPlaylist playlist;
        try {
            playlist = parse_hls_media_playlist(doc, media.url, media.format_index, skip);
        } catch (const std::exception &e) {
            throw Error(MMRL_ERR_FETCH, std::string("cannot read the HLS playlist: ") + e.what());
        }
        if (!playlist.can_download) {
            throw Error(MMRL_ERR_UNSUPPORTED, playlist.has_drm ? "this HLS stream is DRM-protected"
                                                               : "this HLS stream uses encryption other than AES-128");
        }
        growing = live && !playlist.ended;
        target_duration = playlist.target_duration;
        media_frags = playlist.media_frags;
        std::vector<FragmentSpec> out;
        for (HlsFragment &h : playlist.fragments) {
            FragmentSpec f;
            f.url = std::move(h.url);
            f.range = h.byte_range;
            f.method = h.method;
            f.key_uri = std::move(h.key_uri);
            f.iv = std::move(h.iv);
            f.media_sequence = h.media_sequence;
            f.is_init = h.is_init;
            out.push_back(std::move(f));
        }
        return out;
    };

    /* yt-dlp's FD_NAME for each fragment downloader. */
    const std::string fd_name = protocol == "hls" ? "hlsnative" : protocol == "dash" ? "dashsegments" : protocol;
    const bool mhtml = protocol == "mhtml";
    if (protocol == "hls") {
        say("[hlsnative] Downloading m3u8 manifest");
        list = read_hls(0);
        if (list.empty()) throw Error(MMRL_ERR_NO_MEDIA, "the HLS playlist has no segments");
    } else {
        if (!media.fragments || media.fragments->empty()) {
            throw Error(MMRL_ERR_UNSUPPORTED, "this " + protocol + " format has no fragment list");
        }
        for (const Fragment &frag : *media.fragments) {
            FragmentSpec f;
            if (frag.is_path) {
                std::optional<std::string> joined =
                    media.fragment_base_url ? resolve_url(*media.fragment_base_url, frag.location) : std::nullopt;
                if (!joined) throw Error(MMRL_ERR_FETCH, "cannot build the URL of fragment " + frag.location);
                f.url = *joined;
            } else {
                f.url = frag.location;
            }
            f.duration = frag.duration;
            list.push_back(std::move(f));
        }
        if (protocol == "ism" && !media.ism) throw Error(MMRL_ERR_UNSUPPORTED, "this Smooth Streaming format has no stream details");
    }

    /* --test: only the first fragment, as yt-dlp's downloaders take it (HLS still counts them all,
       those outside the --hls-split-discontinuity part too). */
    const bool test = (opt_.flags & MMRL_DOWNLOAD_TEST) != 0;
    const std::size_t listed = protocol == "hls" ? static_cast<std::size_t>(media_frags) : list.size();
    if (test && list.size() > 1) list.resize(1);
    if (test) growing = false;

    const bool use_part = !(opt_.flags & MMRL_DOWNLOAD_NO_PART);
    const fs::path final_path = path_from_utf8(filename);
    const fs::path part_path = use_part ? path_from_utf8(filename + ".part") : final_path;
    const fs::path state_path = path_from_utf8(filename + ".ytdl");
    const std::string part_name = use_part ? filename + ".part" : filename;
    const std::string state_name = filename + ".ytdl";
    ensure_parent(filename);
    if (opt_.flags & MMRL_DOWNLOAD_NO_CONTINUE) {
        remove_quietly(part_path);
        remove_quietly(state_path);
    }

    /* _prepare_frag_download */
    say("[" + fd_name + "] Total fragments: " +
        (growing ? std::string("unknown (live)") : std::to_string(protocol == "hls" ? listed : list.size())));
    progress_.fragment_count = growing ? 0 : list.size();
    report(MMRL_PROGRESS_STARTED, true); /* The destination line. */

    /* Resume as yt-dlp does: the fragments the state file counts, appended to the .part file as it is. */
    FragmentState state;
    {
        std::error_code ec;
        if (fs::exists(state_path, ec)) {
            std::optional<FragmentState> saved = read_state(state_path);
            const unsigned long long resume_len = file_size_or_zero(part_path);
            if (!saved || (saved->index > 0 && resume_len == 0)) {
                say(std::string(!saved ? ".ytdl file is corrupt" : "Inconsistent state of incomplete fragment download") +
                        ". Restarting from the beginning ...",
                    MMRL_LOG_WARNING);
            } else if (saved->index <= static_cast<long long>(list.size())) {
                state = *saved;
                state.part_size = resume_len;
            }
        }
    }
    /* mhtml: the parts so far are written with the saved boundary; with none, start again. */
    if (mhtml && state.mime_boundary.empty()) {
        if (state.index > 0) say(".ytdl file is corrupt. Restarting from the beginning ...", MMRL_LOG_WARNING);
        state = FragmentState{};
        state.mime_boundary = random_mime_boundary();
    }
    /* Opened as yt-dlp's sanitize_open: an error the retries don't fix ends the download. */
    auto open_or_fail = [&](const std::function<std::optional<FileError>()> &op) {
        if (std::optional<std::string> err = file_access("open", true, op)) {
            throw Error(MMRL_ERR_IO, "Unable to download video: " + *err);
        }
    };
    open_or_fail([&] { return write_state(state_path, state, state_name); });
    std::ofstream out;
    open_or_fail([&] {
        return open_out(out, part_path, std::ios::binary | (state.index == 0 ? std::ios::trunc : std::ios::app), part_name);
    });
    report(MMRL_PROGRESS_DOWNLOADING, true); /* _start_frag_download */
    if (mhtml && state.part_size == 0) {
        const std::string &boundary = state.mime_boundary;
        const Value *t = info_ ? info_->find("title") : nullptr;
        const std::string title = t && t->is_string() ? t->as_string() : media.format_id;
        const Value *page = info_ ? info_->find("webpage_url") : nullptr;
        const std::string origin = page && page->is_string() ? page->as_string() : media.url;
        const std::string stub = mhtml_stub(list, boundary, title);
        const std::string head = "MIME-Version: 1.0\r\nFrom: <nowhere@mmrl.invalid>\r\nTo: <nowhere@mmrl.invalid>\r\nSubject: " +
                                 mhtml_escape_mime(title) + "\r\nContent-type: multipart/related; boundary=\"" + boundary +
                                 "\"; type=\"text/html\"\r\nX.mmrl.Origin: " + origin + "\r\n\r\n--" + boundary +
                                 "\r\nContent-Type: text/html; charset=utf-8\r\nContent-Length: " + std::to_string(stub.size()) +
                                 "\r\n\r\n" + stub + "\r\n";
        out.write(head.data(), static_cast<std::streamsize>(head.size()));
        out.flush();
        if (!out) throw Error(MMRL_ERR_IO, "cannot write " + filename);
        state.part_size += head.size();
    }

    std::map<std::string, std::string> keys;
    bool ism_header_written = state.part_size > 0;
    std::optional<long long> fragment_filetime;
    const bool abort_on_missing = (opt_.flags & MMRL_DOWNLOAD_ABORT_ON_UNAVAILABLE_FRAGMENT) != 0;
    double done_duration = 0;
    int idle_reloads = 0;

    std::size_t position = 0; /* Index into list. */
    auto count = [&]() { return growing ? std::size_t(0) : list.size(); };
    progress_.fragment_count = count();
    progress_.fragment_index = static_cast<std::size_t>(state.index);
    progress_.downloaded_bytes = state.part_size;

    /* One fragment, fetched and retried as yt-dlp's download_fragment does; on a worker thread with -N. */
    struct Fetched {
        bool got = false;
        std::string data;
        std::optional<long long> filetime;
        std::exception_ptr error;
    };
    const std::size_t first_position = static_cast<std::size_t>(state.index);
    const bool ism_header_at_start = ism_header_written;
    /* yt-dlp never gives up on an HLS segment it can skip; DASH needs its first one, and so does Smooth Streaming for its header. */
    auto is_fatal = [&](std::size_t pos) {
        return abort_on_missing || list[pos].is_init || (protocol == "dash" && pos == 0) ||
               (protocol == "ism" && !ism_header_at_start && pos == first_position);
    };
    auto fetch_fragment = [&](std::size_t pos) {
        Fetched r;
        const FragmentSpec &frag = list[pos];
        const long long frag_number = static_cast<long long>(pos) + 1;
        try {
            for (unsigned int attempt = 1;; ++attempt) {
                try {
                    std::optional<std::string> modified;
                    std::optional<std::string> body = fragment_body(frag.url, kMaxFragmentBytes, frag.range, &modified);
                    if (!body) break; /* yt-dlp's downloader gave up on it: no fragment retries. */
                    r.data = std::move(*body);
                    if (opt_.flags & MMRL_DOWNLOAD_KEEP_FRAGMENTS) {
                        /* yt-dlp downloads each fragment to a file of its own and keeps it, as it came. */
                        fs::path frag_path = path_from_utf8(filename + (use_part ? ".part" : "") + "-Frag" + std::to_string(frag_number));
                        std::ofstream frag_out(frag_path, std::ios::binary | std::ios::trunc);
                        frag_out.write(r.data.data(), static_cast<std::streamsize>(r.data.size()));
                        if (!frag_out) throw Error(MMRL_ERR_IO, "cannot write " + filename + "-Frag" + std::to_string(frag_number));
                    }
                    if (modified) {
                        std::optional<long long> t = parse_rfc2822_time(*modified);
                        if (t && *t) r.filetime = *t;
                    }
                    r.got = true;
                    break;
                } catch (const Error &e) {
                    if (e.status() == MMRL_ERR_LIMIT || e.status() == MMRL_ERR_IO || e.status() == MMRL_ERR_THROTTLED) throw;
                    if (!report_retry(e.what(), attempt, opt_.fragment_retries, opt_.retry_sleep_fragment,
                                      "fragment " + std::to_string(frag_number), is_fatal(pos))) {
                        break;
                    }
                }
            }
        } catch (...) {
            r.error = std::current_exception();
        }
        return r;
    };

    for (;;) {
        /* The fragments of this pass still to fetch, in order. */
        std::vector<std::size_t> todo;
        for (std::size_t pos = position; pos < list.size(); ++pos) {
            if (static_cast<long long>(pos) + 1 > state.index) todo.push_back(pos);
        }
        const unsigned int threads = opt_.concurrent_fragments;
        std::optional<FragmentPool<Fetched>> pool;
        if (threads > 1 && todo.size() > 1) {
            pool.emplace(threads, todo.size(), std::size_t(threads) * 2, [&](std::size_t i) { return fetch_fragment(todo[i]); });
        }
        std::size_t next_todo = 0;
        for (; position < list.size(); ++position) {
            const FragmentSpec &frag = list[position];
            const long long frag_number = static_cast<long long>(position) + 1;
            if (protocol == "hls" && !frag.is_init) last_sequence = frag.media_sequence;
            if (frag_number <= state.index) continue;

            Fetched fetched = pool ? pool->take(next_todo) : fetch_fragment(position);
            ++next_todo;
            if (fetched.error) std::rethrow_exception(fetched.error);
            const bool fatal = is_fatal(position);
            const bool got = fetched.got;
            std::string data = std::move(fetched.data);
            /* fragment_filetime: the newest fragment that had a time. With -N, yt-dlp keeps it in a copy it then drops. */
            if (fetched.filetime && !pool) fragment_filetime = fetched.filetime;
            /* yt-dlp leaves a --test fragment encrypted: it is cut short and need not decrypt. */
            if (got && frag.method == "AES-128" && !test) {
                /* decrypt_fragment, as yt-dlp does it, once the fragment is in. */
                auto key = keys.find(frag.key_uri);
                if (key == keys.end()) {
                    std::string k = fetch_body(frag.key_uri, kMaxKeyBytes);
                    if (k.size() != 16 && k.size() != 24 && k.size() != 32) {
                        throw Error(MMRL_ERR_FETCH, "the AES-128 key is " + std::to_string(k.size()) + " bytes");
                    }
                    key = keys.emplace(frag.key_uri, std::move(k)).first;
                }
                try {
                    data = unpad_pkcs7(aes_cbc_decrypt(data, key->second, iv_for(frag)));
                } catch (const std::invalid_argument &e) {
                    throw Error(MMRL_ERR_FETCH, std::string("cannot decrypt the segment: ") + e.what());
                }
            }
            if (!got) {
                if (fatal) throw Error(MMRL_ERR_DOWNLOAD, "fragment " + std::to_string(frag_number) + " not found, unable to continue");
                say("[download] fragment not found; Skipping fragment " + std::to_string(frag_number) + " ...");
            } else {
                if (protocol == "ism" && !ism_header_written) {
                    std::optional<std::uint32_t> track = ism_track_id(data);
                    if (!track) throw Error(MMRL_ERR_FETCH, "the first Smooth Streaming fragment has no track header");
                    std::string head;
                    try {
                        head = piff_header(*media.ism, *track, static_cast<std::uint64_t>(std::time(nullptr)));
                    } catch (const std::runtime_error &e) {
                        throw Error(MMRL_ERR_UNSUPPORTED, e.what());
                    }
                    out.write(head.data(), static_cast<std::streamsize>(head.size()));
                    state.part_size += head.size();
                    ism_header_written = true;
                }
                if (mhtml) {
                    /* One part for each image, as MhtmlFD writes it. */
                    std::string head = "--" + state.mime_boundary + "\r\nContent-ID: <" + mhtml_cid(position, state.mime_boundary) +
                                       ">\r\nContent-type: image/" + mhtml_image_type(data) + "\r\nContent-length: " +
                                       std::to_string(data.size()) + "\r\nContent-location: " + frag.url + "\r\n";
                    if (frag.duration) {
                        char buf[64];
                        std::snprintf(buf, sizeof buf, "%f", *frag.duration);
                        head += std::string("X.mmrl.Duration: ") + buf + "\r\n";
                    }
                    data = head + "\r\n" + data + "\r\n";
                }
                out.write(data.data(), static_cast<std::streamsize>(data.size()));
                out.flush();
                if (!out) throw Error(MMRL_ERR_IO, "cannot write " + filename);
                state.part_size += data.size();
                session_bytes_ += data.size();
            }
            state.index = frag_number;
            open_or_fail([&] { return write_state(state_path, state, state_name); });

            if (frag.duration) done_duration += *frag.duration;
            progress_.fragment_index = static_cast<std::size_t>(frag_number);
            progress_.fragment_count = count();
            progress_.downloaded_bytes = state.part_size;
            if (!growing && frag_number > 0) {
                progress_.total_bytes_estimate =
                    state.part_size * static_cast<unsigned long long>(list.size()) / static_cast<unsigned long long>(frag_number);
            }
            report(MMRL_PROGRESS_DOWNLOADING, true); /* Once per fragment, as yt-dlp does. */
            if (opt_.rate_limit) {
                double should = static_cast<double>(session_bytes_) / static_cast<double>(opt_.rate_limit);
                double took = std::chrono::duration<double>(Clock::now() - started_).count();
                if (should > took) std::this_thread::sleep_for(std::chrono::duration<double>(std::min(should - took, 5.0)));
            }
        }

        pool.reset(); /* Every worker is done before the list grows. */
        if (!growing) break;
        /* A live HLS stream: wait for new segments and take those past the newest one. */
        std::this_thread::sleep_for(std::chrono::duration<double>(std::clamp(target_duration, 1.0, 30.0)));
        report(MMRL_PROGRESS_DOWNLOADING, true); /* Lets the caller stop a live download. */
        std::vector<FragmentSpec> next = read_hls(0);
        std::size_t before = list.size();
        for (FragmentSpec &f : next) {
            if (f.is_init) continue;
            if (last_sequence && f.media_sequence <= *last_sequence) continue;
            list.push_back(std::move(f));
        }
        idle_reloads = list.size() == before ? idle_reloads + 1 : 0;
        if (idle_reloads >= kLiveIdleReloads) break;
    }
    (void)done_duration;
    if (mhtml) {
        const std::string end = "--" + state.mime_boundary + "--\r\n\r\n";
        out.write(end.data(), static_cast<std::streamsize>(end.size()));
        if (!out) throw Error(MMRL_ERR_IO, "cannot write " + filename);
        state.part_size += end.size();
    }
    out.close();

    progress_.fragment_count = list.size();
    progress_.total_bytes = state.part_size;
    progress_.downloaded_bytes = state.part_size;
    move_into_place(part_path, final_path, part_name, filename);
    if ((opt_.flags & MMRL_DOWNLOAD_UPDATE_TIME) && fragment_filetime) {
        std::error_code ec;
        set_file_mtime(filename, static_cast<double>(*fragment_filetime), ec);
    }
    remove_quietly(state_path);
    report(MMRL_PROGRESS_FINISHED, true);
}

void Job::download_stream(const MediaCandidate &media, const std::string &filename, std::size_t stream, std::size_t streams,
                          bool live, std::vector<std::string> &files) {
    if (media.has_drm) throw Error(MMRL_ERR_UNSUPPORTED, "this format is DRM-protected, and MMRL does not download DRM-protected media");
    begin(filename, stream, streams);
    const fs::path final_path = path_from_utf8(filename);
    std::error_code ec;
    if (fs::exists(final_path, ec)) {
        if (opt_.flags & MMRL_DOWNLOAD_FORCE_OVERWRITES) {
            remove_quietly(final_path);
            remove_quietly(path_from_utf8(filename + ".part"));
            remove_quietly(path_from_utf8(filename + ".ytdl"));
        } else {
            found(filename);
            files.push_back(filename);
            return;
        }
    }
    real_download_ = true;
    const HeaderList headers = format_request_headers(inst_.fetcher, media);
    struct Reset {
        const HeaderList *&p;
        ~Reset() { p = nullptr; }
    } reset{stream_headers_};
    stream_headers_ = &headers;
    const std::string &protocol = media.protocol;
    if (protocol == "http" || protocol.empty()) {
        const bool before = aborted_;
        http(media.url, filename);
        if (aborted_ && !before) return; /* Given up on for its size: there is no file. */
    } else if (protocol == "hls" || protocol == "dash" || protocol == "ism" || protocol == "mhtml") {
        fragments(media, filename, live);
    } else {
        throw Error(MMRL_ERR_UNSUPPORTED, "MMRL cannot download the " + protocol + " protocol yet");
    }
    files.push_back(filename);
}

/* ---- yt-dlp's FFmpegFD ---- */

/* yt-dlp's EXT_TO_OUT_FORMATS: ffmpeg's muxer for an extension. */
std::string ffmpeg_out_format(const std::string &ext) {
    static const std::map<std::string, std::string> formats = {
        {"aac", "adts"}, {"flac", "flac"}, {"m4a", "ipod"}, {"mka", "matroska"}, {"mkv", "matroska"}, {"mpg", "mpeg"},
        {"ogv", "ogg"},  {"ts", "mpegts"}, {"wma", "asf"},  {"wmv", "asf"},      {"weba", "webm"},    {"vtt", "webvtt"}};
    auto it = formats.find(ext);
    return it == formats.end() ? ext : it->second;
}

/* str() of a Python int or float. */
std::string python_number(const Value &v) {
    return v.is_int() ? std::to_string(v.as_int()) : python_float(v.as_double());
}

/* determine_ext with its default. */
std::string ext_of_name(const std::string &name) {
    std::string base = name.substr(0, name.find('?'));
    std::size_t dot = base.rfind('.');
    if (dot == std::string::npos) return "unknown_video";
    std::string guess = base.substr(dot + 1);
    if (guess.empty()) return "unknown_video";
    for (char c : guess) {
        if (!std::isalnum(static_cast<unsigned char>(c))) return "unknown_video";
    }
    return guess;
}

bool truthy_number(const Value *v) { return v && v->is_number() && v->as_double() != 0; }

/* Whether info asks for a part of the video (section_start or section_end). */
bool wants_section(const Value &info) {
    return truthy_number(info.find("section_start")) || truthy_number(info.find("section_end"));
}

/* re.sub(r'^file://(?:localhost)?/', replacement, url), FFmpegFD's fix for how ffmpeg reads file: URLs. */
std::string replace_file_prefix(const std::string &url, const char *replacement) {
    for (const char *prefix : {"file://localhost/", "file:///"}) {
        const std::size_t n = std::char_traits<char>::length(prefix);
        if (url.compare(0, n, prefix) == 0) return replacement + url.substr(n);
    }
    return url;
}

/* FFmpegFD.supports for mmrl's protocols: plain files and HLS playlists that ffmpeg reads whole. */
bool ffmpeg_supports(const MediaCandidate &media) {
    if (media.has_drm) return false;
    if (media.protocol == "http" || media.protocol.empty()) return !is_local_url(media.url); /* "file" and "data". */
    if (media.protocol == "dash") return true; /* FFmpegFD is given the manifest. */
    return media.protocol == "hls" && !media.format_index;
}

/* The downloaders MMRL has: its own (yt-dlp's HttpFD, HlsFD, DashSegmentsFD and IsmFD) and ffmpeg (FFmpegFD). */
enum class Downloader { Native, FFmpeg, External };

/* yt-dlp's shorten_protocol_name(protocol, simplify=True), the key --downloader is looked up by. */
std::string short_protocol(const MediaCandidate &media) {
    if (media.protocol == "hls") return "m3u8";
    if (media.protocol == "dash" || media.protocol == "ism" || media.protocol == "mhtml") return media.protocol;
    return "http";
}

/* yt-dlp's _get_suitable_downloader, for one stream that is not cut to a section. */
Downloader pick_downloader(const Options &o, const MediaCandidate &media, bool live, const std::function<bool()> &ffmpeg_ok,
                           const std::function<const ExternalTool *(const std::string &)> &find_tool,
                           const ExternalTool **tool) {
    std::string ed;
    auto it = o.downloaders.find(short_protocol(media));
    if (it == o.downloaders.end()) it = o.downloaders.find("default");
    if (it != o.downloaders.end()) ed = it->second;
    const bool native = lower(ed) == "native";
    if (!ed.empty() && !native) {
        if (external_downloader_name(ed) == "ffmpeg") {
            if (ffmpeg_supports(media) && ffmpeg_ok()) return Downloader::FFmpeg;
        } else if ((media.protocol == "http" || media.protocol.empty()) && !media.has_drm && !is_local_url(media.url)) {
            /* ExternalFD.can_download: the program runs, and the format is plain HTTP. Else it is passed over. */
            if (const ExternalTool *found = find_tool(ed)) {
                *tool = found;
                return Downloader::External;
            }
        }
    }
    /* What ffmpeg cannot be given (DRM, or one part of an HLS playlist) stays with MMRL's own downloader. */
    if (!ffmpeg_supports(media)) return Downloader::Native;
    if (media.protocol == "dash" && live && !native) return Downloader::FFmpeg;
    if (media.protocol == "hls") {
        if (live) return Downloader::FFmpeg;
        if (native || o.hls_prefer_native == 1) return Downloader::Native;
        if (o.hls_prefer_native == 0) return Downloader::FFmpeg;
        /* yt-dlp's "m3u8" protocol, which an extractor names for a stream its own downloader cannot read: FFmpegFD. */
        if (media.protocol_name && *media.protocol_name == "m3u8") return Downloader::FFmpeg;
    }
    return Downloader::Native;
}

void Job::ffmpeg_download(const std::vector<const MediaCandidate *> &inputs, const Value &info, const std::string &filename,
                          bool live, std::size_t stream, std::size_t streams) {
    pp::Context c;
    c.log = [this](pp::Level level, const std::string &msg) {
        say(msg, level == pp::Level::Info ? MMRL_LOG_INFO : level == pp::Level::Warning ? MMRL_LOG_WARNING : MMRL_LOG_DEBUG);
    };
    c.run = [](const std::vector<std::string> &argv) { return run_process(argv); };
    c.tools = pp::find_tools(opt_.ffmpeg_location, c.run, c.log);
    c.pp_args = opt_.downloader_args; /* --downloader-args, read as yt-dlp's ExternalFD reads them. */

    begin(filename, stream, streams);
    progress_.external = 1;
    report(MMRL_PROGRESS_STARTED, true); /* report_destination */
    const bool no_part = (opt_.flags & MMRL_DOWNLOAD_NO_PART) != 0;
    const std::string tmpfilename = no_part ? filename : filename + ".part";
    ensure_parent(filename);

    if (!c.tools.available()) {
        throw Error(MMRL_ERR_DOWNLOAD, "m3u8 download detected but ffmpeg could not be found. Please install");
    }
    pp::FFmpeg ffpp(c, "FFmpegFD");
    ffpp.check_version();

    std::vector<std::string> args = {c.tools.executable(), "-y"};
    if (opt_.ffmpeg_log_level == 1) args.insert(args.end(), {"-loglevel", "quiet"});
    else if (opt_.ffmpeg_log_level == 2) args.insert(args.end(), {"-loglevel", "verbose"});
    if (opt_.ffmpeg_log_level != 2) args.push_back("-hide_banner");

    const Value *start_v = info.find("section_start");
    const Value *end_v = info.find("section_end");
    const bool has_start = truthy_number(start_v), has_end = truthy_number(end_v);
    const Value *requested = info.find("requested_formats");
    const bool multiple = requested && requested->is_array() && !requested->items().empty();
    std::string protocol;
    pp::FFmpeg fd_args(c, "ffmpeg"); /* _configuration_args for FFmpegFD: main key and program are both "ffmpeg". */
    for (std::size_t i = 0; i < inputs.size(); ++i) {
        const MediaCandidate &media = *inputs[i];
        const Value *fmt = multiple && i < requested->items().size() ? &requested->items()[i] : &info;
        std::string url = media.url;
        const bool is_http = url.rfind("http://", 0) == 0 || url.rfind("https://", 0) == 0;
        const Value *headers = fmt->find("http_headers");
        if (!headers || !headers->is_object() || headers->members().empty()) headers = info.find("http_headers");
        if (is_http && inst_.fetcher.cookies) {
            std::string block;
            for (const Cookie &k : inst_.fetcher.cookies->cookies_for_url(url)) {
                block += k.name + "=" + (k.value ? *k.value : std::string("None")) + "; path=" + k.path + "; domain=" + k.domain + ";\r\n";
            }
            if (!block.empty()) args.insert(args.end(), {"-cookies", block});
        }
        if (is_http) {
            /* The format's http_headers, as yt-dlp passes them. */
            std::string block;
            if (headers && headers->is_object()) {
                for (const auto &[k, v] : headers->members()) {
                    if (v.is_string()) block += k + ": " + v.as_string() + "\r\n";
                }
            }
            if (block.empty() && !inst_.transport.user_agent.empty()) block = "User-Agent: " + inst_.transport.user_agent + "\r\n";
            if (!block.empty()) args.insert(args.end(), {"-headers", block});
        }
        if (has_start) args.insert(args.end(), {"-ss", python_number(*start_v)});
        if (has_end) {
            Value length = start_v && start_v->is_int() && end_v->is_int()
                               ? Value::integer(end_v->as_int() - start_v->as_int())
                               : Value::number(end_v->as_double() - (start_v && start_v->is_number() ? start_v->as_double() : 0.0));
            args.insert(args.end(), {"-t", python_number(length)});
        }
        protocol = media.protocol;
        /* ffmpeg could read past a live DASH manifest's newest segments without -re. */
        if (protocol == "dash" && live) args.push_back("-re");
        if (inst_.fetcher.enable_file_urls && url.compare(0, 5, "file:") == 0) {
            /* ffmpeg reads a local playlist's segments only from these, and takes "file:" off as a prefix. */
            args.insert(args.end(), {"-protocol_whitelist", "file,crypto,data,http,https,tcp,tls"});
#ifdef _WIN32
            url = replace_file_prefix(url, "file:");
#else
            url = replace_file_prefix(url, "file:/");
#endif
        }
        /* The format's downloader_options ffmpeg_args, or the first format's when it has none (yt-dlp takes the
           info dict's then, which for one format is that format's). */
        const std::vector<std::string> &input_args = !media.ffmpeg_args.empty() || multiple ? media.ffmpeg_args : inputs[0]->ffmpeg_args;
        args.insert(args.end(), input_args.begin(), input_args.end());
        const std::vector<std::string> extra = fd_args.configuration_args("ffmpeg", {"_i" + std::to_string(i + 1), "_i"});
        args.insert(args.end(), extra.begin(), extra.end());
        args.insert(args.end(), {"-i", url});
    }
    if (!(has_start || has_end) || !opt_.force_keyframes_at_cuts) args.insert(args.end(), {"-c", "copy"});
    if (multiple || protocol == "dash") {
        for (std::size_t i = 0; i < inputs.size(); ++i) args.insert(args.end(), {"-map", std::to_string(i) + ":0"});
    }
    if (opt_.flags & MMRL_DOWNLOAD_TEST) args.insert(args.end(), {"-fs", "10241"});

    std::string ext;
    if (const Value *e = info.find("ext"); e && e->is_string()) ext = e->as_string();
    if (protocol == "hls") {
        const bool use_mpegts = opt_.hls_use_mpegts == -1 ? live : opt_.hls_use_mpegts == 1;
        if (use_mpegts) {
            args.insert(args.end(), {"-f", "mpegts"});
        } else {
            args.insert(args.end(), {"-f", "mp4"});
            std::string acodec;
            if (const Value *a = info.find("acodec"); a && a->is_string()) acodec = a->as_string();
            const std::string first = acodec.substr(0, acodec.find('.'));
            if (c.tools.basename == "ffmpeg" && c.tools.needs_adtstoasc && (acodec.empty() || first == "aac" || first == "mp4a")) {
                args.insert(args.end(), {"-bsf:a", "aac_adtstoasc"});
            }
        }
    } else if (ext == "unknown_video") {
        std::string named = tmpfilename;
        if (named.size() > 5 && named.compare(named.size() - 5, 5, ".part") == 0) named.resize(named.size() - 5);
        ext = ext_of_name(named);
        if (ext == "unknown_video") {
            say("The video format is unknown and cannot be downloaded by ffmpeg. "
                "Explicitly set the extension in the filename to attempt download in that format",
                MMRL_LOG_WARNING);
        } else {
            say("The video format is unknown. Trying to download as " + ext + " according to the filename", MMRL_LOG_WARNING);
            args.insert(args.end(), {"-f", ffmpeg_out_format(ext)});
        }
    } else {
        args.insert(args.end(), {"-f", ffmpeg_out_format(ext)});
    }
    /* The info dict's downloader_options ffmpeg_args_out: the format's own when there is one format. */
    if (!multiple && !inputs.empty()) args.insert(args.end(), inputs[0]->ffmpeg_args_out.begin(), inputs[0]->ffmpeg_args_out.end());
    const std::vector<std::string> out_args = fd_args.configuration_args("ffmpeg", {"_o1", "_o", ""});
    args.insert(args.end(), out_args.begin(), out_args.end());
    args.push_back(pp::ffmpeg_filename_argument(tmpfilename));
    say("ffmpeg command line: " + shell_quote(args), MMRL_LOG_DEBUG);

    real_download_ = true;
    const fs::path part_path = path_from_utf8(tmpfilename);
    bool cancelled = false;
    /* yt-dlp shows nothing while ffmpeg runs; the host still hears of the part file's size and can stop it. */
    auto stop = [&]() {
        progress_.downloaded_bytes = file_size_or_zero(part_path);
        session_bytes_ = progress_.downloaded_bytes;
        try {
            report(MMRL_PROGRESS_DOWNLOADING, false);
        } catch (const Cancelled &) {
            cancelled = true;
        }
        return cancelled;
    };
    ProcessResult r = run_process(args, stop);
    if (cancelled) throw Cancelled{};
    if (!r.started) throw Error(MMRL_ERR_DOWNLOAD, "ffmpeg could not be run");
    if (!r.err.empty()) say(r.err, MMRL_LOG_DEBUG); /* yt-dlp leaves ffmpeg's messages on the terminal. */
    if (r.exit_code != 0) throw Error(MMRL_ERR_DOWNLOAD, "ffmpeg exited with code " + std::to_string(r.exit_code));

    const fs::path tmp_path = path_from_utf8(tmpfilename);
    const unsigned long long size = file_size_or_zero(tmp_path);
    if (tmpfilename != filename) move_into_place(tmp_path, path_from_utf8(filename), tmpfilename, filename);
    progress_.downloaded_bytes = progress_.total_bytes = size;
    session_bytes_ = size;
    report(MMRL_PROGRESS_FINISHED, true);
}

void Job::external_download(const ExternalTool &tool, const MediaCandidate &media, const Value &info,
                            const std::string &filename, std::size_t stream, std::size_t streams) {
    begin(filename, stream, streams);
    progress_.external = 1;
    report(MMRL_PROGRESS_STARTED, true); /* report_destination */
    const bool no_part = (opt_.flags & MMRL_DOWNLOAD_NO_PART) != 0;
    const std::string tmpfilename = no_part ? filename : filename + ".part";
    ensure_parent(filename);
    const std::string &url = media.url;
    const std::string &name = tool.name;

    /* info's http_headers: the format's, as the selection gave them. */
    std::vector<std::pair<std::string, std::string>> headers;
    if (const Value *h = info.find("http_headers"); h && h->is_object()) {
        for (const auto &[k, v] : h->members()) {
            if (v.is_string()) headers.emplace_back(k, v.as_string());
        }
    }
    if (headers.empty() && !inst_.transport.user_agent.empty()) headers.emplace_back("User-Agent", inst_.transport.user_agent);

    /* _write_cookies: the jar goes to the --cookies file when there is one, and to a temporary file otherwise. */
    CookieJar *jar = inst_.fetcher.cookies.get();
    std::string cookies_file;
    auto write_cookies = [&]() -> std::string {
        auto write_file = [](const fs::path &path, std::string text) {
#ifdef _WIN32
            std::string crlf; /* Python writes the file in text mode. */
            for (char ch : text) {
                if (ch == '\n') crlf += '\r';
                crlf += ch;
            }
            text.swap(crlf);
#endif
            std::ofstream out(path, std::ios::binary | std::ios::trunc);
            if (out) out.write(text.data(), static_cast<std::streamsize>(text.size()));
            if (out) out.close();
            return static_cast<bool>(out);
        };
        const std::optional<std::string> jar_file = jar ? jar->filename() : std::nullopt;
        if (jar_file) {
            if (!write_file(path_from_utf8(*jar_file), jar->save_text("MMRL"))) {
                throw Error(MMRL_ERR_IO, "cannot write the cookie file " + *jar_file);
            }
            return *jar_file;
        }
        std::error_code ec;
        const fs::path dir = fs::temp_directory_path(ec);
        static const char kLetters[] = "abcdefghijklmnopqrstuvwxyz0123456789_";
        std::random_device random;
        for (int attempt = 0; attempt < 100 && cookies_file.empty(); ++attempt) {
            std::string base = "tmp";
            for (int i = 0; i < 8; ++i) base += kLetters[random() % (sizeof kLetters - 1)];
            const fs::path candidate = dir / path_from_utf8(base + ".cookies");
            if (fs::exists(candidate, ec)) continue;
            if (!write_file(candidate, "")) break;
            cookies_file = path_to_utf8(candidate);
        }
        if (cookies_file.empty()) throw Error(MMRL_ERR_IO, "could not write a temporary cookies file");
        say("[download] Writing temporary cookies file to \"" + cookies_file + "\"");
        const std::string text = jar ? jar->save_text("MMRL")
                                     : std::string("# Netscape HTTP Cookie File\n# This file is generated by MMRL.  Do not edit.\n\n");
        if (!write_file(path_from_utf8(cookies_file), text)) throw Error(MMRL_ERR_IO, "could not write a temporary cookies file");
        return cookies_file;
    };
    /* get_cookie_header, which axel and httpie are given. */
    const std::optional<std::string> cookie_header =
        jar && (name == "axel" || name == "httpie") ? jar->cookie_header(url) : std::nullopt;
    bool cookies_on_stdin = false;
    struct RemoveCookies {
        std::string &path;
        ~RemoveCookies() {
            if (!path.empty()) remove_quietly(path_from_utf8(path));
        }
    } remove_cookies{cookies_file};

    /* yt-dlp's params, as its cli_option helpers read them. */
    const bool continuedl = !(opt_.flags & MMRL_DOWNLOAD_NO_CONTINUE);
    const bool verbose = opt_.ffmpeg_log_level == 2;
    const std::optional<std::string> ratelimit =
        opt_.rate_limit ? std::optional<std::string>(std::to_string(opt_.rate_limit)) : std::nullopt;
    const std::string retries = opt_.retries == UINT_MAX ? "inf" : std::to_string(opt_.retries);
    const std::optional<std::string> &proxy = inst_.transport.proxy;
    const std::optional<std::string> &source_address = inst_.transport.source_address;
    const bool nocheckcertificate = !inst_.transport.verify_certificates;

    std::vector<std::string> cmd;
    auto add = [&cmd](std::initializer_list<std::string> items) { cmd.insert(cmd.end(), items); };
    if (name == "curl") {
        add({tool.exe, "--location", "-o", tmpfilename, "--compressed"});
        if (tool.version >= std::vector<int>{7, 59}) {
            add({"--cookie", "-"}); /* The cookie lines go to curl's input. */
            cookies_on_stdin = true;
        } else {
            std::error_code ec;
            if (fs::is_symlink("/dev/fd/0", ec)) {
                add({"--cookie", "/dev/fd/0"});
                cookies_on_stdin = true;
            } else {
                const std::string file = write_cookies();
                if (file.find('=') != std::string::npos) {
                    throw Error(MMRL_ERR_DOWNLOAD, "curl version too old or temp directory contains `=`; please use another downloader or update curl");
                }
                add({"--cookie", file});
            }
        }
        for (const auto &[k, v] : headers) add({"--header", k + ": " + v});
        add({"--continue-at", continuedl ? "-" : "0"});
        if (opt_.no_progress == 1) add({"--silent"});
        if (verbose) add({"--verbose"});
        if (ratelimit) add({"--limit-rate", *ratelimit});
        add({"--retry", retries == "inf" ? "2147483647" : retries});
        if (opt_.max_filesize) add({"--max-filesize", std::to_string(opt_.max_filesize)});
        if (source_address) add({"--interface", *source_address});
        if (proxy) add({"--proxy", *proxy});
        if (nocheckcertificate) add({"--insecure"});
    } else if (name == "axel") {
        add({tool.exe, "-o", tmpfilename});
        for (const auto &[k, v] : headers) add({"-H", k + ": " + v});
        if (cookie_header) add({"-H", "Cookie: " + *cookie_header, "--max-redirect=0"});
    } else if (name == "wget") {
        add({tool.exe, "-O", tmpfilename, "-nv", "--compression=auto"});
        add({"--load-cookies", write_cookies()});
        for (const auto &[k, v] : headers) add({"--header", k + ": " + v});
        if (ratelimit) add({"--limit-rate", *ratelimit});
        add({"--tries", retries == "inf" ? "0" : retries});
        if (source_address) add({"--bind-address", *source_address});
        if (proxy && !proxy->empty()) add({"--execute", "http_proxy=" + *proxy, "--execute", "https_proxy=" + *proxy});
        if (nocheckcertificate) add({"--no-check-certificate"});
    } else if (name == "aria2c") {
        add({tool.exe, "--no-conf", "--auto-save-interval=10", "--console-log-level=warn", "--summary-interval=0",
             "--download-result=hide", "--http-accept-gzip=true", "--file-allocation=none", "-x16", "-j16", "-s16",
             "--min-split-size", "1M"});
        add({"--load-cookies=" + write_cookies()});
        for (const auto &[k, v] : headers) add({"--header", k + ": " + v});
        if (ratelimit) add({"--max-overall-download-limit", *ratelimit});
        if (source_address) add({"--interface", *source_address});
        if (proxy) add({"--all-proxy", *proxy});
        add({std::string("--check-certificate=") + (nocheckcertificate ? "false" : "true")});
        if (opt_.update_time != -1) add({std::string("--remote-time=") + (opt_.update_time ? "true" : "false")});
        if (opt_.no_progress != -1) add({std::string("--show-console-readout=") + (opt_.no_progress ? "false" : "true")});
        add({std::string("--remove-control-file=") + (continuedl ? "false" : "true")});
    } else { /* httpie */
        add({"http", "--download", "--output", tmpfilename, url});
        for (const auto &[k, v] : headers) add({k + ":" + v});
        if (cookie_header) add({"Cookie:" + *cookie_header});
    }
    if (name != "httpie") {
        pp::Context c;
        c.pp_args = opt_.downloader_args;
        const pp::FFmpeg fd_args(c, name); /* _configuration_args: main key the class's name, program its EXE_NAME. */
        const std::vector<std::string> extra = fd_args.configuration_args(name == "httpie" ? "http" : name, {""});
        cmd.insert(cmd.end(), extra.begin(), extra.end());
    }
    if (name == "aria2c") {
        /* _aria2c_filename: aria2c trims spaces from names, so relative ones start with ./ */
        const fs::path tmp = path_from_utf8(tmpfilename);
        auto aria2c_name = [](const std::string &fn) {
            return path_from_utf8(fn).is_absolute() ? fn : "." + std::string(1, static_cast<char>(fs::path::preferred_separator)) + fn;
        };
        const std::string dn = path_to_utf8(tmp.parent_path());
        add({"--allow-overwrite=true", "--always-resume=false", "--auto-file-renaming=false", "--force-save=false"});
        if (!dn.empty()) add({"--dir", aria2c_name(dn) + std::string(1, static_cast<char>(fs::path::preferred_separator))});
        add({"--out", aria2c_name(path_to_utf8(tmp.filename())), "--", url});
    } else if (name != "httpie") {
        add({"--", url});
    }
    {
        std::string exe = cmd.front();
        const std::size_t cut = exe.find_last_of("/\\");
        if (cut != std::string::npos) exe = exe.substr(cut + 1);
        say(exe + " command line: " + shell_quote(cmd), MMRL_LOG_DEBUG);
    }

    real_download_ = true;
    const fs::path part_path = path_from_utf8(tmpfilename);
    bool cancelled = false;
    auto stop = [&]() {
        progress_.downloaded_bytes = file_size_or_zero(part_path);
        session_bytes_ = progress_.downloaded_bytes;
        try {
            report(MMRL_PROGRESS_DOWNLOADING, false);
        } catch (const Cancelled &) {
            cancelled = true;
        }
        return cancelled;
    };
    std::string cookie_input;
    if (cookies_on_stdin) {
        /* _call_process: Popen.run(cmd, text=True, input=...) with _really_save's lines. */
        if (jar) cookie_input = jar->cookie_lines();
#ifdef _WIN32
        std::string crlf;
        for (char ch : cookie_input) {
            if (ch == '\n') crlf += '\r';
            crlf += ch;
        }
        cookie_input.swap(crlf);
#endif
    }
    ProcessResult r = run_process(cmd, stop, 64u * 1024 * 1024, cookies_on_stdin ? &cookie_input : nullptr);
    if (cancelled) throw Cancelled{};
    if (!r.started) throw Error(MMRL_ERR_DOWNLOAD, name + " could not be run");
    if (!r.err.empty()) say(r.err, MMRL_LOG_DEBUG); /* yt-dlp leaves the program's messages on the terminal. */
    if (r.exit_code != 0) throw Error(MMRL_ERR_DOWNLOAD, name + " exited with code " + std::to_string(r.exit_code));

    std::error_code ec;
    if (!fs::exists(part_path, ec)) throw Error(MMRL_ERR_DOWNLOAD, name + " did not write " + tmpfilename);
    const unsigned long long size = file_size_or_zero(part_path);
    if (tmpfilename != filename) move_into_place(part_path, path_from_utf8(filename), tmpfilename, filename);
    progress_.downloaded_bytes = progress_.total_bytes = size;
    session_bytes_ = size;
    report(MMRL_PROGRESS_FINISHED, true);
}

void Job::found(const std::string &filename) {
    progress_.downloaded_bytes = progress_.total_bytes = file_size_or_zero(path_from_utf8(filename));
    report(MMRL_PROGRESS_ALREADY_DOWNLOADED, true);
}

const mmrl_selection::Download &download_at(const mmrl_selection *selection, std::size_t index) {
    if (!selection || index >= selection->downloads.size()) {
        throw Error(MMRL_ERR_INVALID_ARGUMENT, "index is past the selection's downloads");
    }
    return selection->downloads[index];
}

MetadataLogger metadata_log(const ExtrasLogger &log) {
    if (!log) return {};
    return [log](MetadataLog level, const std::string &msg) {
        log(level == MetadataLog::Info ? ExtrasLevel::Info : level == MetadataLog::Warning ? ExtrasLevel::Warning : ExtrasLevel::Debug, msg);
    };
}

/* The postprocessors yt-dlp runs 'before_dl': --parse-metadata before_dl:..., --convert-subs, then --convert-thumbnails. */
void run_before_download(mmrl_download &d, const Options &o, const ExtrasLogger &log) {
    if (d.metadata_actions) run_metadata_actions(*d.metadata_actions, "before_dl", d.info, metadata_log(log), d.na_placeholder);
    if (o.convert_subs.empty() && o.convert_thumbnails.empty()) return;
    pp::Context c;
    c.log = [&log](pp::Level level, const std::string &msg) {
        if (log) log(level == pp::Level::Info ? ExtrasLevel::Info : level == pp::Level::Warning ? ExtrasLevel::Warning : ExtrasLevel::Debug, msg);
    };
    c.run = [](const std::vector<std::string> &argv) { return run_process(argv); };
    c.pp_args = o.pp_args;
    c.keep_video = (o.flags & MMRL_DOWNLOAD_KEEP_VIDEO) != 0;
    c.tools = pp::find_tools(o.ffmpeg_location, c.run, c.log);

    Value &info = d.info;
    info.set("__files_to_move", pp::files_to_move_value(d.files_to_move));
    try {
        if (!o.convert_subs.empty()) pp::finish_files(c, info, pp::subtitles_convertor(c, info, o.convert_subs));
        if (!o.convert_thumbnails.empty()) pp::finish_files(c, info, pp::thumbnails_convertor(c, info, o.convert_thumbnails));
    } catch (const pp::PostProcessingError &e) {
        d.files_to_move = pp::files_to_move_list(info);
        info.erase("__files_to_move");
        throw Error(MMRL_ERR_POSTPROCESS, "Preprocessing: " + e.message);
    }
    d.files_to_move = pp::files_to_move_list(info);
    info.erase("__files_to_move");
}

std::unique_ptr<mmrl_download> run(mmrl_instance &instance, const mmrl_selection &selection, std::size_t index,
                                   const Options &options) {
    const mmrl_selection::Download &d = download_at(&selection, index);
    auto result = std::make_unique<mmrl_download>();
    result->info = d.info;
    result->live = selection.live;
    result->metadata_actions = selection.metadata_actions;
    result->sponsorblock_query = selection.sponsorblock_query;
    result->sponsorblock_remove = selection.sponsorblock_remove;
    result->na_placeholder = options.na_placeholder;
    ExtrasLogger log = [&options](ExtrasLevel level, const std::string &msg) {
        if (!options.log) return;
        mmrl_log_level l = level == ExtrasLevel::Info ? MMRL_LOG_INFO : level == ExtrasLevel::Warning ? MMRL_LOG_WARNING : MMRL_LOG_DEBUG;
        options.log(options.log_user_data, l, msg.c_str());
    };
    /* yt-dlp's process_info starts with the 'video' preprocessors, before the file is named. */
    if (result->metadata_actions) {
        run_metadata_actions(*result->metadata_actions, "video", result->info, metadata_log(log), result->na_placeholder);
    }
    const std::string full_filename = prepare_filename(result->info, options);
    const std::string temp_filename = prepare_filename(result->info, options, "temp");
    {
        std::error_code ec;
        fs::path abs = fs::absolute(path_from_utf8(full_filename), ec);
        auto u8 = (ec ? path_from_utf8(full_filename) : abs).lexically_normal().parent_path().u8string();
        result->final_dir.assign(u8.begin(), u8.end());
    }
    result->no_overwrites = (options.flags & MMRL_DOWNLOAD_NO_OVERWRITES) != 0;
    Job job(instance, options);

    /* The files process_info writes before the download. */
    const Overwrites overwrites = (options.flags & MMRL_DOWNLOAD_FORCE_OVERWRITES) ? Overwrites::Force
                                  : result->no_overwrites                          ? Overwrites::Never
                                                                                   : Overwrites::Default;
    {
        ExtraFilesOptions x;
        const unsigned f = options.flags;
        x.write_description = (f & MMRL_DOWNLOAD_WRITE_DESCRIPTION) != 0;
        x.write_info_json = (f & MMRL_DOWNLOAD_WRITE_INFO_JSON) != 0;
        x.clean_info_json = !(f & MMRL_DOWNLOAD_NO_CLEAN_INFO_JSON);
        x.write_thumbnail = (f & MMRL_DOWNLOAD_WRITE_THUMBNAIL) != 0;
        x.write_all_thumbnails = (f & MMRL_DOWNLOAD_WRITE_ALL_THUMBNAILS) != 0;
        x.write_subs = selection.subs_requested;
        x.write_url_link = (f & MMRL_DOWNLOAD_WRITE_URL_LINK) != 0;
        x.write_webloc_link = (f & MMRL_DOWNLOAD_WRITE_WEBLOC_LINK) != 0;
        x.write_desktop_link = (f & MMRL_DOWNLOAD_WRITE_DESKTOP_LINK) != 0;
        if (f & MMRL_DOWNLOAD_WRITE_LINK) {
#if defined(__APPLE__)
            x.write_webloc_link = true;
#elif defined(__linux__)
            x.write_desktop_link = true;
#else
            x.write_url_link = true;
#endif
        }
        x.overwrites = overwrites;
        x.sleep_subtitles = options.sleep_subtitles;
        x.epoch = static_cast<long long>(std::time(nullptr));
        x.version = mmrl_version();
        const OutputNaming naming = naming_of(options);
        Value &info = result->info;
        x.output_path = [&info, &naming](const std::string &type) { return prepare_output_filename(info, type, naming); };
        ExtraFetcher fetch = [&job](const std::string &url, const Value *headers) { return job.fetch_extra(url, headers); };
        x.download_subtitle = [&job](const std::string &url, const Value *headers, const std::string &file) {
            return job.download_subtitle(url, headers, file);
        };
        ExtraFiles extras = write_extra_files(result->info, full_filename, temp_filename, x, fetch, log);
        result->files_to_move = std::move(extras.files_to_move);
        result->clean_info_json = x.clean_info_json;
        result->prepare_filename = [naming](const Value &info, const std::string &type) {
            return prepare_output_filename(info, type, naming);
        };
    }
    run_before_download(*result, options, log);
    if (options.flags & MMRL_DOWNLOAD_SKIP_DOWNLOAD) {
        result->filename = move_files_after_download(temp_filename, result->final_dir, result->files_to_move, false,
                                                     overwrites, log);
        result->files_to_move.clear();
        result->info.set("filepath", Value::string(result->filename));
        result->skipped = true;
        return result;
    }
    result->filename = temp_filename;
    if (full_filename != temp_filename && !(options.flags & MMRL_DOWNLOAD_FORCE_OVERWRITES)) {
        /* existing_video_file: the finished file is already where it belongs. */
        std::error_code ec;
        if (fs::exists(path_from_utf8(full_filename), ec)) {
            job.begin(full_filename, 0, 1);
            job.found(full_filename);
            result->filename = full_filename;
            result->files.push_back(full_filename);
            return result;
        }
    }
    const std::size_t n = d.streams.size();
    result->needs_merge = n > 1;
    if (n > 1 && !(options.flags & MMRL_DOWNLOAD_FORCE_OVERWRITES)) {
        /* The merged file is already there, as yt-dlp's existing_video_file finds it. */
        std::error_code ec;
        if (fs::exists(path_from_utf8(result->filename), ec)) {
            job.begin(result->filename, 0, 1);
            job.found(result->filename);
            result->files.push_back(result->filename);
            result->needs_merge = false;
            return result;
        }
    }
    std::vector<const MediaCandidate *> streams;
    for (std::size_t i = 0; i < n; ++i) streams.push_back(&selection.candidates[d.streams[i]]);
    std::optional<bool> ffmpeg_available;
    auto ffmpeg_ok = [&]() {
        if (!ffmpeg_available) {
            pp::Runner run = [](const std::vector<std::string> &argv) { return run_process(argv); };
            ffmpeg_available = pp::find_tools(options.ffmpeg_location, run, {}).available();
        }
        return *ffmpeg_available;
    };
    auto all_supported = [&]() {
        return std::all_of(streams.begin(), streams.end(), [](const MediaCandidate *m) { return ffmpeg_supports(*m); });
    };
    /* yt-dlp's get_suitable_downloader for the whole download: FFmpegFD when every stream picks it and one ffmpeg
       run can read them all (can_merge_formats), else the one downloader they share, else none. */
    std::map<std::string, std::optional<ExternalTool>> tools_found;
    auto find_tool = [&tools_found](const std::string &ed) -> const ExternalTool * {
        auto it = tools_found.find(ed);
        if (it == tools_found.end()) it = tools_found.emplace(ed, find_external_tool(ed)).first;
        return it->second ? &*it->second : nullptr;
    };
    std::vector<Downloader> picks;
    std::vector<const ExternalTool *> tools;
    for (const MediaCandidate *m : streams) {
        const ExternalTool *tool = nullptr;
        picks.push_back(pick_downloader(options, *m, selection.live, ffmpeg_ok, find_tool, &tool));
        tools.push_back(tool);
    }
    const bool one_ffmpeg_run = std::all_of(picks.begin(), picks.end(), [](Downloader p) { return p == Downloader::FFmpeg; }) &&
                                all_supported() && ffmpeg_ok();
    if (wants_section(d.info)) {
        /* _get_suitable_downloader picks FFmpegFD for a section when it can, and nothing else can cut one. */
        const bool available = ffmpeg_ok();
        if (!all_supported() || !available) {
            throw Error(MMRL_ERR_UNSUPPORTED, std::string(available ? "This format cannot be partially downloaded"
                                                                    : "You have requested downloading the video partially, but ffmpeg is not installed") +
                                                  ". Aborting");
        }
    }
    if (wants_section(d.info) || one_ffmpeg_run) {
        result->needs_merge = false;
        std::error_code ec;
        if (!(options.flags & MMRL_DOWNLOAD_FORCE_OVERWRITES) && fs::exists(path_from_utf8(result->filename), ec)) {
            job.begin(result->filename, 0, 1);
            job.found(result->filename);
            result->files.push_back(result->filename);
            return result;
        }
        try {
            job.ffmpeg_download(streams, d.info, result->filename, selection.live);
        } catch (const Cancelled &) {
            throw Error(MMRL_ERR_CANCELLED, "the download was cancelled");
        }
        result->files.push_back(result->filename);
        result->real_download = job.real_download();
        return result;
    }
    try {
        for (std::size_t i = 0; i < n; ++i) {
            const MediaCandidate &media = *streams[i];
            std::string name = result->filename;
            const Value *requested = d.info.find("requested_formats");
            const Value *format = requested && requested->type() == Value::Type::Array && i < requested->items().size()
                                      ? &requested->items()[i]
                                      : nullptr;
            if (n > 1) {
                /* The stream's own ext and id, as the requested format lists them. */
                std::string ext = media.ext ? *media.ext : d.ext, id = media.format_id;
                if (format) {
                    if (const Value *e = format->find("ext"); e && e->is_string()) ext = e->as_string();
                    if (const Value *fid = format->find("format_id"); fid && fid->is_string()) id = fid->as_string();
                }
                name = stream_filename(result->filename, d.ext, ext, id);
            }
            Downloader use = picks[i];
            if (use == Downloader::FFmpeg && !ffmpeg_ok() && selection.live) {
                /* yt-dlp would fail here; MMRL's own downloader can still follow the stream. */
                job.warn("Live streams are downloaded with ffmpeg, which is not installed. MMRL's own downloader will be used");
                use = Downloader::Native;
            }
            if (use == Downloader::Native) {
                job.set_info(&d.info);
                job.download_stream(media, name, i, n, selection.live, result->files);
                continue;
            }
            /* yt-dlp's dl() for one requested format: the download's info with that format's fields. */
            Value info = d.info;
            if (format) {
                info.erase("requested_formats");
                for (const auto &[k, v] : format->members()) info.set(k, v);
            }
            const fs::path path = path_from_utf8(name);
            std::error_code ec;
            if (fs::exists(path, ec)) {
                if (options.flags & MMRL_DOWNLOAD_FORCE_OVERWRITES) {
                    remove_quietly(path);
                    remove_quietly(path_from_utf8(name + ".part"));
                } else {
                    job.begin(name, i, n);
                    job.found(name);
                    result->files.push_back(name);
                    continue;
                }
            }
            if (use == Downloader::External) {
                job.external_download(*tools[i], media, info, name, i, n);
            } else {
                job.ffmpeg_download({&media}, info, name, selection.live, i, n);
            }
            result->files.push_back(name);
        }
    } catch (const Cancelled &) {
        throw Error(MMRL_ERR_CANCELLED, "the download was cancelled");
    }
    result->real_download = job.real_download();
    result->aborted = job.aborted();
    return result;
}

bool run_test_format(mmrl_instance &instance, const MediaCandidate &media, const std::string &dir, const TestLog &log) {
    /* yt-dlp gives the test downloader only these parameters, so it has no retries and no rate limit. */
    Options o;
    o.flags = MMRL_DOWNLOAD_TEST | MMRL_DOWNLOAD_NO_PART | MMRL_DOWNLOAD_FORCE_OVERWRITES | MMRL_DOWNLOAD_ABORT_ON_UNAVAILABLE_FRAGMENT;
    o.retries = 0;
    o.fragment_retries = 0;
    o.log = [](void *user, mmrl_log_level level, const char *msg) {
        if (level != MMRL_LOG_WARNING && level != MMRL_LOG_ERROR) return; /* The test downloader is quiet. */
        const TestLog &out = *static_cast<const TestLog *>(user);
        if (out) out(level, msg ? msg : "");
    };
    o.log_user_data = const_cast<TestLog *>(&log);

    std::error_code ec;
    fs::path folder = dir.empty() ? fs::temp_directory_path(ec) : path_from_utf8(dir);
    if (!dir.empty()) fs::create_directories(folder, ec);
    /* As Python's NamedTemporaryFile(suffix='.tmp'): a new file with a random name. */
    static const char kLetters[] = "abcdefghijklmnopqrstuvwxyz0123456789_";
    std::random_device random;
    fs::path file;
    for (int attempt = 0; attempt < 100; ++attempt) {
        std::string name = "tmp";
        for (int i = 0; i < 8; ++i) name += kLetters[random() % (sizeof kLetters - 1)];
        fs::path candidate = folder / path_from_utf8(name + ".tmp");
        if (!fs::exists(candidate, ec)) {
            file = candidate;
            break;
        }
    }
    if (file.empty()) return false;
    { std::ofstream create(file, std::ios::binary); }
    const std::string filename = path_to_utf8(file);
    bool ok = false;
    try {
        Job job(instance, o);
        std::vector<std::string> files;
        job.download_stream(media, filename, 0, 1, false, files);
        ok = !job.aborted();
    } catch (const Cancelled &) {
    } catch (const Error &e) {
        /* What yt-dlp's downloader reports as an error is printed; what it raises (a 404, say) is not. */
        if (e.status() == MMRL_ERR_DOWNLOAD && log) log(MMRL_LOG_ERROR, e.what());
    } catch (const std::exception &) {
    }
    for (const char *suffix : {"", ".part", ".ytdl"}) remove_quietly(path_from_utf8(filename + suffix));
    return ok;
}

}  // namespace

bool test_format(mmrl_instance &instance, const MediaCandidate &media, const std::string &dir, const TestLog &log) {
    return run_test_format(instance, media, dir, log);
}

std::optional<std::string> head_request_error(mmrl_instance &instance, const std::string &url) {
    Job job(instance, Options{});
    return job.head_error(url);
}

std::string http_error_text(int status) { return http_error(status); }

}  // namespace mmrl

extern "C" {

void mmrl_download_options_init(mmrl_download_options *options) {
    if (!options) return;
    std::memset(options, 0, sizeof *options);
    options->struct_size = sizeof *options;
    options->retries = 10;
    options->fragment_retries = 10;
    options->retry_sleep_http.limit = -1;
    options->retry_sleep_fragment.limit = -1;
    options->file_access_retries = 3;
    options->retry_sleep_file_access.limit = -1;
    options->stall_timeout_ms = 20000;
    options->concurrent_fragments = 1;
    options->hls_use_mpegts = -1;
    options->hls_prefer_native = -1;
    options->no_progress = -1;
    options->update_time = -1;
}

mmrl_status mmrl_download_selection(mmrl_instance *instance, const mmrl_selection *selection, size_t index,
                                    const mmrl_download_options *options, mmrl_download **out_download) {
    if (out_download) *out_download = nullptr;
    if (!instance) return MMRL_ERR_INVALID_ARGUMENT;
    std::string &error = instance->last_error;
    error.clear();
    if (!selection || !out_download) {
        error = "selection and out_download must not be NULL";
        return MMRL_ERR_INVALID_ARGUMENT;
    }
    try {
        mmrl::load_pending_cookies(instance->fetcher); /* Before any request, so no retry takes it for a failed fetch. */
        mmrl::Options o = mmrl::read_options(options);
        *out_download = mmrl::run(*instance, *selection, index, o).release();
        return MMRL_OK;
    } catch (const mmrl::Error &e) {
        error = e.what();
        return e.status();
    } catch (const std::bad_alloc &) {
        error = "out of memory";
        return MMRL_ERR_OUT_OF_MEMORY;
    } catch (const std::filesystem::filesystem_error &e) {
        error = e.what();
        return MMRL_ERR_IO;
    } catch (const std::exception &e) {
        error = e.what();
        return MMRL_ERR_INTERNAL;
    }
}

mmrl_status mmrl_concat_playlist(mmrl_instance *instance, const char *playlist_json, const char *template_json,
                                 const mmrl_download_options *download_options, const mmrl_postprocess_options *options,
                                 int only_multi_video, char **out_playlist_json) {
    if (out_playlist_json) *out_playlist_json = nullptr;
    if (!instance) return MMRL_ERR_INVALID_ARGUMENT;
    std::string &error = instance->last_error;
    error.clear();
    using namespace mmrl;
    Value info, extra = Value::object();
    if (!playlist_json || !read_json(playlist_json, info) || !info.is_object()) {
        error = "playlist_json must be a JSON object";
        return MMRL_ERR_INVALID_ARGUMENT;
    }
    if (template_json && (!read_json(template_json, extra) || !extra.is_object())) {
        error = "template_json must be a JSON object";
        return MMRL_ERR_INVALID_ARGUMENT;
    }
    try {
        Options o = read_options(download_options);
        const OutputNaming naming = naming_of(o);
        PrepareFilename prepare = [&extra, &naming](const Value &fields, const std::string &type) {
            Value merged = extra;
            for (const auto &m : fields.members()) merged.set(m.first, m.second);
            return prepare_output_filename(merged, type, naming);
        };
        concat_playlist(info, options, prepare, only_multi_video != 0);
        if (out_playlist_json) {
            std::string json;
            write_json(info, json);
            char *copy = static_cast<char *>(std::malloc(json.size() + 1));
            if (!copy) {
                error = "out of memory";
                return MMRL_ERR_OUT_OF_MEMORY;
            }
            std::memcpy(copy, json.c_str(), json.size() + 1);
            *out_playlist_json = copy;
        }
        return MMRL_OK;
    } catch (const pp::PostProcessingError &e) {
        error = e.message;
        return MMRL_ERR_POSTPROCESS;
    } catch (const pp::Cancelled &) {
        error = "post-processing was cancelled";
        return MMRL_ERR_CANCELLED;
    } catch (const Error &e) {
        error = e.what();
        return e.status();
    } catch (const std::bad_alloc &) {
        error = "out of memory";
        return MMRL_ERR_OUT_OF_MEMORY;
    } catch (const std::filesystem::filesystem_error &e) {
        error = e.what();
        return MMRL_ERR_IO;
    } catch (const std::exception &e) {
        error = e.what();
        return MMRL_ERR_INTERNAL;
    }
}

mmrl_status mmrl_write_playlist_files(mmrl_instance *instance, const char *playlist_json, const char *template_json,
                                      const mmrl_download_options *options, int updated, int *out_info_json_written) {
    if (out_info_json_written) *out_info_json_written = 0;
    if (!instance) return MMRL_ERR_INVALID_ARGUMENT;
    std::string &error = instance->last_error;
    error.clear();
    using namespace mmrl;
    Value info, fields;
    if (!playlist_json || !read_json(playlist_json, info) || !info.is_object()) {
        error = "playlist_json must be a JSON object";
        return MMRL_ERR_INVALID_ARGUMENT;
    }
    if (template_json) {
        if (!read_json(template_json, fields) || !fields.is_object()) {
            error = "template_json must be a JSON object";
            return MMRL_ERR_INVALID_ARGUMENT;
        }
    } else {
        fields = info;
    }
    try {
        Options o = read_options(options);
        ExtrasLogger log = [&o](ExtrasLevel level, const std::string &msg) {
            if (!o.log) return;
            mmrl_log_level l = level == ExtrasLevel::Info ? MMRL_LOG_INFO : level == ExtrasLevel::Warning ? MMRL_LOG_WARNING : MMRL_LOG_DEBUG;
            o.log(o.log_user_data, l, msg.c_str());
        };
        ExtraFilesOptions x;
        const unsigned f = o.flags;
        x.write_info_json = (f & MMRL_DOWNLOAD_WRITE_INFO_JSON) != 0;
        x.clean_info_json = !(f & MMRL_DOWNLOAD_NO_CLEAN_INFO_JSON);
        x.write_description = !updated && (f & MMRL_DOWNLOAD_WRITE_DESCRIPTION) != 0;
        x.write_thumbnail = !updated && (f & MMRL_DOWNLOAD_WRITE_THUMBNAIL) != 0;
        x.write_all_thumbnails = !updated && (f & MMRL_DOWNLOAD_WRITE_ALL_THUMBNAILS) != 0;
        x.overwrites = (f & MMRL_DOWNLOAD_FORCE_OVERWRITES) ? Overwrites::Force
                       : (f & MMRL_DOWNLOAD_NO_OVERWRITES)  ? Overwrites::Never
                                                            : Overwrites::Default;
        x.epoch = static_cast<long long>(std::time(nullptr));
        x.version = mmrl_version();
        const OutputNaming naming = naming_of(o);
        x.output_path = [&fields, &naming](const std::string &type) { return prepare_output_filename(fields, type, naming); };
        if (updated) {
            rewrite_playlist_info_json(info, x, log);
        } else {
            Job job(*instance, o);
            ExtraFetcher fetch = [&job](const std::string &url, const Value *headers) { return job.fetch_extra(url, headers); };
            bool written = write_playlist_files(info, x, fetch, log);
            if (out_info_json_written) *out_info_json_written = written ? 1 : 0;
        }
        return MMRL_OK;
    } catch (const Error &e) {
        error = e.what();
        return e.status();
    } catch (const std::bad_alloc &) {
        error = "out of memory";
        return MMRL_ERR_OUT_OF_MEMORY;
    } catch (const std::filesystem::filesystem_error &e) {
        error = e.what();
        return MMRL_ERR_IO;
    } catch (const std::exception &e) {
        error = e.what();
        return MMRL_ERR_INTERNAL;
    }
}

void mmrl_download_free(mmrl_download *download) { delete download; }

const char *mmrl_download_filename(const mmrl_download *download) { return download ? download->filename.c_str() : nullptr; }

size_t mmrl_download_file_count(const mmrl_download *download) { return download ? download->files.size() : 0; }

const char *mmrl_download_file(const mmrl_download *download, size_t index) {
    if (!download || index >= download->files.size()) return nullptr;
    return download->files[index].c_str();
}

int mmrl_download_needs_merge(const mmrl_download *download) { return download && download->needs_merge ? 1 : 0; }

int mmrl_download_aborted(const mmrl_download *download) { return download && download->aborted ? 1 : 0; }

const char *mmrl_download_info_json(const mmrl_download *download) {
    if (!download) return nullptr;
    try {
        download->info_json.clear();
        mmrl::write_json(mmrl::sanitize_info(download->info, true, static_cast<long long>(std::time(nullptr)),
                                             mmrl_version()),
                         download->info_json);
    } catch (...) {
        download->info_json = "{}";
    }
    return download->info_json.c_str();
}

mmrl_status mmrl_prepare_filename(mmrl_instance *instance, const mmrl_selection *selection, size_t index,
                                  const mmrl_download_options *options, char **out_filename) {
    if (out_filename) *out_filename = nullptr;
    if (!instance) return MMRL_ERR_INVALID_ARGUMENT;
    std::string &error = instance->last_error;
    error.clear();
    if (!selection || !out_filename) {
        error = "selection and out_filename must not be NULL";
        return MMRL_ERR_INVALID_ARGUMENT;
    }
    try {
        mmrl::Options o = mmrl::read_options(options);
        mmrl::Value info = mmrl::download_at(selection, index).info;
        if (selection->metadata_actions) mmrl::run_metadata_actions(*selection->metadata_actions, "video", info, {}, o.na_placeholder);
        std::string name = mmrl::prepare_filename(info, o);
        char *copy = static_cast<char *>(std::malloc(name.size() + 1));
        if (!copy) throw std::bad_alloc();
        std::memcpy(copy, name.c_str(), name.size() + 1);
        *out_filename = copy;
        return MMRL_OK;
    } catch (const mmrl::Error &e) {
        error = e.what();
        return e.status();
    } catch (const std::bad_alloc &) {
        error = "out of memory";
        return MMRL_ERR_OUT_OF_MEMORY;
    } catch (const std::exception &e) {
        error = e.what();
        return MMRL_ERR_INTERNAL;
    }
}

void mmrl_free_string(char *string) { std::free(string); }

}  // extern "C"
