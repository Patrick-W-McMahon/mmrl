/*
 * Output templates, ported from yt-dlp's YoutubeDL.prepare_outtmpl and
 * utils.sanitize_filename / sanitize_path. Behaviour is checked against
 * yt-dlp itself by tests/outtmpl_test.cpp.
 */
#include "outtmpl.hpp"

#include "internal.hpp"

#include <algorithm>
#include <cctype>
#include <clocale>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <limits>
#include <optional>
#include <vector>

namespace mmrl {
namespace {

/* ---- UTF-8 ---- */

std::u32string decode(std::string_view s) {
    std::u32string out;
    out.reserve(s.size());
    std::size_t i = 0;
    while (i < s.size()) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        char32_t cp = 0xfffd;
        std::size_t len = 1;
        if (c < 0x80) {
            cp = c;
        } else if (c >= 0xc2 && c < 0xe0 && i + 1 < s.size()) {
            cp = (c & 0x1fu) << 6 | (static_cast<unsigned char>(s[i + 1]) & 0x3fu);
            len = 2;
        } else if (c >= 0xe0 && c < 0xf0 && i + 2 < s.size()) {
            cp = (c & 0x0fu) << 12 | (static_cast<unsigned char>(s[i + 1]) & 0x3fu) << 6 |
                 (static_cast<unsigned char>(s[i + 2]) & 0x3fu);
            len = 3;
        } else if (c >= 0xf0 && c < 0xf5 && i + 3 < s.size()) {
            cp = (c & 0x07u) << 18 | (static_cast<unsigned char>(s[i + 1]) & 0x3fu) << 12 |
                 (static_cast<unsigned char>(s[i + 2]) & 0x3fu) << 6 | (static_cast<unsigned char>(s[i + 3]) & 0x3fu);
            len = 4;
        }
        out.push_back(cp);
        i += len;
    }
    return out;
}

void append_utf8(std::string &out, char32_t cp) {
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xc0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3f));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xe0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3f));
        out += static_cast<char>(0x80 | (cp & 0x3f));
    } else {
        out += static_cast<char>(0xf0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3f));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3f));
        out += static_cast<char>(0x80 | (cp & 0x3f));
    }
}

std::string encode(const std::u32string &s) {
    std::string out;
    out.reserve(s.size());
    for (char32_t cp : s) append_utf8(out, cp);
    return out;
}

/* ---- Unicode classes, close enough to Python's for file names ---- */

bool in_ranges(char32_t cp, const char32_t (*ranges)[2], std::size_t n) {
    for (std::size_t i = 0; i < n; ++i) {
        if (cp >= ranges[i][0] && cp <= ranges[i][1]) return true;
    }
    return false;
}

/* Control, format, surrogate and private-use characters (Unicode category C). */
bool is_other(char32_t cp) {
    static const char32_t ranges[][2] = {
        {0x0000, 0x001f}, {0x007f, 0x009f}, {0x00ad, 0x00ad}, {0x0600, 0x0605}, {0x061c, 0x061c},
        {0x06dd, 0x06dd}, {0x070f, 0x070f}, {0x08e2, 0x08e2}, {0x180e, 0x180e}, {0x200b, 0x200f},
        {0x202a, 0x202e}, {0x2060, 0x2064}, {0x2066, 0x206f}, {0xd800, 0xf8ff}, {0xfeff, 0xfeff},
        {0xfff9, 0xfffb}, {0xfffe, 0xffff}, {0x110bd, 0x110bd}, {0x1d173, 0x1d17a}, {0xe0001, 0xe0001},
        {0xe0020, 0xe007f}, {0xf0000, 0x10ffff},
    };
    return in_ranges(cp, ranges, sizeof ranges / sizeof ranges[0]);
}

/* Combining marks (Unicode category M), the common blocks. */
bool is_mark(char32_t cp) {
    static const char32_t ranges[][2] = {
        {0x0300, 0x036f}, {0x0483, 0x0489}, {0x0591, 0x05bd}, {0x05bf, 0x05bf}, {0x05c1, 0x05c2},
        {0x05c4, 0x05c5}, {0x05c7, 0x05c7}, {0x0610, 0x061a}, {0x064b, 0x065f}, {0x0670, 0x0670},
        {0x06d6, 0x06dc}, {0x06df, 0x06e4}, {0x06e7, 0x06e8}, {0x06ea, 0x06ed}, {0x0e31, 0x0e31},
        {0x0e34, 0x0e3a}, {0x0e47, 0x0e4e}, {0x1ab0, 0x1aff}, {0x1dc0, 0x1dff}, {0x20d0, 0x20ff},
        {0x302a, 0x302f}, {0x3099, 0x309a}, {0xfe00, 0xfe0f}, {0xfe20, 0xfe2f}, {0xe0100, 0xe01ef},
    };
    return in_ranges(cp, ranges, sizeof ranges / sizeof ranges[0]);
}

/* Python's str.isspace. */
bool is_space(char32_t cp) {
    return (cp >= 0x09 && cp <= 0x0d) || (cp >= 0x1c && cp <= 0x20) || cp == 0x85 || cp == 0xa0 || cp == 0x1680 ||
           (cp >= 0x2000 && cp <= 0x200a) || cp == 0x2028 || cp == 0x2029 || cp == 0x202f || cp == 0x205f || cp == 0x3000;
}

/* Python's str.isprintable. */
bool is_printable(char32_t cp) {
    if (cp == ' ') return true;
    if (is_other(cp) || is_space(cp)) return false;
    return true;
}

/* Python's \w for one character: letters, digits and "_" (non-ASCII counts as a letter). */
bool is_word(unsigned char c) { return std::isalnum(c) || c == '_' || c >= 0x80; }

/* A few NFKC mappings that matter for --restrict-filenames: full-width forms and ligatures. */
std::u32string nfkc_subset(const std::u32string &s) {
    std::u32string out;
    out.reserve(s.size());
    for (char32_t cp : s) {
        if (cp >= 0xff01 && cp <= 0xff5e) {
            out.push_back(cp - 0xfee0);
        } else if (cp == 0x3000) {
            out.push_back(' ');
        } else if (cp == 0xfb00) {
            out += U"ff";
        } else if (cp == 0xfb01) {
            out += U"fi";
        } else if (cp == 0xfb02) {
            out += U"fl";
        } else if (cp == 0xfb03) {
            out += U"ffi";
        } else if (cp == 0xfb04) {
            out += U"ffl";
        } else if (cp == 0x00b2 || cp == 0x00b3) {
            out.push_back(cp - 0xb2 + '2');
        } else if (cp == 0x00b9) {
            out.push_back('1');
        } else {
            out.push_back(cp);
        }
    }
    return out;
}

const char32_t *accent_replacement(char32_t cp) {
    static const char32_t from[] =
        U"ÂÃÄÀÁÅÆÇÈÉÊËÌÍÎÏÐÑÒÓÔÕÖŐØŒÙÚÛÜŰÝÞßàáâãäåæçèéêëìíîïðñòóôõöőøœùúûüűýþÿ";
    static const char32_t *const to[] = {
        U"A", U"A", U"A", U"A", U"A", U"A", U"AE", U"C", U"E", U"E", U"E", U"E", U"I", U"I", U"I", U"I", U"D", U"N",
        U"O", U"O", U"O", U"O", U"O", U"O", U"O", U"OE", U"U", U"U", U"U", U"U", U"U", U"Y", U"TH", U"ss",
        U"a", U"a", U"a", U"a", U"a", U"a", U"ae", U"c", U"e", U"e", U"e", U"e", U"i", U"i", U"i", U"i", U"o", U"n",
        U"o", U"o", U"o", U"o", U"o", U"o", U"o", U"oe", U"u", U"u", U"u", U"u", U"u", U"y", U"th", U"y",
    };
    static_assert(sizeof from / sizeof from[0] - 1 == sizeof to / sizeof to[0], "accent table");
    for (std::size_t i = 0; i + 1 < sizeof from / sizeof from[0]; ++i) {
        if (from[i] == cp) return to[i];
    }
    return nullptr;
}

}  // namespace

/* ---- File names ---- */

