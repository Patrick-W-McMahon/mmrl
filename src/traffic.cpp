/*
 * --print-traffic: requests and responses written as Python's http.client
 * writes them at debuglevel 1 ("send: b'...'", "reply: '...'",
 * "header: Name: value"), which is what yt-dlp prints.
 */
#include "internal.hpp"

#include <cstdio>
#include <string>
#include <string_view>

namespace mmrl {

namespace {

/* Python's repr() of a str or bytes, for the text http.client prints. */
std::string python_repr(std::string_view text, bool bytes) {
    const bool single = text.find('\'') != std::string_view::npos;
    const bool dbl = text.find('"') != std::string_view::npos;
    const char quote = single && !dbl ? '"' : '\'';
    std::string out = bytes ? "b" : "";
    out += quote;
    for (unsigned char c : text) {
        if (c == static_cast<unsigned char>(quote) || c == '\\') {
            out += '\\';
            out += static_cast<char>(c);
        } else if (c == '\t') {
            out += "\\t";
        } else if (c == '\n') {
            out += "\\n";
        } else if (c == '\r') {
            out += "\\r";
        } else if (c < 0x20 || c == 0x7f || (c >= 0x80 && (bytes || c <= 0xa0 || c == 0xad))) {
            char buf[8];
            std::snprintf(buf, sizeof buf, "\\x%02x", c);
            out += buf;
        } else if (c >= 0x80) {
            /* A str from http.client holds the status line decoded as Latin-1. */
            out += static_cast<char>(0xc0 | (c >> 6));
            out += static_cast<char>(0x80 | (c & 0x3f));
        } else {
            out += static_cast<char>(c);
        }
    }
    out += quote;
    return out;
}

/* Latin-1, as http.client decodes header lines, written out as UTF-8. */
std::string latin1_to_utf8(std::string_view text) {
    std::string out;
    for (unsigned char c : text) {
        if (c < 0x80) {
            out += static_cast<char>(c);
        } else {
            out += static_cast<char>(0xc0 | (c >> 6));
            out += static_cast<char>(0x80 | (c & 0x3f));
        }
    }
    return out;
}

void emit(const TransportConfig &config, const std::string &line) {
    config.traffic(config.traffic_user_data, line.c_str());
}

}  // namespace

void trace_sent(const TransportConfig &config, std::string_view data) {
    if (!config.traffic || data.empty()) return;
    emit(config, "send: " + python_repr(data, true));
}

void trace_reply(const TransportConfig &config, std::string_view block) {
    if (!config.traffic || block.empty()) return;
    std::size_t end = block.find("\r\n");
    std::string_view status = block.substr(0, end == std::string_view::npos ? block.size() : end + 2);
    emit(config, "reply: " + python_repr(status, false));
    std::size_t pos = end == std::string_view::npos ? block.size() : end + 2;
    while (pos < block.size()) {
        std::size_t next = block.find("\r\n", pos);
        std::string_view line = block.substr(pos, next == std::string_view::npos ? std::string_view::npos : next - pos);
        pos = next == std::string_view::npos ? block.size() : next + 2;
        if (line.empty()) break;
        std::size_t colon = line.find(':');
        if (colon == std::string_view::npos) continue;
        std::string_view value = line.substr(colon + 1); /* As email's compat32 policy: leading blanks go. */
        while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) value.remove_prefix(1);
        emit(config, "header: " + latin1_to_utf8(line.substr(0, colon)) + ": " + latin1_to_utf8(value));
    }
}

}  // namespace mmrl
