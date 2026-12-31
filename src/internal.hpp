#ifndef MMRL_INTERNAL_HPP
#define MMRL_INTERNAL_HPP

#include "mmrl/mmrl.h"
#include "headers.hpp"
#include "format_select.hpp"
#include "manifest.hpp"
#include "metadata.hpp"
#include "regex.hpp"
#include "value.hpp"

#include <cstddef>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

struct lua_State;

namespace mmrl {

/* mmrl.keys(t) for the table at the top of the stack: pops it, pushes the list of its keys in order. */
int lua_keys_in_order(lua_State *L);

/* Whether the table at idx keeps a key order of its own: a decoded JSON object or an mmrl.ordered table. */
bool lua_has_key_order(lua_State *L, int idx);

/* Thrown inside MMRL and turned into a status at the C boundary. */
class Error : public std::runtime_error {
public:
    Error(mmrl_status status, const std::string &message, bool bare = false)
        : std::runtime_error(message), status_(status), bare_(bare) {}
    mmrl_status status() const noexcept { return status_; }
    /* mmrl.fail with { bare = true }: the message is shown as is, with no "[adapter]" in front. */
    bool bare() const noexcept { return bare_; }

private:
    mmrl_status status_;
    bool bare_;
};

/* ---- URLs (url.cpp) ---- */

struct Url {
    std::string scheme;   /* Lowercase, "http" or "https"; "file" or "data" from parse_media_url; any other from parse_app_url. */
    std::string host;     /* Lowercase, no trailing dot. IPv6 keeps its brackets. */
    std::string port;     /* Digits, or empty. */
    std::string path;     /* Starts with "/", or is empty. */
    std::string query;    /* Without "?", or empty. */
    std::string fragment; /* Without "#", or empty. */
    bool has_query = false;
    bool has_fragment = false;

