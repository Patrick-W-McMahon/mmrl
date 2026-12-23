/* The public C API. No C++ exception crosses this boundary. */
#include "browser.hpp"
#include "cookies.hpp"
#include "fileutil.hpp"
#include "cache.hpp"
#include "internal.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>
#include <iterator>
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

template <typename Fn>
mmrl_status guarded(std::string &error_out, bool &bare_out, Fn &&fn) {
    try {
        error_out.clear();
        bare_out = false;
        fn();
        return MMRL_OK;
    } catch (const mmrl::Error &e) {
        error_out = e.what();
        bare_out = e.bare();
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

constexpr int kMaxUrlHops = 3;
constexpr long long kMaxSearchResults = 10000;

/* A parsed search target such as "exsearch10:cats". */
struct SearchTarget {
    const mmrl::Adapter *adapter = nullptr;
    std::string query;
    std::optional<long long> limit; /* Nothing: "all", page by page. */
};

/* Returns a search if target names an adapter's search prefix. Throws for a malformed one. */
std::optional<SearchTarget> parse_search(const mmrl_instance &instance, const std::string &target) {
    std::size_t colon = target.find(':');
    if (colon == std::string::npos || colon == 0) return std::nullopt;
    std::string head = target.substr(0, colon);
    for (char c : head) {
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) return std::nullopt;
    }
    if (head == "http" || head == "https" || head == "file" || head == "data") return std::nullopt;
    if (target.compare(colon + 1, 2, "//") == 0) return std::nullopt; /* A URL with another scheme. */
    /* An app link an adapter claims, such as "tco:<code>", is no search. */
    for (const auto &adapter : instance.adapters) {
        if (adapter->claims_scheme(head)) return std::nullopt;
    }

    for (const auto &adapter : instance.adapters) {
        const std::string &prefix = adapter->search_prefix();
        if (prefix.empty() || head.compare(0, prefix.size(), prefix) != 0) continue;
        std::string count = head.substr(prefix.size());
        SearchTarget search;
        search.adapter = adapter.get();
        if (count.empty()) {
            search.limit = 1;
        } else if (count == "all") {
            search.limit = std::nullopt;
        } else if (count.size() <= 6 && std::all_of(count.begin(), count.end(), [](char c) { return c >= '0' && c <= '9'; })) {
            long long n = std::stoll(count);
            if (n < 1 || n > kMaxSearchResults) {
                throw mmrl::Error(MMRL_ERR_INVALID_ARGUMENT, "a search asks for 1 to " + std::to_string(kMaxSearchResults) + " results");
            }
            search.limit = n;
        } else {
            continue;
        }
        search.query = target.substr(colon + 1);
        if (search.query.empty() || search.query.size() > 1024 || !mmrl::is_valid_utf8(search.query) ||
            std::any_of(search.query.begin(), search.query.end(), [](char c) { return static_cast<unsigned char>(c) < 0x20; })) {
            throw mmrl::Error(MMRL_ERR_INVALID_ARGUMENT, "a search query must be 1 to 1024 bytes of text on one line");
        }
        return search;
    }
    throw mmrl::Error(MMRL_ERR_UNSUPPORTED, "no adapter offers the search prefix in '" + head + ":'");
}

mmrl::DiscoverContext make_context(const mmrl_instance &instance) {
    mmrl::DiscoverContext context;
    context.fetcher = &instance.fetcher;
    context.limits = &instance.limits;
    context.adapters = &instance.adapters;
    context.ignore_dynamic_mpd = instance.ignore_dynamic_mpd;
    context.hls_split_discontinuity = instance.hls_split_discontinuity;
    context.login = &instance.login;
    context.cache_dir = &instance.cache_dir;
    context.log = instance.log;
    context.ignore_no_formats_error = instance.ignore_no_formats_error;
    context.no_playlist = instance.no_playlist;
    context.want_subtitles = instance.want_subtitles;
    context.no_check_formats = instance.no_check_formats;
    context.live_from_start = instance.live_from_start;
    context.clock = instance.clock;
    context.clock_user_data = instance.clock_user_data;
    context.age_limit = instance.age_limit;
    context.extractor_args = instance.extractor_args;
    context.extractor_retries = instance.extractor_retries;
    context.retry_sleep_extractor = instance.retry_sleep_extractor;
    return context;
}

/* Checks what only the caller of an adapter function can check. */
void check_paging(const mmrl::Adapter &adapter, const mmrl::Extraction &ext) {
    if (ext.next_page && !adapter.has_page()) {
        throw mmrl::Error(MMRL_ERR_INVALID_RESULT, "adapter " + adapter.name() + " returned next_page but has no page function");
    }
}

mmrl::Adapter *adapter_by_name(const mmrl_instance &instance, const std::string &name) {
    for (const auto &adapter : instance.adapters) {
        if (adapter->name() == name) return adapter.get();
    }
    if (instance.generic && instance.generic->name() == name) return instance.generic.get();
    return nullptr;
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

CommentsAnswer get_comments(mmrl_instance &instance, const mmrl_result &result, const Value &info) {
    CommentsAnswer answer;
    mmrl::Adapter *adapter = result.adapter.empty() ? nullptr : adapter_by_name(instance, result.adapter);
    if (!adapter || !adapter->has_comments()) return answer;
    answer.supported = true;
    answer.adapter = adapter->name();
    const Value *page = info.find("webpage_url");
    std::string url = page && page->is_string() ? page->as_string() : result.url.value_or(std::string());
    const Value *id = info.find("id");
    mmrl::DiscoverContext context = make_context(instance);
    answer.comments = adapter->comments(url, id && id->is_string() ? id->as_string() : std::string(), context);
    return answer;
}

}  // namespace mmrl

namespace {
mmrl::CookieJar::Warn cookie_log(mmrl_log_fn log, void *user_data, mmrl_log_level level) {
    if (!log) return nullptr;
    return [log, user_data, level](const std::string &line) { log(user_data, level, line.c_str()); };
}
}  // namespace

extern "C" {

unsigned int mmrl_abi_version(void) { return MMRL_ABI_VERSION; }

const char *mmrl_version(void) { return MMRL_VERSION_STRING; }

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
        case MMRL_ERR_NO_FORMAT: return "requested format is not available";
        case MMRL_ERR_CANCELLED: return "cancelled";
        case MMRL_ERR_POSTPROCESS: return "post-processing failed";
        case MMRL_ERR_DOWNLOAD: return "the download failed";
        case MMRL_ERR_THROTTLED: return "the download speed is below throttle limit";
        case MMRL_ERR_COOKIES: return "the cookie file could not be loaded";
        case MMRL_ERR_NOTHING: return "the adapter returned nothing";
    }
    return "unknown status";
}