std::string sanitize_filename(std::string_view input, bool restricted) {
    if (input.empty()) return std::string();
    std::u32string s = decode(input);
    if (restricted) s = nfkc_subset(s);

    /* Timestamps such as 12:34:56 become 12_34_56. */
    for (std::size_t i = 0; i < s.size();) {
        if (!(s[i] >= '0' && s[i] <= '9')) {
            ++i;
            continue;
        }
        std::size_t j = i;
        while (j < s.size() && s[j] >= '0' && s[j] <= '9') ++j;
        std::size_t end = j;
        while (end + 1 < s.size() && s[end] == ':' && s[end + 1] >= '0' && s[end + 1] <= '9') {
            std::size_t k = end + 1;
            while (k < s.size() && s[k] >= '0' && s[k] <= '9') ++k;
            s[end] = '_';
            end = k;
        }
        i = end;
    }

    std::u32string r;
    r.reserve(s.size());
    for (char32_t c : s) {
        if (restricted) {
            if (const char32_t *rep = accent_replacement(c)) {
                r += rep;
                continue;
            }
        } else if (c == '\n') {
            r.push_back(0);
            r.push_back(' ');
            continue;
        }
        if (!restricted && std::char_traits<char32_t>::find(U"\"*:<>?|/\\", 9, c)) {
            if (c == '/') r.push_back(0x29f8);
            else if (c == '\\') r.push_back(0x29f9);
            else r.push_back(c + 0xfee0);
            continue;
        }
        if (c == '?' || c < 32 || c == 127) continue;
        if (c == '"') {
            if (!restricted) r.push_back('\'');
            continue;
        }
        if (c == ':') {
            r.push_back(0);
            r.push_back(restricted ? '_' : ' ');
            r.push_back(0);
            r.push_back('-');
            continue;
        }
        if (c == '\\' || c == '/' || c == '|' || c == '*' || c == '<' || c == '>') {
            r.push_back(0);
            r.push_back('_');
            continue;
        }
        if (restricted && (std::char_traits<char32_t>::find(U"!&'()[]{}$;`^,#", 15, c) || is_space(c) || c > 127)) {
            if (!is_other(c) && !is_mark(c)) {
                r.push_back(0);
                r.push_back('_');
            }
            continue;
        }
        r.push_back(c);
    }

    /* Repeated substitutes collapse to one. */
    std::u32string collapsed;
    collapsed.reserve(r.size());
    for (std::size_t i = 0; i < r.size();) {
        if (r[i] == 0 && i + 1 < r.size()) {
            char32_t x = r[i + 1];
            collapsed.push_back(0);
            collapsed.push_back(x);
            std::size_t j = i + 2;
            while (j + 1 < r.size() && r[j] == 0 && r[j + 1] == x) j += 2;
            i = j;
        } else {
            collapsed.push_back(r[i]);
            ++i;
        }
    }
    r.swap(collapsed);

    /* Substitutes, spaces, "_" and "-" around a substitute at either end go. */
    auto strip_char = [](char32_t c) { return c == ' ' || c == '_' || c == '-'; };
    std::size_t begin = 0, end = r.size();
    if (end >= 2 && r[0] == 0) {
        std::size_t i = 2;
        for (;;) {
            if (i + 1 < end && r[i] == 0) i += 2;
            else if (i < end && strip_char(r[i])) ++i;
            else break;
        }
        begin = i;
    }
    if (end >= begin + 2 && r[end - 2] == 0) {
        std::size_t i = end - 2;
        for (;;) {
            if (i >= begin + 2 && r[i - 2] == 0) i -= 2;
            else if (i > begin && strip_char(r[i - 1]) && !(i >= begin + 2 && r[i - 2] == 0)) --i;
            else break;
        }
        end = i;
    }
    std::u32string result;
    for (std::size_t i = begin; i < end; ++i) {
        if (r[i] != 0) result.push_back(r[i]);
    }
    if (result.empty()) return "_";
    return encode(result);
}

std::string sanitize_path(std::string_view s, bool windows) {
#ifndef _WIN32
    if (!windows) return std::string(s);
    std::string root = !s.empty() && s[0] == '/' ? "/" : "";
    std::vector<std::string> parts;
    std::size_t start = 0;
    for (std::size_t i = 0; i <= s.size(); ++i) {
        if (i == s.size() || s[i] == '/') {
            parts.emplace_back(s.substr(start, i - start));
            start = i + 1;
        }
    }
    const char sep = '/';
#else
    (void)windows;
    std::string normed(s);
    std::replace(normed.begin(), normed.end(), '/', '\\');
    std::string root;
    std::string rest;
    if (normed.compare(0, 2, "\\\\") == 0) {
        /* UNC path or device path: keep \\server\share\ as the root. */
        std::size_t pos = 0;
        int seps = 0;
        while (pos < normed.size() && seps < 4) {
            if (normed[pos] == '\\') ++seps;
            if (seps < 4) ++pos;
        }
        root = normed.substr(0, pos) + "\\";
        rest = pos < normed.size() ? normed.substr(pos + 1) : std::string();
    } else if (normed.size() >= 2 && normed[1] == ':') {
        std::size_t offset = normed.size() >= 3 && normed[2] == '\\' ? 3 : 2;
        root = normed.substr(0, offset);
        rest = normed.substr(offset);
    } else {
        root = !normed.empty() && normed[0] == '\\' ? "\\" : "";
        rest = normed;
    }
    std::vector<std::string> parts;
    std::size_t start = 0;
    for (std::size_t i = 0; i <= rest.size(); ++i) {
        if (i == rest.size() || rest[i] == '\\') {
            parts.push_back(rest.substr(start, i - start));
            start = i + 1;
        }
    }
    const char sep = '\\';
#endif
    std::vector<std::string> out;
    for (const std::string &part : parts) {
        if (part.empty() || part == ".") continue;
        if (part == "..") {
            if (!out.empty() && out.back() != "..") out.pop_back();
            else out.push_back("..");
            continue;
        }
        std::string p = part;
        for (char &c : p) {
            if (std::strchr("/<>:\"|\\?*", c) && c != '\0') c = '#';
        }
        if (!p.empty()) {
            unsigned char last = static_cast<unsigned char>(p.back());
            if (last == '.' || last == ' ' || (last >= 0x09 && last <= 0x0d) || (last >= 0x1c && last <= 0x1f)) p.back() = '#';
        }
        /* Device names: Windows opens the device for CON, NUL, COM1 and the like, whatever the extension. */
        std::string stem = p.substr(0, p.find('.'));
        while (!stem.empty() && stem.back() == ' ') stem.pop_back();
        std::string upper;
        for (char c : stem) upper += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        static const char *const devices[] = {"CON", "PRN", "AUX", "NUL", "CONIN$", "CONOUT$"};
        bool device = std::any_of(std::begin(devices), std::end(devices), [&](const char *d) { return upper == d; });
        if (!device && upper.size() == 4 && (upper.compare(0, 3, "COM") == 0 || upper.compare(0, 3, "LPT") == 0) &&
            upper[3] >= '0' && upper[3] <= '9') {
            device = true;
        }
        if (device) p.insert(stem.size(), "_");
        out.push_back(std::move(p));
    }
    std::string path = root;
    for (std::size_t i = 0; i < out.size(); ++i) {
        if (i) path += sep;
        path += out[i];
    }
    return path.empty() ? "." : path;
}

/* ---- Python's str, repr, ascii and json.dumps ---- */

namespace {

void repr_string(const std::string &s, bool ascii_only, std::string &out) {
    std::u32string cps = decode(s);
    bool has_single = cps.find(U'\'') != std::u32string::npos;
    bool has_double = cps.find(U'"') != std::u32string::npos;
    char32_t quote = has_single && !has_double ? '"' : '\'';
    out += static_cast<char>(quote);
    char buf[16];
    for (char32_t c : cps) {
        if (c == quote || c == '\\') {
            out += '\\';
            out += static_cast<char>(c);
        } else if (c == '\t') {
            out += "\\t";
        } else if (c == '\n') {
            out += "\\n";
        } else if (c == '\r') {
            out += "\\r";
        } else if (c < 0x20 || c == 0x7f) {
            std::snprintf(buf, sizeof buf, "\\x%02x", static_cast<unsigned>(c));
            out += buf;
        } else if (c >= 0x80 && (ascii_only || !is_printable(c))) {
            if (c <= 0xff) std::snprintf(buf, sizeof buf, "\\x%02x", static_cast<unsigned>(c));
            else if (c <= 0xffff) std::snprintf(buf, sizeof buf, "\\u%04x", static_cast<unsigned>(c));
            else std::snprintf(buf, sizeof buf, "\\U%08x", static_cast<unsigned>(c));
            out += buf;
        } else {
            append_utf8(out, c);
        }
    }
    out += static_cast<char>(quote);
}

void repr_value(const Value &v, bool ascii_only, bool top_str, std::string &out) {
    switch (v.type()) {
        case Value::Type::Null: out += "None"; break;
        case Value::Type::Bool: out += v.as_bool() ? "True" : "False"; break;
        case Value::Type::Int: out += std::to_string(v.as_int()); break;
        case Value::Type::Double: out += python_float(v.as_double()); break;
        case Value::Type::String:
            if (top_str) out += v.as_string();
            else repr_string(v.as_string(), ascii_only, out);
            break;
        case Value::Type::Array: {
            out += '[';
            bool first = true;
            for (const Value &item : v.items()) {
                if (!first) out += ", ";
                first = false;
                repr_value(item, ascii_only, false, out);
            }
            out += ']';
            break;
        }
        case Value::Type::Object: {
            out += '{';
            bool first = true;
            for (const auto &member : v.members()) {
                if (!first) out += ", ";
                first = false;
                repr_string(member.first, ascii_only, out);
                out += ": ";
                repr_value(member.second, ascii_only, false, out);
            }
            out += '}';
            break;
        }
    }
}

std::string python_ascii(const Value &v) {
    std::string out;
    repr_value(v, true, false, out);
    return out;
}

void json_string(const std::string &s, bool ensure_ascii, std::string &out) {
    char buf[16];
    out += '"';
    for (char32_t c : decode(s)) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            default:
                if (c < 0x20 || (ensure_ascii && c >= 0x7f)) {
                    if (c >= 0x10000) {
                        char32_t v = c - 0x10000;
                        std::snprintf(buf, sizeof buf, "\\u%04x\\u%04x", static_cast<unsigned>(0xd800 + (v >> 10)),
                                      static_cast<unsigned>(0xdc00 + (v & 0x3ff)));
                    } else {
                        std::snprintf(buf, sizeof buf, "\\u%04x", static_cast<unsigned>(c));
                    }
                    out += buf;
                } else {
                    append_utf8(out, c);
                }
        }
    }
    out += '"';
}