    std::string str() const;
};

constexpr std::size_t kMaxUrlLength = 8192;

/* Parses an absolute http(s) URL. Returns nothing if it is not one. */
std::optional<Url> parse_http_url(std::string_view text);

/* Also takes "file:" URLs (host empty, "localhost" or another name; "file:/path" is read as "file:///path") and
   "data:" URLs, whose path holds all that follows "data:". For the places a media URL may be local. */
std::optional<Url> parse_media_url(std::string_view text);
/* True if text starts with "file:" or "data:", in any case. */
bool is_local_url(std::string_view text);
/* An app link such as "instagram://media?id=1": any scheme but http(s), file and data, kept whole after the
   colon in path (host empty). Only the adapter that claims the scheme takes one. */
std::optional<Url> parse_app_url(std::string_view text);

/* Resolves ref against an absolute http(s) base, as a browser would for an href. */
std::optional<std::string> resolve_url(std::string_view base, std::string_view ref);

/* True for request headers the transport sets itself, which adapters and media may not set. */
bool is_forbidden_request_header(std::string_view name);

/* Percent-encodes bytes outside printable ASCII so every transport gets the same URL. */
std::string wire_url(const std::string &url);

/* True if host matches pattern: an exact name, or "*.example.com" for its subdomains. */
bool host_matches(std::string_view pattern, std::string_view host);

/* ---- Python conversions (outtmpl.cpp) ---- */

/* Python's float() and int() on a string: spaces around, "_" between digits; float takes inf and nan.
   int gives nothing past the range of long long. */
std::optional<double> parse_python_float(const std::string &s);
std::optional<long long> parse_python_int(const std::string &s);

/* ---- Files (fs.cpp) ---- */

struct SourceFile {
    std::string name;     /* File name only, UTF-8. */
    std::string contents;
};

constexpr std::size_t kMaxAdapterFileBytes = 4u * 1024u * 1024u;

/* Reads every *.lua file directly inside an absolute directory, sorted by name. */
std::vector<SourceFile> read_adapter_dir(const std::string &dir_utf8);

/* ---- Limits ---- */

struct Limits {
    std::size_t max_response_bytes;
    std::size_t max_fetches;
    std::size_t memory_bytes;
    unsigned long long instructions;
};

/* ---- Discovery state shared with adapters ---- */

/* Settings for the built-in transport. */
struct TransportConfig {
    std::string user_agent;
    std::optional<std::string> proxy; /* Nothing: system setting. Empty: no proxy. */
    unsigned long timeout_ms = 30000; /* The whole request. 0: no limit. */
    unsigned int max_redirects = 10;
    /* Downloads: give up when no data arrives for this long (and when connecting takes this long). 0: off. */
    unsigned long stall_timeout_ms = 0;
    /* --no-check-certificate: false accepts any server certificate. */
    bool verify_certificates = true;
    /* --source-address, -4 and -6: the local address to connect from. Its family (IPv6 when it holds a
       ":") also picks the server addresses tried, as yt-dlp's create_connection picks them. */
    std::optional<std::string> source_address;
    /* --client-certificate, --client-certificate-key and --client-certificate-password. */
    std::optional<std::string> client_certificate, client_certificate_key, client_certificate_password;
    /* --print-traffic: each line of each request and response. */
    void (*traffic)(void *user_data, const char *line) = nullptr;
    void *traffic_user_data = nullptr;
};

/* Write a request (headers and body as sent) or one response's status line and
   headers (as received, ending with the blank line) to config.traffic. */
void trace_sent(const TransportConfig &config, std::string_view data);
void trace_reply(const TransportConfig &config, std::string_view block);

class CookieJar;

struct Fetcher {
    mmrl_fetch_fn fetch = nullptr;
    void *user_data = nullptr;
    bool builtin = false;
    /* The instance's cookies: sent with every request and kept from every response, as yt-dlp's cookiejar. */
    std::shared_ptr<CookieJar> cookies;
    /* yt-dlp's params['http_headers']: sent with every request that does not set the header itself. */
    std::shared_ptr<const HeaderList> headers;
    /* --enable-file-urls: file: URLs are read from local files. data: URLs are always answered. */
    bool enable_file_urls = false;
};

/* Answers a file: or data: URL as urllib does, without a transport. Returns false, touching nothing, for any
   other URL. */
bool fetch_local_url(const Fetcher &fetcher, const std::string &url, mmrl_fetch_sink &sink, mmrl_status &status);
/* Whether a file's type may also come from the system's tables (mime.types files, the Windows registry), as
   Python's mimetypes reads them, or only from Python's own. For tests; call it before the first file: URL. */
void use_system_mime_types(bool use);

/*
 * Every request goes through here. The jar's Cookie header is added (unless the
 * request has one) and Set-Cookie headers are kept. With the built-in transport
 * the redirects are followed here, one request at a time, as yt-dlp's
 * RedirectHandler follows them. user_data is what the callback is given.
 */
mmrl_status perform_fetch(const Fetcher &fetcher, void *user_data, const std::string &url, mmrl_fetch_sink &sink);

/* Reads the cookie file mmrl_set_cookie_file named, if it has not been read yet.
   Throws Error(MMRL_ERR_COOKIES) with yt-dlp's message when it cannot be loaded. */
void load_pending_cookies(const Fetcher &fetcher);

/* ---- Built-in transport (transport_*.cpp) ---- */

/* True when this build has a built-in transport. */
bool builtin_transport_available();
/* Whether the built-in transport can connect from a chosen local address (WinHTTP cannot). */
bool builtin_transport_binds_source_address();

/* An mmrl_fetch_fn over the built-in transport. user_data is a TransportConfig. */
mmrl_status builtin_fetch(void *user_data, const char *url, mmrl_fetch_sink *sink);

/* ---- Generic discovery (generic_lua.cpp, generated from src/generic.lua) ---- */

extern const unsigned char kGenericLua[];
extern const std::size_t kGenericLuaSize;

class Adapter;

/* mmrl_set_login: yt-dlp's credential options (ABI 19). */
struct LoginSettings {
    std::optional<std::string> username, password, twofactor, video_password;
    bool use_netrc = false;
    std::optional<std::string> netrc_location; /* Nothing: the home folder. */
    std::optional<std::string> netrc_command;
    mmrl_prompt_fn prompt = nullptr;
    void *prompt_user_data = nullptr;
};

/* mmrl_set_log: where adapters' messages go. */
struct LogSink {
    mmrl_log_fn fn = nullptr;
    void *user_data = nullptr;
    void operator()(mmrl_log_level level, const std::string &message) const {
        if (fn) fn(user_data, level, message.c_str());
    }
};

/* Lives for one mmrl_discover call. */
struct DiscoverContext {
    const Fetcher *fetcher = nullptr;
    bool ignore_no_formats_error = false; /* yt-dlp's ignore_no_formats_error, for mmrl.raise_no_formats. */
    bool no_playlist = false;              /* yt-dlp's noplaylist, for mmrl.no_playlist. */
    bool want_subtitles = false;           /* yt-dlp's writesubtitles or listsubtitles, for mmrl.want_subtitles. */
    bool no_check_formats = false;         /* yt-dlp's check_formats False, for mmrl.check_formats. */
    bool live_from_start = false;          /* yt-dlp's live_from_start, for mmrl.live_from_start. */
    double (*clock)(void *) = nullptr;     /* mmrl_config's clock, for mmrl.time; NULL: the system clock. */
    void *clock_user_data = nullptr;
    std::optional<int> age_limit;          /* yt-dlp's age_limit, for mmrl.age_limit. */
    std::shared_ptr<const Value> extractor_args; /* yt-dlp's extractor_args, for mmrl.configuration_arg. */
    int extractor_retries = 3;                   /* yt-dlp's extractor_retries; negative: no limit. */
    mmrl_retry_sleep retry_sleep_extractor{};    /* --retry-sleep extractor:EXPR, for mmrl.report_retry. */
    const Limits *limits = nullptr;
    const std::vector<std::unique_ptr<Adapter>> *adapters = nullptr; /* For mmrl.adapter_for. */
    std::size_t fetch_count = 0;
    /* Fragment lists handed to the adapter as "mmrl-fragments:<n>" tokens by the manifest helpers. */
    struct FragmentSet {
        std::shared_ptr<const FragmentList> fragments;
        std::shared_ptr<const IsmParams> ism;
    };
    std::vector<FragmentSet> fragment_sets;
    bool ignore_dynamic_mpd = false;      /* mmrl_config.ignore_dynamic_mpd. */
    bool hls_split_discontinuity = false; /* mmrl_config.hls_split_discontinuity. */
    const LoginSettings *login = nullptr;  /* mmrl_set_login. */
    LogSink log;                           /* mmrl_set_log. */
    const std::optional<std::string> *cache_dir = nullptr; /* mmrl_set_cache_dir: nullptr or nullopt when off. */
};

constexpr std::size_t kMaxFragmentSets = 4096;

/* The fragment set a token names, or nullptr. */
const DiscoverContext::FragmentSet *find_fragment_set(const DiscoverContext *context, std::string_view token);

/* Result checks shared with the manifest helpers (result_reader.cpp). */
bool valid_text(const std::string &s, std::size_t max, bool multiline);
bool valid_language(const std::string &s);
bool valid_format_id(const std::string &s);
bool id_char(char c);
bool codec_char(char c);

/* The DiscoverContext of the adapter call running in L, or nullptr (adapter.cpp). */
DiscoverContext *discover_context_of(lua_State *L);

/* Raises a Lua error that the adapter call reports with status (adapter.cpp). */
int adapter_fail(lua_State *L, mmrl_status status, const char *message);
/* Pushes mmrl.null (adapter.cpp). */
void push_lua_null(lua_State *L);
/* Whether the value at index is mmrl.null (adapter.cpp). */
bool is_lua_null(lua_State *L, int index);
/* Adds mmrl.re_search and the other regular expression functions to the table on top of L's stack (regex_lua.cpp). */
void register_regex(lua_State *L);
/* Adds the date and number readers to the table on top of L's stack, and runs src/helpers.lua (page_helpers.cpp). */
void register_page_helpers(lua_State *L);
void run_helpers_prelude(lua_State *L);
/* yt-dlp's unescapeHTML (page_helpers.cpp). */
std::string unescape_html(std::string_view text);

/* The manifest helpers: push a list of media tables and a subtitles table (manifest_lua.cpp). */
void push_manifest_media(lua_State *L, const ManifestResult &result, DiscoverContext *context);

/* True if s is well-formed UTF-8 (no overlongs, surrogates or values past U+10FFFF). */
bool is_valid_utf8(std::string_view s);

/* yt-dlp's mimetype2ext: the extension for a MIME type, or nullopt when its table has none (then
   *subtype_out gets the subtype, which mimetype2ext turns into the extension). */
std::optional<std::string> mimetype2ext_known(std::string_view mt, std::string *subtype_out = nullptr);
std::string mimetype2ext(std::string_view mt);

/* yt-dlp's determine_ext for a URL, with its default "unknown_video". */
std::string url_determine_ext(std::string_view url, std::string_view default_ext = "unknown_video");

struct MediaCandidate {
    mmrl_media_kind kind = MMRL_MEDIA_VIDEO;
    std::string url;
    std::string format_id;
    std::optional<std::string> ext;
    std::optional<std::string> mime_type;
    int width = 0;
    int height = 0;
    double bitrate_kbps = 0.0;
    std::string protocol; /* "http", "hls", "dash", "ism" or "mhtml". Filled in if the adapter left it out. */
    std::optional<std::string> protocol_name; /* yt-dlp's "http" or "https" as the adapter named it, over the URL's scheme;
                                                 or "m3u8" for an HLS stream that yt-dlp gives to ffmpeg. */
    std::optional<std::string> vcodec;
    std::optional<std::string> acodec;
    bool height_given = false; /* The adapter gave a height, 0 included: yt-dlp keeps "height": 0 for an audio rendition. */
    double fps = 0.0;
    bool fps_float = false; /* The adapter gave fps as a float, as yt-dlp's m3u8 FRAME-RATE, so it is written as 60.0, not 60. */
    double abr_kbps = 0.0;
    double vbr_kbps = 0.0;
    int asr = 0;
    int audio_channels = 0;
    unsigned long long filesize = 0;
    unsigned long long filesize_approx = 0;
    std::optional<std::string> format_note;
    std::optional<std::string> format_text; /* yt-dlp's "format", when the adapter gives one; otherwise "<id> - <resolution>". */
    std::optional<std::string> language;
    /* Added for format sorting (yt-dlp's names). */
    std::optional<double> preference;
    std::optional<double> quality;
    std::optional<double> language_preference;
    std::optional<double> source_preference;
    std::optional<std::string> dynamic_range; /* SDR, HDR10, HDR10+, HDR12, HLG or DV. */
    bool has_drm = false;
    bool drm_known = false;      /* has_drm was given, false included (manifest formats always give it). */
    bool needs_testing = false;   /* yt-dlp's __needs_testing: --check-formats' default tests it before choosing it. */
    std::optional<bool> working;  /* yt-dlp's __working: what a test download (--check-formats) found. */
    /* Added for downloading (milestone 5). */
    std::optional<std::string> manifest_url;
    std::optional<std::string> fragment_base_url;
    std::optional<std::string> container;
    std::optional<long long> format_index; /* HLS: the part of the playlist between discontinuities to download (from 0). */
    std::optional<long long> manifest_stream_number; /* DASH: which stream of its URL in the manifest (from 0). */
    bool is_dash_periods = false; /* DASH: the format joins the manifest's periods (yt-dlp's is_dash_periods). */
    bool is_from_start = false;   /* A live stream's format that downloads from its start (yt-dlp's is_from_start). */
    std::shared_ptr<const FragmentList> fragments;
    std::shared_ptr<const IsmParams> ism;
    /* Milestone 9w: a storyboard's grid (yt-dlp's rows and columns), the thumbnails in each of its images. */
    std::optional<double> duration; /* The format's own duration in seconds, as some yt-dlp extractors give it. */
    bool duration_integer = false;  /* Given as a whole number, so written without ".0". */
    bool duration_none = false;     /* Given as mmrl.null: yt-dlp's None, which a lone format's merge carries over. */
    int rows = 0;
    int columns = 0;
    std::optional<double> aspect_ratio; /* As the adapter gave it; otherwise width / height. */
    /* yt-dlp's downloader_options: ffmpeg's input and output arguments when ffmpeg downloads the format.
       Only arguments from a short list that cannot name a file (result_reader.cpp). */
    std::vector<std::string> ffmpeg_args;
    std::vector<std::string> ffmpeg_args_out;
    /* Milestone 8d: the format's http_headers, or the video's when the format has none (yt-dlp's
       ChainMap(format, info)). Nothing when neither set any. */
    std::optional<HeaderList> http_headers;
};

/* YoutubeDL._calc_headers without the cookies: the instance's headers with the format's over
   them, cleaned and without a Cookie header (fetch.cpp). */
HeaderList format_request_headers(const Fetcher &fetcher, const MediaCandidate &media);

/* What an adapter function returned, checked (result_reader.cpp). */
struct Extraction {
    enum class Type { Video, Playlist, Url, Empty }; /* Empty: a playlist entry with nothing in it. */
    Type type = Type::Video;
    Value info = Value::object();         /* Metadata fields, as yt-dlp names them. */
    std::vector<MediaCandidate> media;    /* Video only. */
    std::vector<Extraction> entries;      /* Playlist only: videos and "url" entries. */
    std::optional<std::string> url;       /* Url only: where the media is. */
    bool names_adapter = true;            /* Url only: false for ie = false, yt-dlp's url_result with no extractor. */
    std::optional<std::string> ie;        /* Url only: the adapter named with ie = "name". */
    std::optional<std::string> extractor_key; /* Video only: an extractor_key of its own, as yt-dlp's entries may set. */
    bool transparent = false;             /* Url only: yt-dlp's url_transparent, whose fields go over the page's. */
    std::optional<std::string> next_page; /* Playlist only: token for the adapter's page function. */
    bool no_id = false;                   /* Playlist only: id = mmrl.null, yt-dlp's playlist_result(id=None). */
};

/* Reads the table at the top of the Lua stack. Raises a Lua error if it is not a valid result. */
void read_extraction(lua_State *L, Extraction &out);
/* Reads the list of comments at the top of the Lua stack. Raises a Lua error if it is not valid. */
Value read_comment_list(lua_State *L);

/* ---- Lua adapters (adapter.cpp) ---- */

class Adapter {
public:
    /* Loads one adapter in its own sandboxed Lua state. Throws Error.
       builtin_generic: the built-in generic adapter, which lists no hosts. */
    Adapter(const SourceFile &file, const Limits &limits, bool builtin_generic = false);
    /* Loads a variant the file names in its 'variants' list, in a Lua state of its own: the file runs with
       the variant's name as its argument and returns that variant's table. */
    Adapter(const SourceFile &file, const Limits &limits, const std::string &variant);
    ~Adapter();
    Adapter(const Adapter &) = delete;
    Adapter &operator=(const Adapter &) = delete;

