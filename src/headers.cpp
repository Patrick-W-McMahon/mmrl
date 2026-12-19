#include "headers.hpp"

#include "internal.hpp"

#include <algorithm>
#include <cctype>

namespace mmrl {

std::string title_case(std::string_view name) {
    std::string out(name);
    bool after_letter = false;
    for (char &c : out) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (std::isalpha(u) && u < 0x80) {
            c = static_cast<char>(after_letter ? std::tolower(u) : std::toupper(u));
            after_letter = true;
        } else {
            after_letter = false;
        }
    }
    return out;
}

bool same_header(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) return false;
    }
    return true;
}

namespace {

/* str.strip() for the ASCII whitespace a header value can hold. */
std::string_view strip(std::string_view v) {
    const char *space = " \t\n\r\f\v";
    const std::size_t first = v.find_first_not_of(space);
    if (first == std::string_view::npos) return {};
    return v.substr(first, v.find_last_not_of(space) - first + 1);
}

bool token_char(unsigned char c) {
    if (std::isalnum(c) && c < 0x80) return true;
    return std::string_view("!#$%&'*+-.^_`|~").find(static_cast<char>(c)) != std::string_view::npos;
}

}  // namespace

void header_set(HeaderList &headers, std::string_view name, std::string_view value) {
    std::string key = title_case(name);
    std::string v(strip(value));
    for (auto &h : headers) {
        if (same_header(h.first, key)) {
            h.first = std::move(key);
            h.second = std::move(v);
            return;
        }
    }
    headers.emplace_back(std::move(key), std::move(v));
}

void header_update(HeaderList &headers, const HeaderList &more) {
    for (const auto &h : more) header_set(headers, h.first, h.second);
}

const std::string *header_get(const HeaderList &headers, std::string_view name) {
    for (const auto &h : headers) {
        if (same_header(h.first, name)) return &h.second;
    }
    return nullptr;
}

void header_remove(HeaderList &headers, std::string_view name) {
    headers.erase(std::remove_if(headers.begin(), headers.end(), [&](const auto &h) { return same_header(h.first, name); }),
                  headers.end());
}

void clean_headers(HeaderList &headers) {
    if (header_get(headers, "Youtubedl-No-Compression")) {
        header_remove(headers, "Youtubedl-No-Compression");
        header_set(headers, "Accept-Encoding", "identity");
    }
    header_remove(headers, "Ytdl-Socks-Proxy");
    header_remove(headers, "Cookie");
}

std::optional<std::string> header_problem(std::string_view name, std::string_view value, bool cookie_ok) {
    if (name.empty() || name.size() > 256 || !std::all_of(name.begin(), name.end(), [](char c) { return token_char(static_cast<unsigned char>(c)); })) {
        return "is not a header name";
    }
    if (is_forbidden_request_header(name)) return "is a header the transport sets itself";
    if (!cookie_ok && same_header(name, "Cookie")) {
        return "cannot be set: the cookies a site sets are kept and sent by MMRL itself";
    }
    if (value.size() > 8192 || value.find_first_of(std::string_view("\r\n\0", 3)) != std::string_view::npos) {
        return "must be one line of at most 8192 bytes";
    }
    return std::nullopt;
}

}  // namespace mmrl
