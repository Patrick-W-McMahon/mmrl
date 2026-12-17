/*
 * TTML (DFXP) subtitles to SRT, giving the same text as yt-dlp's
 * utils.dfxp2srt: the same paragraphs, numbering, time codes and the
 * <b>, <i>, <u> and <font> tags it makes from TTML styling.
 */
#include "ffmpeg.hpp"
#include "xml.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace mmrl {
namespace pp {
namespace {

const char kTtml[] = "http://www.w3.org/ns/ttml";
const char kStyling[] = "http://www.w3.org/ns/ttml#styling";
const char kXml[] = "http://www.w3.org/XML/1998/namespace";

/* yt-dlp's SUPPORTED_STYLING, which is also sorted order. */
const char *const kStyles[] = {"color", "fontFamily", "fontSize", "fontStyle", "fontWeight", "textDecoration"};

using Style = std::map<std::string, std::string>; /* Sorted by name, as sorted(style.items()). */

void replace_all(std::string &s, const std::string &from, const std::string &to) {
    for (std::size_t pos = 0; (pos = s.find(from, pos)) != std::string::npos; pos += to.size()) s.replace(pos, from.size(), to);
}

const std::string *attr(const xml::Element &e, const std::string &key) { return e.attribute(key); }

/* Element.get(key) as a truthy value: missing or empty is false. */
std::optional<std::string> truthy_attr(const xml::Element &e, const std::string &key) {
    const std::string *v = attr(e, key);
    if (!v || v->empty()) return std::nullopt;
    return *v;
}

/* Element.findall('.//{ns}name'): all descendants in document order. */
void descendants(const xml::Element &e, const std::string &ns, const std::string &name, std::vector<const xml::Element *> &out) {
    for (const auto &child : e.children) {
        if (child->ns == ns && child->name == name) out.push_back(child.get());
        descendants(*child, ns, name, out);
    }
}

const xml::Element *first_descendant(const xml::Element &e, const std::string &ns, const std::string &name) {
    std::vector<const xml::Element *> all;
    descendants(e, ns, name, all);
    return all.empty() ? nullptr : all.front();
}

bool all_digits(const std::string &s, std::size_t from, std::size_t to) {
    if (from >= to) return false;
    for (std::size_t i = from; i < to; ++i) {
        if (s[i] < '0' || s[i] > '9') return false;
    }
    return true;
}

/* NUMBER_RE: \d+(?:\.\d+)? over s[from, to). */
bool is_number(const std::string &s, std::size_t from, std::size_t to) {
    std::size_t dot = s.find('.', from);
    if (dot == std::string::npos || dot >= to) return all_digits(s, from, to);
    return all_digits(s, from, dot) && all_digits(s, dot + 1, to);
}

double to_double(const std::string &s) { return std::strtod(s.c_str(), nullptr); }

/* yt-dlp's parse_dfxp_time_expr. Python's '$' also matches before one final newline. */
std::optional<double> parse_time(const std::string *expr) {
    if (!expr || expr->empty()) return std::nullopt;
    std::string s = *expr;
    if (!s.empty() && s.back() == '\n') s.pop_back();
    std::size_t end = s.size();
    if (end && s[end - 1] == 's' && is_number(s, 0, end - 1)) return to_double(s.substr(0, end - 1));
    if (is_number(s, 0, end)) return to_double(s);
    /* (\d+):(\d\d):(\d\d(?:(?:\.|:)\d+)?) */
    std::size_t c1 = s.find(':');
    if (c1 == std::string::npos || !all_digits(s, 0, c1)) return std::nullopt;
    if (s.size() < c1 + 6 || s[c1 + 3] != ':' || !all_digits(s, c1 + 1, c1 + 3) || !all_digits(s, c1 + 4, c1 + 6)) return std::nullopt;
    std::size_t rest = c1 + 6;
    std::string seconds = s.substr(c1 + 4, 2);
    if (rest < s.size()) {
        if ((s[rest] != '.' && s[rest] != ':') || !all_digits(s, rest + 1, s.size())) return std::nullopt;
        seconds += "." + s.substr(rest + 1);
    }
    if (c1 > 15) return std::nullopt; /* Hours too large to be a real time. */
    long long hours = std::stoll(s.substr(0, c1));
    long long minutes = std::stoll(s.substr(c1 + 1, 2));
    return static_cast<double>(3600 * hours + 60 * minutes) + to_double(seconds);
}

/* Python's divmod for non-negative floats. */
std::pair<double, double> py_divmod(double a, double b) {
    double mod = std::fmod(a, b);
    double div = (a - mod) / b;
    if (mod && ((b < 0) != (mod < 0))) {
        mod += b;
        div -= 1.0;
    }
    double floordiv;
    if (div) {
        floordiv = std::floor(div);
        if (div - floordiv > 0.5) floordiv += 1.0;
    } else {
        floordiv = std::copysign(0.0, a / b);
    }
    return {floordiv, mod};
}

/* srt_subtitles_timecode: '%02d:%02d:%02d,%03d' % timetuple_from_msec(seconds * 1000). */
std::string srt_timecode(double seconds) {
    auto [secs, msec] = py_divmod(seconds * 1000, 1000);
    auto [mins, s] = py_divmod(secs, 60);
    auto [hrs, m] = py_divmod(mins, 60);
    char buf[96];
    std::snprintf(buf, sizeof buf, "%02lld:%02lld:%02lld,%03lld", static_cast<long long>(hrs), static_cast<long long>(m),
                  static_cast<long long>(s), static_cast<long long>(msec));
    return buf;
}

/* Python's str.strip() on UTF-8: the characters for which str.isspace() is true. */
std::size_t space_at(const std::string &s, std::size_t i) {
    unsigned char c = static_cast<unsigned char>(s[i]);
    if (c == ' ' || (c >= 0x09 && c <= 0x0D) || (c >= 0x1C && c <= 0x1F)) return 1;
    auto starts = [&](const char *seq) { return s.compare(i, std::char_traits<char>::length(seq), seq) == 0; };
    static const char *const two[] = {"\xC2\x85", "\xC2\xA0"};
    for (const char *t : two) {
        if (starts(t)) return 2;
    }
    static const char *const three[] = {"\xE1\x9A\x80", "\xE2\x80\xA8", "\xE2\x80\xA9", "\xE2\x80\xAF", "\xE2\x81\x9F", "\xE3\x80\x80"};
    for (const char *t : three) {
        if (starts(t)) return 3;
    }
    if (i + 2 < s.size() && c == 0xE2 && static_cast<unsigned char>(s[i + 1]) == 0x80) {
        unsigned char d = static_cast<unsigned char>(s[i + 2]);
        if (d >= 0x80 && d <= 0x8A) return 3;
    }
    return 0;
}

std::string py_strip(const std::string &s) {
    std::size_t begin = 0;
    while (begin < s.size()) {
        std::size_t n = space_at(s, begin);
        if (!n) break;
        begin += n;
    }
    std::size_t end = s.size();
    while (end > begin) {
        /* Step back over one UTF-8 character. */
        std::size_t start = end - 1;
        while (start > begin && (static_cast<unsigned char>(s[start]) & 0xC0) == 0x80) --start;
        if (space_at(s, start) != end - start) break;
        end = start;
    }
    return s.substr(begin, end - begin);
}

/*
 * yt-dlp's TTMLPElementParser. Its stacks are class attributes, shared by
 * every paragraph of one file, so a style that closed no tag stays applied
 * to the paragraphs after it; this state is shared the same way.
 */
struct ParserState {
    std::vector<std::vector<std::string>> unclosed;
    std::vector<Style> applied;
};

class ParagraphParser {
public:
    ParagraphParser(ParserState &state, const std::map<std::string, Style> &styles, const Style &default_style)
        : st_(state), styles_(styles), default_style_(default_style) {}

