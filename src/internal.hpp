#ifndef MMRL_INTERNAL_HPP
#define MMRL_INTERNAL_HPP

#include "mmrl/mmrl.h"

#include <cstddef>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

struct lua_State;

namespace mmrl {

/* Thrown inside MMRL and turned into a status at the C boundary. */
class Error : public std::runtime_error {
public:
    Error(mmrl_status status, const std::string &message)
        : std::runtime_error(message), status_(status) {}
    mmrl_status status() const noexcept { return status_; }

private:
    mmrl_status status_;
};

/* ---- URLs (url.cpp) ---- */

struct Url {
    std::string scheme;   /* Lowercase, "http" or "https". */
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

/* Resolves ref against an absolute http(s) base, as a browser would for an href. */
std::optional<std::string> resolve_url(std::string_view base, std::string_view ref);

/* True if host matches pattern: an exact name, or "*.example.com" for its subdomains. */
bool host_matches(std::string_view pattern, std::string_view host);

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
    unsigned long timeout_ms = 30000;
    unsigned int max_redirects = 10;
};

struct Fetcher {
    mmrl_fetch_fn fetch = nullptr;
    void *user_data = nullptr;
    bool builtin = false;
};

/* ---- Built-in transport (transport_*.cpp) ---- */

/* True when this build has a built-in transport. */
bool builtin_transport_available();

/* An mmrl_fetch_fn over the built-in transport. user_data is a TransportConfig. */
mmrl_status builtin_fetch(void *user_data, const char *url, mmrl_fetch_sink *sink);

/* ---- Generic discovery (generic_lua.cpp, generated from src/generic.lua) ---- */

extern const unsigned char kGenericLua[];
extern const std::size_t kGenericLuaSize;

/* Lives for one mmrl_discover call. */
struct DiscoverContext {
    const Fetcher *fetcher = nullptr;
    const Limits *limits = nullptr;
    std::size_t fetch_count = 0;
};

struct MediaCandidate {
    mmrl_media_kind kind = MMRL_MEDIA_VIDEO;
    std::string url;
    std::string format_id;
    std::optional<std::string> ext;
    std::optional<std::string> mime_type;
    int width = 0;
    int height = 0;
    double bitrate_kbps = 0.0;
    std::string protocol; /* "http", "hls" or "dash". Filled in if the adapter left it out. */
};

struct Extraction {
    std::optional<std::string> title;
    std::vector<MediaCandidate> media;
};

/* ---- Lua adapters (adapter.cpp) ---- */

class Adapter {
public:
    /* Loads one adapter in its own sandboxed Lua state. Throws Error.
       builtin_generic: the built-in generic adapter, which lists no hosts. */
    Adapter(const SourceFile &file, const Limits &limits, bool builtin_generic = false);
    ~Adapter();
    Adapter(const Adapter &) = delete;
    Adapter &operator=(const Adapter &) = delete;

    const std::string &name() const noexcept { return name_; }
    const std::string &file_name() const noexcept { return file_name_; }
    const std::vector<std::string> &hosts() const noexcept { return hosts_; }
    bool handles(std::string_view host) const;

    /* Runs the adapter's extract function. Returns nothing if it found no media. Throws Error. */
    std::optional<Extraction> extract(const std::string &url, DiscoverContext &context);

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
    };

private:
    /* Runs fn(args) under lua_pcall with fresh limits. Throws Error on failure. */
    void call(int (*fn)(lua_State *), void *args);

    std::string file_name_;
    std::string name_;
    std::vector<std::string> hosts_;
    Limits limits_;
    Runtime runtime_;
    lua_State *L_ = nullptr;
    int extract_ref_ = -1;
};

}  // namespace mmrl

/* The opaque C handles. */
struct mmrl_instance {
    mmrl::Limits limits{};
    mmrl::TransportConfig transport{};
    mmrl::Fetcher fetcher{};
    std::vector<std::unique_ptr<mmrl::Adapter>> adapters;
    std::unique_ptr<mmrl::Adapter> generic;
    std::string last_error;
};

struct mmrl_result {
    std::string adapter;
    std::string url;
    std::optional<std::string> title;
    std::vector<mmrl::MediaCandidate> candidates;
    std::vector<mmrl_media> media; /* Points into candidates. */
};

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
};

namespace mmrl {
/* Header checks shared by adapters and the sink. */
bool valid_header_name(std::string_view name);
bool valid_header_value(std::string_view value);
constexpr std::size_t kMaxHeaders = 256;
}  // namespace mmrl

#endif