void mmrl_config_init(mmrl_config *config) {
    if (!config) return;
    std::memset(config, 0, sizeof *config);
    config->struct_size = sizeof *config;
    config->age_limit = -1;
    config->extractor_retries = 3;
    config->retry_sleep_extractor.limit = -1;
}

mmrl_status mmrl_create(const mmrl_config *config, mmrl_instance **out_instance) {
    if (out_instance) *out_instance = nullptr;
    mmrl_instance *created = nullptr;
    bool create_bare = false;
    mmrl_status status = guarded(g_create_error, create_bare, [&] {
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
        instance->ignore_dynamic_mpd = config->ignore_dynamic_mpd != 0;
        instance->hls_split_discontinuity = config->hls_split_discontinuity != 0;
        instance->keep_videos_without_media = config->keep_videos_without_media != 0;
        instance->ignore_no_formats_error = config->ignore_no_formats_error != 0;
        instance->no_playlist = config->no_playlist != 0;
        instance->want_subtitles = config->want_subtitles != 0;
        instance->no_check_formats = config->no_check_formats != 0;
        instance->live_from_start = config->live_from_start != 0;
        instance->clock = config->clock;
        instance->clock_user_data = config->clock_user_data;
        if (config->age_limit >= 0) instance->age_limit = config->age_limit;
        if (config->extractor_args) {
            /* {"ie_key": {"name": ["value", ...]}}, as yt-dlp keeps --extractor-args. */
            auto args = std::make_shared<mmrl::Value>();
            bool ok = mmrl::read_json(config->extractor_args, *args) && args->is_object();
            if (ok) {
                for (const auto &ie : args->members()) {
                    if (!ie.second.is_object()) ok = false;
                    else for (const auto &arg : ie.second.members()) {
                        if (!arg.second.is_array()) ok = false;
                        else for (const mmrl::Value &v : arg.second.items()) if (!v.is_string()) ok = false;
                    }
                }
            }
            if (!ok) {
                throw mmrl::Error(MMRL_ERR_INVALID_ARGUMENT,
                                  "config.extractor_args must be a JSON object of objects of lists of strings");
            }
            instance->extractor_args = std::move(args);
        }
        instance->extractor_retries = config->extractor_retries;
        if (config->retry_sleep_extractor.kind > MMRL_RETRY_SLEEP_EXP) {
            throw mmrl::Error(MMRL_ERR_INVALID_ARGUMENT, "config.retry_sleep_extractor.kind is not a mmrl_retry_sleep_kind value");
        }
        instance->retry_sleep_extractor = config->retry_sleep_extractor;
        instance->transport.traffic = config->traffic;
        instance->transport.traffic_user_data = config->traffic_user_data;
        instance->transport.verify_certificates = config->no_check_certificate == 0;
        instance->transport.source_address = config_string(config->source_address, "source_address");
        instance->transport.client_certificate = config_string(config->client_certificate, "client_certificate");
        instance->transport.client_certificate_key =
            config_string(config->client_certificate_key, "client_certificate_key");
        instance->transport.client_certificate_password =
            config_string(config->client_certificate_password, "client_certificate_password");
        /* yt-dlp only loads a certificate when one is given; a key or a password alone does nothing. */
        if (instance->transport.client_certificate && instance->transport.client_certificate->empty()) {
            instance->transport.client_certificate.reset();
        }
        if (!instance->transport.client_certificate) {
            instance->transport.client_certificate_key.reset();
            instance->transport.client_certificate_password.reset();
        }
        if (config->fetch) {
            instance->fetcher.fetch = config->fetch;
            instance->fetcher.user_data = config->fetch_user_data;
        } else if (!config->disable_builtin_transport && mmrl::builtin_transport_available()) {
            instance->fetcher.fetch = mmrl::builtin_fetch;
            instance->fetcher.user_data = &instance->transport;
            instance->fetcher.builtin = true;
            if (instance->transport.source_address && !mmrl::builtin_transport_binds_source_address()) {
                throw mmrl::Error(MMRL_ERR_INVALID_ARGUMENT,
                                  "the built-in WinHTTP transport cannot connect from a chosen source address");
            }
        }
        instance->fetcher.enable_file_urls = config->enable_file_urls != 0;
        instance->fetcher.cookies = std::make_shared<mmrl::CookieJar>();
        instance->fetcher.headers =
            std::make_shared<const mmrl::HeaderList>(mmrl::HeaderList{{"User-Agent", instance->transport.user_agent}});

        if (!config->disable_generic) {
            mmrl::SourceFile generic;
            generic.name = "generic.lua (built in)";
            generic.contents.assign(reinterpret_cast<const char *>(mmrl::kGenericLua), mmrl::kGenericLuaSize);
            instance->generic = std::make_unique<mmrl::Adapter>(generic, instance->limits, true);
        }

        for (const mmrl::SourceFile &file : mmrl::read_adapter_dir(config->adapter_dir)) {
            std::vector<std::unique_ptr<mmrl::Adapter>> loaded;
            loaded.push_back(std::make_unique<mmrl::Adapter>(file, instance->limits));
            /* A file's variants follow its first adapter, in the order it lists them. */
            for (const std::string &variant : loaded.front()->variants()) {
                loaded.push_back(std::make_unique<mmrl::Adapter>(file, instance->limits, variant));
            }
            for (auto &adapter : loaded) {
                if (adapter->name() == "generic") {
                    throw mmrl::Error(MMRL_ERR_ADAPTER, file.name + ": the name 'generic' is reserved for built-in discovery");
                }
                for (const auto &other : instance->adapters) {
                    if (other->name() == adapter->name()) {
                        throw mmrl::Error(MMRL_ERR_ADAPTER, "adapters " + other->file_name() + " and " + file.name +
                                                                " are both named '" + adapter->name() + "'");
                    }
                    const std::string &a = other->search_prefix(), &b = adapter->search_prefix();
                    if (!a.empty() && !b.empty() && (a.compare(0, b.size(), b) == 0 || b.compare(0, a.size(), a) == 0)) {
                        throw mmrl::Error(MMRL_ERR_ADAPTER, "adapters " + other->file_name() + " and " + file.name +
                                                                " have overlapping search prefixes '" + a + "' and '" + b + "'");
                    }
                }
                instance->adapters.push_back(std::move(adapter));
            }
        }
        created = instance.release();
    });
    if (status == MMRL_OK) *out_instance = created;
    return status;
}