void json_value(const Value &v, bool ensure_ascii, int indent, int depth, std::string &out) {
    auto newline = [&](int d) {
        out += '\n';
        out.append(static_cast<std::size_t>(indent * d), ' ');
    };
    switch (v.type()) {
        case Value::Type::Null: out += "null"; break;
        case Value::Type::Bool: out += v.as_bool() ? "true" : "false"; break;
        case Value::Type::Int: out += std::to_string(v.as_int()); break;
        case Value::Type::Double: {
            double d = v.as_double();
            out += std::isnan(d) ? "NaN" : std::isinf(d) ? (d < 0 ? "-Infinity" : "Infinity") : python_float(d);
            break;
        }
        case Value::Type::String: json_string(v.as_string(), ensure_ascii, out); break;
        case Value::Type::Array: {
            if (v.items().empty()) {
                out += "[]";
                break;
            }
            out += '[';
            bool first = true;
            for (const Value &item : v.items()) {
                if (!first) out += indent ? "," : ", ";
                first = false;
                if (indent) newline(depth + 1);
                json_value(item, ensure_ascii, indent, depth + 1, out);
            }
            if (indent) newline(depth);
            out += ']';
            break;
        }
        case Value::Type::Object: {
            if (v.members().empty()) {
                out += "{}";
                break;
            }
            out += '{';
            bool first = true;
            for (const auto &member : v.members()) {
                if (!first) out += indent ? "," : ", ";
                first = false;
                if (indent) newline(depth + 1);
                json_string(member.first, ensure_ascii, out);
                out += ": ";
                json_value(member.second, ensure_ascii, indent, depth + 1, out);
            }
            if (indent) newline(depth);
            out += '}';
            break;
        }
    }
}

}  // namespace

std::string python_json(const Value &v, bool ensure_ascii, int indent) {
    std::string out;
    json_value(v, ensure_ascii, indent, 0, out);
    return out;
}

std::string python_str(const Value &v) {
    std::string out;
    repr_value(v, false, true, out);
    return out;
}

std::string python_repr(const Value &v) {
    std::string out;
    repr_value(v, false, false, out);
    return out;
}

/* ---- Templates ---- */

namespace {

[[noreturn]] void bad_template(const std::string &why) {
    throw Error(MMRL_ERR_INVALID_ARGUMENT, "invalid output template: " + why);
}

bool truthy(const Value &v) {
    switch (v.type()) {
        case Value::Type::Null: return false;
        case Value::Type::Bool: return v.as_bool();
        case Value::Type::Int: return v.as_int() != 0;
        case Value::Type::Double: return v.as_double() != 0;
        case Value::Type::String: return !v.as_string().empty();
        case Value::Type::Array: return !v.items().empty();
        case Value::Type::Object: return !v.members().empty();
    }
    return false;
}

}  // namespace