    const std::string &name() const noexcept { return name_; }
    /* yt-dlp's ie_key: the adapter's 'key', or its name with the first letter capitalized. */
    const std::string &key() const noexcept { return key_; }
    const std::string &file_name() const noexcept { return file_name_; }
    /* The names in the file's 'variants' list, for the file's first adapter. */
    const std::vector<std::string> &variants() const noexcept { return variants_; }
    const std::vector<std::string> &hosts() const noexcept { return hosts_; }
    bool handles(std::string_view host) const;
    /* The app link schemes the adapter's 'schemes' lists, lowercase. */
    const std::vector<std::string> &schemes() const noexcept { return schemes_; }
    bool claims_scheme(std::string_view scheme) const;
    /* Lists the host (or, for an app link, its scheme), and the URL matches one of its 'urls' patterns when it gives any. */
    bool handles(std::string_view url, std::string_view host) const;
    /* yt-dlp's get_temp_id: the "id" group of the first 'urls' pattern that matches url, or nothing. */
    std::optional<std::string> temp_id(std::string_view url) const;

    const std::string &search_prefix() const noexcept { return search_prefix_; } /* Empty: no search. */
    bool has_page() const noexcept { return has_page_; }

    /* Run the adapter's functions. Return nothing if it returned nil. Throw Error. */
    std::optional<Extraction> extract(const std::string &url, DiscoverContext &context);
    std::optional<Extraction> search(const std::string &query, std::optional<long long> limit, DiscoverContext &context);
    std::optional<Extraction> page(const std::string &token, DiscoverContext &context);
    /* The adapter's comments function (getcomments). Nothing when it returned nil (comments are off). */
    bool has_comments() const noexcept { return comments_ref_ != -2; }
    std::optional<Value> comments(const std::string &url, const std::string &id, DiscoverContext &context);

