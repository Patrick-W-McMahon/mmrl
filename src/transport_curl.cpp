/*
 * Built-in transport over libcurl, used on Linux and macOS.
 *
 * Only http and https are allowed, on the first request and on every
 * redirect. Each request gets its own easy handle, so instances can fetch
 * from several threads at once.
 */
#include "internal.hpp"

#include <curl/curl.h>

#include <cctype>
#include <cstring>
#include <mutex>
#include <new>
#include <string>
#include <string_view>

namespace mmrl {
namespace {

struct Transfer {
    mmrl_fetch_sink *sink = nullptr;
    CURL *easy = nullptr;
    const TransportConfig *config = nullptr;
    bool write_failed = false;
    bool body_started = false;
    std::string sent;  /* --print-traffic: the request being sent, written when the reply starts. */
    std::string reply; /* --print-traffic: the response's status line and headers so far. */
};

void flush_sent(Transfer &t) {
    if (t.sent.empty()) return;
    trace_sent(*t.config, t.sent);
    t.sent.clear();
}

/* --print-traffic: curl hands over each request's header block, then its body. */
int on_debug(CURL *, curl_infotype type, char *data, std::size_t size, void *user) {
    auto *t = static_cast<Transfer *>(user);
    try {
        if (type == CURLINFO_HEADER_OUT) {
            flush_sent(*t);
            t->sent.assign(data, size);
        } else if (type == CURLINFO_DATA_OUT) {
            t->sent.append(data, size);
        } else if (type == CURLINFO_HEADER_IN || type == CURLINFO_DATA_IN) {
            flush_sent(*t);
        }
    } catch (const std::bad_alloc &) {
    }
    return 0;
}

std::size_t on_body(char *data, std::size_t size, std::size_t count, void *user) {
    auto *t = static_cast<Transfer *>(user);
    std::size_t bytes = size * count;
    if (!t->body_started) {
        /* Streaming writers read the final URL before the body. */
        t->body_started = true;
        char *effective = nullptr;
        if (curl_easy_getinfo(t->easy, CURLINFO_EFFECTIVE_URL, &effective) == CURLE_OK && effective) {
            mmrl_fetch_sink_set_final_url(t->sink, effective);
        }
    }
    if (mmrl_fetch_sink_write(t->sink, data, bytes) != MMRL_OK) {
        t->write_failed = true;
        return 0; /* Makes curl stop with CURLE_WRITE_ERROR. */
    }
    return bytes;
}

/* Called once per header line, for every response in a redirect chain. */
std::size_t on_header(char *data, std::size_t size, std::size_t count, void *user) {
    auto *t = static_cast<Transfer *>(user);
    std::size_t bytes = size * count;
    std::string_view line(data, bytes);
    if (t->config && t->config->traffic) {
        try {
            flush_sent(*t);
            t->reply.append(data, bytes);
            if (line == "\r\n" || line == "\n") {
                trace_reply(*t->config, t->reply);
                t->reply.clear();
            }
        } catch (const std::bad_alloc &) {
            return 0;
        }
    }
    while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.remove_suffix(1);
    if (line.size() >= 5 && line.substr(0, 5) == "HTTP/") {
        t->sink->headers.clear(); /* A new response starts; keep only the last one's headers. */
        /* "HTTP/1.1 206 Partial Content": the status is known before the body. */
        std::size_t space = line.find(' ');
        if (space != std::string_view::npos && line.size() >= space + 4) {
            int code = 0;
            bool digits = true;
            for (std::size_t i = space + 1; i < space + 4; ++i) {
                char c = line[i];
                if (c < '0' || c > '9') digits = false;
                else code = code * 10 + (c - '0');
            }
            if (digits) mmrl_fetch_sink_set_status(t->sink, code);
        }
        return bytes;
    }
    std::size_t colon = line.find(':');
    if (colon == std::string_view::npos || colon == 0) return bytes;
    try {
        std::string name(line.substr(0, colon));
        std::string value(line.substr(colon + 1));
        mmrl_fetch_sink_add_header(t->sink, name.c_str(), value.c_str()); /* Bad or extra headers are skipped. */
    } catch (const std::bad_alloc &) {
        return 0;
    }
    return bytes;
}

struct EasyDeleter {
    void operator()(CURL *h) const { curl_easy_cleanup(h); }
};
struct ListDeleter {
    void operator()(curl_slist *l) const { curl_slist_free_all(l); }
};

bool global_init() {
    static std::once_flag once;
    static bool ok = false;
    std::call_once(once, [] { ok = curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK; });
    return ok;
}

}  // namespace

namespace {

/* The family of a URL's host when it is an address written out: 4, 6, or 0 for a name. */
int literal_family(std::string_view url) {
    std::size_t start = url.find("://");
    if (start == std::string_view::npos) return 0;
    start += 3;
    std::size_t end = url.find_first_of("/?#", start);
    std::string_view authority = url.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start);
    const std::size_t at = authority.rfind('@');
    if (at != std::string_view::npos) authority.remove_prefix(at + 1);
    if (!authority.empty() && authority.front() == '[') return 6;
    const std::size_t colon = authority.find(':');
    if (colon != std::string_view::npos) authority = authority.substr(0, colon);
    int parts = 0;
    std::size_t i = 0;
    while (i <= authority.size()) {
        std::size_t dot = authority.find('.', i);
        if (dot == std::string_view::npos) dot = authority.size();
        const std::string_view part = authority.substr(i, dot - i);
        if (part.empty() || part.size() > 3) return 0;
        int value = 0;
        for (char c : part) {
            if (c < '0' || c > '9') return 0;
            value = value * 10 + (c - '0');
        }
        if (value > 255) return 0;
        ++parts;
        i = dot + 1;
    }
    return parts == 4 ? 4 : 0;
}

}  // namespace