/* Python's float() on a string: spaces around, "_" between digits, inf and nan. */
std::optional<double> parse_python_float(const std::string &s) {
    std::size_t a = 0, b = s.size();
    while (a < b && is_space(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && is_space(static_cast<unsigned char>(s[b - 1]))) --b;
    if (a == b) return std::nullopt;
    std::string t;
    for (std::size_t i = a; i < b; ++i) {
        char c = s[i];
        if (c == '_') {
            bool ok = i > a && i + 1 < b && std::isdigit(static_cast<unsigned char>(s[i - 1])) &&
                      std::isdigit(static_cast<unsigned char>(s[i + 1]));
            if (!ok) return std::nullopt;
            continue;
        }
        t += c;
    }
    std::string lower;
    for (char c : t) lower += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    std::string body = lower;
    bool negative = false;
    if (!body.empty() && (body[0] == '+' || body[0] == '-')) {
        negative = body[0] == '-';
        body = body.substr(1);
    }
    if (body == "inf" || body == "infinity") return negative ? -INFINITY : INFINITY;
    if (body == "nan") return NAN;
    /* Digits, an optional point and an optional exponent: nothing strtod would also take, like hex. */
    std::size_t i = 0;
    bool digits = false;
    while (i < body.size() && std::isdigit(static_cast<unsigned char>(body[i]))) ++i, digits = true;
    if (i < body.size() && body[i] == '.') {
        ++i;
        while (i < body.size() && std::isdigit(static_cast<unsigned char>(body[i]))) ++i, digits = true;
    }
    if (!digits) return std::nullopt;
    if (i < body.size() && body[i] == 'e') {
        ++i;
        if (i < body.size() && (body[i] == '+' || body[i] == '-')) ++i;
        bool exp_digits = false;
        while (i < body.size() && std::isdigit(static_cast<unsigned char>(body[i]))) ++i, exp_digits = true;
        if (!exp_digits) return std::nullopt;
    }
    if (i != body.size()) return std::nullopt;
    /* strtod honours the C locale's decimal point; parse by hand around it. */
    std::string c_text = t;
    char point = *std::localeconv()->decimal_point;
    if (point != '.') std::replace(c_text.begin(), c_text.end(), '.', point);
    return std::strtod(c_text.c_str(), nullptr);
}

namespace {

/* yt-dlp's float_or_none. */
std::optional<double> float_or_none(const Value &v) {
    switch (v.type()) {
        case Value::Type::Bool: return v.as_bool() ? 1.0 : 0.0;
        case Value::Type::Int:
        case Value::Type::Double: return v.as_double();
        case Value::Type::String: return parse_python_float(v.as_string());
        default: return std::nullopt;
    }
}

}  // namespace

/* Python's int() on a string, for int_or_none on a path component. */
std::optional<long long> parse_python_int(const std::string &s) {
    std::size_t a = 0, b = s.size();
    while (a < b && is_space(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && is_space(static_cast<unsigned char>(s[b - 1]))) --b;
    if (a == b) return std::nullopt;
    std::size_t i = a;
    bool negative = false;
    if (s[i] == '+' || s[i] == '-') negative = s[i++] == '-';
    if (i == b) return std::nullopt;
    long long value = 0;
    bool last_digit = false;
    for (; i < b; ++i) {
        char c = s[i];
        if (c == '_') {
            if (!last_digit || i + 1 >= b || !std::isdigit(static_cast<unsigned char>(s[i + 1]))) return std::nullopt;
            last_digit = false;
            continue;
        }
        if (!std::isdigit(static_cast<unsigned char>(c))) return std::nullopt;
        if (value > (std::numeric_limits<long long>::max() - 9) / 10) return std::nullopt;
        value = value * 10 + (c - '0');
        last_digit = true;
    }
    return negative ? -value : value;
}

namespace {

/* ---- Field traversal, as traverse_obj(info, fields, traverse_string=True) ---- */

struct Slice {
    std::optional<long long> start, stop, step;
};

struct PathKey;
using Path = std::vector<PathKey>;

struct PathKey {
    enum class Kind { Key, Index, Slice, All, Dict } kind = Kind::Key;
    std::string key;
    long long index = 0;
    Slice slice;
    std::vector<std::pair<std::string, Path>> dict;
};

PathKey from_user_input(const std::string &field) {
    PathKey k;
    if (field == ":") {
        k.kind = PathKey::Kind::All;
    } else if (field.find(':') != std::string::npos) {
        k.kind = PathKey::Kind::Slice;
        std::vector<std::string> parts;
        std::size_t start = 0;
        for (std::size_t i = 0; i <= field.size(); ++i) {
            if (i == field.size() || field[i] == ':') {
                parts.push_back(field.substr(start, i - start));
                start = i + 1;
            }
        }
        if (parts.size() > 3) bad_template("slice '" + field + "' has too many parts");
        std::optional<long long> *slots[] = {&k.slice.start, &k.slice.stop, &k.slice.step};
        for (std::size_t i = 0; i < parts.size(); ++i) *slots[i] = parse_python_int(parts[i]);
        if (k.slice.step && *k.slice.step == 0) bad_template("slice step cannot be zero");
    } else if (std::optional<long long> n = parse_python_int(field)) {
        k.kind = PathKey::Kind::Index;
        k.index = *n;
    } else {
        k.key = field;
    }
    return k;
}

std::vector<std::string> split_on(const std::string &s, char sep) {
    std::vector<std::string> parts;
    std::size_t start = 0;
    for (std::size_t i = 0; i <= s.size(); ++i) {
        if (i == s.size() || s[i] == sep) {
            parts.push_back(s.substr(start, i - start));
            start = i + 1;
        }
    }
    return parts;
}

/* re.split(r'\.({.+?})\.?', fields), then splitting the rest on ".". */
Path parse_path(const std::string &fields) {
    std::vector<std::string> pieces;
    std::size_t pos = 0, chunk = 0;
    while (pos < fields.size()) {
        if (fields[pos] == '.' && pos + 1 < fields.size() && fields[pos + 1] == '{') {
            std::size_t close = fields.find('}', pos + 3);
            if (close != std::string::npos) {
                pieces.push_back(fields.substr(chunk, pos - chunk));
                pieces.push_back(fields.substr(pos + 1, close - pos));
                pos = close + 1;
                if (pos < fields.size() && fields[pos] == '.') ++pos;
                chunk = pos;
                continue;
            }
        }
        ++pos;
    }
    pieces.push_back(fields.substr(chunk));

    std::vector<std::string> names;
    for (const std::string &piece : pieces) {
        if (!piece.empty() && piece[0] == '{') {
            names.push_back(piece);
        } else {
            for (std::string &part : split_on(piece, '.')) names.push_back(std::move(part));
        }
    }
    if (!names.empty() && names.front().empty()) names.erase(names.begin());
    if (!names.empty() && names.back().empty()) names.pop_back();

    Path path;
    for (const std::string &name : names) {
        if (name.empty() || name[0] != '{') {
            path.push_back(from_user_input(name));
            continue;
        }
        PathKey dict;
        dict.kind = PathKey::Kind::Dict;
        for (const std::string &item : split_on(name.substr(1, name.size() - 2), ',')) {
            Path sub;
            for (const std::string &part : split_on(item, '.')) sub.push_back(from_user_input(part));
            dict.dict.emplace_back(item, std::move(sub));
        }
        path.push_back(std::move(dict));
    }
    return path;
}

std::u32string string_of(const Value &v) { return decode(python_str(v)); }

/* Python slice indices for a sequence of length n. */
std::vector<std::size_t> slice_indices(const Slice &s, std::size_t n) {
    long long len = static_cast<long long>(n);
    long long step = s.step.value_or(1);
    long long start, stop;
    auto adjust = [&](long long v, long long lo, long long hi) {
        if (v < 0) {
            v += len;
            if (v < lo) v = lo;
        } else if (v > hi) {
            v = hi;
        }
        return v;
    };
    if (step > 0) {
        start = s.start ? adjust(*s.start, 0, len) : 0;
        stop = s.stop ? adjust(*s.stop, 0, len) : len;
    } else {
        start = s.start ? adjust(*s.start, -1, len - 1) : len - 1;
        stop = s.stop ? adjust(*s.stop, -1, len - 1) : -1;
    }
    std::vector<std::size_t> out;
    for (long long i = start; step > 0 ? i < stop : i > stop; i += step) out.push_back(static_cast<std::size_t>(i));
    return out;
}

/* One step of traverse_obj. Sets branched when the key fans out. */
std::vector<Value> apply_key(const PathKey &key, const Value &obj, bool &branched);

std::vector<Value> apply_path(const Value &start, const Path &path, bool &branched) {
    std::vector<Value> objs{start};
    branched = false;
    for (const PathKey &key : path) {
        std::vector<Value> next;
        for (const Value &obj : objs) {
            bool b = false;
            std::vector<Value> results = apply_key(key, obj, b);
            branched = branched || b;
            for (Value &r : results) next.push_back(std::move(r));
        }
        objs.swap(next);
    }
    return objs;
}

bool unhelpful(const Value &v) { return v.is_null() || (v.is_object() && v.members().empty()); }

/* The value of a path, or Null. */
Value traverse(const Value &obj, const Path &path, bool *is_dict_out = nullptr) {
    bool branched = false;
    std::vector<Value> results = apply_path(obj, path, branched);
    std::vector<Value> kept;
    for (Value &r : results) {
        if (!unhelpful(r)) kept.push_back(std::move(r));
    }
    bool is_dict = !path.empty() && path.back().kind == PathKey::Kind::Dict;
    if (is_dict_out) *is_dict_out = is_dict;
    if (branched) {
        Value list = Value::array();
        for (Value &r : kept) list.push(std::move(r));
        return list;
    }
    if (!kept.empty()) return kept.front();
    return is_dict ? Value::object() : Value();
}

std::vector<Value> apply_key(const PathKey &key, const Value &obj, bool &branched) {
    branched = false;
    if (obj.is_null()) {
        if (key.kind == PathKey::Kind::All || key.kind == PathKey::Kind::Slice) {
            branched = true;
            return {};
        }
        if (key.kind != PathKey::Kind::Dict) return {Value()};
    }
    switch (key.kind) {
        case PathKey::Kind::All: {
            if (obj.type() == Value::Type::Object) {
                branched = true;
                std::vector<Value> out;
                for (const auto &m : obj.members()) out.push_back(m.second);
                return out;
            }
            if (obj.type() == Value::Type::Array) {
                branched = true;
                return obj.items();
            }
            return {Value::string(python_str(obj))};
        }
        case PathKey::Kind::Dict: {
            Value out = Value::object();
            for (const auto &entry : key.dict) {
                Value v = traverse(obj, entry.second);
                if (!v.is_null()) out.set(entry.first, std::move(v));
            }
            if (out.members().empty()) return {Value()};
            return {out};
        }
        case PathKey::Kind::Key:
            if (obj.type() == Value::Type::Object) {
                const Value *v = obj.find(key.key);
                return {v ? *v : Value()};
            }
            return {Value()};
        case PathKey::Kind::Index:
        case PathKey::Kind::Slice: {
            if (obj.type() == Value::Type::Object) return {Value()};
            bool slice = key.kind == PathKey::Kind::Slice;
            if (obj.type() == Value::Type::Array) {
                const auto &items = obj.items();
                if (slice) {
                    branched = true;
                    std::vector<Value> out;
                    for (std::size_t i : slice_indices(key.slice, items.size())) out.push_back(items[i]);
                    return out;
                }
                long long i = key.index < 0 ? key.index + static_cast<long long>(items.size()) : key.index;
                if (i < 0 || i >= static_cast<long long>(items.size())) return {Value()};
                return {items[static_cast<std::size_t>(i)]};
            }
            std::u32string s = string_of(obj);
            if (slice) {
                std::u32string part;
                for (std::size_t i : slice_indices(key.slice, s.size())) part.push_back(s[i]);
                return {Value::string(encode(part))};
            }
            long long i = key.index < 0 ? key.index + static_cast<long long>(s.size()) : key.index;
            if (i < 0 || i >= static_cast<long long>(s.size())) return {Value()};
            return {Value::string(encode(std::u32string(1, s[static_cast<std::size_t>(i)])))};
        }
    }
    return {Value()};
}

/* ---- The key grammar: INTERNAL_FORMAT_RE ---- */

struct KeyMatch {
    bool negate = false;
    std::string fields;
    std::string maths;
    std::optional<std::string> strf;
    std::string remaining;
    std::optional<std::string> alternate;
    std::optional<std::string> replacement;
    std::optional<std::string> default_value;
};

/* -?\d+ at pos; returns the end or npos. */
std::size_t match_int(const std::string &s, std::size_t pos) {
    std::size_t i = pos;
    if (i < s.size() && s[i] == '-') ++i;
    std::size_t d = i;
    while (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i]))) ++i;
    return i > d ? i : std::string::npos;
}

/* (?:-?\d+)?(?::(?:-?\d+)?){1,2} */
std::size_t match_slice(const std::string &s, std::size_t pos) {
    std::size_t i = pos;
    std::size_t n = match_int(s, i);
    if (n != std::string::npos) i = n;
    int colons = 0;
    while (colons < 2 && i < s.size() && s[i] == ':') {
        ++i;
        ++colons;
        std::size_t m = match_int(s, i);
        if (m != std::string::npos) i = m;
    }
    return colons ? i : std::string::npos;
}

/* FIELD_INNER_RE: \w+ | -?\d+ | slice, the longest that matches. */
std::size_t match_inner(const std::string &s, std::size_t pos) {
    std::size_t best = std::string::npos;
    std::size_t i = pos;
    while (i < s.size() && is_word(static_cast<unsigned char>(s[i]))) ++i;
    if (i > pos) best = i;
    std::size_t n = match_int(s, pos);
    if (n != std::string::npos && (best == std::string::npos || n > best)) best = n;
    std::size_t sl = match_slice(s, pos);
    if (sl != std::string::npos && (best == std::string::npos || sl > best)) best = sl;
    return best;
}

/* \w*(?:\.inner)* */
std::size_t match_simple_field(const std::string &s, std::size_t pos) {
    std::size_t i = pos;
    while (i < s.size() && is_word(static_cast<unsigned char>(s[i]))) ++i;
    while (i < s.size() && s[i] == '.') {
        std::size_t e = match_inner(s, i + 1);
        if (e == std::string::npos) break;
        i = e;
    }
    return i;
}