    void walk(const xml::Element &e) {
        start(e);
        out_ += e.text;
        for (const auto &child : e.children) {
            walk(*child);
            out_ += child->tail;
        }
        end(e);
    }

    std::string close() const { return py_strip(out_); }

private:
    static bool is_br(const xml::Element &e) { return e.name == "br" && (e.ns == kTtml || e.ns.empty()); }

    void start(const xml::Element &e) {
        if (is_br(e)) {
            out_ += '\n';
            return;
        }
        std::vector<std::string> unclosed;
        Style style;
        if (!default_style_.empty()) {
            for (const auto &kv : default_style_) style[kv.first] = kv.second;
        }
        if (auto id = truthy_attr(e, "style")) {
            auto it = styles_.find(*id);
            if (it != styles_.end()) {
                for (const auto &kv : it->second) style[kv.first] = kv.second;
            }
        }
        for (const char *prop : kStyles) {
            if (auto v = truthy_attr(e, std::string("{") + kStyling + "}" + prop)) style[prop] = *v;
        }
        if (!style.empty()) {
            std::string font;
            for (const auto &[k, v] : style) {
                if (!st_.applied.empty()) {
                    auto it = st_.applied.back().find(k);
                    if (it != st_.applied.back().end() && it->second == v) continue;
                }
                if (k == "color") {
                    font += " color=\"" + v + "\"";
                } else if (k == "fontSize") {
                    font += " size=\"" + v + "\"";
                } else if (k == "fontFamily") {
                    font += " face=\"" + v + "\"";
                } else if (k == "fontWeight" && v == "bold") {
                    out_ += "<b>";
                    unclosed.push_back("b");
                } else if (k == "fontStyle" && v == "italic") {
                    out_ += "<i>";
                    unclosed.push_back("i");
                } else if (k == "textDecoration" && v == "underline") {
                    out_ += "<u>";
                    unclosed.push_back("u");
                }
            }
            if (!font.empty()) {
                out_ += "<font" + font + ">";
                unclosed.push_back("font");
            }
            Style applied;
            if (!st_.applied.empty()) applied = st_.applied.back();
            for (const auto &kv : style) applied[kv.first] = kv.second;
            st_.applied.push_back(std::move(applied));
        }
        st_.unclosed.push_back(std::move(unclosed));
    }

