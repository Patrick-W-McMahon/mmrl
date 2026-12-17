/* Python's shlex.split and shlex.quote (POSIX mode). */
#include "shlex.hpp"

#include "internal.hpp"

namespace mmrl {

std::vector<std::string> shlex_split(const std::string &s, bool comments) {
    std::vector<std::string> out;
    std::string token;
    bool quoted = false;
    char state = ' ', escaped_state = 'a';
    auto ws = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    std::size_t i = 0;
    auto skip_comment = [&] {
        while (i < s.size() && s[i] != '\n') ++i;
        if (i < s.size()) ++i;
    };
    while (true) {
        if (i >= s.size()) {
            if (state == '\'' || state == '"') throw Error(MMRL_ERR_INVALID_ARGUMENT, "No closing quotation");
            if (state == '\\') throw Error(MMRL_ERR_INVALID_ARGUMENT, "No escaped character");
            if (state == 'a' && (!token.empty() || quoted)) out.push_back(token);
            break;
        }
        char c = s[i];
        if (state == ' ') {
            ++i;
            if (ws(c)) continue;
            if (comments && c == '#') {
                skip_comment();
            } else if (c == '\\') {
                escaped_state = 'a';
                state = '\\';
            } else if (c == '\'' || c == '"') {
                state = c;
            } else {
                token = std::string(1, c);
                state = 'a';
            }
        } else if (state == 'a') {
            ++i;
            if (ws(c)) {
                state = ' ';
                if (!token.empty() || quoted) {
                    out.push_back(token);
                }
                token.clear();
                quoted = false;
            } else if (comments && c == '#') {
                skip_comment();
                state = ' ';
                if (!token.empty() || quoted) out.push_back(token);
                token.clear();
                quoted = false;
            } else if (c == '\'' || c == '"') {
                state = c;
            } else if (c == '\\') {
                escaped_state = 'a';
                state = '\\';
            } else {
                token += c;
            }
        } else if (state == '\'' || state == '"') {
            ++i;
            quoted = true;
            if (c == state) {
                state = 'a';
            } else if (c == '\\' && state == '"') {
                escaped_state = state;
                state = '\\';
            } else {
                token += c;
            }
        } else { /* escape */
            ++i;
            if ((escaped_state == '\'' || escaped_state == '"') && c != '\\' && c != escaped_state) token += '\\';
            token += c;
            state = escaped_state;
        }
    }
    return out;
}

std::string shlex_quote(const std::string &s) {
    if (s.empty()) return "''";
    bool safe = true;
    for (char c : s) {
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                  std::string("@%+=:,./-_").find(c) != std::string::npos;
        if (!ok) safe = false;
    }
    if (safe) return s;
    std::string out = "'";
    for (char c : s) {
        if (c == '\'') out += "'\"'\"'";
        else out += c;
    }
    return out + "'";
}

}  // namespace mmrl