/* FIELD_RE: \w*(?:\.(?:inner|{field(?:,field)*}))* */
std::size_t match_field(const std::string &s, std::size_t pos) {
    std::size_t i = pos;
    while (i < s.size() && is_word(static_cast<unsigned char>(s[i]))) ++i;
    while (i < s.size() && s[i] == '.') {
        if (i + 1 < s.size() && s[i + 1] == '{') {
            std::size_t j = match_simple_field(s, i + 2);
            while (j < s.size() && s[j] == ',') j = match_simple_field(s, j + 1);
            if (j < s.size() && s[j] == '}') {
                i = j + 1;
                continue;
            }
        }
        std::size_t e = match_inner(s, i + 1);
        if (e == std::string::npos) break;
        i = e;
    }
    return i;
}

/* The tail: (?:,[^|&)]+)? (?:&.*?)? (?:\|.*?)? $, with "," not after "\". */
bool match_remaining(const std::string &s, std::size_t pos, KeyMatch &m) {
    std::size_t i = pos;
    m.remaining = s.substr(pos);
    m.alternate.reset();
    m.replacement.reset();
    m.default_value.reset();
    if (i < s.size() && s[i] == ',' && !(i > 0 && s[i - 1] == '\\')) {
        std::size_t j = i + 1;
        while (j < s.size() && s[j] != '|' && s[j] != '&' && s[j] != ')') ++j;
        if (j > i + 1) {
            m.alternate = s.substr(i, j - i);
            i = j;
        }
    }
    if (i < s.size() && s[i] == '&') {
        std::size_t bar = s.find('|', i + 1);
        if (bar == std::string::npos) {
            m.replacement = s.substr(i + 1);
            i = s.size();
        } else {
            m.replacement = s.substr(i + 1, bar - i - 1);
            i = bar;
        }
    }
    if (i < s.size() && s[i] == '|') {
        m.default_value = s.substr(i + 1);
        i = s.size();
    }
    return i == s.size();
}

std::optional<KeyMatch> match_key(const std::string &s) {
    KeyMatch m;
    std::size_t i = 0;
    if (i < s.size() && s[i] == '-') {
        m.negate = true;
        ++i;
    }
    std::size_t f = match_field(s, i);
    m.fields = s.substr(i, f - i);
    i = f;
    std::size_t maths_start = i;
    while (i < s.size() && (s[i] == '+' || s[i] == '-' || s[i] == '*')) {
        std::size_t j = match_field(s, i + 1);
        if (j == i + 1) {
            /* FIELD_RE matched nothing; the number alternative is never reached. */
            std::size_t n = i + 1;
            (void)n;
        }
        i = j;
    }
    m.maths = s.substr(maths_start, i - maths_start);
    if (i < s.size() && s[i] == '>') {
        /* The shortest strftime format after which the rest matches. */
        for (std::size_t e = i + 2; e <= s.size(); ++e) {
            KeyMatch tail = m;
            if (match_remaining(s, e, tail)) {
                tail.strf = s.substr(i + 1, e - i - 1);
                return tail;
            }
        }
        return std::nullopt;
    }
    if (!match_remaining(s, i, m)) return std::nullopt;
    return m;
}

/* ---- strftime ---- */

struct CivilTime {
    long long year;
    int month, day, hour, minute, second, microsecond;
    int weekday; /* 0 = Monday */
    int yday;    /* 1-based */
};

