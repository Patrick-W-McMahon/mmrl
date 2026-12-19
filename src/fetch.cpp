/*
 * The one way requests leave the library: cookies, and redirects for the
 * built-in transport.
 *
 * yt-dlp sends every request through a cookiejar (http.cookiejar's
 * add_cookie_header and extract_cookies) and follows redirects with its own
 * RedirectHandler, which recomputes the cookies for each hop. To do the same,
 * the built-in transport is told not to follow redirects, and each hop is
 * requested here.
 */
#include "cookies.hpp"
#include "internal.hpp"

#include <algorithm>
#include <cctype>
#include <map>

namespace mmrl {
namespace {

using Headers = std::vector<std::pair<std::string, std::string>>;

bool same_name(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) return false;
    }
    return true;
}

bool has_header(const Headers &headers, std::string_view name) {
    for (const auto &h : headers) {
        if (same_name(h.first, name)) return true;
    }
    return false;
}

void remove_header(Headers &headers, std::string_view name) {
    headers.erase(std::remove_if(headers.begin(), headers.end(), [&](const auto &h) { return same_name(h.first, name); }),
                  headers.end());
}

const std::string *first_header(const Headers &headers, std::string_view name) {
    for (const auto &h : headers) {
        if (same_name(h.first, name)) return &h.second;
    }
    return nullptr;
}

/* HTTPCookieProcessor.http_request: the jar's cookies, unless the request has its own. */
void add_cookies(const Fetcher &fetcher, const std::string &url, Headers &headers) {
    if (!fetcher.cookies || has_header(headers, "Cookie")) return;
    std::optional<std::string> cookie = fetcher.cookies->cookie_header(url);
    if (cookie) headers.emplace_back("Cookie", *cookie);
}

/* RequestHandler._merge_headers: the instance's headers, then the request's over them. */
void add_default_headers(const Fetcher &fetcher, Headers &headers) {
    if (!fetcher.headers) return;
    for (const auto &h : *fetcher.headers) {
        if (!has_header(headers, h.first)) headers.emplace_back(h.first, h.second);
    }
    if (has_header(headers, "Youtubedl-No-Compression")) {
        remove_header(headers, "Youtubedl-No-Compression");
        remove_header(headers, "Accept-Encoding");
        headers.emplace_back("Accept-Encoding", "identity");
    }
}

/* HTTPCookieProcessor.http_response. */
void keep_cookies(const Fetcher &fetcher, const std::string &url, const Headers &headers) {
    if (!fetcher.cookies) return;
    std::vector<std::string> values;
    for (const auto &h : headers) {
        if (same_name(h.first, "Set-Cookie")) values.push_back(h.second);
    }
    if (!values.empty()) fetcher.cookies->extract(url, values);
}

bool is_redirect(int status) { return status == 301 || status == 302 || status == 303 || status == 307 || status == 308; }

/* The Location of a redirect (or URI, as urllib also takes), or nullptr. */
const std::string *redirect_target(const mmrl_fetch_sink &sink) {
    if (!is_redirect(sink.status)) return nullptr;
    const std::string *location = first_header(sink.headers, "Location");
    return location ? location : first_header(sink.headers, "URI");
}

int port_of(const Url &url) {
    if (!url.port.empty()) {
        try {
            return std::stoi(url.port);
        } catch (const std::exception &) {
            return -1;
        }
    }
    return url.scheme == "https" ? 443 : 80;
}

/* _should_strip_sensitive_headers: a cross-origin redirect drops Authorization. */
bool cross_origin(const Url &from, const Url &to) {
    if (from.host != to.host) return true;
    if (from.scheme != to.scheme && !(from.scheme == "http" && to.scheme == "https")) return true;
    const int a = port_of(from), b = port_of(to);
    return a != b && !(a == 80 && b == 443);
}

/* get_redirect_method. */
std::string redirect_method(const std::string &method, int status) {
    if (status == 303 && method != "HEAD") return "GET";
    if ((status == 301 || status == 302) && method == "POST") return "GET";
    return method;
}

/* http_error_302's quote(newurl, safe=string.punctuation): spaces, controls and non-ASCII bytes. */
std::string quote_location(const std::string &location) {
    static const char kHex[] = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : location) {
        if (c > 0x20 && c < 0x7f) {
            out += static_cast<char>(c);
        } else {
            out += '%';
            out += kHex[c >> 4];
            out += kHex[c & 15];
        }
    }
    return out;
}

mmrl_status fail(mmrl_fetch_sink &sink, const std::string &message) {
    mmrl_fetch_sink_set_error(&sink, message.c_str());
    return MMRL_ERR_FETCH;
}

}  // namespace

HeaderList format_request_headers(const Fetcher &fetcher, const MediaCandidate &media) {
    HeaderList out = fetcher.headers ? *fetcher.headers : HeaderList{};
    if (media.http_headers) header_update(out, *media.http_headers);
    clean_headers(out);
    return out;
}

void load_pending_cookies(const Fetcher &fetcher) {
    if (!fetcher.cookies) return;
    try {
        fetcher.cookies->ensure_loaded();
    } catch (const CookieLoadError &e) {
        throw Error(MMRL_ERR_COOKIES, e.what());
    }
}