    /*
     * yt-dlp's InfoExtractor.initialize: the first time, signs in with the
     * adapter's login function when it has a netrc_machine and login info is
     * given, or warns that it cannot sign in when only a username is. Done
     * once; a sign-in that fails is tried again next time. url is the page
     * being discovered, passed to login. Throws Error.
     */
    void initialize(DiscoverContext &context, const std::string &url, bool new_extraction = true);
    const std::optional<std::string> &netrc_machine() const noexcept { return netrc_machine_; }

    /* Used by the Lua allocator, hook and host functions. */
    struct Runtime {
        std::size_t memory_used = 0;
        std::size_t memory_limit = 0;
        bool memory_exceeded = false;
        unsigned long long instruction_budget = 0;
        unsigned long long instructions_used = 0;
        bool instructions_exceeded = false;
        DiscoverContext *context = nullptr;
        mmrl_status failure = MMRL_OK; /* Set by host code before it raises a Lua error. */
        const Adapter *adapter = nullptr;
        std::optional<std::string> expected_error; /* Set by mmrl.fail: the message as the host shows it. */
        bool expected_bare = false; /* mmrl.fail was given { bare = true }. */
        std::set<std::string> printed_once; /* Warnings shown with { once = true }: yt-dlp's _printed_messages. */
    };

private:
    /* Runs fn(args) under lua_pcall with fresh limits. Throws Error on failure. */
    void call(int (*fn)(lua_State *), void *args);
    std::optional<Extraction> run(int function_ref, std::vector<std::optional<std::string>> strings,
                                  std::optional<long long> integer, DiscoverContext &context);