CivilTime civil_from_timestamp(double ts) {
    double whole = std::floor(ts);
    long long secs = static_cast<long long>(whole);
    int micro = static_cast<int>(std::llround((ts - whole) * 1e6));
    if (micro >= 1000000) {
        micro -= 1000000;
        ++secs;
    }
    long long days = secs / 86400;
    long long rem = secs % 86400;
    if (rem < 0) {
        rem += 86400;
        --days;
    }
    CivilTime t{};
    t.hour = static_cast<int>(rem / 3600);
    t.minute = static_cast<int>(rem / 60 % 60);
    t.second = static_cast<int>(rem % 60);
    t.microsecond = micro;
    t.weekday = static_cast<int>(((days % 7) + 7 + 3) % 7); /* 1970-01-01 was a Thursday. */
    long long z = days + 719468;
    long long era = (z >= 0 ? z : z - 146096) / 146097;
    long long doe = z - era * 146097;
    long long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    long long y = yoe + era * 400;
    long long doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    long long mp = (5 * doy + 2) / 153;
    t.day = static_cast<int>(doy - (153 * mp + 2) / 5 + 1);
    t.month = static_cast<int>(mp < 10 ? mp + 3 : mp - 9);
    if (t.month <= 2) ++y;
    t.year = y;
    static const int before[] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
    bool leap = (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
    t.yday = before[t.month - 1] + t.day + (leap && t.month > 2 ? 1 : 0);
    return t;
}

long long days_from_civil(long long y, int m, int d) {
    y -= m <= 2;
    long long era = (y >= 0 ? y : y - 399) / 400;
    long long yoe = y - era * 400;
    long long doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    long long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

std::optional<double> timestamp_of(const Value &v) {
    if (v.type() == Value::Type::Int || v.type() == Value::Type::Double) return v.as_double();
    if (v.type() == Value::Type::Bool) return v.as_bool() ? 1.0 : 0.0;
    if (v.type() != Value::Type::String) return std::nullopt;
    /* strptime(value, '%Y%m%d'): a 4-digit year then 1-2 digit month and day. */
    const std::string &s = v.as_string();
    if (s.size() < 6 || s.size() > 8) return std::nullopt;
    for (char c : s) {
        if (!std::isdigit(static_cast<unsigned char>(c))) return std::nullopt;
    }
    long long year = std::atoll(s.substr(0, 4).c_str());
    std::string rest = s.substr(4);
    /* Python's strptime is greedy: two digits for the month when they make a valid month. */
    for (std::size_t mlen = 2; mlen >= 1; --mlen) {
        if (rest.size() < mlen + 1) continue;
        int month = std::atoi(rest.substr(0, mlen).c_str());
        std::string day_text = rest.substr(mlen);
        if (day_text.size() > 2 || month < 1 || month > 12) continue;
        int day = std::atoi(day_text.c_str());
        static const int lengths[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
        bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
        int max_day = lengths[month - 1] + (month == 2 && leap ? 1 : 0);
        if (day < 1 || day > max_day) return std::nullopt;
        if (year < 1) return std::nullopt;
        return static_cast<double>(days_from_civil(year, month, day)) * 86400.0;
    }
    return std::nullopt;
}

std::optional<std::string> strftime_value(const Value &v, const std::string &format) {
    std::optional<double> ts = timestamp_of(v);
    if (!ts || !std::isfinite(*ts) || std::fabs(*ts) > 2.5e11) return std::nullopt;
    CivilTime t = civil_from_timestamp(*ts);
    if (t.year < 1 || t.year > 9999) return std::nullopt;
    static const char *const days[] = {"Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday", "Sunday"};
    static const char *const months[] = {"January", "February", "March",     "April",   "May",      "June",
                                         "July",    "August",   "September", "October", "November", "December"};
    std::string out;
    char buf[64];
    for (std::size_t i = 0; i < format.size(); ++i) {
        char c = format[i];
        if (c != '%' || i + 1 >= format.size()) {
            out += c;
            continue;
        }
        char d = format[++i];
        switch (d) {
            case 'Y': std::snprintf(buf, sizeof buf, "%lld", t.year); out += buf; break;
            case 'y': std::snprintf(buf, sizeof buf, "%02lld", t.year % 100); out += buf; break;
            case 'm': std::snprintf(buf, sizeof buf, "%02d", t.month); out += buf; break;
            case 'd': std::snprintf(buf, sizeof buf, "%02d", t.day); out += buf; break;
            case 'e': std::snprintf(buf, sizeof buf, "%2d", t.day); out += buf; break;
            case 'H': std::snprintf(buf, sizeof buf, "%02d", t.hour); out += buf; break;
            case 'I': std::snprintf(buf, sizeof buf, "%02d", t.hour % 12 == 0 ? 12 : t.hour % 12); out += buf; break;
            case 'M': std::snprintf(buf, sizeof buf, "%02d", t.minute); out += buf; break;
            case 'S': std::snprintf(buf, sizeof buf, "%02d", t.second); out += buf; break;
            case 'f': std::snprintf(buf, sizeof buf, "%06d", t.microsecond); out += buf; break;
            case 'j': std::snprintf(buf, sizeof buf, "%03d", t.yday); out += buf; break;
            case 'p': out += t.hour < 12 ? "AM" : "PM"; break;
            case 'A': out += days[t.weekday]; break;
            case 'a': out += std::string(days[t.weekday]).substr(0, 3); break;
            case 'B': out += months[t.month - 1]; break;
            case 'b':
            case 'h': out += std::string(months[t.month - 1]).substr(0, 3); break;
            case 'w': out += static_cast<char>('0' + (t.weekday + 1) % 7); break;
            case 'u': out += static_cast<char>('1' + t.weekday); break;
            case 'z': out += "+0000"; break;
            case 'Z': out += "UTC"; break;
            case 's': std::snprintf(buf, sizeof buf, "%lld", static_cast<long long>(std::floor(*ts))); out += buf; break;
            case 'F':
                std::snprintf(buf, sizeof buf, "%lld-%02d-%02d", t.year, t.month, t.day);
                out += buf;
                break;
            case 'T':
                std::snprintf(buf, sizeof buf, "%02d:%02d:%02d", t.hour, t.minute, t.second);
                out += buf;
                break;
            case 'D':
                std::snprintf(buf, sizeof buf, "%02d/%02d/%02lld", t.month, t.day, t.year % 100);
                out += buf;
                break;
            case '%': out += '%'; break;
            default:
                out += '%';
                out += d;
        }
    }
    return out;
}

/* ---- Python %-formatting of one value ---- */

struct Spec {
    std::string flags;
    int width = -1;
    int precision = -1;
    char type = 's';
};

Spec parse_spec(const std::string &fmt) {
    Spec spec;
    std::size_t i = 0;
    while (i < fmt.size() && std::strchr("#0- +", fmt[i]) && fmt[i]) spec.flags += fmt[i++];
    if (i < fmt.size() && std::isdigit(static_cast<unsigned char>(fmt[i]))) {
        spec.width = 0;
        while (i < fmt.size() && std::isdigit(static_cast<unsigned char>(fmt[i]))) {
            spec.width = std::min(spec.width * 10 + (fmt[i++] - '0'), 100000);
        }
    }
    if (i < fmt.size() && fmt[i] == '.') {
        ++i;
        spec.precision = 0;
        while (i < fmt.size() && std::isdigit(static_cast<unsigned char>(fmt[i]))) {
            spec.precision = std::min(spec.precision * 10 + (fmt[i++] - '0'), 100000);
        }
    }
    if (i + 1 < fmt.size() && (fmt[i] == 'h' || fmt[i] == 'l' || fmt[i] == 'L')) ++i;
    spec.type = i < fmt.size() ? fmt[i] : 's';
    return spec;
}

bool has_flag(const Spec &s, char f) { return s.flags.find(f) != std::string::npos; }

std::string pad(std::string body, std::size_t length, const Spec &spec, bool zero_ok, std::size_t sign_len) {
    if (spec.width < 0 || length >= static_cast<std::size_t>(spec.width)) return body;
    std::size_t fill = static_cast<std::size_t>(spec.width) - length;
    if (has_flag(spec, '-')) return body + std::string(fill, ' ');
    if (zero_ok && has_flag(spec, '0')) return body.substr(0, sign_len) + std::string(fill, '0') + body.substr(sign_len);
    return std::string(fill, ' ') + body;
}

std::string format_string(const std::string &s, const Spec &spec) {
    std::u32string cps = decode(s);
    if (spec.precision >= 0 && cps.size() > static_cast<std::size_t>(spec.precision)) {
        cps.resize(static_cast<std::size_t>(spec.precision));
    }
    return pad(encode(cps), cps.size(), spec, false, 0);
}

/* The decimal digits of trunc(d), exactly as Python's int() gives them. */
std::string integer_digits(double d, bool &negative) {
    double t = std::trunc(d);
    negative = t < 0;
    char buf[400];
    std::snprintf(buf, sizeof buf, "%.0f", std::fabs(t));
    return buf;
}

std::string format_integer(double d, const Spec &spec) {
    if (std::isnan(d)) bad_template("cannot convert NaN to an integer");
    if (std::isinf(d)) bad_template("cannot convert infinity to an integer");
    bool negative = false;
    std::string digits;
    char t = spec.type;
    if (t == 'x' || t == 'X' || t == 'o') {
        double a = std::fabs(std::trunc(d));
        negative = d <= -1;
        if (a > 1.8e19) bad_template("number too large for %" + std::string(1, t));
        unsigned long long u = static_cast<unsigned long long>(a);
        char buf[32];
        std::snprintf(buf, sizeof buf, t == 'x' ? "%llx" : t == 'X' ? "%llX" : "%llo", u);
        digits = buf;
    } else {
        digits = integer_digits(d, negative);
        if (digits == "0") negative = false;
    }
    if (spec.precision >= 0 && digits.size() < static_cast<std::size_t>(spec.precision)) {
        digits.insert(0, static_cast<std::size_t>(spec.precision) - digits.size(), '0');
    }
    std::string prefix;
    if (negative) prefix = "-";
    else if (has_flag(spec, '+')) prefix = "+";
    else if (has_flag(spec, ' ')) prefix = " ";
    if (has_flag(spec, '#')) {
        if (t == 'x') prefix += "0x";
        else if (t == 'X') prefix += "0X";
        else if (t == 'o') prefix += "0o";
    }
    std::string body = prefix + digits;
    return pad(body, body.size(), spec, true, prefix.size());
}

std::string format_float(double d, const Spec &spec) {
    std::string fmt = "%";
    fmt += spec.flags;
    if (spec.width >= 0) fmt += std::to_string(std::min(spec.width, 1000));
    fmt += '.';
    fmt += std::to_string(spec.precision >= 0 ? std::min(spec.precision, 1000) : 6);
    fmt += spec.type;
    std::vector<char> buf(2400);
    std::snprintf(buf.data(), buf.size(), fmt.c_str(), d);
    std::string out = buf.data();
    char point = *std::localeconv()->decimal_point;
    if (point != '.') std::replace(out.begin(), out.end(), point, '.');
    return out;
}

std::string format_value(const std::string &fmt, const Value &value) {
    Spec spec = parse_spec(fmt);
    switch (spec.type) {
        case 's': return format_string(python_str(value), spec);
        case 'r': return format_string(python_repr(value), spec);
        case 'a': return format_string(python_ascii(value), spec);
        case 'c': {
            /* %c takes one character and ignores the precision. */
            std::string s = value.is_string() ? value.as_string() : python_str(value);
            spec.precision = -1;
            return format_string(s, spec);
        }
        default: break;
    }
    std::optional<double> d = float_or_none(value);
    if (!d || value.is_string()) bad_template("%" + std::string(1, spec.type) + " needs a number");
    switch (spec.type) {
        case 'd':
        case 'i':
        case 'u':
        case 'x':
        case 'X':
        case 'o': return format_integer(*d, spec);
        default: return format_float(*d, spec);
    }
}

/* ---- Conversions yt-dlp adds: l j h q B U D S ---- */

std::string html_escape(const std::string &s) {
    std::string out;
    for (char c : s) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            case '\'': out += "&#39;"; break;
            default: out += c;
        }
    }
    return out;
}

std::string shell_quote_one(const std::string &s) {
#ifdef _WIN32
    bool plain = !s.empty();
    for (unsigned char c : s) {
        if (!(c < 0x80 && (std::isalnum(c) || std::strchr("_#$*-+./:?@\\", c))) || c == 0) plain = false;
    }
    if (plain) return s;
    std::string t;
    /* Backslashes before a quote or the end are doubled; quotes become "". */
    std::size_t i = 0;
    while (i < s.size()) {
        if (s[i] == '\\') {
            std::size_t j = i;
            while (j < s.size() && s[j] == '\\') ++j;
            std::size_t n = j - i;
            if (j == s.size() || s[j] == '"') n *= 2;
            t.append(n, '\\');
            i = j;
            continue;
        }
        /* As yt-dlp quotes for cmd.exe; "%=%" needs the "=" variable its Popen sets. */
        if (s[i] == '"') t += "\"\"";
        else if (s[i] == '\n' || s[i] == '\r') t += "%=%";
        else if (s[i] == '%') t += "%%cd:~,%";
        else t += s[i];
        ++i;
    }
    return "\"" + t + "\"";
#else
    if (s.empty()) return "''";
    bool plain = true;
    for (unsigned char c : s) {
        if (!(std::isalnum(c) || c == '_' || std::strchr("@%+=:,./-", c)) || c == 0 || c >= 0x80) plain = false;
    }
    if (plain) return s;
    std::string out = "'";
    for (char c : s) {
        if (c == '\'') out += "'\"'\"'";
        else out += c;
    }
    return out + "'";
#endif
}

std::vector<Value> variadic_items(const Value &v) {
    if (v.type() == Value::Type::Array) return v.items();
    if (v.type() == Value::Type::Object) {
        std::vector<Value> keys;
        for (const auto &m : v.members()) keys.push_back(Value::string(m.first));
        return keys;
    }
    return {v};
}

std::optional<std::string> decimal_suffix(const Value &value, const std::string &num_fmt, double factor) {
    std::optional<double> num = float_or_none(value);
    if (!num || *num < 0 || std::isnan(*num)) return std::nullopt;
    static const char *const suffixes[] = {"", "k", "M", "G", "T", "P", "E", "Z", "Y"};
    int exponent = 0;
    if (*num != 0) {
        double l = std::log(*num) / std::log(factor);
        if (std::isinf(l)) bad_template("number too large for %D");
        exponent = std::min(static_cast<int>(l), 8);
    }
    std::string suffix = suffixes[std::max(exponent, 0)];
    if (exponent < 0) suffix = "";
    if (factor == 1024) suffix = suffix == "k" ? "Ki" : suffix.empty() ? "" : suffix + "i";
    double converted = *num / std::pow(factor, exponent);
    std::string text = num_fmt.empty() ? format_integer(converted, parse_spec("d")) : format_value(num_fmt + "f", Value::number(converted));
    return text + suffix;
}

/* "{}" and "{0}" with optional !s/!r/!a, for the "&" replacement. */
std::optional<std::string> replacement_format(const std::string &tmpl, const Value &value) {
    std::string out;
    for (std::size_t i = 0; i < tmpl.size(); ++i) {
        char c = tmpl[i];
        if (c == '{') {
            if (i + 1 < tmpl.size() && tmpl[i + 1] == '{') {
                out += '{';
                ++i;
                continue;
            }
            std::size_t close = tmpl.find('}', i);
            if (close == std::string::npos) return std::nullopt;
            std::string field = tmpl.substr(i + 1, close - i - 1);
            std::string conversion, spec;
            std::size_t colon = field.find(':');
            if (colon != std::string::npos) {
                spec = field.substr(colon + 1);
                field = field.substr(0, colon);
            }
            std::size_t bang = field.find('!');
            if (bang != std::string::npos) {
                conversion = field.substr(bang + 1);
                field = field.substr(0, bang);
            }
            if (!field.empty() && !std::all_of(field.begin(), field.end(), [](char ch) { return std::isdigit(static_cast<unsigned char>(ch)) != 0; })) {
                return std::nullopt;
            }
            std::string text;
            if (conversion.empty() || conversion == "s") text = python_str(value);
            else if (conversion == "r") text = python_repr(value);
            else if (conversion == "a") text = python_ascii(value);
            else return std::nullopt;
            if (!spec.empty()) {
                /* [[fill]align][width] for text. */
                char fill = ' ', align = '<';
                std::size_t p = 0;
                if (spec.size() >= 2 && std::strchr("<>^", spec[1])) {
                    fill = spec[0];
                    align = spec[1];
                    p = 2;
                } else if (std::strchr("<>^", spec[0])) {
                    align = spec[0];
                    p = 1;
                }
                std::string width_text = spec.substr(p);
                if (width_text.empty() ||
                    !std::all_of(width_text.begin(), width_text.end(), [](char ch) { return std::isdigit(static_cast<unsigned char>(ch)) != 0; })) {
                    return std::nullopt;
                }
                std::size_t width = static_cast<std::size_t>(std::min(std::atoi(width_text.c_str()), 100000));
                std::size_t len = decode(text).size();
                if (len < width) {
                    std::size_t fill_n = width - len;
                    if (align == '<') text += std::string(fill_n, fill);
                    else if (align == '>') text = std::string(fill_n, fill) + text;
                    else text = std::string(fill_n / 2, fill) + text + std::string(fill_n - fill_n / 2, fill);
                }
            }
            out += text;
            i = close;
        } else if (c == '}') {
            if (i + 1 < tmpl.size() && tmpl[i + 1] == '}') {
                out += '}';
                ++i;
                continue;
            }
            return std::nullopt;
        } else {
            out += c;
        }
    }
    return out;
}

std::string replace_all(std::string s, const std::string &from, const std::string &to) {
    std::size_t pos = 0;
    while ((pos = s.find(from, pos)) != std::string::npos) {
        s.replace(pos, from.size(), to);
        pos += to.size();
    }
    return s;
}

/* yt-dlp's formatSeconds: whole seconds, rounded down. */
std::string format_seconds(double secs, const char *delim) {
    double total = std::floor(std::floor(secs * 1000) / 1000);
    double h = std::floor(total / 3600);
    double m = std::floor((total - h * 3600) / 60);
    double s = total - h * 3600 - m * 60;
    char buf[96];
    if (h != 0) std::snprintf(buf, sizeof buf, "%.0f%s%02.0f%s%02.0f", h, delim, m, delim, s);
    else if (m != 0) std::snprintf(buf, sizeof buf, "%.0f%s%02.0f", m, delim, s);
    else std::snprintf(buf, sizeof buf, "%.0f", s);
    return buf;
}

class Evaluator {
public:
    Evaluator(const Value &info, const TemplateOptions &options) : info_(info), options_(options) {}

    std::string run(std::string_view tmpl) {
        std::string t(tmpl);
        template_ = t;
        std::string out;
        std::size_t i = 0;
        while (i < t.size()) {
            char c = t[i];
            if (c != '%') {
                out += c;
                ++i;
                continue;
            }
            if (i + 1 < t.size() && t[i + 1] == '%') {
                out += '%';
                i += 2;
                continue;
            }
            if (i + 1 >= t.size() || t[i + 1] != '(') {
                out += '%';
                ++i;
                continue;
            }
            std::size_t close = t.find(')', i + 2);
            if (close == std::string::npos) bad_template("a field is not closed with ')'");
            std::string key = t.substr(i + 2, close - i - 2);
            std::size_t j = close + 1;
            std::size_t fmt_start = j;
            while (j < t.size() && std::strchr("#0- +", t[j]) && t[j]) ++j;
            while (j < t.size() && std::isdigit(static_cast<unsigned char>(t[j]))) ++j;
            if (j < t.size() && t[j] == '.') {
                std::size_t k = j + 1;
                while (k < t.size() && std::isdigit(static_cast<unsigned char>(t[k]))) ++k;
                if (k > j + 1) j = k;
            }
            auto is_type = [&](std::size_t k) { return k < t.size() && t[k] && std::strchr("diouxXeEfFgGcrsaljhqBUDS", t[k]); };
            /* A length modifier (h, l, L) is skipped, unless it is itself the conversion. */
            if (j < t.size() && t[j] && std::strchr("hlL", t[j]) && is_type(j + 1)) ++j;
            if (!is_type(j)) {
                bad_template("field '%(" + key + ")' needs a conversion such as 's' or 'd'");
            }
            std::string fmt = t.substr(fmt_start, j + 1 - fmt_start);
            out += expand(key, fmt);
            i = j + 1;
        }
        return out;
    }

private:
    std::string template_;
    Value get_value(const KeyMatch &m) {
        Value value = traverse(info_, parse_path(m.fields));
        if (m.negate) {
            std::optional<double> d = float_or_none(value);
            value = d ? Value::number(-*d) : Value();
        }
        if (!m.maths.empty()) {
            std::optional<double> current = float_or_none(value);
            std::string rest = m.maths;
            while (!rest.empty()) {
                char op = rest[0];
                rest = rest.substr(1);
                if (rest.empty()) break; /* A trailing operator does nothing, as in yt-dlp. */
                std::size_t end = match_field(rest, 0);
                std::string item = rest.substr(0, end);
                rest = rest.substr(end);
                if (item.empty()) bad_template("a maths operator has nothing after it");
                double multiplier = 1;
                if (item[0] == '-') {
                    item = item.substr(1);
                    multiplier = -1;
                }
                std::optional<double> offset = parse_python_float(item);
                if (!offset) offset = float_or_none(traverse(info_, parse_path(item)));
                if (!current || !offset) return Value();
                double rhs = multiplier * *offset;
                if (op == '+') *current += rhs;
                else if (op == '-') *current -= rhs;
                else *current *= rhs;
            }
            value = current ? Value::number(*current) : Value();
        }
        if (m.strf) {
            std::optional<std::string> s = strftime_value(value, replace_all(*m.strf, "\\,", ","));
            value = s ? Value::string(*s) : Value();
        }
        if (options_.sanitize && value.is_string() && value.as_string().empty()) value = Value();
        return value;
    }

    /* YoutubeDL.prepare_outtmpl with _exec=True. */
    void check_exec(const std::string &fmt, const std::string &default_value) const {
        static const char *const advisory =
            "See  https://github.com/yt-dlp/yt-dlp/security/advisories/GHSA-69qj-pvh9-c5wg  for details";
        const std::string tmpl = python_repr(Value::string(template_));
        if (fmt.empty() || std::string("difq").find(fmt.back()) == std::string::npos) {
            throw Error(MMRL_ERR_INVALID_ARGUMENT, "Unsafe conversion(s) in exec command: " + tmpl +
                                                       "\nConversions such as %()s are too dangerous to be used in "
                                                       "--exec command templates; use %()q instead. " + advisory);
        }
        if (default_value.find_first_of("\"' \n\t;&|^$%*<>{}()[]`#\\") == std::string::npos) return;
        if (default_value == options_.na_placeholder) {
            throw Error(MMRL_ERR_INVALID_ARGUMENT, "Unsafe placeholder for exec command: " +
                                                       python_repr(Value::string(options_.na_placeholder)) +
                                                       "\nThe --output-na-placeholder argument also applies to "
                                                       "--exec command templates. " + advisory);
        }
        throw Error(MMRL_ERR_INVALID_ARGUMENT, "Unsafe default(s) in exec command: " + tmpl +
                                                   "\nConversions are not applied to --exec command template defaults, "
                                                   "e.g. %(...|DEFAULT;)q. " + advisory);
    }

    std::string sanitize(const Value &value) const {
        std::string s = python_str(value);
#ifndef _WIN32
        if (!options_.restrict_filenames && options_.no_windows_filenames && !options_.windows_filenames) {
            s = replace_all(s, "/", "\xe2\xa7\xb8");
            s.erase(std::remove(s.begin(), s.end(), '\0'), s.end());
            return s;
        }
#endif
        return sanitize_filename(s, options_.restrict_filenames);
    }

    std::string expand(const std::string &key, std::string fmt) {
        Value value;
        std::optional<std::string> replacement;
        std::string default_value = options_.na_placeholder;
        std::string last_field;
        std::optional<KeyMatch> m = match_key(key);
        while (m) {
            if (m->default_value) default_value = *m->default_value;
            value = get_value(*m);
            last_field = m->fields;
            replacement = m->replacement;
            if (value.is_null() && m->alternate) {
                m = match_key(m->remaining.substr(1));
            } else {
                break;
            }
        }
        if (!value.is_null() && replacement) {
            std::optional<std::string> formatted = replacement_format(*replacement, value);
            if (formatted) {
                value = Value::string(*formatted);
            } else {
                value = Value();
                default_value = options_.na_placeholder;
            }
        }

        if (fmt == "s" && value.type() == Value::Type::Int) {
            int size = -1;
            if (last_field == "playlist_index") size = digits_of(info_.find("__last_playlist_index"));
            else if (last_field == "playlist_autonumber") size = digits_of(info_.find("n_entries"));
            else if (last_field == "autonumber") size = options_.autonumber_size;
            if (size >= 0) fmt = "0" + std::to_string(size) + "d";
        }

        if (options_.exec_check) check_exec(fmt, default_value);

        Spec spec = parse_spec(fmt);
        char type = spec.type;
        std::string str_fmt = fmt.substr(0, fmt.size() - 1) + "s";
        const std::string &flags = spec.flags;
        auto flag = [&](char f) { return flags.find(f) != std::string::npos; };

        if (value.is_null()) {
            value = Value::string(default_value);
            fmt = "s";
        } else if (type == 'l') {
            std::string joined;
            bool first = true;
            for (const Value &item : variadic_items(value)) {
                if (!first) joined += flag('#') ? "\n" : ", ";
                first = false;
                joined += python_str(item);
            }
            value = Value::string(joined);
            fmt = str_fmt;
        } else if (type == 'j') {
            std::string json;
            json_value(value, !flag('+'), flag('#') ? 4 : 0, 0, json);
            value = Value::string(json);
            fmt = str_fmt;
        } else if (type == 'h') {
            value = Value::string(html_escape(python_str(value)));
            fmt = str_fmt;
        } else if (type == 'q') {
            std::string quoted;
            /* Unlike %l, an object counts as one item here. */
            std::vector<Value> items = flag('#') && value.type() == Value::Type::Array ? value.items() : std::vector<Value>{value};
            for (std::size_t i = 0; i < items.size(); ++i) {
                if (i) quoted += ' ';
                quoted += shell_quote_one(python_str(items[i]));
            }
            value = Value::string(quoted);
            fmt = str_fmt;
        } else if (type == 'B') {
            std::string bytes = python_str(value);
            Spec bspec = parse_spec(str_fmt);
            if (bspec.precision >= 0 && bytes.size() > static_cast<std::size_t>(bspec.precision)) {
                bytes.resize(static_cast<std::size_t>(bspec.precision));
            }
            bytes = pad(bytes, bytes.size(), bspec, false, 0);
            value = Value::string(encode(decode_ignore(bytes)));
            fmt = "s";
        } else if (type == 'U') {
            value = Value::string(python_str(value)); /* Unicode normalization is not applied. */
            fmt = str_fmt;
        } else if (type == 'D') {
            std::string num_fmt = fmt.substr(0, fmt.size() - 1);
            num_fmt.erase(std::remove(num_fmt.begin(), num_fmt.end(), '#'), num_fmt.end());
            std::optional<std::string> text = decimal_suffix(value, num_fmt, flag('#') ? 1024 : 1000);
            value = text ? Value::string(*text) : Value::string("None");
            fmt = "s";
        } else if (type == 'S') {
            value = Value::string(sanitize_filename(python_str(value), flag('#')));
            fmt = str_fmt;
        } else if (type == 'c') {
            if (truthy(value)) {
                std::u32string s = string_of(value);
                value = Value::string(encode(s.substr(0, 1)));
            } else {
                fmt = str_fmt;
            }
        } else if (!std::strchr("rsa", type)) {
            std::optional<double> d = float_or_none(value);
            if (!d) {
                value = Value::string(default_value);
                fmt = "s";
            } else {
                value = Value::number(*d);
            }
        }

        if (options_.sanitize) {
            char t = fmt.back();
            if (t == 'r') {
                value = Value::string(python_repr(value));
                fmt = str_fmt;
            } else if (t == 'a') {
                value = Value::string(python_ascii(value));
                fmt = str_fmt;
            }
            t = fmt.back();
            if (t == 'c' || t == 's' || t == 'r' || t == 'a') value = Value::string(sanitize(value));
        }
        return format_value(fmt, value);
    }

    static int digits_of(const Value *v) {
        long long n = 0;
        if (v && v->is_number()) n = v->as_int();
        return static_cast<int>(std::to_string(n).size());
    }

    /* bytes.decode('utf-8', 'ignore'): bad and cut-off sequences are dropped. */
    static std::u32string decode_ignore(const std::string &s) {
        std::u32string out;
        std::size_t i = 0;
        while (i < s.size()) {
            unsigned char c = static_cast<unsigned char>(s[i]);
            std::size_t len = c < 0x80 ? 1 : (c >= 0xc2 && c < 0xe0) ? 2 : (c >= 0xe0 && c < 0xf0) ? 3 : (c >= 0xf0 && c < 0xf5) ? 4 : 0;
            if (len == 0 || i + len > s.size()) {
                ++i;
                continue;
            }
            bool ok = true;
            for (std::size_t k = 1; k < len; ++k) {
                if ((static_cast<unsigned char>(s[i + k]) & 0xc0) != 0x80) ok = false;
            }
            if (!ok) {
                ++i;
                continue;
            }
            std::u32string one = decode(s.substr(i, len));
            out += one;
            i += len;
        }
        return out;
    }

    const Value &info_;
    const TemplateOptions &options_;
};

}  // namespace

