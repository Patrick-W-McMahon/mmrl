/* The public C API. No C++ exception crosses this boundary. */
#include "internal.hpp"

#include <cstring>
#include <new>
#include <set>

namespace {

thread_local std::string g_create_error;

constexpr std::size_t kDefaultMaxResponseBytes = 16u * 1024u * 1024u;
constexpr std::size_t kDefaultMaxFetches = 32;
constexpr std::size_t kDefaultMemoryBytes = 64u * 1024u * 1024u;
constexpr unsigned long kDefaultInstructionThousands = 100000ul;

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
    std::size_t next = 1;
    for (auto &m : media) {
        if (!m.format_id.empty()) continue;
        std::string id;
        do {
            id = std::string(kind_name(m.kind)) + "-" + std::to_string(next++);
        } while (used.count(id));
        used.insert(id);
        m.format_id = id;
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
        instance->fetcher.fetch = config->fetch;
        instance->fetcher.user_data = config->fetch_user_data;

        for (const mmrl::SourceFile &file : mmrl::read_adapter_dir(config->adapter_dir)) {
            auto adapter = std::make_unique<mmrl::Adapter>(file, instance->limits);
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
        if (!match) throw mmrl::Error(MMRL_ERR_UNSUPPORTED, "no adapter handles " + parsed->host);

        mmrl::DiscoverContext context;
        context.fetcher = &instance->fetcher;
        context.limits = &instance->limits;
        std::optional<mmrl::Extraction> extraction = match->extract(page, context);
        if (!extraction || extraction->media.empty()) {
            throw mmrl::Error(MMRL_ERR_NO_MEDIA, "adapter " + match->name() + " found no media at " + page);
        }
        finish_format_ids(extraction->media);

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
    if (sink->overflow || size > sink->max_bytes - sink->body.size()) {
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