void mmrl_destroy(mmrl_instance *instance) { delete instance; }

const char *mmrl_last_create_error(void) { return g_create_error.c_str(); }

const char *mmrl_last_error(const mmrl_instance *instance) { return instance ? instance->last_error.c_str() : ""; }


mmrl_status mmrl_load_cookies(mmrl_instance *instance, const char *path, mmrl_log_fn log, void *log_user_data) {
    if (!instance) return MMRL_ERR_INVALID_ARGUMENT;
    return guarded(instance->last_error, instance->last_error_bare, [&] {
        if (!path) {
            mmrl::load_pending_cookies(instance->fetcher);
            return;
        }
        if (!*path) throw mmrl::Error(MMRL_ERR_INVALID_ARGUMENT, "path must not be empty");
        try {
            instance->fetcher.cookies->load_file(path, cookie_log(log, log_user_data, MMRL_LOG_WARNING));
        } catch (const mmrl::CookieLoadError &e) {
            throw mmrl::Error(MMRL_ERR_COOKIES, e.what());
        }
    });
}

mmrl_status mmrl_set_cookie_file(mmrl_instance *instance, const char *path, mmrl_log_fn log, void *log_user_data) {
    if (!instance) return MMRL_ERR_INVALID_ARGUMENT;
    return guarded(instance->last_error, instance->last_error_bare, [&] {
        if (!path || !*path) throw mmrl::Error(MMRL_ERR_INVALID_ARGUMENT, "path is required");
        instance->fetcher.cookies->set_pending_file(path, cookie_log(log, log_user_data, MMRL_LOG_WARNING),
                                                    cookie_log(log, log_user_data, MMRL_LOG_ERROR));
    });
}