std::optional<std::string> strftime_or_none(const Value &v, const std::string &format) {
    return strftime_value(v, format);
}

std::string shell_quote_arg(const std::string &s) { return shell_quote_one(s); }

bool template_has_fields(std::string_view t) {
    for (std::size_t i = 0; i < t.size(); ++i) {
        if (t[i] != '%') continue;
        if (i + 1 < t.size() && t[i + 1] == '%') {
            ++i;
            continue;
        }
        if (i + 1 >= t.size() || t[i + 1] != '(') continue;
        std::size_t close = t.find(')', i + 2);
        if (close == std::string_view::npos) return false;
        std::size_t j = close + 1;
        while (j < t.size() && t[j] && std::strchr("#0- +", t[j])) ++j;
        while (j < t.size() && std::isdigit(static_cast<unsigned char>(t[j]))) ++j;
        if (j < t.size() && t[j] == '.') {
            std::size_t k = j + 1;
            while (k < t.size() && std::isdigit(static_cast<unsigned char>(t[k]))) ++k;
            if (k > j + 1) j = k;
        }
        auto is_type = [&](std::size_t k) { return k < t.size() && t[k] && std::strchr("diouxXeEfFgGcrsaljhqBUDS", t[k]); };
        if (j < t.size() && t[j] && std::strchr("hlL", t[j]) && is_type(j + 1)) ++j;
        if (is_type(j) && close > i + 2) return true;
    }
    return false;
}