    std::string key_;
    std::string file_name_;
    std::vector<std::string> variants_;
    void load(const SourceFile &file, bool builtin_generic, const std::string *variant);
    std::string name_;
    std::vector<std::string> hosts_;
    std::vector<std::string> schemes_;
    std::vector<regex::Pattern> urls_;
    Limits limits_;
    Runtime runtime_;
    lua_State *L_ = nullptr;
    std::string search_prefix_;
    int extract_ref_ = -1;
    int search_ref_ = -2; /* LUA_NOREF. */
    int page_ref_ = -2;
    bool has_page_ = false;
    int comments_ref_ = -2; /* LUA_NOREF. */
    std::optional<std::string> netrc_machine_;
    int login_ref_ = -2; /* LUA_NOREF. */
    int initialize_ref_ = -2; /* LUA_NOREF. yt-dlp's _real_initialize. */
    std::mutex init_mu_;
    bool ready_ = false;
};

/* The first adapter that handles url, whose host is host, or nullptr. */
const Adapter *find_adapter(const std::vector<std::unique_ptr<Adapter>> &adapters, std::string_view url, std::string_view host);
/* parse_media_url, or else an app link whose scheme one of the adapters claims. */
std::optional<Url> parse_target_url(const std::vector<std::unique_ptr<Adapter>> &adapters, std::string_view text);
/* A "url" result's target while an adapter runs: an http(s), file: or data: URL, or an app link whose
   scheme an adapter of the running instance claims, such as yt-dlp's "wistia:<id>". */
std::optional<Url> parse_result_url(lua_State *L, std::string_view text);

}  // namespace mmrl

