/*
 * Python-style regular expressions on top of std::regex. See pyregex.hpp.
 */
#include "pyregex.hpp"

#include <cctype>
#include <cstring>

#include "internal.hpp"

namespace mmrl {
namespace {

[[noreturn]] void bad(const std::string &pattern, const std::string &why) {
    throw Error(MMRL_ERR_INVALID_ARGUMENT, why + " in regex " + pattern);
}

bool is_word_start(char c) { return std::isalpha(static_cast<unsigned char>(c)) || c == '_'; }
bool is_word(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; }
bool is_digit(char c) { return c >= '0' && c <= '9'; }
bool is_octal(char c) { return c >= '0' && c <= '7'; }

void append_utf8(std::string &out, unsigned cp) {
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

/* A literal byte for ECMAScript: escaped when it means something there. */
void append_literal(std::string &out, char c) {
    if (std::strchr(".^$|?*+()[]{}\\/", c) && c != '\0') out += '\\';
    out += c;
}

/* A literal code point: itself when it is a letter or digit, \uHHHH when it fits, else its UTF-8. */
void append_code(std::string &out, unsigned cp) {
    static const char hex[] = "0123456789ABCDEF";
    if (cp < 0x80 && is_word(static_cast<char>(cp))) {
        out += static_cast<char>(cp);
    } else if (cp < 0x10000) {
        out += "\\u";
        for (int shift = 12; shift >= 0; shift -= 4) out += hex[(cp >> shift) & 15];
    } else {
        append_utf8(out, cp);
    }
}

/* UTF-8 to wchar_t text. Bytes that are not UTF-8 become U+DC80..U+DCFF, as Python's surrogateescape does. */
PyRegex::Wide widen(const std::string &s) {
    PyRegex::Wide w;
    w.text.reserve(s.size());
    w.offsets.reserve(s.size() + 1);
    std::size_t i = 0;
    while (i < s.size()) {
        unsigned char b = static_cast<unsigned char>(s[i]);
        unsigned cp = 0;
        std::size_t len = 0;
        if (b < 0x80) {
            cp = b, len = 1;
        } else if (b >= 0xC2 && b < 0xE0) {
            cp = b & 0x1F, len = 2;
        } else if (b >= 0xE0 && b < 0xF0) {
            cp = b & 0x0F, len = 3;
        } else if (b >= 0xF0 && b < 0xF5) {
            cp = b & 0x07, len = 4;
        }
        bool ok = len > 0 && i + len <= s.size();
        for (std::size_t k = 1; ok && k < len; ++k) {
            unsigned char c = static_cast<unsigned char>(s[i + k]);
            if ((c & 0xC0) != 0x80) ok = false;
            cp = (cp << 6) | (c & 0x3F);
        }
        if (ok && ((len == 3 && (cp < 0x800 || (cp >= 0xD800 && cp < 0xE000))) || (len == 4 && (cp < 0x10000 || cp > 0x10FFFF)))) {
            ok = false;
        }
        if (!ok) {
            cp = 0xDC00 + b;
            len = 1;
        }
        if (sizeof(wchar_t) == 2 && cp >= 0x10000) {
            w.offsets.push_back(i);
            w.text += static_cast<wchar_t>(0xD800 + ((cp - 0x10000) >> 10));
            w.offsets.push_back(i);
            w.text += static_cast<wchar_t>(0xDC00 + ((cp - 0x10000) & 0x3FF));
        } else {
            w.offsets.push_back(i);
            w.text += static_cast<wchar_t>(cp);
        }
        i += len;
    }
    w.offsets.push_back(s.size());
    return w;
}

/* The UTF-8 for units [from, to) of wide text made by widen. */
std::string narrow(const std::wstring &w, std::size_t from, std::size_t to) {
    std::string out;
    for (std::size_t i = from; i < to; ++i) {
        unsigned cp = static_cast<unsigned>(w[i]);
        if (sizeof(wchar_t) == 2 && cp >= 0xD800 && cp < 0xDC00 && i + 1 < to) {
            unsigned lo = static_cast<unsigned>(w[i + 1]);
            if (lo >= 0xDC00 && lo < 0xE000) {
                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                ++i;
            }
        }
        if (cp >= 0xDC80 && cp < 0xDD00) {
            out += static_cast<char>(cp - 0xDC00); /* A byte that was not UTF-8. */
        } else if (cp >= 0x10000) {
            out += static_cast<char>(0xF0 | (cp >> 18));
            out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else {
            append_utf8(out, cp);
        }
    }
    return out;
}

struct Translator {
    const std::string &p;
    std::size_t i = 0;
    std::string out;
    bool icase = false, multiline = false, dotall = false, verbose = false;
    std::size_t groups = 0;
    std::vector<std::pair<std::string, std::size_t>> names;
    bool at_start = true; /* Only inline flags so far. */

    explicit Translator(const std::string &pattern) : p(pattern) {}

    [[noreturn]] void fail(const std::string &why) { bad(p, why); }

    std::size_t group_of(const std::string &name) {
        for (const auto &n : names) {
            if (n.first == name) return n.second;
        }
        fail("unknown group name '" + name + "'");
    }

    std::string read_name(char end) {
        std::size_t close = p.find(end, i);
        if (close == std::string::npos) fail("missing " + std::string(1, end));
        std::string name = p.substr(i, close - i);
        if (name.empty() || !is_word_start(name[0])) fail("bad character in group name '" + name + "'");
        for (char c : name) {
            if (!is_word(c) && !(static_cast<unsigned char>(c) & 0x80)) fail("bad character in group name '" + name + "'");
        }
        i = close + 1;
        return name;
    }

    void skip_verbose() {
        while (verbose && i < p.size()) {
            char c = p[i];
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v') {
                ++i;
            } else if (c == '#') {
                while (i < p.size() && p[i] != '\n') ++i;
            } else {
                break;
            }
        }
    }

    /* After a quantifier: its lazy "?", and no second quantifier (Python's "multiple repeat"). */
    void after_quantifier() {
        bool lazy = false;
        if (i < p.size() && p[i] == '?') {
            out += '?';
            ++i;
            lazy = true;
        }
        if (i >= p.size()) return;
        if (p[i] == '+') {
            if (lazy) fail("multiple repeat");
            fail("possessive quantifiers are not supported");
        }
        if (p[i] == '*' || p[i] == '?' || (p[i] == '{' && quantifier_shape(i))) fail("multiple repeat");
    }

    bool quantifier_shape(std::size_t at) const {
        std::size_t j = at + 1;
        bool lo = false, comma = false;
        while (j < p.size() && is_digit(p[j])) ++j, lo = true;
        if (j < p.size() && p[j] == ',') {
            comma = true;
            ++j;
            while (j < p.size() && is_digit(p[j])) ++j;
        }
        return j < p.size() && p[j] == '}' && (lo || comma);
    }

    /* Escapes outside a class. */
    void escape() {
        if (i + 1 >= p.size()) fail("bad escape (end of pattern)");
        char c = p[i + 1];
        i += 2;
        switch (c) {
        case 'A':
            if (multiline) fail("\\A with the m flag is not supported");
            out += '^';
            return;
        case 'Z':
            if (multiline) fail("\\Z with the m flag is not supported");
            out += '$';
            return;
        case 'b': case 'B': case 'd': case 'D': case 's': case 'S': case 'w': case 'W':
        case 'n': case 't': case 'r': case 'f': case 'v':
            out += '\\';
            out += c;
            return;
        case 'a':
            out += "\\x07";
            return;
        case 'x': {
            if (i + 2 > p.size() || !std::isxdigit(static_cast<unsigned char>(p[i])) ||
                !std::isxdigit(static_cast<unsigned char>(p[i + 1]))) {
                fail("incomplete escape \\x");
            }
            append_code(out, static_cast<unsigned>(std::stoul(p.substr(i, 2), nullptr, 16)));
            i += 2;
            return;
        }
        case 'u': {
            if (i + 4 > p.size()) fail("incomplete escape \\u");
            for (std::size_t k = 0; k < 4; ++k) {
                if (!std::isxdigit(static_cast<unsigned char>(p[i + k]))) fail("incomplete escape \\u");
            }
            append_code(out, static_cast<unsigned>(std::stoul(p.substr(i, 4), nullptr, 16)));
            i += 4;
            return;
        }
        default:
            break;
        }
        if (c == '0') {
            unsigned v = 0;
            for (int k = 0; k < 2 && i < p.size() && is_octal(p[i]); ++k) v = v * 8 + static_cast<unsigned>(p[i++] - '0');
            append_code(out, v);
            return;
        }
        if (is_digit(c)) {
            std::string digits(1, c);
            if (i < p.size() && is_digit(p[i])) {
                if (is_octal(c) && is_octal(p[i]) && i + 1 < p.size() && is_octal(p[i + 1])) {
                    unsigned v = static_cast<unsigned>((c - '0') * 64 + (p[i] - '0') * 8 + (p[i + 1] - '0'));
                    if (v > 0377) fail("octal escape value outside of range 0-0o377");
                    i += 2;
                    append_code(out, v);
                    return;
                }
                digits += p[i++];
            }
            std::size_t n = std::stoul(digits);
            if (n > groups) fail("invalid group reference " + digits);
            out += '\\';
            out += digits;
            return;
        }
        if (std::isalpha(static_cast<unsigned char>(c))) fail(std::string("bad escape \\") + c);
        append_literal(out, c);
    }

    void char_class() {
        out += '[';
        ++i;
        if (i < p.size() && p[i] == '^') {
            out += '^';
            ++i;
        }
        bool first = true;
        for (;;) {
            if (i >= p.size()) fail("unterminated character set");
            char c = p[i];
            if (c == ']' && !first) {
                out += ']';
                ++i;
                return;
            }
            first = false;
            if (c == '\\') {
                if (i + 1 >= p.size()) fail("bad escape (end of pattern)");
                char e = p[i + 1];
                i += 2;
                if (std::strchr("dDsSwWntrfv", e)) {
                    out += '\\';
                    out += e;
                } else if (e == 'b') {
                    out += "\\x08";
                } else if (e == 'a') {
                    out += "\\x07";
                } else if (e == 'x' || e == 'u') {
                    std::size_t len = e == 'x' ? 2 : 4;
                    if (i + len > p.size()) fail(std::string("incomplete escape \\") + e);
                    for (std::size_t k = 0; k < len; ++k) {
                        if (!std::isxdigit(static_cast<unsigned char>(p[i + k]))) fail(std::string("incomplete escape \\") + e);
                    }
                    unsigned cp = static_cast<unsigned>(std::stoul(p.substr(i, len), nullptr, 16));
                    i += len;
                    append_code(out, cp);
                } else if (is_octal(e)) {
                    unsigned v = static_cast<unsigned>(e - '0');
                    for (int k = 0; k < 2 && i < p.size() && is_octal(p[i]); ++k) v = v * 8 + static_cast<unsigned>(p[i++] - '0');
                    if (v > 0377) fail("octal escape value outside of range 0-0o377");
                    append_code(out, v);
                } else if (std::isalnum(static_cast<unsigned char>(e))) {
                    fail(std::string("bad escape \\") + e);
                } else {
                    out += '\\';
                    out += e;
                }
                continue;
            }
            if (c == '[' || c == ']') {
                out += '\\';
                out += c;
            } else {
                out += c;
            }
            ++i;
        }
    }

    void inline_flags() {
        /* i is just past "(?" and at a flag letter or '-'. */
        std::size_t start = i;
        while (i < p.size() && std::strchr("aiLmsux", p[i]) && p[i] != '\0') ++i;
        if (i < p.size() && (p[i] == ':' || p[i] == '-')) fail("scoped inline flags are not supported");
        if (i >= p.size() || p[i] != ')') fail("missing -, : or )");
        if (!at_start) fail("global flags not at the start of the expression");
        for (std::size_t k = start; k < i; ++k) {
            switch (p[k]) {
            case 'i': icase = true; break;
            case 'm': multiline = true; break;
            case 's': dotall = true; break;
            case 'x': verbose = true; break;
            case 'L': fail("bad inline flags: cannot use 'locale' flag with a str pattern");
            default: break; /* a, u */
            }
        }
        ++i;
    }

    void group() {
        ++i; /* '(' */
        if (i < p.size() && p[i] == '?') {
            ++i;
            if (i >= p.size()) fail("unexpected end of pattern");
            char c = p[i];
            if (c == 'P') {
                ++i;
                if (i < p.size() && p[i] == '<') {
                    ++i;
                    std::string name = read_name('>');
                    for (const auto &n : names) {
                        if (n.first == name) fail("redefinition of group name '" + name + "'");
                    }
                    names.emplace_back(name, ++groups);
                    out += '(';
                    return;
                }
                if (i < p.size() && p[i] == '=') {
                    ++i;
                    std::string name = read_name(')');
                    out += "(?:\\" + std::to_string(group_of(name)) + ")";
                    at_start = false;
                    return;
                }
                fail("unknown extension ?P");
            }
            if (c == ':' || c == '=' || c == '!') {
                out += "(?";
                out += c;
                ++i;
                return;
            }
            if (c == '<') {
                if (i + 1 < p.size() && (p[i + 1] == '=' || p[i + 1] == '!')) fail("lookbehind is not supported");
                fail("unknown extension ?<");
            }
            if (c == '#') {
                std::size_t close = p.find(')', i);
                if (close == std::string::npos) fail("missing ), unterminated comment");
                i = close + 1;
                return;
            }
            if (c == '>') fail("atomic groups are not supported");
            if (c == '(') fail("conditional groups are not supported");
            if (std::strchr("aiLmsux-", c)) {
                inline_flags();
                return;
            }
            fail(std::string("unknown extension ?") + c);
        }
        ++groups;
        out += '(';
    }

    /* "{" starting a Python quantifier: {m}, {m,}, {,n}, {m,n} or {,} */
    bool quantifier() {
        std::size_t j = i + 1;
        std::string lo, hi;
        while (j < p.size() && is_digit(p[j])) lo += p[j++];
        bool comma = false;
        if (j < p.size() && p[j] == ',') {
            comma = true;
            ++j;
            while (j < p.size() && is_digit(p[j])) hi += p[j++];
        } else {
            hi = lo;
        }
        if (j >= p.size() || p[j] != '}') return false;
        if (!comma && lo.empty()) return false; /* "{}" is literal text. */
        i = j + 1;
        if (lo.empty() && hi.empty()) {
            out += '*';
        } else {
            out += '{';
            out += lo.empty() ? "0" : lo;
            if (comma) out += ',';
            if (comma) out += hi;
            out += '}';
            if (!lo.empty() && !hi.empty() && std::stoul(lo) > std::stoul(hi)) fail("min repeat greater than max repeat");
        }
        after_quantifier();
        return true;
    }

    void run() {
        while (i < p.size()) {
            skip_verbose();
            if (i >= p.size()) break;
            char c = p[i];
            if (c == '(' && i + 1 < p.size() && p[i + 1] == '?' && i + 2 < p.size() && std::strchr("aiLmsux", p[i + 2]) &&
                p[i + 2] != '\0') {
                i += 2;
                inline_flags();
                continue;
            }
            at_start = false;
            switch (c) {
            case '\\':
                escape();
                break;
            case '[':
                char_class();
                break;
            case '(':
                group();
                break;
            case ')':
                out += ')';
                ++i;
                break;
            case '.':
                out += dotall ? "[\\s\\S]" : "[^\\n]";
                ++i;
                break;
            case '$':
                out += multiline ? "$" : "(?=\\n?$)";
                ++i;
                break;
            case '*': case '+': case '?':
                out += c;
                ++i;
                after_quantifier();
                break;
            case '{':
                if (!quantifier()) {
                    out += "\\{";
                    ++i;
                }
                break;
            case '}':
                out += "\\}";
                ++i;
                break;
            case '/':
                out += "\\/";
                ++i;
                break;
            default:
                out += c;
                ++i;
                break;
            }
        }
    }
};

}  // namespace

PyRegex::PyRegex(const std::string &pattern) : pattern_(pattern) {
    Translator t(pattern);
    t.run();
    translated_ = t.out;
    names_ = t.names;
    group_count_ = t.groups;
    auto flags = std::wregex::ECMAScript;
    if (t.icase) flags |= std::wregex::icase;
    if (t.multiline) flags |= std::wregex::multiline;
    multiline_ = t.multiline;
    try {
        re_ = std::make_shared<std::wregex>(widen(translated_).text, flags);
        shifted_ = std::make_shared<std::wregex>(widen("[\\s\\S](?:" + translated_ + ")").text, flags);
    } catch (const std::regex_error &e) {
        bad(pattern, std::string("bad pattern (") + e.what() + ")");
    }
}

std::vector<std::pair<std::string, std::optional<std::string>>> PyRegex::Match::named() const {
    std::vector<std::pair<std::string, std::optional<std::string>>> out;
    if (!re) return out;
    for (const auto &n : re->names()) out.emplace_back(n.first, n.second < groups.size() ? groups[n.second] : std::nullopt);
    return out;
}

bool PyRegex::search_at(const Wide &text, std::size_t pos, bool continuous, bool not_null, Match &out) const {
    /*
     * Searching from inside the text, ^, $ and \b have to see the character
     * before. match_prev_avail says it is there, but libc++ still lets ^ match
     * where the search starts and never tries an empty match at the very end.
     * So search from one character earlier with a pattern that takes that
     * character first: every library then sees the text as Python does.
     */
    std::wsmatch m;
    std::size_t base = pos, skip = 0;
    bool found = false;
    if (pos > 0) {
        auto flags = std::regex_constants::match_default;
        if (continuous) flags |= std::regex_constants::match_continuous;
        found = std::regex_search(text.text.cbegin() + static_cast<std::ptrdiff_t>(pos - 1), text.text.cend(), m, *shifted_, flags);
        if (found) {
            base = pos - 1;
            skip = 1;
            /* An empty match where it may not be empty: let the engine look for a longer one. */
            if (not_null && m.length(0) == 1) found = false;
        }
    }
    if (!found) {
        if (pos > 0 && skip == 0) return false; /* The shifted search already looked everywhere. */
        base = pos;
        skip = 0;
        auto flags = std::regex_constants::match_default;
        if (pos > 0) {
            flags |= std::regex_constants::match_prev_avail;
            if (!(multiline_ && text.text[pos - 1] == L'\n')) flags |= std::regex_constants::match_not_bol;
        }
        if (continuous) flags |= std::regex_constants::match_continuous;
        if (not_null) flags |= std::regex_constants::match_not_null;
        if (!std::regex_search(text.text.cbegin() + static_cast<std::ptrdiff_t>(pos), text.text.cend(), m, *re_, flags)) return false;
    }
    out.re = this;
    const std::size_t start = base + static_cast<std::size_t>(m.position(0)) + skip;
    const std::size_t end = base + static_cast<std::size_t>(m.position(0)) + static_cast<std::size_t>(m.length(0));
    out.start = start; /* In units until the caller turns them into bytes. */
    out.end = end;
    out.groups.assign(group_count_ + 1, std::nullopt);
    for (std::size_t g = 0; g <= group_count_ && g < m.size(); ++g) {
        if (!m[g].matched) continue;
        /* Group 0 of a shifted search holds the character before; leave it out. */
        const std::size_t from = g == 0 ? start : static_cast<std::size_t>(m[g].first - text.text.cbegin());
        const std::size_t to = static_cast<std::size_t>(m[g].second - text.text.cbegin());
        out.groups[g] = narrow(text.text, from, to);
    }
    return true;
}

std::optional<PyRegex::Match> PyRegex::search(const std::string &text) const {
    Wide w = widen(text);
    Match m;
    if (!search_at(w, 0, false, false, m)) return std::nullopt;
    m.start = w.offsets[m.start];
    m.end = w.offsets[m.end];
    return m;
}

namespace {

/* Python's re template: literals and group numbers. */
struct Template {
    std::vector<std::pair<std::string, long>> parts; /* (literal, -1) or ("", group) */
};

Template parse_template(const std::string &repl, const PyRegex &re, std::size_t group_count) {
    Template t;
    std::string lit;
    auto add_group = [&](std::size_t g) {
        if (g > group_count) bad(re.pattern(), "invalid group reference " + std::to_string(g));
        t.parts.emplace_back(lit, -1);
        lit.clear();
        t.parts.emplace_back(std::string(), static_cast<long>(g));
    };
    std::size_t i = 0;
    while (i < repl.size()) {
        char c = repl[i];
        if (c != '\\') {
            lit += c;
            ++i;
            continue;
        }
        if (i + 1 >= repl.size()) bad(re.pattern(), "bad escape (end of pattern) in the replacement");
        char e = repl[i + 1];
        i += 2;
        if (e == 'g') {
            if (i >= repl.size() || repl[i] != '<') bad(re.pattern(), "missing < in the replacement");
            std::size_t close = repl.find('>', i + 1);
            if (close == std::string::npos) bad(re.pattern(), "missing >, unterminated name in the replacement");
            std::string name = repl.substr(i + 1, close - i - 1);
            i = close + 1;
            if (name.empty()) bad(re.pattern(), "missing group name in the replacement");
            bool decimal = true;
            for (char d : name) decimal = decimal && is_digit(d);
            if (decimal) {
                add_group(std::stoul(name));
            } else {
                bool found = false;
                for (const auto &n : re.names()) {
                    if (n.first == name) {
                        add_group(n.second);
                        found = true;
                        break;
                    }
                }
                if (!found) bad(re.pattern(), "unknown group name '" + name + "' in the replacement");
            }
        } else if (e == '0') {
            unsigned v = 0;
            for (int k = 0; k < 2 && i < repl.size() && is_octal(repl[i]); ++k) v = v * 8 + static_cast<unsigned>(repl[i++] - '0');
            append_utf8(lit, v & 0xFF);
        } else if (is_digit(e)) {
            std::string digits(1, e);
            bool octal = false;
            if (i < repl.size() && is_digit(repl[i])) {
                digits += repl[i++];
                if (is_octal(e) && is_octal(digits[1]) && i < repl.size() && is_octal(repl[i])) {
                    digits += repl[i++];
                    unsigned v = static_cast<unsigned>(std::stoul(digits, nullptr, 8));
                    if (v > 0377) bad(re.pattern(), "octal escape value outside of range 0-0o377 in the replacement");
                    append_utf8(lit, v);
                    octal = true;
                }
            }
            if (!octal) add_group(std::stoul(digits));
        } else {
            switch (e) {
            case 'a': lit += '\a'; break;
            case 'b': lit += '\b'; break;
            case 'f': lit += '\f'; break;
            case 'n': lit += '\n'; break;
            case 'r': lit += '\r'; break;
            case 't': lit += '\t'; break;
            case 'v': lit += '\v'; break;
            case '\\': lit += '\\'; break;
            default:
                if (std::isalpha(static_cast<unsigned char>(e))) {
                    bad(re.pattern(), std::string("bad escape \\") + e + " in the replacement");
                }
                lit += '\\';
                lit += e;
                break;
            }
        }
    }
    t.parts.emplace_back(lit, -1);
    return t;
}

}  // namespace

std::pair<std::string, std::size_t> PyRegex::subn(const std::string &repl, const std::string &text) const {
    Template t = parse_template(repl, *this, group_count_);
    Wide w = widen(text);
    const std::size_t n = w.text.size();
    std::string out;
    std::size_t copied = 0, pos = 0, count = 0;
    bool must_advance = false;
    while (pos <= n) {
        Match m;
        bool found;
        if (must_advance) {
            /* After an empty match, the next one may not be empty at the same place. */
            found = search_at(w, pos, true, true, m);
            if (!found) {
                if (pos >= n) break;
                std::size_t next = pos + 1;
                if (sizeof(wchar_t) == 2 && next < n && w.text[next] >= 0xDC00 && w.text[next] < 0xE000 &&
                    w.text[pos] >= 0xD800 && w.text[pos] < 0xDC00) {
                    ++next;
                }
                found = search_at(w, next, false, false, m);
            }
        } else {
            found = search_at(w, pos, false, false, m);
        }
        if (!found) break;
        out.append(text, w.offsets[copied], w.offsets[m.start] - w.offsets[copied]);
        for (const auto &part : t.parts) {
            if (part.second < 0) {
                out += part.first;
            } else if (m.groups[static_cast<std::size_t>(part.second)]) {
                out += *m.groups[static_cast<std::size_t>(part.second)];
            }
        }
        copied = m.end;
        ++count;
        must_advance = m.start == m.end;
        pos = m.end;
    }
    out.append(text, w.offsets[copied], std::string::npos);
    return {out, count};
}

}  // namespace mmrl
