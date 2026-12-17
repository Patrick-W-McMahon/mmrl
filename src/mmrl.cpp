/* The public C API. No C++ exception crosses this boundary. */
#include "internal.hpp"

#include <cctype>
#include <cstring>
#include <new>
#include <set>

namespace {

thread_local std::string g_create_error;

constexpr std::size_t kDefaultMaxResponseBytes = 16u * 1024u * 1024u;
constexpr std::size_t kDefaultMaxFetches = 32;
constexpr std::size_t kDefaultMemoryBytes = 64u * 1024u * 1024u;
constexpr unsigned long kDefaultInstructionThousands = 100000ul;
constexpr unsigned long kDefaultTimeoutMs = 30000ul;
constexpr unsigned int kDefaultMaxRedirects = 10;
constexpr std::size_t kMaxConfigString = 2048;

#ifndef MMRL_VERSION_STRING
#define MMRL_VERSION_STRING "0"
#endif

std::optional<std::string> config_string(const char *value, const char *what) {
    if (!value) return std::nullopt;
    std::string s(value);
    if (s.size() > kMaxConfigString || !mmrl::valid_header_value(s)) {
        throw mmrl::Error(MMRL_ERR_INVALID_ARGUMENT, std::string("config.") + what + " is not valid");
    }
    return s;
}

const char *kind_name(mmrl_media_kind kind) {
    switch (kind) {
        case MMRL_MEDIA_VIDEO: return "video";
        case MMRL_MEDIA_AUDIO: return "audio";
        case MMRL_MEDIA_IMAGE: return "image";
    }
    return "media";
}

/* Assigns missing format ids and rejects duplicates. */
void finish_format_ids(std::vector<mmrl::MediaCandidate> &media) {
    std::set<std::string> used;
    for (const auto &m : media) {
        if (m.format_id.empty()) continue;
        if (!used.insert(m.format_id).second) {
            throw mmrl::Error(MMRL_ERR_INVALID_RESULT, "format_id '" + m.format_id + "' is used more than once");
        }
    }
    std::size_t next[4] = {1, 1, 1, 1}; /* Numbered per kind: video-1, video-2, audio-1. */
    for (auto &m : media) {
        if (!m.format_id.empty()) continue;
        std::size_t &counter = next[static_cast<int>(m.kind) & 3];
        std::string id;
        do {
            id = std::string(kind_name(m.kind)) + "-" + std::to_string(counter++);
        } while (used.count(id));
        used.insert(id);
        m.format_id = id;
    }
}

/* Fills in protocol from the extension or media type when the adapter left it out. */
void finish_protocols(std::vector<mmrl::MediaCandidate> &media) {
    for (auto &m : media) {
        if (!m.protocol.empty()) continue;
        std::string mime = m.mime_type ? *m.mime_type : std::string();
        for (char &c : mime) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        std::string ext = m.ext ? *m.ext : std::string();
        if (ext.empty()) {
            std::optional<mmrl::Url> url = mmrl::parse_http_url(m.url);
            if (url) {
                std::string_view path = url->path;
                std::size_t slash = path.rfind('/');
                std::string_view last = slash == std::string_view::npos ? path : path.substr(slash + 1);
                std::size_t dot = last.rfind('.');
                if (dot != std::string_view::npos) ext = std::string(last.substr(dot + 1));
                for (char &c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            }
        }
        if (ext == "m3u8" || mime.find("mpegurl") != std::string::npos) {
            m.protocol = "hls";
        } else if (ext == "mpd" || mime == "application/dash+xml") {
            m.protocol = "dash";
        } else {
            m.protocol = "http";
        }
    }
}

template <typename Fn>
mmrl_status guarded(std::string &error_out, Fn &&fn) {
    try {
        error_out.clear();
        fn();
        return MMRL_OK;
    } catch (const mmrl::Error &e) {
        error_out = e.what();
        return e.status();
    } catch (const std::bad_alloc &) {
        error_out = "out of memory";
        return MMRL_ERR_OUT_OF_MEMORY;
    } catch (const std::exception &e) {
        error_out = e.what();
        return MMRL_ERR_INTERNAL;
    } catch (...) {
        error_out = "unexpected internal error";
        return MMRL_ERR_INTERNAL;
    }
}

}  // namespace

namespace mmrl {

bool valid_header_name(std::string_view name) {
    if (name.empty() || name.size() > 256) return false;
    for (char c : name) {
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                  std::strchr("!#$%&'*+-.^_`|~", c) != nullptr;
        if (!ok || c == '\0') return false;
    }
    return true;
}

bool valid_header_value(std::string_view value) {
    if (value.size() > 8192) return false;
    for (char c : value) {
        if (c == '\r' || c == '\n' || c == '\0') return false;
    }
    return true;
}

}  // namespace mmrl

extern "C" {

unsigned int mmrl_abi_version(void) { return MMRL_ABI_VERSION; }

const char *mmrl_status_string(mmrl_status status) {
    switch (status) {
        case MMRL_OK: return "ok";
        case MMRL_ERR_INVALID_ARGUMENT: return "invalid argument";
        case MMRL_ERR_OUT_OF_MEMORY: return "out of memory";
        case MMRL_ERR_IO: return "file system error";
        case MMRL_ERR_ADAPTER: return "adapter error";
        case MMRL_ERR_UNSUPPORTED: return "no adapter handles this URL";
        case MMRL_ERR_FETCH: return "fetch failed";
        case MMRL_ERR_LIMIT: return "limit reached";
        case MMRL_ERR_INVALID_RESULT: return "adapter returned an invalid result";
        case MMRL_ERR_NO_MEDIA: return "no media found";
        case MMRL_ERR_INTERNAL: return "internal error";
    }
    return "unknown status";
}

void mmrl_config_init(mmrl_config *config) {
    if (!config) return;
    std::memset(config, 0, sizeof *config);
    config->struct_size = sizeof *config;
}

mmrl_status mmrl_create(const mmrl_config *config, mmrl_instance **out_instance) {
    if (out_instance) *out_instance = nullptr;
    mmrl_instance *created = nullptr;
    mmrl_status status = guarded(g_create_error, [&] {
        if (!config || !out_instance) throw mmrl::Error(MMRL_ERR_INVALID_ARGUMENT, "config and out_instance are required");
        if (config->struct_size < sizeof(mmrl_config)) {
            throw mmrl::Error(MMRL_ERR_INVALID_ARGUMENT, "config was not set up with mmrl_config_init");
        }
        if (!config->adapter_dir || !*config->adapter_dir) {
            throw mmrl::Error(MMRL_ERR_INVALID_ARGUMENT, "config.adapter_dir is required");
        }

        auto instance = std::make_unique<mmrl_instance>();
        instance->limits.max_response_bytes = config->max_response_bytes ? config->max_response_bytes : kDefaultMaxResponseBytes;
        instance->limits.max_fetches = config->max_fetches ? config->max_fetches : kDefaultMaxFetches;
        instance->limits.memory_bytes = config->adapter_memory_limit ? config->adapter_memory_limit : kDefaultMemoryBytes;
        unsigned long thousands = config->adapter_instruction_limit ? config->adapter_instruction_limit : kDefaultInstructionThousands;
        instance->limits.instructions = static_cast<unsigned long long>(thousands) * 1000ull;
        instance->transport.user_agent =
            config_string(config->user_agent, "user_agent").value_or("mmrl/" MMRL_VERSION_STRING);
        instance->transport.proxy = config_string(config->proxy, "proxy");
        instance->transport.timeout_ms = config->timeout_ms ? config->timeout_ms : kDefaultTimeoutMs;
        instance->transport.max_redirects = config->max_redirects ? config->max_redirects : kDefaultMaxRedirects;
        if (config->fetch) {
            instance->fetcher.fetch = config->fetch;
            instance->fetcher.user_data = config->fetch_user_data;
        } else if (!config->disable_builtin_transport && mmrl::builtin_transport_available()) {
            instance->fetcher.fetch = mmrl::builtin_fetch;
            instance->fetcher.user_data = &instance->transport;
            instance->fetcher.builtin = true;
        }

        if (!config->disable_generic) {
            mmrl::SourceFile generic;
            generic.name = "generic.lua (built in)";
            generic.contents.assign(reinterpret_cast<const char *>(mmrl::kGenericLua), mmrl::kGenericLuaSize);
            instance->generic = std::make_unique<mmrl::Adapter>(generic, instance->limits, true);
        }

        for (const mmrl::SourceFile &file : mmrl::read_adapter_dir(config->adapter_dir)) {
            auto adapter = std::make_unique<mmrl::Adapter>(file, instance->limits);
            if (adapter->name() == "generic") {
                throw mmrl::Error(MMRL_ERR_ADAPTER, file.name + ": the name 'generic' is reserved for built-in discovery");
            }
            for (const auto &other : instance->adapters) {
                if (other->name() == adapter->name()) {
                    throw mmrl::Error(MMRL_ERR_ADAPTER, "adapters " + other->file_name() + " and " + file.name +
                                                            " are both named '" + adapter->name() + "'");
                }
            }
            instance->adapters.push_back(std::move(adapter));
        }
        created = instance.release();
    });
    if (status == MMRL_OK) *out_instance = created;
    return status;
}

void mmrl_destroy(mmrl_instance *instance) { delete instance; }

const char *mmrl_last_create_error(void) { return g_create_error.c_str(); }

const char *mmrl_last_error(const mmrl_instance *instance) { return instance ? instance->last_error.c_str() : ""; }

size_t mmrl_adapter_count(const mmrl_instance *instance) { return instance ? instance->adapters.size() : 0; }

const char *mmrl_adapter_name(const mmrl_instance *instance, size_t index) {
    if (!instance || index >= instance->adapters.size()) return nullptr;
    return instance->adapters[index]->name().c_str();
}

mmrl_status mmrl_discover(mmrl_instance *instance, const char *url, mmrl_result **out_result) {
    if (out_result) *out_result = nullptr;
    if (!instance) return MMRL_ERR_INVALID_ARGUMENT;
    mmrl_result *created = nullptr;
    mmrl_status status = guarded(instance->last_error, [&] {
        if (!url || !out_result) throw mmrl::Error(MMRL_ERR_INVALID_ARGUMENT, "url and out_result are required");
        std::optional<mmrl::Url> parsed = mmrl::parse_http_url(url);
        if (!parsed) throw mmrl::Error(MMRL_ERR_INVALID_ARGUMENT, "not an absolute http(s) URL");
        std::string page = parsed->str();

        mmrl::Adapter *match = nullptr;
        for (const auto &adapter : instance->adapters) {
            if (adapter->handles(parsed->host)) {
                match = adapter.get();
                break;
            }
        }
        bool generic = false;
        if (!match) {
            if (!instance->generic || !instance->fetcher.fetch) {
                throw mmrl::Error(MMRL_ERR_UNSUPPORTED, "no adapter handles " + parsed->host);
            }
            match = instance->generic.get();
            generic = true;
        }

        mmrl::DiscoverContext context;
        context.fetcher = &instance->fetcher;
        context.limits = &instance->limits;
        std::optional<mmrl::Extraction> extraction = match->extract(page, context);
        if (!extraction || extraction->media.empty()) {
            if (generic) {
                throw mmrl::Error(MMRL_ERR_UNSUPPORTED,
                                  "no adapter handles " + parsed->host + ", and generic discovery found no media at " + page);
            }
            throw mmrl::Error(MMRL_ERR_NO_MEDIA, "adapter " + match->name() + " found no media at " + page);
        }
        finish_format_ids(extraction->media);
        finish_protocols(extraction->media);

        auto result = std::make_unique<mmrl_result>();
        result->adapter = match->name();
        result->url = page;
        result->title = std::move(extraction->title);
        result->candidates = std::move(extraction->media);
        result->media.reserve(result->candidates.size());
        for (const mmrl::MediaCandidate &c : result->candidates) {
            mmrl_media m{};
            m.kind = c.kind;
            m.url = c.url.c_str();
            m.format_id = c.format_id.c_str();
            m.ext = c.ext ? c.ext->c_str() : nullptr;
            m.mime_type = c.mime_type ? c.mime_type->c_str() : nullptr;
            m.width = c.width;
            m.height = c.height;
            m.bitrate_kbps = c.bitrate_kbps;
            m.protocol = c.protocol.c_str();
            result->media.push_back(m);
        }
        created = result.release();
    });
    if (status == MMRL_OK) *out_result = created;
    return status;
}

void mmrl_result_free(mmrl_result *result) { delete result; }

const char *mmrl_result_adapter(const mmrl_result *result) { return result ? result->adapter.c_str() : nullptr; }

const char *mmrl_result_url(const mmrl_result *result) { return result ? result->url.c_str() : nullptr; }

const char *mmrl_result_title(const mmrl_result *result) {
    return result && result->title ? result->title->c_str() : nullptr;
}

size_t mmrl_result_media_count(const mmrl_result *result) { return result ? result->media.size() : 0; }

const mmrl_media *mmrl_result_media(const mmrl_result *result, size_t index) {
    if (!result || index >= result->media.size()) return nullptr;
    return &result->media[index];
}

int mmrl_has_builtin_transport(void) { return mmrl::builtin_transport_available() ? 1 : 0; }

const char *mmrl_fetch_sink_method(const mmrl_fetch_sink *sink) { return sink ? sink->method.c_str() : nullptr; }

size_t mmrl_fetch_sink_request_header_count(const mmrl_fetch_sink *sink) { return sink ? sink->request_headers.size() : 0; }

const char *mmrl_fetch_sink_request_header_name(const mmrl_fetch_sink *sink, size_t index) {
    if (!sink || index >= sink->request_headers.size()) return nullptr;
    return sink->request_headers[index].first.c_str();
}

const char *mmrl_fetch_sink_request_header_value(const mmrl_fetch_sink *sink, size_t index) {
    if (!sink || index >= sink->request_headers.size()) return nullptr;
    return sink->request_headers[index].second.c_str();
}

const void *mmrl_fetch_sink_request_body(const mmrl_fetch_sink *sink, size_t *size) {
    if (size) *size = 0;
    if (!sink || !sink->has_request_body) return nullptr;
    if (size) *size = sink->request_body.size();
    return sink->request_body.data();
}

mmrl_status mmrl_fetch_sink_add_header(mmrl_fetch_sink *sink, const char *name, const char *value) {
    if (!sink || !name || !value) return MMRL_ERR_INVALID_ARGUMENT;
    std::string_view n(name), v(value);
    while (!v.empty() && (v.front() == ' ' || v.front() == '\t')) v.remove_prefix(1);
    while (!v.empty() && (v.back() == ' ' || v.back() == '\t')) v.remove_suffix(1);
    if (!mmrl::valid_header_name(n) || !mmrl::valid_header_value(v)) return MMRL_ERR_INVALID_ARGUMENT;
    if (sink->headers.size() >= mmrl::kMaxHeaders) return MMRL_ERR_LIMIT;
    try {
        sink->headers.emplace_back(std::string(n), std::string(v));
    } catch (const std::bad_alloc &) {
        return MMRL_ERR_OUT_OF_MEMORY;
    }
    return MMRL_OK;
}

void mmrl_fetch_sink_set_error(mmrl_fetch_sink *sink, const char *message) {
    if (!sink || !message) return;
    try {
        std::size_t len = 0;
        while (len < 1024 && message[len]) ++len;
        std::string m(message, len);
        for (char &c : m) {
            if (static_cast<unsigned char>(c) < 0x20) c = ' ';
        }
        sink->error = std::move(m);
    } catch (const std::bad_alloc &) {
    }
}

void mmrl_fetch_sink_set_status(mmrl_fetch_sink *sink, int http_status) {
    if (sink) sink->status = http_status;
}

mmrl_status mmrl_fetch_sink_set_final_url(mmrl_fetch_sink *sink, const char *url) {
    if (!sink || !url) return MMRL_ERR_INVALID_ARGUMENT;
    try {
        std::optional<mmrl::Url> parsed = mmrl::parse_http_url(url);
        if (!parsed) return MMRL_ERR_INVALID_ARGUMENT;
        sink->final_url = parsed->str();
    } catch (const std::bad_alloc &) {
        return MMRL_ERR_OUT_OF_MEMORY;
    }
    return MMRL_OK;
}

mmrl_status mmrl_fetch_sink_write(mmrl_fetch_sink *sink, const void *data, size_t size) {
    if (!sink || (!data && size)) return MMRL_ERR_INVALID_ARGUMENT;
    if (sink->overflow) return MMRL_ERR_LIMIT;
    std::size_t room = sink->max_bytes - sink->body.size();
    if (size > room) {
        /* Keep what fits, so adapters that asked to truncate get the first max_bytes. */
        try {
            sink->body.append(static_cast<const char *>(data), room);
        } catch (const std::bad_alloc &) {
            return MMRL_ERR_OUT_OF_MEMORY;
        }
        sink->overflow = true;
        return MMRL_ERR_LIMIT;
    }
    try {
        sink->body.append(static_cast<const char *>(data), size);
    } catch (const std::bad_alloc &) {
        return MMRL_ERR_OUT_OF_MEMORY;
    }
    return MMRL_OK;
}

}  // extern "C"