/* The opaque C handles. */
struct mmrl_instance {
    mmrl::Limits limits{};
    mmrl::TransportConfig transport{};
    mmrl::Fetcher fetcher{};
    std::vector<std::unique_ptr<mmrl::Adapter>> adapters;
    std::unique_ptr<mmrl::Adapter> generic;
    bool ignore_dynamic_mpd = false;
    bool hls_split_discontinuity = false;
    bool keep_videos_without_media = false;
    bool ignore_no_formats_error = false;
    bool no_playlist = false;
    bool want_subtitles = false;
    bool no_check_formats = false;
    bool live_from_start = false;
    double (*clock)(void *) = nullptr;
    void *clock_user_data = nullptr;
    std::optional<int> age_limit;
    std::shared_ptr<const mmrl::Value> extractor_args;
    int extractor_retries = 3;
    mmrl_retry_sleep retry_sleep_extractor{};
    mmrl::LoginSettings login;
    std::optional<std::string> cache_dir; /* mmrl_set_cache_dir; nullopt: no cache. */
    mmrl::LogSink log;
    std::string last_error;
    bool last_error_bare = false; /* last_error came from mmrl.fail with { bare = true }. */
};

struct mmrl_result {
    mmrl_result_kind kind = MMRL_RESULT_VIDEO;
    std::string adapter;                 /* Empty when unknown (a "url" entry no adapter handles). */
    std::string adapter_key;             /* yt-dlp's extractor_key for adapter. */
    bool names_adapter = true;           /* A "url" entry: whether its JSON gives ie_key. */
    std::optional<std::string> temp_id;  /* A "url" entry: see mmrl_result_temp_id. */
    bool transparent = false;            /* A "url" entry that is yt-dlp's url_transparent. */
    bool title_generated = false;        /* "title" is yt-dlp's generic "<adapter> video #<id>", not the adapter's. */
    std::optional<std::string> url;      /* See mmrl_result_url. */
    mmrl::Value info = mmrl::Value::object(); /* Every metadata field, derived ones included. */
    std::vector<mmrl::MediaCandidate> candidates;
    std::vector<mmrl_media> media;       /* Points into candidates. */
    std::vector<std::unique_ptr<mmrl_result>> entries;
    std::optional<std::string> next_page;
    std::optional<std::size_t> entry_limit; /* A search for a count: how many entries the pages after this may hold. */
    mutable std::optional<std::string> json; /* Filled in by the first mmrl_result_json call. */
};