std::string evaluate_template(std::string_view tmpl, const Value &info_in, const TemplateOptions &options) {
    Value info = info_in;
    const Value *duration = info.find("duration");
    std::optional<double> seconds;
    if (duration && duration->is_number()) seconds = duration->as_double();
    if (seconds && std::isfinite(*seconds) && std::fabs(*seconds) < 1e15) {
        info.set("duration_string", Value::string(format_seconds(*seconds, options.sanitize ? "-" : ":")));
    } else {
        info.erase("duration_string");
    }
    const Value *resolution = info.find("resolution");
    if (!resolution || resolution->is_null()) {
        const Value *vcodec = info.find("vcodec");
        const Value *acodec = info.find("acodec");
        const Value *width = info.find("width");
        const Value *height = info.find("height");
        auto positive = [](const Value *v) { return v && v->is_number() && v->as_double() != 0; };
        std::optional<std::string> res;
        if (vcodec && vcodec->is_string() && vcodec->as_string() == "none" &&
            !(acodec && acodec->is_string() && acodec->as_string() == "none")) {
            res = "audio only";
        } else if (positive(width) && positive(height)) {
            res = std::to_string(width->as_int()) + "x" + std::to_string(height->as_int());
        } else if (positive(height)) {
            res = python_str(*height) + "p";
        } else if (positive(width)) {
            res = std::to_string(width->as_int()) + "x?";
        }
        if (res) info.set("resolution", Value::string(*res));
    }
    Evaluator evaluator(info, options);
    return evaluator.run(tmpl);
}

}  // namespace mmrl
