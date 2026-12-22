#include "internal.hpp"

#include <algorithm>
#include <cctype>
#include <string>
#include <string_view>

namespace mmrl {
namespace {

bool is_alpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
bool is_digit(char c) { return c >= '0' && c <= '9'; }
char to_lower(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

std::string lower(std::string_view s) {
    std::string out(s);
    for (char &c : out) c = to_lower(c);
    return out;
}

bool has_forbidden_bytes(std::string_view s) {
    for (unsigned char c : s) {
        if (c <= 0x20 || c == 0x7f || c == '\\') return true;
    }
    return false;
}

bool valid_reg_name(std::string_view host) {
    if (host.empty() || host.size() > 253) return false;
    std::size_t label = 0;
    for (char c : host) {
        if (c == '.') {
            if (label == 0) return false;
            label = 0;
            continue;
        }
        if (!(is_alpha(c) || is_digit(c) || c == '-' || c == '_')) return false;
        if (++label > 63) return false;
    }
    return label != 0;
}

bool valid_ipv6_literal(std::string_view host) {
    if (host.size() < 4 || host.front() != '[' || host.back() != ']') return false;
    for (char c : host.substr(1, host.size() - 2)) {
        if (!(is_digit(c) || (c >= 'a' && c <= 'f') || c == ':' || c == '.')) return false;
    }
    return true;
}

/* Finds the end of a "scheme:" prefix, or npos if text does not start with one. */
std::size_t scheme_end(std::string_view text) {
    if (text.empty() || !is_alpha(text[0])) return std::string_view::npos;
    for (std::size_t i = 1; i < text.size(); ++i) {
        char c = text[i];
        if (c == ':') return i;
        if (!(is_alpha(c) || is_digit(c) || c == '+' || c == '-' || c == '.')) break;
    }
    return std::string_view::npos;
}

struct Parts {
    std::string path;
    std::string query;
    std::string fragment;
    bool has_query = false;
    bool has_fragment = false;
};

Parts split_path(std::string_view s) {
    Parts p;
    std::size_t hash = s.find('#');
    if (hash != std::string_view::npos) {
        p.fragment = std::string(s.substr(hash + 1));
        p.has_fragment = true;
        s = s.substr(0, hash);
    }
    std::size_t q = s.find('?');
    if (q != std::string_view::npos) {
        p.query = std::string(s.substr(q + 1));
        p.has_query = true;
        s = s.substr(0, q);
    }
    p.path = std::string(s);
    return p;
}

/* RFC 3986, section 5.2.4. */
std::string remove_dot_segments(std::string_view path) {
    std::vector<std::string_view> out;
    bool absolute = !path.empty() && path.front() == '/';
    bool trailing_slash = false;
    std::size_t pos = absolute ? 1 : 0;
    while (pos <= path.size()) {
        std::size_t next = path.find('/', pos);
        if (next == std::string_view::npos) next = path.size();
        std::string_view seg = path.substr(pos, next - pos);
        bool last = next == path.size();
        trailing_slash = false;
        if (seg == "..") {
            if (!out.empty()) out.pop_back();
            trailing_slash = true;
        } else if (seg == ".") {
            trailing_slash = true;
        } else if (!seg.empty() || !last) {
            out.push_back(seg);
        }
        pos = next + 1;
    }
    std::string result = absolute ? "/" : "";
    for (std::size_t i = 0; i < out.size(); ++i) {
        if (i) result += '/';
        result += out[i];
    }
    if (trailing_slash && !out.empty()) result += '/';
    if (!path.empty() && path.back() == '/' && !out.empty() && result.back() != '/') result += '/';
    return result;
}

std::string_view trim_ascii_space(std::string_view s) {
    auto space = [](char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; };
    while (!s.empty() && space(s.front())) s.remove_prefix(1);
    while (!s.empty() && space(s.back())) s.remove_suffix(1);
    return s;
}

}  // namespace

std::string Url::str() const {
    if (scheme != "http" && scheme != "https" && scheme != "file") return scheme + ":" + path; /* data:, app links */
    std::string out = scheme + "://" + host;
    if (!port.empty()) out += ":" + port;
    out += path.empty() ? "/" : path;
    if (has_query) out += "?" + query;
    if (has_fragment) out += "#" + fragment;
    return out;
}

std::optional<Url> parse_http_url(std::string_view text) {
    if (text.empty() || text.size() > kMaxUrlLength || has_forbidden_bytes(text)) return std::nullopt;

    std::size_t colon = scheme_end(text);
    if (colon == std::string_view::npos) return std::nullopt;
    Url url;
    url.scheme = lower(text.substr(0, colon));
    if (url.scheme != "http" && url.scheme != "https") return std::nullopt;
    if (text.substr(colon, 3) != "://") return std::nullopt;

    std::string_view rest = text.substr(colon + 3);
    std::size_t auth_end = rest.find_first_of("/?#");
    std::string_view authority = rest.substr(0, auth_end);
    if (authority.find('@') != std::string_view::npos) return std::nullopt; /* No credentials in URLs. */

    std::string_view host = authority;
    if (!authority.empty() && authority.front() == '[') {
        std::size_t close = authority.find(']');
        if (close == std::string_view::npos) return std::nullopt;
        host = authority.substr(0, close + 1);
        std::string_view after = authority.substr(close + 1);
        if (!after.empty()) {
            if (after.front() != ':') return std::nullopt;
            url.port = std::string(after.substr(1));
        }
        url.host = lower(host);
        if (!valid_ipv6_literal(url.host)) return std::nullopt;
    } else {
        std::size_t port_colon = authority.find(':');
        if (port_colon != std::string_view::npos) {
            url.port = std::string(authority.substr(port_colon + 1));
            host = authority.substr(0, port_colon);
        }
        url.host = lower(host);
        if (!url.host.empty() && url.host.back() == '.') url.host.pop_back();
        if (!valid_reg_name(url.host)) return std::nullopt;
    }

    if (authority.find(':') != std::string_view::npos && url.port.empty() &&
        authority.back() == ':') {
        /* "host:" with an empty port is allowed and means the default. */
    } else if (!url.port.empty()) {
        if (url.port.size() > 5) return std::nullopt;
        unsigned long value = 0;
        for (char c : url.port) {
            if (!is_digit(c)) return std::nullopt;
            value = value * 10 + static_cast<unsigned long>(c - '0');
        }
        if (value == 0 || value > 65535) return std::nullopt;
    }

    if (auth_end != std::string_view::npos) {
        Parts p = split_path(rest.substr(auth_end));
        url.path = p.path;
        url.query = p.query;
        url.fragment = p.fragment;
        url.has_query = p.has_query;
        url.has_fragment = p.has_fragment;
    }
    if (url.path.empty()) url.path = "/";
    return url;
}

bool is_local_url(std::string_view text) {
    std::size_t colon = scheme_end(text);
    if (colon == std::string_view::npos) return false;
    std::string scheme = lower(text.substr(0, colon));
    return scheme == "file" || scheme == "data";
}

std::optional<Url> parse_app_url(std::string_view text) {
    if (text.empty() || text.size() > kMaxUrlLength || has_forbidden_bytes(text)) return std::nullopt;
    std::size_t colon = scheme_end(text);
    if (colon == std::string_view::npos) return std::nullopt;
    Url url;
    url.scheme = lower(text.substr(0, colon));
    if (url.scheme == "http" || url.scheme == "https" || url.scheme == "file" || url.scheme == "data") return std::nullopt;
    url.path = std::string(text.substr(colon + 1));
    return url;
}

std::optional<Url> parse_media_url(std::string_view text) {
    if (std::optional<Url> http = parse_http_url(text)) return http;
    if (text.empty() || text.size() > kMaxUrlLength || has_forbidden_bytes(text)) return std::nullopt;
    std::size_t colon = scheme_end(text);
    if (colon == std::string_view::npos) return std::nullopt;
    Url url;
    url.scheme = lower(text.substr(0, colon));
    std::string_view rest = text.substr(colon + 1);
    if (url.scheme == "data") {
        /* Opaque: everything after "data:" is the media type and the data. */
        url.path = std::string(rest);
        return url;
    }
    if (url.scheme != "file") return std::nullopt;
    if (rest.substr(0, 2) == "//") {
        rest.remove_prefix(2);
        std::size_t host_end = rest.find_first_of("/?#");
        std::string_view authority = rest.substr(0, host_end);
        if (authority.find('@') != std::string_view::npos) return std::nullopt;
        url.host = lower(authority);
        std::string_view name = url.host;
        std::size_t port_colon = name.rfind(':');
        if (port_colon != std::string_view::npos && name.find(']') == std::string_view::npos) name = name.substr(0, port_colon);
        if (!name.empty() && !valid_reg_name(name) && !valid_ipv6_literal(name)) return std::nullopt;
        rest = host_end == std::string_view::npos ? std::string_view() : rest.substr(host_end);
    }
    /* "file:/path" is "file:///path", as urllib reads it. */
    if (rest.empty() || rest.front() != '/') return std::nullopt;
    Parts p = split_path(rest);
    url.path = p.path;
    url.query = p.query;
    url.fragment = p.fragment;
    url.has_query = p.has_query;
    url.has_fragment = p.has_fragment;
    if (url.path.empty()) url.path = "/";
    return url;
}

std::optional<std::string> resolve_url(std::string_view base_text, std::string_view ref_text) {
    std::optional<Url> base = parse_http_url(base_text);
    /* A local playlist or manifest (--enable-file-urls) may name other local files. */
    const bool file_base = !base && (base = parse_media_url(base_text)) && base->scheme == "file";
    if (base && base->scheme == "data") {
        /* A data: URL has no path to resolve against: only another data: URL comes out. */
        std::optional<Url> abs = parse_media_url(trim_ascii_space(ref_text));
        if (abs && abs->scheme == "data") return abs->str();
        return std::nullopt;
    }
    if (!base || (!file_base && base->scheme != "http" && base->scheme != "https")) return std::nullopt;
    const auto parse = [file_base](std::string_view text) -> std::optional<Url> {
        std::optional<Url> u = parse_http_url(text);
        if (!u && file_base && (u = parse_media_url(text)) && u->scheme != "file") u.reset();
        return u;
    };

    std::string ref;
    for (char c : trim_ascii_space(ref_text)) {
        if (c != '\t' && c != '\n' && c != '\r') ref += c;
    }
    if (ref.size() > kMaxUrlLength) return std::nullopt;

    if (scheme_end(ref) != std::string_view::npos) {
        std::optional<Url> abs = parse(ref);
        if (!abs) return std::nullopt;
        return abs->str();
    }
    if (ref.rfind("//", 0) == 0) {
        std::optional<Url> abs = parse(base->scheme + ":" + ref);
        if (!abs) return std::nullopt;
        return abs->str();
    }

    Url out = *base;
    out.has_fragment = false;
    out.fragment.clear();
    if (ref.empty()) return out.str();

    Parts p = split_path(ref);
    out.has_fragment = p.has_fragment;
    out.fragment = p.fragment;
    if (p.path.empty()) {
        if (p.has_query) {
            out.query = p.query;
            out.has_query = true;
        }
    } else {
        out.query = p.query;
        out.has_query = p.has_query;
        if (p.path.front() == '/') {
            out.path = remove_dot_segments(p.path);
        } else {
            std::string dir = base->path.substr(0, base->path.rfind('/') + 1);
            out.path = remove_dot_segments(dir + p.path);
        }
        if (out.path.empty() || out.path.front() != '/') out.path.insert(0, "/");
    }
    std::string result = out.str();
    if (!parse(result)) return std::nullopt;
    return result;
}

bool host_matches(std::string_view pattern, std::string_view host) {
    if (pattern.size() > 2 && pattern[0] == '*' && pattern[1] == '.') {
        std::string_view suffix = pattern.substr(1); /* ".example.com" */
        return host.size() > suffix.size() &&
               host.substr(host.size() - suffix.size()) == suffix;
    }
    return pattern == host;
}

bool is_forbidden_request_header(std::string_view name) {
    static const char *const kForbidden[] = {
        "host", "content-length", "transfer-encoding", "connection", "keep-alive", "upgrade",
        "te", "trailer", "expect", "proxy-authorization", "proxy-connection",
    };
    std::string lower(name);
    for (char &c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    for (const char *f : kForbidden) {
        if (lower == f) return true;
    }
    return false;
}

/* Percent-encodes bytes outside printable ASCII so every transport gets the same URL. */
std::string wire_url(const std::string &url) {
    static const char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(url.size());
    for (unsigned char c : url) {
        if (c >= 0x80) {
            out += '%';
            out += kHex[c >> 4];
            out += kHex[c & 15];
        } else {
            out += static_cast<char>(c);
        }
    }
    return out;
}


/* yt-dlp's determine_ext with its default. */
std::string url_determine_ext(std::string_view url, std::string_view default_ext) {
    static const char *const kKnown[] = {
        "3g2", "3gp", "f4v", "mk3d", "divx", "mpg", "ogv", "m4v", "wmv", "avi", "flv", "mkv", "mov", "mp4", "webm",
        "aac", "ape", "asf", "f4a", "f4b", "m4b", "m4r", "oga", "ogx", "spx", "vorbis", "wma", "weba", "aiff", "alac",
        "flac", "m4a", "mka", "mp3", "ogg", "opus", "wav", "f4f", "f4m", "m3u8", "smil", "mpd",
    };
    if (url.find('.') == std::string_view::npos) return std::string(default_ext);
    std::string_view before_query = url.substr(0, url.find('?'));
    std::string_view guess = before_query.substr(before_query.rfind('.') == std::string_view::npos ? before_query.size()
                                                                                                  : before_query.rfind('.') + 1);
    if (before_query.rfind('.') == std::string_view::npos) guess = before_query;
    bool alnum = !guess.empty() && std::all_of(guess.begin(), guess.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || is_digit(c);
    });
    if (alnum) return std::string(guess);
    std::string_view trimmed = guess;
    while (!trimmed.empty() && trimmed.back() == '/') trimmed.remove_suffix(1);
    for (const char *k : kKnown) {
        if (trimmed == k) return std::string(trimmed);
    }
    return std::string(default_ext);
}

}  // namespace mmrl