namespace mmrl {
/* An adapter's comments for a video result (getcomments). */
struct CommentsAnswer {
    bool supported = false;        /* The adapter has a comments function. */
    std::string adapter;
    std::optional<Value> comments; /* Nothing: comments are turned off for this video. */
};
CommentsAnswer get_comments(mmrl_instance &instance, const mmrl_result &result, const Value &info);
}  // namespace mmrl

struct mmrl_selection {
    struct Download {
        std::string format_id;
        std::string ext;
        std::vector<std::size_t> streams; /* Indexes into sorted_media. */
        mmrl::Value info;                 /* For output templates. */
    };
    std::vector<mmrl::MediaCandidate> candidates; /* Copies, best first. */
    std::vector<mmrl_media> sorted_media;         /* Points into candidates. */
    std::vector<Download> downloads;
    bool live = false;
    bool subs_requested = false; /* --write-subs or --write-auto-subs. */
    std::string json;
    std::shared_ptr<const std::vector<mmrl::MetadataAction>> metadata_actions; /* --parse-metadata and friends. */
    bool sponsorblock_query = false;             /* --sponsorblock-mark or --sponsorblock-remove was given. */
    std::vector<std::string> sponsorblock_remove; /* --sponsorblock-remove's categories. */
};

/* A finished download, which post-processing updates in place. */
struct mmrl_download {
    std::string filename;            /* The final file, or the merged file to be. */
    std::vector<std::string> files;  /* One per stream. */
    bool needs_merge = false;
    bool real_download = false;      /* Something was fetched, not only found on disk. */
    bool live = false;
    bool skipped = false;            /* --skip-download: only the extra files were written. */
    bool aborted = false;            /* A file was given up on for its size: nothing is post-processed. */
    mmrl::Value info;                /* The selection's info dict for this download. */
    std::shared_ptr<const std::vector<mmrl::MetadataAction>> metadata_actions; /* From the selection. */
    bool sponsorblock_query = false;              /* From the selection. */
    std::vector<std::string> sponsorblock_remove; /* From the selection. */
    std::string na_placeholder = "NA";
    std::string final_dir;           /* Where the video belongs, when it is downloaded somewhere else ("temp:"). */
    std::vector<std::pair<std::string, std::string>> files_to_move; /* Extra files -> where they belong. */
    bool no_overwrites = false;      /* --no-overwrites, for moving files. */
    mutable std::string info_json;   /* Filled in by mmrl_download_info_json. */
    /* yt-dlp's prepare_filename(info, type) with the download's -o and -P, for --embed-info-json. */
    std::function<std::string(const mmrl::Value &, const std::string &)> prepare_filename;
    bool clean_info_json = true;     /* Not --no-clean-info-json. */
};