    void end(const xml::Element &e) {
        if (is_br(e)) return;
        std::vector<std::string> unclosed = std::move(st_.unclosed.back());
        st_.unclosed.pop_back();
        for (auto it = unclosed.rbegin(); it != unclosed.rend(); ++it) out_ += "</" + *it + ">";
        if (!unclosed.empty() && !st_.applied.empty()) st_.applied.pop_back();
    }

    ParserState &st_;
    const std::map<std::string, Style> &styles_;
    const Style &default_style_;
    std::string out_;
};

}  // namespace

std::string dfxp2srt(std::string data) {
    replace_all(data, "encoding='UTF-16'", "encoding='UTF-8'");
    for (const char *ns : {"http://www.w3.org/2004/11/ttaf1", "http://www.w3.org/2006/04/ttaf1", "http://www.w3.org/2006/10/ttaf1"}) {
        replace_all(data, ns, kTtml);
    }
    replace_all(data, "http://www.w3.org/ns/ttml#style", kStyling);

    std::unique_ptr<xml::Element> root;
    try {
        root = xml::parse(data);
    } catch (const std::runtime_error &e) {
        throw PostProcessingError{std::string("Invalid dfxp/TTML subtitle: ") + e.what()};
    }
    const xml::Element &dfxp = *root;

    std::vector<const xml::Element *> paras;
    descendants(dfxp, kTtml, "p", paras);
    if (paras.empty()) descendants(dfxp, "", "p", paras);
    if (paras.empty()) throw PostProcessingError{"Invalid dfxp/TTML subtitle"};

    std::map<std::string, Style> styles;
    std::vector<const xml::Element *> style_elements;
    descendants(dfxp, kTtml, "style", style_elements);
    /*
     * yt-dlp goes round again while a style names a parent it hasn't seen,
     * and never stops when the parent doesn't exist; this stops once a
     * pass changes nothing.
     */
    for (int pass = 0;; ++pass) {
        bool repeat = false;
        const std::map<std::string, Style> before = styles;
        for (const xml::Element *style : style_elements) {
            std::optional<std::string> id = truthy_attr(*style, "id");
            if (!id) id = truthy_attr(*style, std::string("{") + kXml + "}id");
            if (!id) continue;
            if (auto parent = truthy_attr(*style, "style")) {
                auto it = styles.find(*parent);
                if (it == styles.end()) {
                    repeat = true;
                    continue;
                }
                Style copy = it->second;
                styles[*id] = std::move(copy);
            }
            for (const char *prop : kStyles) {
                if (auto v = truthy_attr(*style, std::string("{") + kStyling + "}" + prop)) styles[*id][prop] = *v;
            }
        }
        if (!repeat || (pass > 0 && styles == before)) break;
    }

    Style default_style;
    for (const char *p : {"body", "div"}) {
        const xml::Element *ele = first_descendant(dfxp, kTtml, p);
        if (!ele) ele = first_descendant(dfxp, "", p);
        if (!ele) continue;
        const std::string *sid = attr(*ele, "style");
        if (!sid) continue;
        auto it = styles.find(*sid);
        if (it == styles.end() || it->second.empty()) continue;
        for (const auto &kv : it->second) default_style[kv.first] = kv.second;
    }

    ParserState state;
    std::string out;
    long long index = 0;
    for (const xml::Element *para : paras) {
        ++index;
        std::optional<double> begin = parse_time(attr(*para, "begin"));
        std::optional<double> end = parse_time(attr(*para, "end"));
        std::optional<double> dur = parse_time(attr(*para, "dur"));
        if (!begin) continue;
        if (!end || *end == 0.0) {
            if (!dur || *dur == 0.0) continue;
            end = *begin + *dur;
        }
        ParagraphParser parser(state, styles, default_style);
        parser.walk(*para);
        out += std::to_string(index) + "\n" + srt_timecode(*begin) + " --> " + srt_timecode(*end) + "\n" + parser.close() + "\n\n";
    }
    return out;
}

}  // namespace pp
}  // namespace mmrl