mmrl_status perform_fetch(const Fetcher &fetcher, void *user_data, const std::string &url, mmrl_fetch_sink &sink) {
    if (!fetcher.fetch) return fail(sink, "no fetch callback was given and this build has no built-in transport");
    /* The jar is loaded when the first request needs it, as YoutubeDL.cookiejar is. */
    try {
        load_pending_cookies(fetcher);
    } catch (const Error &e) {
        mmrl_fetch_sink_set_error(&sink, e.what());
        return e.status();
    }
    /* urllib's DataHandler and FileHandler: no cookies, no redirects, the same with any transport. */
    mmrl_status local_status = MMRL_OK;
    if (fetch_local_url(fetcher, url, sink, local_status)) return local_status;
    if (!fetcher.builtin) {
        /* A host's transport follows redirects itself: cookies for the first URL, kept from the last response. */
        add_default_headers(fetcher, sink.request_headers);
        add_cookies(fetcher, url, sink.request_headers);
        const mmrl_status status = fetcher.fetch(user_data, url.c_str(), &sink);
        keep_cookies(fetcher, sink.final_url.empty() ? url : sink.final_url, sink.headers);
        return status;
    }

    const auto *config = static_cast<const TransportConfig *>(user_data);
    const unsigned int max_redirects = config && config->max_redirects ? config->max_redirects : 10;
    const std::string method = sink.method;
    const Headers request_headers = sink.request_headers;
    const std::string request_body = sink.request_body;
    const bool has_request_body = sink.has_request_body;
    const auto writer = sink.writer;

    /* Redirect bodies are read and dropped, as http_error_302 does. */
    if (writer) {
        sink.writer = [&sink, &writer](const void *data, std::size_t size) -> mmrl_status {
            if (redirect_target(sink)) return MMRL_OK;
            return writer(data, size);
        };
    }
    struct Restore {
        mmrl_fetch_sink &sink;
        const std::string &method;
        const Headers &headers;
        const std::string &body;
        bool has_body;
        const std::function<mmrl_status(const void *, std::size_t)> &writer;
        ~Restore() {
            sink.method = method;
            sink.request_headers = headers;
            sink.request_body = body;
            sink.has_request_body = has_body;
            sink.writer = writer;
            sink.follow_redirects = true;
        }
    } restore{sink, method, request_headers, request_body, has_request_body, writer};
    add_default_headers(fetcher, sink.request_headers);

    std::string hop_url = url;
    std::map<std::string, unsigned int> visited; /* HTTPRedirectHandler's redirect_dict. */
    sink.follow_redirects = false;
    add_cookies(fetcher, hop_url, sink.request_headers);
    for (;;) {
        sink.body.clear();
        sink.headers.clear();
        sink.final_url.clear();
        sink.error.clear();
        sink.status = 200;
        sink.overflow = false;
        sink.write_status = MMRL_OK;

        mmrl_status status = fetcher.fetch(user_data, hop_url.c_str(), &sink);
        const std::string *location = redirect_target(sink);
        /* A redirect body past the size limit does not matter: it is dropped. */
        if (status != MMRL_OK && !(location && status == MMRL_ERR_LIMIT && !writer)) return status;
        if (sink.final_url.empty()) mmrl_fetch_sink_set_final_url(&sink, hop_url.c_str());
        keep_cookies(fetcher, hop_url, sink.headers);
        if (!location) return status;

        const std::string quoted = quote_location(*location);
        std::optional<std::string> resolved = resolve_url(hop_url, quoted);
        std::optional<Url> next = resolved ? parse_http_url(*resolved) : std::nullopt;
        if (!next) {
            return fail(sink, "HTTP Error " + std::to_string(sink.status) + ": Redirection to url '" + *location +
                                  "' is not allowed");
        }
        next->has_fragment = false; /* Never sent to the server. */
        next->fragment.clear();
        const std::string next_url = wire_url(next->str());
        auto found = visited.find(next_url);
        if ((found != visited.end() && found->second >= 4) || visited.size() >= max_redirects) {
            return fail(sink, "HTTP Error " + std::to_string(sink.status) +
                                  ": The HTTP server returned a redirect error that would lead to an infinite loop");
        }
        ++visited[next_url];

        /* RedirectHandler.redirect_request. */
        std::optional<Url> current = parse_http_url(hop_url);
        remove_header(sink.request_headers, "Cookie");
        remove_header(sink.request_headers, "Proxy-Authorization");
        if (!current || cross_origin(*current, *next)) remove_header(sink.request_headers, "Authorization");
        const std::string new_method = redirect_method(sink.method, sink.status);
        if (new_method != sink.method) {
            sink.method = new_method;
            sink.request_body.clear();
            sink.has_request_body = false;
            remove_header(sink.request_headers, "Content-Length");
            remove_header(sink.request_headers, "Content-Type");
        }
        hop_url = next_url;
        add_cookies(fetcher, hop_url, sink.request_headers);
    }
}

}  // namespace mmrl