mmrl_status mmrl_save_cookies(mmrl_instance *instance, const char *path) {
    if (!instance) return MMRL_ERR_INVALID_ARGUMENT;
    return guarded(instance->last_error, instance->last_error_bare, [&] {
        if (!path || !*path) throw mmrl::Error(MMRL_ERR_INVALID_ARGUMENT, "path is required");
        mmrl::load_pending_cookies(instance->fetcher); /* YoutubeDLCookieJar.save goes through the cookiejar too. */
        std::string text = instance->fetcher.cookies->save_text("MMRL");
#ifdef _WIN32
        /* Python writes the file in text mode. */
        std::string crlf;
        for (char c : text) {
            if (c == '\n') crlf += '\r';
            crlf += c;
        }
        text.swap(crlf);
#endif
        std::ofstream out(mmrl::path_from_utf8(path), std::ios::binary | std::ios::trunc);
        if (out) out.write(text.data(), static_cast<std::streamsize>(text.size()));
        if (out) out.close();
        if (!out) throw mmrl::Error(MMRL_ERR_IO, std::string("cannot write the cookie file ") + path);
    });
}

mmrl_status mmrl_set_browser_cookies(mmrl_instance *instance, const char *browser, const char *profile,
                                     const char *keyring, const char *container, mmrl_log_fn log, void *log_user_data) {
    if (!instance) return MMRL_ERR_INVALID_ARGUMENT;
    return guarded(instance->last_error, instance->last_error_bare, [&] {
        if (!browser || !*browser) throw mmrl::Error(MMRL_ERR_INVALID_ARGUMENT, "browser is required");
        mmrl::BrowserSpec spec;
        spec.browser = browser;
        std::transform(spec.browser.begin(), spec.browser.end(), spec.browser.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (!mmrl::is_supported_browser(spec.browser)) {
            throw mmrl::Error(MMRL_ERR_INVALID_ARGUMENT,
                              "unsupported browser specified for cookies: \"" + spec.browser +
                                  "\". Supported browsers are: brave, chrome, chromium, edge, firefox, opera, safari, vivaldi, whale");
        }
        if (keyring) {
            std::string k = keyring;
            std::transform(k.begin(), k.end(), k.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
            if (!mmrl::is_supported_keyring(k)) {
                throw mmrl::Error(MMRL_ERR_INVALID_ARGUMENT,
                                  "unsupported keyring specified for cookies: \"" + k +
                                      "\". Supported keyrings are: BASICTEXT, GNOMEKEYRING, KWALLET, KWALLET5, KWALLET6");
            }
            spec.keyring = k;
        }
        if (profile) spec.profile = std::string(profile);
        if (container) spec.container = std::string(container);
        mmrl::BrowserLog blog;
        blog.info = cookie_log(log, log_user_data, MMRL_LOG_INFO);
        blog.warning = cookie_log(log, log_user_data, MMRL_LOG_WARNING);
        blog.debug = cookie_log(log, log_user_data, MMRL_LOG_DEBUG);
        blog.error = cookie_log(log, log_user_data, MMRL_LOG_ERROR);
        auto quiet = [](const std::string &) {};
        if (!blog.info) blog.info = quiet;
        if (!blog.warning) blog.warning = quiet;
        if (!blog.debug) blog.debug = quiet;
        if (!blog.error) blog.error = quiet;
        instance->fetcher.cookies->set_pending_browser(
            [spec, blog] { return mmrl::extract_browser_cookies(spec, blog); },
            cookie_log(log, log_user_data, MMRL_LOG_ERROR));
    });
}

mmrl_status mmrl_set_log(mmrl_instance *instance, mmrl_log_fn log, void *log_user_data) {
    if (!instance) return MMRL_ERR_INVALID_ARGUMENT;
    instance->log.fn = log;
    instance->log.user_data = log ? log_user_data : nullptr;
    return MMRL_OK;
}

mmrl_status mmrl_set_http_headers(mmrl_instance *instance, const char *const *headers, size_t count) {
    if (!instance) return MMRL_ERR_INVALID_ARGUMENT;
    return guarded(instance->last_error, instance->last_error_bare, [&] {
        if (count && !headers) throw mmrl::Error(MMRL_ERR_INVALID_ARGUMENT, "headers is NULL but count is not 0");
        if (count > mmrl::kMaxRequestHeaders) {
            throw mmrl::Error(MMRL_ERR_INVALID_ARGUMENT, "at most " + std::to_string(mmrl::kMaxRequestHeaders) + " headers can be set");
        }
        /* yt-dlp's HTTPHeaderDict(std_headers, http_headers): a User-Agent is always there. */
        mmrl::HeaderList list{{"User-Agent", instance->transport.user_agent}};
        for (size_t i = 0; i < count; ++i) {
            const char *name = headers[2 * i];
            const char *value = headers[2 * i + 1];
            if (!name || !value) throw mmrl::Error(MMRL_ERR_INVALID_ARGUMENT, "header " + std::to_string(i) + " has a NULL name or value");
            if (std::optional<std::string> problem = mmrl::header_problem(name, value, false)) {
                throw mmrl::Error(MMRL_ERR_INVALID_ARGUMENT, std::string("header \"") + name + "\" " + *problem);
            }
            mmrl::header_set(list, name, value);
        }
        instance->fetcher.headers = std::make_shared<const mmrl::HeaderList>(std::move(list));
    });
}

void mmrl_login_options_init(mmrl_login_options *options) {
    if (!options) return;
    std::memset(options, 0, sizeof *options);
    options->struct_size = sizeof *options;
}

mmrl_status mmrl_set_login(mmrl_instance *instance, const mmrl_login_options *options) {
    if (!instance) return MMRL_ERR_INVALID_ARGUMENT;
    return guarded(instance->last_error, instance->last_error_bare, [&] {
        if (!options || options->struct_size < sizeof(mmrl_login_options)) {
            throw mmrl::Error(MMRL_ERR_INVALID_ARGUMENT, "options must come from mmrl_login_options_init");
        }
        auto opt = [](const char *s) { return s ? std::optional<std::string>(s) : std::nullopt; };
        mmrl::LoginSettings login;
        login.username = opt(options->username);
        login.password = opt(options->password);
        login.twofactor = opt(options->twofactor);
        login.video_password = opt(options->video_password);
        login.use_netrc = options->use_netrc != 0;
        login.netrc_location = opt(options->netrc_location);
        login.netrc_command = opt(options->netrc_command);
        login.prompt = options->prompt;
        login.prompt_user_data = options->prompt_user_data;
        instance->login = std::move(login);
    });
}

mmrl_status mmrl_set_cache_dir(mmrl_instance *instance, const char *dir) {
    if (!instance) return MMRL_ERR_INVALID_ARGUMENT;
    return guarded(instance->last_error, instance->last_error_bare, [&] {
        instance->cache_dir = dir ? std::optional<std::string>(dir) : std::nullopt;
    });
}

mmrl_status mmrl_remove_cache(mmrl_instance *instance, int *existed) {
    if (existed) *existed = 0;
    if (!instance) return MMRL_ERR_INVALID_ARGUMENT;
    return guarded(instance->last_error, instance->last_error_bare, [&] {
        if (!instance->cache_dir) {
            throw mmrl::Error(MMRL_ERR_INVALID_ARGUMENT, "Cache is disabled (Did you combine --no-cache-dir and --rm-cache-dir?)");
        }
        bool was = mmrl::cache_remove(*instance->cache_dir);
        if (existed) *existed = was ? 1 : 0;
    });
}

namespace {
/* Not an app link: generic discovery can try it. */
bool is_web_or_local(const mmrl::Url &url) {
    return url.scheme == "http" || url.scheme == "https" || url.scheme == "file" || url.scheme == "data";
}
}  // namespace

mmrl_status mmrl_initialize(mmrl_instance *instance, const char *target) {
    if (!instance) return MMRL_ERR_INVALID_ARGUMENT;
    return guarded(instance->last_error, instance->last_error_bare, [&] {
        if (!target) throw mmrl::Error(MMRL_ERR_INVALID_ARGUMENT, "target is required");
        const std::string input(target);
        mmrl::Adapter *adapter = nullptr;
        if (std::optional<SearchTarget> search = parse_search(*instance, input)) {
            adapter = const_cast<mmrl::Adapter *>(search->adapter);
        } else if (std::optional<mmrl::Url> url = mmrl::parse_target_url(instance->adapters, input)) {
            adapter = const_cast<mmrl::Adapter *>(mmrl::find_adapter(instance->adapters, input, url->host));
            if (!adapter && is_web_or_local(*url) && instance->generic && instance->fetcher.fetch) adapter = instance->generic.get();
        }
        if (!adapter) return; /* mmrl_discover reports it. */
        mmrl::DiscoverContext context = make_context(*instance);
        adapter->initialize(context, input);
    });
}

size_t mmrl_adapter_count(const mmrl_instance *instance) { return instance ? instance->adapters.size() : 0; }

const char *mmrl_adapter_name(const mmrl_instance *instance, size_t index) {
    if (!instance || index >= instance->adapters.size()) return nullptr;
    return instance->adapters[index]->name().c_str();
}

const char *mmrl_adapter_search_prefix(const mmrl_instance *instance, size_t index) {
    if (!instance || index >= instance->adapters.size()) return nullptr;
    const std::string &prefix = instance->adapters[index]->search_prefix();
    return prefix.empty() ? nullptr : prefix.c_str();
}

namespace {
/* mmrl_discover, and mmrl_discover_entry for a playlist entry: entry_fields are a url_transparent
   entry's own fields, which go over what its page gives, as yt-dlp's process_ie_result merges them. */
mmrl_status discover(mmrl_instance *instance, const char *target, const mmrl::Value *entry_fields, mmrl_result **out_result) {
    if (out_result) *out_result = nullptr;
    if (!instance) return MMRL_ERR_INVALID_ARGUMENT;
    std::unique_ptr<mmrl_result> created;
    mmrl_status status = guarded(instance->last_error, instance->last_error_bare, [&] {
        if (!target || !out_result) throw mmrl::Error(MMRL_ERR_INVALID_ARGUMENT, "target and out_result are required");
        std::string input(target);
        mmrl::DiscoverContext context = make_context(*instance);

        if (std::optional<SearchTarget> search = parse_search(*instance, input)) {
            const mmrl::Adapter &adapter = *search->adapter;
            const_cast<mmrl::Adapter &>(adapter).initialize(context, input);
            std::optional<mmrl::Extraction> ext = const_cast<mmrl::Adapter &>(adapter).search(search->query, search->limit, context);
            if (!ext) {
                ext.emplace();
                ext->type = mmrl::Extraction::Type::Playlist;
            }
            if (ext->type != mmrl::Extraction::Type::Playlist) {
                throw mmrl::Error(MMRL_ERR_INVALID_RESULT, "adapter " + adapter.name() + ": search must return a playlist");
            }
            check_paging(adapter, *ext);
            /* A count: the pages stop once they hold that many entries, as yt-dlp's islice over the search's
               generator. The pages come as the host asks for them, so a page that fails does so in its turn. */
            std::optional<std::size_t> left;
            if (search->limit) {
                std::size_t want = static_cast<std::size_t>(*search->limit);
                if (ext->entries.size() > want) ext->entries.resize(want);
                left = want - ext->entries.size();
                if (*left == 0) ext->next_page.reset();
            }
            if (!ext->info.find("id")) ext->info.set("id", mmrl::Value::string(search->query));
            if (!ext->info.find("title")) ext->info.set("title", mmrl::Value::string(search->query));
            mmrl::ResultOrigin origin;
            origin.adapter = adapter.name();
            origin.url = input;
            origin.original_url = input;
            origin.webpage_url = input; /* yt-dlp's webpage_url for a search is the search itself. */
            created = mmrl::build_result(std::move(*ext), origin, *instance);
            if (created->next_page) created->entry_limit = left;
            return;
        }

        std::optional<mmrl::Url> parsed = mmrl::parse_target_url(instance->adapters, input);
        if (!parsed) throw mmrl::Error(MMRL_ERR_INVALID_ARGUMENT, "not an absolute http(s), file: or data: URL or a search");
        std::string page = parsed->str();
        /* yt-dlp hands the extractor the URL as it was given, and webpage_url and original_url keep it:
           "https://x.simplecast.com" gets no slash added. A URL that reads otherwise once parsed (an uppercase
           scheme or host, say) goes on in its parsed form, as mmrl's adapters match it. */
        const bool given_as_is = page == input ||
            (page.size() == input.size() + 1 && page.back() == '/' && page.compare(0, input.size(), input) == 0);
        const std::string given = given_as_is ? input : page;
        std::set<std::string> visited;
        /* After a url_transparent result: its fields, which go over what the page over there gives, and its page. */
        std::optional<mmrl::Value> overlay;
        std::string overlay_page; /* Empty for an entry's fields: the video keeps its own page, as in yt-dlp. */
        if (entry_fields) overlay = *entry_fields;

        for (int hop = 0;; ++hop) {
            visited.insert(page);
            std::optional<mmrl::Url> here = mmrl::parse_target_url(instance->adapters, page);
            mmrl::Adapter *match = const_cast<mmrl::Adapter *>(mmrl::find_adapter(instance->adapters, page, here->host));
            bool generic = false;
            if (!match && !is_web_or_local(*here)) {
                /* An app link that its scheme's adapters do not take: no web page to try. */
                throw mmrl::Error(MMRL_ERR_UNSUPPORTED, "Unsupported URL: " + page);
            }
            if (!match) {
                if (!instance->generic || !instance->fetcher.fetch) {
                    throw mmrl::Error(MMRL_ERR_UNSUPPORTED, "no adapter handles " + here->host);
                }
                match = instance->generic.get();
                generic = true;
            }

            match->initialize(context, page);
            /* yt-dlp's InfoExtractor.extract says it for the page a url result led to; the host says it for the first. */
            if (hop > 0) context.log(MMRL_LOG_INFO, "[" + match->name() + "] Extracting URL: " + page);
            /* A page a url result led to is the one that result named. */
            std::optional<mmrl::Extraction> ext = match->extract(hop == 0 ? given : page, context);
            bool empty = !ext ||
                         (ext->type == mmrl::Extraction::Type::Video && ext->media.empty() &&
                          (generic || !instance->keep_videos_without_media)) ||
                         /* An adapter's empty playlist is a result, as yt-dlp's is; generic discovery's is not. */
                         (ext->type == mmrl::Extraction::Type::Playlist && ext->entries.empty() && !ext->next_page && generic);
            if (empty) {
                if (generic) {
                    throw mmrl::Error(MMRL_ERR_UNSUPPORTED,
                                      "no adapter handles " + here->host + ", and generic discovery found no media at " + page);
                }
                throw mmrl::Error(MMRL_ERR_NO_MEDIA, "adapter " + match->name() + " found no media at " + page);
            }
            check_paging(*match, *ext);

            if (ext->type == mmrl::Extraction::Type::Url) {
                /* An embed or a redirect to another page: discover that page instead. */
                if (ext->transparent || overlay) {
                    /* yt-dlp merges the fields: what the earlier transparent result gave wins over this one's. */
                    mmrl::Value merged = std::move(ext->info);
                    if (overlay) {
                        for (const auto &member : overlay->members()) {
                            if (!member.second.is_null()) merged.set(member.first, member.second);
                        }
                    } else {
                        overlay_page = page;
                    }
                    overlay = std::move(merged);
                }
                const std::string &next = *ext->url;
                if (visited.count(next)) {
                    throw mmrl::Error(MMRL_ERR_INVALID_RESULT, "adapter " + match->name() + " points back to " + next);
                }
                if (hop + 1 >= kMaxUrlHops) {
                    throw mmrl::Error(MMRL_ERR_LIMIT, "followed " + std::to_string(kMaxUrlHops) + " pages from " + input +
                                                          " without reaching media");
                }
                page = next;
                continue;
            }

            mmrl::ResultOrigin origin;
            origin.adapter = match->name();
            origin.url = parsed->str();
            origin.webpage_url = hop == 0 ? given : page;
            origin.original_url = given;
            if (overlay) {
                /* yt-dlp's url_transparent: the result keeps its id and extractor unless the transparent result
                   cut a section, and takes every other field the transparent result gave, its page included. */
                if (!ext->info.find("id")) ext->info.set("id", mmrl::Value::string(mmrl::default_id(page)));
                const bool section = overlay->find("section_start") || overlay->find("section_end");
                for (const auto &member : overlay->members()) {
                    if (member.second.is_null()) continue;
                    if (!section && member.first == "id") continue;
                    ext->info.set(member.first, member.second);
                }
                if (!overlay_page.empty()) {
                    /* The transparent result's page also goes over a page the result names itself, as yt-dlp's
                       force_properties carry the webpage_url that add_default_extra_info gave it. */
                    origin.webpage_url = overlay_page;
                    if (ext->info.find("webpage_url") && !overlay->find("webpage_url")) {
                        ext->info.set("webpage_url", mmrl::Value::string(overlay_page));
                    }
                }
            }
            created = mmrl::build_result(std::move(*ext), origin, *instance);
            return;
        }
    });
    if (status == MMRL_OK) *out_result = created.release();
    return status;
}
}  // namespace

mmrl_status mmrl_discover(mmrl_instance *instance, const char *target, mmrl_result **out_result) {
    return discover(instance, target, nullptr, out_result);
}

mmrl_status mmrl_discover_entry(mmrl_instance *instance, const mmrl_result *entry, mmrl_result **out_result) {
    if (out_result) *out_result = nullptr;
    if (!instance) return MMRL_ERR_INVALID_ARGUMENT;
    if (!entry || entry->kind != MMRL_RESULT_URL || !entry->url) {
        instance->last_error = "entry must be a \"url\" playlist entry";
        return MMRL_ERR_INVALID_ARGUMENT;
    }
    return discover(instance, entry->url->c_str(), entry->transparent ? &entry->info : nullptr, out_result);
}

mmrl_status mmrl_discover_more(mmrl_instance *instance, const mmrl_result *playlist, mmrl_result **out_next) {
    if (out_next) *out_next = nullptr;
    if (!instance) return MMRL_ERR_INVALID_ARGUMENT;
    std::unique_ptr<mmrl_result> created;
    mmrl_status status = guarded(instance->last_error, instance->last_error_bare, [&] {
        if (!playlist || !out_next) throw mmrl::Error(MMRL_ERR_INVALID_ARGUMENT, "playlist and out_next are required");
        if (playlist->kind != MMRL_RESULT_PLAYLIST || !playlist->next_page) {
            throw mmrl::Error(MMRL_ERR_INVALID_ARGUMENT, "the result is not a playlist with more pages");
        }
        mmrl::Adapter *adapter = adapter_by_name(*instance, playlist->adapter);
        if (!adapter || !adapter->has_page()) {
            throw mmrl::Error(MMRL_ERR_INVALID_ARGUMENT, "this instance has no adapter '" + playlist->adapter + "' that pages");
        }
        mmrl::DiscoverContext context = make_context(*instance);
        adapter->initialize(context, playlist->url.value_or(std::string()), false);
        std::optional<mmrl::Extraction> ext = adapter->page(*playlist->next_page, context);
        if (!ext) {
            ext.emplace();
            ext->type = mmrl::Extraction::Type::Playlist;
        }
        if (ext->type != mmrl::Extraction::Type::Playlist) {
            throw mmrl::Error(MMRL_ERR_INVALID_RESULT, "adapter " + adapter->name() + ": page must return a playlist");
        }
        check_paging(*adapter, *ext);
        /* A page inherits what it does not restate from the playlist. */
        for (const char *key : {"id", "title"}) {
            const mmrl::Value *v = playlist->info.find(key);
            if (v && !ext->info.find(key)) ext->info.set(key, *v);
        }
        mmrl::ResultOrigin origin;
        origin.adapter = adapter->name();
        origin.url = playlist->url ? *playlist->url : std::string();
        if (const mmrl::Value *page = playlist->info.find("webpage_url")) origin.webpage_url = page->as_string();
        const mmrl::Value *original = playlist->info.find("original_url");
        origin.original_url = original ? original->as_string() : origin.url;
        std::optional<std::size_t> left = playlist->entry_limit;
        if (left) {
            if (ext->entries.size() > *left) ext->entries.resize(*left);
            *left -= ext->entries.size();
            if (*left == 0) ext->next_page.reset();
        }
        created = mmrl::build_result(std::move(*ext), origin, *instance);
        if (created->next_page) created->entry_limit = left;
    });
    if (status == MMRL_OK) *out_next = created.release();
    return status;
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
    if (sink->writer) {
        if (sink->write_status != MMRL_OK) return sink->write_status;
        if (size == 0) return MMRL_OK;
        mmrl_status status;
        try {
            status = sink->writer(data, size);
        } catch (const std::bad_alloc &) {
            status = MMRL_ERR_OUT_OF_MEMORY;
        } catch (...) {
            status = MMRL_ERR_INTERNAL;
        }
        sink->write_status = status;
        return status;
    }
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
