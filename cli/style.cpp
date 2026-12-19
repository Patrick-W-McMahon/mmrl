#include "style.hpp"

#include <algorithm>
#include <cctype>
#include <map>
#include <stdexcept>
#include <vector>

namespace mmrl::cli {

namespace {

const std::map<std::string, char> &colors() {
    static const std::map<std::string, char> m{{"BLACK", '0'}, {"RED", '1'},    {"GREEN", '2'}, {"YELLOW", '3'},
                                               {"BLUE", '4'},  {"PURPLE", '5'}, {"CYAN", '6'},  {"WHITE", '7'}};
    return m;
}

const std::map<std::string, char> &text_styles() {
    static const std::map<std::string, char> m{{"NORMAL", '0'}, {"BOLD", '1'}, {"UNDERLINED", '4'}};
    return m;
}

std::string upper(std::string s) {
    for (char &c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

/* Python's str.split(): runs of whitespace. */
std::vector<std::string> words(const std::string &s) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : s) {
        if (std::isspace(static_cast<unsigned char>(c))) {
            if (!cur.empty()) out.push_back(cur);
            cur.clear();
        } else {
            cur += c;
        }
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}

std::string replace_all(std::string s, const std::string &from, const std::string &to) {
    for (std::size_t pos = 0; (pos = s.find(from, pos)) != std::string::npos; pos += to.size()) s.replace(pos, from.size(), to);
    return s;
}

const char *const kReset = "\x1b[0m";

} // namespace

ColorAllow color_allow(const std::string &policy, bool terminal, const std::optional<std::string> &term, bool no_color) {
    if (policy == "always") return ColorAllow::On;
    if (policy == "never") return ColorAllow::Off;
    if (policy == "no_color") return ColorAllow::NoColor;
    /* auto, auto-tty and no_color-tty: by the terminal. */
    bool off = no_color;
    if (policy == "auto-tty" || policy == "no_color-tty") off = policy.rfind("no_color", 0) == 0;
    const bool term_allows = !term || upper(*term) != "DUMB";
    if (term_allows && terminal) return off ? ColorAllow::NoColor : ColorAllow::On;
    return ColorAllow::Off;
}

std::string format_text(const std::string &text, const std::string &format) {
    const std::string f = upper(format);
    std::vector<std::string> tokens = words(f);
    auto bad = [&](const std::string &why) { throw std::invalid_argument(why + " in '" + f + "'"); };

    std::string bg;
    if (std::find(tokens.begin(), tokens.end(), "ON") != tokens.end()) {
        if (tokens.back() == "ON") bad("Empty background format specified");
        auto c = colors().find(tokens.back());
        if (c == colors().end()) bad(tokens.back() + " must be a color");
        tokens.pop_back();
        std::string code = std::string("4") + c->second;
        if (tokens.back() == "LIGHT") {
            code = std::string("0;10") + c->second;
            tokens.pop_back();
        }
        if (tokens.back() != "ON") bad("Invalid background format");
        tokens.pop_back();
        bg = "\x1b[" + code + "m";
    }

    std::string fg;
    if (!tokens.empty()) {
        auto c = colors().find(tokens.back());
        if (c == colors().end()) bad(tokens.back() + " must be a color");
        tokens.pop_back();
        std::string code = std::string("3") + c->second;
        if (!tokens.empty() && tokens.back() == "LIGHT") {
            code = std::string("9") + c->second;
            tokens.pop_back();
        }
        char style = '0';
        if (!tokens.empty()) {
            auto s = text_styles().find(tokens.back());
            if (s != text_styles().end()) {
                style = s->second;
                tokens.pop_back();
            }
        }
        if (!tokens.empty()) bad("Invalid format");
        fg = std::string("\x1b[") + style + ";" + code + "m";
    }

    if (fg.empty() && bg.empty()) return text;
    /* A colored piece inside the text goes back to this color where it ends. */
    return fg + bg + replace_all(text, kReset, fg + bg) + kReset;
}

std::string remove_terminal_sequences(const std::string &text) {
    /* Python's re.sub('\033\\[[^m]+m', '', text). */
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size();) {
        if (text[i] == '\x1b' && i + 2 < text.size() && text[i + 1] == '[' && text[i + 2] != 'm') {
            std::size_t m = text.find('m', i + 2);
            if (m != std::string::npos) {
                i = m + 1;
                continue;
            }
        }
        out += text[i++];
    }
    return out;
}

namespace {

/* Python's codecs.lookup spelling: lower case, with "-" and " " as "_". */
std::string codec_name(const std::string &name) {
    std::string out;
    for (char c : name) {
        if (c == '-' || c == ' ') out += '_';
        else out += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

/* Windows-1252's 0x80 to 0x9F; 0 where it has no character. */
const char32_t kCp1252High[32] = {0x20AC, 0,      0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160,
                                  0x2039, 0x0152, 0,      0x017D, 0,      0,      0x2018, 0x2019, 0x201C, 0x201D, 0x2022,
                                  0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0,      0x017E, 0x0178};

/* The byte for a code point, or -1 when the encoding has none. */
int encode_char(char32_t cp, OutputEncoding encoding) {
    if (cp < 0x80) return static_cast<int>(cp);
    if (encoding == OutputEncoding::Ascii) return -1;
    if (encoding == OutputEncoding::Latin1) return cp < 0x100 ? static_cast<int>(cp) : -1;
    if (cp >= 0xA0 && cp < 0x100) return static_cast<int>(cp);
    for (int i = 0; i < 32; ++i)
        if (kCp1252High[i] && kCp1252High[i] == cp) return 0x80 + i;
    return -1;
}

/* Calls f for each code point of UTF-8 text, with -1 for a byte that starts none (Python's surrogateescape). */
template <typename F>
void each_code_point(const std::string &s, F f) {
    for (std::size_t i = 0; i < s.size();) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        std::size_t n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
        char32_t cp = n == 1 ? c : n == 2 ? (c & 0x1F) : n == 3 ? (c & 0x0F) : (c & 0x07);
        bool ok = n != 0 && i + n <= s.size();
        for (std::size_t k = 1; ok && k < n; ++k) {
            const unsigned char d = static_cast<unsigned char>(s[i + k]);
            if ((d & 0xC0) != 0x80) ok = false;
            else cp = (cp << 6) | (d & 0x3F);
        }
        if (!ok) {
            f(static_cast<char32_t>(-1));
            ++i;
            continue;
        }
        f(cp);
        i += n;
    }
}

} // namespace

std::optional<OutputEncoding> output_encoding(const std::string &name) {
    const std::string n = codec_name(name);
    for (const char *a : {"utf_8", "utf8", "u8", "utf", "cp65001", "utf8_ucs2", "utf8_ucs4"})
        if (n == a) return OutputEncoding::Utf8;
    for (const char *a : {"ascii", "us_ascii", "646", "us", "ansi_x3.4_1968", "ansi_x3_4_1968", "ansi_x3.4_1986", "cp367", "csascii",
                          "ibm367", "iso646_us", "iso_646.irv_1991", "iso_ir_6"})
        if (n == a) return OutputEncoding::Ascii;
    for (const char *a : {"latin_1", "latin1", "latin", "l1", "iso8859_1", "iso_8859_1", "iso_8859_1_1987", "8859", "cp819",
                          "ibm819", "iso_ir_100", "csisolatin1"})
        if (n == a) return OutputEncoding::Latin1;
    for (const char *a : {"cp1252", "windows_1252", "1252"})
        if (n == a) return OutputEncoding::Cp1252;
    return std::nullopt;
}

std::string encode_text(const std::string &utf8, OutputEncoding encoding) {
    if (encoding == OutputEncoding::Utf8) return utf8;
    std::string out;
    out.reserve(utf8.size());
    each_code_point(utf8, [&](char32_t cp) {
        if (cp == static_cast<char32_t>(-1)) return;
        const int b = encode_char(cp, encoding);
        if (b >= 0) out += static_cast<char>(b);
    });
    return out;
}

bool can_encode(const std::string &utf8, OutputEncoding encoding) {
    if (encoding == OutputEncoding::Utf8) return true;
    bool ok = true;
    each_code_point(utf8, [&](char32_t cp) {
        if (cp == static_cast<char32_t>(-1) || encode_char(cp, encoding) < 0) ok = false;
    });
    return ok;
}

std::string TextStyle::operator()(const std::string &text, const char *format, const std::optional<std::string> &fallback,
                                  bool test_encoding) const {
    std::string t = text;
    if (test_encoding && !can_encode(t, encoding)) {
        /* Python drops what the encoding can't write; text that lost something gives way to the fallback. */
        if (fallback) t = *fallback;
    }
    if (allow == ColorAllow::On) return format_text(t, format);
    return fallback ? *fallback : t;
}

} // namespace mmrl::cli