bool builtin_transport_available() { return true; }
bool builtin_transport_binds_source_address() { return true; }

mmrl_status builtin_fetch(void *user_data, const char *url, mmrl_fetch_sink *sink) {
    const auto *config = static_cast<const TransportConfig *>(user_data);
    if (!config || !url || !sink) return MMRL_ERR_INVALID_ARGUMENT;
    if (!global_init()) {
        mmrl_fetch_sink_set_error(sink, "libcurl could not start");
        return MMRL_ERR_FETCH;
    }
    std::unique_ptr<CURL, EasyDeleter> easy(curl_easy_init());
    if (!easy) return MMRL_ERR_OUT_OF_MEMORY;
    CURL *h = easy.get();

    std::unique_ptr<curl_slist, ListDeleter> headers;
    auto add_header = [&](const std::string &line) {
        curl_slist *next = curl_slist_append(headers.get(), line.c_str());
        if (!next) throw std::bad_alloc();
        headers.release();
        headers.reset(next);
    };

    char error[CURL_ERROR_SIZE] = {0};
    Transfer transfer;
    transfer.sink = sink;
    transfer.easy = h;
    transfer.config = config;
    try {
        for (const auto &header : sink->request_headers) add_header(header.first + ": " + header.second);
        add_header("Expect:"); /* No 100-continue round trip for POST bodies. */
    } catch (const std::bad_alloc &) {
        return MMRL_ERR_OUT_OF_MEMORY;
    }

    curl_easy_setopt(h, CURLOPT_URL, url);
#if LIBCURL_VERSION_NUM >= 0x075500
    curl_easy_setopt(h, CURLOPT_PROTOCOLS_STR, "http,https");
    curl_easy_setopt(h, CURLOPT_REDIR_PROTOCOLS_STR, "http,https");
#else
    curl_easy_setopt(h, CURLOPT_PROTOCOLS, static_cast<long>(CURLPROTO_HTTP | CURLPROTO_HTTPS));
    curl_easy_setopt(h, CURLOPT_REDIR_PROTOCOLS, static_cast<long>(CURLPROTO_HTTP | CURLPROTO_HTTPS));
#endif
    curl_easy_setopt(h, CURLOPT_FOLLOWLOCATION, sink->follow_redirects ? 1L : 0L);
    curl_easy_setopt(h, CURLOPT_MAXREDIRS, static_cast<long>(config->max_redirects));
    curl_easy_setopt(h, CURLOPT_TIMEOUT_MS, static_cast<long>(config->timeout_ms));
    if (config->stall_timeout_ms) {
        long seconds = static_cast<long>((config->stall_timeout_ms + 999) / 1000);
        curl_easy_setopt(h, CURLOPT_CONNECTTIMEOUT_MS, static_cast<long>(config->stall_timeout_ms));
        curl_easy_setopt(h, CURLOPT_LOW_SPEED_LIMIT, 1L);
        curl_easy_setopt(h, CURLOPT_LOW_SPEED_TIME, seconds);
    }
    curl_easy_setopt(h, CURLOPT_NOSIGNAL, 1L);
    bool own_encoding = false;
    for (const auto &header : sink->request_headers) {
        std::string name = header.first;
        for (char &c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (name == "accept-encoding") own_encoding = true;
    }
    /* Every encoding this libcurl can decode, unless the request chose (downloads ask for "identity"). */
    if (!own_encoding) curl_easy_setopt(h, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(h, CURLOPT_USERAGENT, config->user_agent.c_str());
    if (config->proxy) curl_easy_setopt(h, CURLOPT_PROXY, config->proxy->c_str()); /* "" turns proxies off. */
    /* TLS as yt-dlp's make_ssl_context sets it up: TLS 1.2 or later, and only the server's name checked
       against its certificate when certificates are checked at all. */
    curl_easy_setopt(h, CURLOPT_SSLVERSION, static_cast<long>(CURL_SSLVERSION_TLSv1_2));
    if (!config->verify_certificates) {
        curl_easy_setopt(h, CURLOPT_SSL_VERIFYPEER, 0L);
        curl_easy_setopt(h, CURLOPT_SSL_VERIFYHOST, 0L);
    }
    std::string bind_to;
    if (config->source_address) {
        const bool v6 = config->source_address->find(':') != std::string::npos;
        /* libcurl's IPRESOLVE does not apply to an address written in the URL, so check it as yt-dlp does. */
        const int family = literal_family(url);
        if (family && family != (v6 ? 6 : 4)) {
            const std::string want = v6 ? "6" : "4";
            mmrl_fetch_sink_set_error(sink, ("No remote IPv" + want + " addresses available for connect. Can't use \"" +
                                             *config->source_address + "\" as source address").c_str());
            return MMRL_ERR_FETCH;
        }
        curl_easy_setopt(h, CURLOPT_IPRESOLVE, v6 ? CURL_IPRESOLVE_V6 : CURL_IPRESOLVE_V4);
        /* An empty address binds to any (IPv4) address, as Python's bind(("", 0)). */
        if (!config->source_address->empty()) {
            bind_to = "host!" + *config->source_address;
            curl_easy_setopt(h, CURLOPT_INTERFACE, bind_to.c_str());
        }
    }
    if (config->client_certificate) {
        curl_easy_setopt(h, CURLOPT_SSLCERTTYPE, "PEM");
        curl_easy_setopt(h, CURLOPT_SSLCERT, config->client_certificate->c_str());
        /* With no key file, the key is read from the certificate file, as load_cert_chain reads it. */
        curl_easy_setopt(h, CURLOPT_SSLKEY,
                         (config->client_certificate_key ? *config->client_certificate_key : *config->client_certificate).c_str());
        if (config->client_certificate_password) {
            curl_easy_setopt(h, CURLOPT_KEYPASSWD, config->client_certificate_password->c_str());
        }
    }
    curl_easy_setopt(h, CURLOPT_HTTPHEADER, headers.get());
    curl_easy_setopt(h, CURLOPT_ERRORBUFFER, error);
    curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, on_body);
    curl_easy_setopt(h, CURLOPT_WRITEDATA, &transfer);
    curl_easy_setopt(h, CURLOPT_HEADERFUNCTION, on_header);
    curl_easy_setopt(h, CURLOPT_HEADERDATA, &transfer);
    if (config->traffic) {
        curl_easy_setopt(h, CURLOPT_DEBUGFUNCTION, on_debug);
        curl_easy_setopt(h, CURLOPT_DEBUGDATA, &transfer);
        curl_easy_setopt(h, CURLOPT_VERBOSE, 1L);
    }
    if (sink->method == "HEAD") {
        curl_easy_setopt(h, CURLOPT_NOBODY, 1L);
    } else if (sink->method == "POST") {
        curl_easy_setopt(h, CURLOPT_POST, 1L);
        curl_easy_setopt(h, CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(sink->request_body.size()));
        curl_easy_setopt(h, CURLOPT_POSTFIELDS, sink->request_body.data());
    }

    CURLcode rc = curl_easy_perform(h);
    if (config->traffic) flush_sent(transfer);
    if (transfer.write_failed) {
        if (sink->writer) return sink->write_status != MMRL_OK ? sink->write_status : MMRL_ERR_FETCH;
        return sink->overflow ? MMRL_ERR_LIMIT : MMRL_ERR_OUT_OF_MEMORY;
    }
    if (rc == CURLE_SSL_CERTPROBLEM) {
        /* yt-dlp's message when load_cert_chain fails. */
        mmrl_fetch_sink_set_error(sink, "Unable to load client certificate");
        return MMRL_ERR_FETCH;
    }
    if (rc != CURLE_OK) {
        mmrl_fetch_sink_set_error(sink, error[0] ? error : curl_easy_strerror(rc));
        return MMRL_ERR_FETCH;
    }

    long code = 0;
    curl_easy_getinfo(h, CURLINFO_RESPONSE_CODE, &code);
    mmrl_fetch_sink_set_status(sink, static_cast<int>(code));
    char *effective = nullptr;
    if (curl_easy_getinfo(h, CURLINFO_EFFECTIVE_URL, &effective) == CURLE_OK && effective) {
        mmrl_fetch_sink_set_final_url(sink, effective);
    }
    return MMRL_OK;
}

}  // namespace mmrl