namespace mmrl {

/* Where a result came from, for the fields MMRL works out itself. */
/* yt-dlp's id fallback for a page: the last path segment without its extension, else the host. */
std::string default_id(const std::string &url);

struct ResultOrigin {
    std::string adapter;                    /* Adapter that returned it. */
    std::string url;                        /* What mmrl_result_url returns at the top level. */
    std::optional<std::string> webpage_url; /* The page the media is on, when it is a page. */
    std::string original_url;               /* What the caller passed to mmrl_discover. */
};

/* Assigns format ids and protocols, then builds the C result (result.cpp). Throws Error. */
std::unique_ptr<mmrl_result> build_result(Extraction &&extraction, const ResultOrigin &origin, const mmrl_instance &instance);
/* yt-dlp's default extractor_key for an adapter name: the first letter capitalized. */
std::string extractor_key(const std::string &adapter);

/* yt-dlp's HTTPError text, "HTTP Error 404: Not Found", with Python's reason phrases. */
std::string http_error_text(int status);

/* yt-dlp-compatible JSON for a result (result.cpp). */
std::string result_json(const mmrl_result &result);

/* A result's info dictionary without formats, in yt-dlp's key order (result.cpp). */
Value result_info_json(const mmrl_result &result);
/* Python's str.lower(). */
std::string python_lower(std::string_view s);
/* yt-dlp's bug_reports_message(), pointing at mmrl's own tracker, with its leading "; ". */
const char *report_note() noexcept;

/* A video result's formats, sorted worst first (result.cpp). Throws Error for a bad sort item. */
std::vector<FormatEntry> sorted_format_entries(const mmrl_result &result, const SortOptions &options);

/* One yt-dlp format dictionary. duration fills in filesize_approx from tbr (result.cpp). */
Value format_json(const MediaCandidate &m, std::optional<double> duration);
/* yt-dlp's "fragments" list of a format. */
Value fragments_json(const FragmentList &fragments);

/* The candidates that are formats in yt-dlp's sense, by index: images are left out when there is playable media. */
std::vector<std::size_t> format_candidates(const mmrl_result &result);

/* The C view of a candidate. Points into it. */
mmrl_media make_media(const MediaCandidate &c);

using TestLog = std::function<void(mmrl_log_level, const std::string &)>;
/*
 * yt-dlp's dl(test=True) for one format (--check-formats): the start of it
 * is downloaded, as --test does, into a temporary file in dir (the
 * system's temporary directory when empty) that is removed afterwards.
 * True when it worked. Like yt-dlp's quiet test downloader, only
 * warnings and errors are logged.
 */
bool test_format(mmrl_instance &instance, const MediaCandidate &media, const std::string &dir, const TestLog &log);
/* A HEAD request, as yt-dlp's check_thumbnails makes it: nothing when it answered, else the error's text. */
std::optional<std::string> head_request_error(mmrl_instance &instance, const std::string &url);

}  // namespace mmrl

struct mmrl_fetch_sink {
    /* Request. */
    std::string method = "GET";
    std::vector<std::pair<std::string, std::string>> request_headers;
    std::string request_body;
    bool has_request_body = false;

    /* Response. */
    std::string body;
    std::string final_url;
    std::vector<std::pair<std::string, std::string>> headers;
    std::string error;
    int status = 200;
    std::size_t max_bytes = 0;
    bool overflow = false;

    /* Downloads: when set, body bytes go to the writer instead of body, with no size cap.
       The status and headers are set before the first write. */
    std::function<mmrl_status(const void *, std::size_t)> writer;
    mmrl_status write_status = MMRL_OK;

    /* Built-in transport: false makes it hand back a redirect as it came. */
    bool follow_redirects = true;
};

namespace mmrl {
/* Header checks shared by adapters and the sink. */
bool valid_header_name(std::string_view name);
bool valid_header_value(std::string_view value);
constexpr std::size_t kMaxHeaders = 256;

/* yt-dlp's prepare_filename(info, type). */
using PrepareFilename = std::function<std::string(const Value &, const std::string &)>;
/* --concat-playlist: FFmpegConcat on a finished playlist, then run_pp's deletion (postprocess.cpp).
   Throws pp::PostProcessingError and pp::Cancelled. */
void concat_playlist(Value &playlist, const mmrl_postprocess_options *options, const PrepareFilename &prepare_filename,
                     bool only_multi_video);
/* yt-dlp's _fill_common_fields(info, final=False), as for a flat entry before it is printed (result.cpp). */
void fill_common_fields(Value &info);
}  // namespace mmrl

#endif
