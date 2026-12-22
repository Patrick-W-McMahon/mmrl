/*
 * Format selection, following yt-dlp's -f language: "best", "bv*+ba/b",
 * "(mp4,webm)[height<480]", "137+140", "ba[ext=m4a]/ba", "b.2", "all",
 * "mergeall" and the rest of it.
 */
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <regex>
#include <set>
#include <string>
#include <vector>

#include "format_select.hpp"
#include "internal.hpp"

namespace mmrl {
namespace {

constexpr std::size_t kMaxSpec = 4096;
constexpr int kMaxDepth = 64;
constexpr std::size_t kMaxResults = 10000;

[[noreturn]] void syntax_error(const std::string &what) {
    throw Error(MMRL_ERR_INVALID_ARGUMENT, "invalid format selector: " + what);
}

std::string lower(std::string s) {
    for (char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

/* ---- Tokens ---- */

struct Token {
    enum Kind { Name, Op, Filter } kind;
    std::string text; /* The name, the operator, or the filter without its brackets. */
};

/*
 * yt-dlp tokenizes with Python's tokenizer and joins everything that is not
 * one of / + , ( ) [ ] into names, dropping spaces. Filters keep their text.
 */
std::vector<Token> tokenize(const std::string &spec) {
    std::vector<Token> tokens;
    std::string name;
    int depth = 0;
    auto flush = [&] {
        if (!name.empty()) tokens.push_back({Token::Name, name});
        name.clear();
    };
    for (std::size_t i = 0; i < spec.size(); ++i) {
        char c = spec[i];
        if (c == '/' || c == '+' || c == ',' || c == '(' || c == ')') {
            flush();
            if (c == '(') ++depth;
            if (c == ')' && --depth < 0) syntax_error("unmatched \")\"");
            tokens.push_back({Token::Op, std::string(1, c)});
        } else if (c == '[') {
            flush();
            std::string filter;
            char quote = 0;
            std::size_t j = i + 1;
            for (; j < spec.size(); ++j) {
                char d = spec[j];
                if (quote) {
                    if (d == '\\' && j + 1 < spec.size()) {
                        filter += d;
                        filter += spec[++j];
                        continue;
                    }
                    if (d == quote) quote = 0;
                } else if (d == '"' || d == '\'') {
                    quote = d;
                } else if (d == ']') {
                    break;
                }
                filter += d;
            }
            if (j >= spec.size()) syntax_error("missing \"]\"");
            tokens.push_back({Token::Filter, filter});
            i = j;
        } else if (c == ']') {
            syntax_error("unmatched \"]\"");
        } else if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            continue;
        } else {
            name += c;
        }
    }
    flush();
    if (depth != 0) syntax_error("missing \")\"");
    return tokens;
}

/* ---- Syntax tree ---- */

struct Node {
    enum Kind { Single, PickFirst, Merge, Group } kind = Single;
    std::string spec;                /* Single */
    std::unique_ptr<Node> first;     /* PickFirst, Merge */
    std::vector<Node> rest;          /* PickFirst, Merge: the second part; Group: its contents */
    std::vector<std::string> filters;
};

class Parser {
public:
    explicit Parser(std::vector<Token> tokens) : tokens_(std::move(tokens)) {}

    std::vector<Node> parse(bool inside_merge, bool inside_choice, bool inside_group, int depth = 0) {
        if (depth > kMaxDepth) syntax_error("nested too deeply");
        std::vector<Node> selectors;
        std::optional<Node> current;
        while (pos_ < tokens_.size()) {
            const Token &tok = tokens_[pos_++];
            if (tok.kind == Token::Name) {
                if (current) syntax_error("unexpected \"" + tok.text + "\"");
                current.emplace();
                current->spec = tok.text;
                continue;
            }
            if (tok.kind == Token::Filter) {
                if (!current) {
                    current.emplace();
                    current->spec = "best";
                }
                current->filters.push_back(tok.text);
                continue;
            }
            const std::string &op = tok.text;
            if (op == ")") {
                if (!inside_group) --pos_;
                break;
            }
            if (inside_merge && (op == "/" || op == ",")) {
                --pos_;
                break;
            }
            if (inside_choice && op == ",") {
                --pos_;
                break;
            }
            if (op == ",") {
                if (!current) syntax_error("\",\" must follow a format selector");
                selectors.push_back(std::move(*current));
                current.reset();
            } else if (op == "/") {
                if (!current) syntax_error("\"/\" must follow a format selector");
                Node n;
                n.kind = Node::PickFirst;
                n.first = std::make_unique<Node>(std::move(*current));
                n.rest = parse(false, true, false, depth + 1);
                current = std::move(n);
            } else if (op == "(") {
                if (current) syntax_error("unexpected \"(\"");
                Node n;
                n.kind = Node::Group;
                n.rest = parse(false, false, true, depth + 1);
                current = std::move(n);
            } else if (op == "+") {
                if (!current) syntax_error("unexpected \"+\"");
                Node n;
                n.kind = Node::Merge;
                n.first = std::make_unique<Node>(std::move(*current));
                n.rest = parse(true, false, false, depth + 1);
                if (n.rest.empty()) syntax_error("expected a selector after \"+\"");
                current = std::move(n);
            }
        }
        if (current) selectors.push_back(std::move(*current));
        return selectors;
    }

private:
    std::vector<Token> tokens_;
    std::size_t pos_ = 0;
};

/* ---- Filters ---- */

/* yt-dlp's parse_filesize units, for values such as 50M, 1.5GiB or 500k. */
std::optional<double> unit_multiplier(const std::string &unit) {
    if (unit == "B" || unit == "b") return 1.0;
    static const std::string prefixes = "KMGTPEZY";
    if (unit.size() < 2 || unit.size() > 3) return std::nullopt;
    char p = unit[0];
    std::size_t power = prefixes.find(static_cast<char>(std::toupper(static_cast<unsigned char>(p))));
    if (power == std::string::npos) return std::nullopt;
    double k = static_cast<double>(power + 1);
    bool upper = std::isupper(static_cast<unsigned char>(p)) != 0;
    std::string tail = unit.substr(1);
    if (tail == "iB" && upper) return std::pow(1024.0, k);
    if (tail == "B") return upper ? std::pow(1000.0, k) : std::pow(1024.0, k);
    if (tail == "b") return std::pow(1000.0, k);
    return std::nullopt;
}

bool word_char(char c) {
    unsigned char u = static_cast<unsigned char>(c);
    return std::isalnum(u) || c == '_' || u >= 0x80;
}

bool key_char(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '.' || c == '-'; }

std::string number_text(double d) {
    if (std::floor(d) == d && std::fabs(d) < 1e15) return std::to_string(static_cast<long long>(d));
    std::string out;
    write_json(Value::number(d), out);
    return out;
}

using FormatTest = std::function<bool(const Value &)>;

struct Cursor {
    const std::string &s;
    std::size_t i = 0;
    void spaces() {
        while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
    }
    bool eat(const char *t) {
        std::size_t n = std::char_traits<char>::length(t);
        if (s.compare(i, n, t) == 0) {
            i += n;
            return true;
        }
        return false;
    }
    bool done() const { return i >= s.size(); }
};

std::optional<FormatTest> numeric_filter(const std::string &spec) {
    Cursor c{spec};
    c.spaces();
    std::size_t k = c.i;
    while (!c.done() && key_char(spec[c.i])) ++c.i;
    if (c.i == k) return std::nullopt;
    std::string key = spec.substr(k, c.i - k);
    c.spaces();
    std::string op;
    for (const char *candidate : {"<=", ">=", "!=", "<", ">", "="}) {
        if (c.eat(candidate)) {
            op = candidate;
            break;
        }
    }
    if (op.empty()) return std::nullopt;
    std::size_t before = c.i;
    c.spaces();
    bool none_inclusive = c.eat("?");
    if (!none_inclusive) c.i = before;
    c.spaces();
    std::size_t v = c.i;
    while (!c.done() && (std::isdigit(static_cast<unsigned char>(spec[c.i])) || spec[c.i] == '.')) ++c.i;
    if (c.i == v) return std::nullopt;
    std::string digits = spec.substr(v, c.i - v);
    std::size_t u = c.i;
    if (!c.done() && std::string("kKmMgGtTpPeEzZyY").find(spec[c.i]) != std::string::npos) {
        ++c.i;
        if (!c.done() && spec[c.i] == 'i') ++c.i;
        if (!c.done() && (spec[c.i] == 'B' || spec[c.i] == 'b')) ++c.i;
    }
    std::string unit = spec.substr(u, c.i - u);
    std::string value_text = spec.substr(v, c.i - v);
    c.spaces();
    if (!c.done()) return std::nullopt;

    char *end = nullptr;
    double number = std::strtod(digits.c_str(), &end);
    if (end != digits.c_str() + digits.size() || std::count(digits.begin(), digits.end(), '.') > 1) {
        syntax_error("invalid value \"" + value_text + "\" in \"" + spec + "\"");
    }
    if (!unit.empty()) {
        std::optional<double> mult = unit_multiplier(unit);
        if (!mult) mult = unit_multiplier(unit + "B");
        if (!mult) syntax_error("invalid value \"" + value_text + "\" in \"" + spec + "\"");
        number = std::floor(number * *mult);
    }
    return FormatTest([key, op, number, none_inclusive, value_text](const Value &f) {
        const Value *actual = f.find(key);
        if (!actual || actual->is_null()) return none_inclusive;
        if (actual->is_string()) {
            /* A text field compared with a number, such as [format_id=22], compares the text. */
            if (op == "=") return actual->as_string() == value_text;
            if (op == "!=") return actual->as_string() != value_text;
            return false;
        }
        double a = actual->type() == Value::Type::Bool ? (actual->as_bool() ? 1.0 : 0.0) : actual->as_double();
        if (!actual->is_number() && actual->type() != Value::Type::Bool) return false;
        if (op == "<") return a < number;
        if (op == "<=") return a <= number;
        if (op == ">") return a > number;
        if (op == ">=") return a >= number;
        if (op == "=") return a == number;
        return a != number;
    });
}

std::optional<FormatTest> string_filter(const std::string &spec) {
    Cursor c{spec};
    c.spaces();
    std::size_t k = c.i;
    while (!c.done() && key_char(spec[c.i])) ++c.i;
    if (c.i == k) return std::nullopt;
    std::string key = spec.substr(k, c.i - k);
    c.spaces();
    bool negate = false;
    if (!c.done() && spec[c.i] == '!') {
        negate = true;
        ++c.i;
        c.spaces();
    }
    std::string op;
    for (const char *candidate : {"^=", "$=", "*=", "~=", "="}) {
        if (c.eat(candidate)) {
            op = candidate;
            break;
        }
    }
    if (op.empty()) return std::nullopt;
    c.spaces();
    bool none_inclusive = false;
    if (c.eat("?")) {
        none_inclusive = true;
        c.spaces();
    }
    std::string raw;
    if (!c.done() && (spec[c.i] == '"' || spec[c.i] == '\'')) {
        char quote = spec[c.i++];
        bool closed = false;
        while (!c.done()) {
            char d = spec[c.i++];
            if (d == '\\' && !c.done()) {
                raw += d;
                raw += spec[c.i++];
            } else if (d == quote) {
                closed = true;
                break;
            } else {
                raw += d;
            }
        }
        if (!closed || raw.empty()) return std::nullopt;
    } else {
        std::size_t v = c.i;
        while (!c.done() && (word_char(spec[c.i]) || spec[c.i] == '.' || spec[c.i] == '-')) ++c.i;
        if (c.i == v) return std::nullopt;
        raw = spec.substr(v, c.i - v);
    }
    c.spaces();
    if (!c.done()) return std::nullopt;

    std::shared_ptr<std::regex> re;
    std::string value;
    if (op == "~=") {
        if (raw.size() > 256) syntax_error("the pattern in \"" + spec + "\" is too long");
        try {
            re = std::make_shared<std::regex>(raw, std::regex::ECMAScript);
        } catch (const std::regex_error &) {
            syntax_error("invalid pattern in \"" + spec + "\"");
        }
    } else {
        for (std::size_t i = 0; i < raw.size(); ++i) {
            if (raw[i] == '\\' && i + 1 < raw.size() && (raw[i + 1] == '\\' || raw[i + 1] == '"' || raw[i + 1] == '\'')) ++i;
            value += raw[i];
        }
    }
    return FormatTest([key, op, value, re, negate, none_inclusive](const Value &f) {
        const Value *actual = f.find(key);
        if (!actual || actual->is_null()) return none_inclusive;
        std::string a;
        if (actual->is_string()) a = actual->as_string();
        else if (actual->is_number()) a = number_text(actual->as_double());
        else if (actual->type() == Value::Type::Bool) a = actual->as_bool() ? "True" : "False";
        else return false;
        bool result;
        if (op == "=") result = a == value;
        else if (op == "^=") result = a.compare(0, value.size(), value) == 0;
        else if (op == "$=") result = a.size() >= value.size() && a.compare(a.size() - value.size(), value.size(), value) == 0;
        else if (op == "*=") result = a.find(value) != std::string::npos;
        else result = std::regex_search(a, *re);
        return negate ? !result : result;
    });
}

FormatTest build_filter(const std::string &spec) {
    if (auto f = numeric_filter(spec)) return *f;
    if (auto f = string_filter(spec)) return *f;
    syntax_error("invalid filter \"[" + spec + "]\"");
}

/* ---- Evaluation ---- */

/* A candidate result: one format, or a merge of several. */
struct Pick {
    const Value *single = nullptr;          /* Points into the sorted list, or null for a merge. */
    std::shared_ptr<Value> merged;          /* The merged format. */
    std::vector<std::size_t> streams;       /* Sorted indexes. */
    const Value &format() const { return single ? *single : *merged; }
};

struct Context {
    std::vector<std::size_t> formats; /* Sorted indexes still in play, worst first. */
    bool has_merged_format = false;
    bool incomplete_formats = false;
};

using Selector = std::function<std::vector<Pick>(const Context &)>;

std::string codec_of(const Value &f, const char *key) {
    const Value *v = f.find(key);
    return v && v->is_string() ? v->as_string() : std::string();
}
bool has_video(const Value &f) { return codec_of(f, "vcodec") != "none"; }
bool has_audio(const Value &f) { return codec_of(f, "acodec") != "none"; }

const std::set<std::string> kAudioExts = {"aiff", "alac", "flac", "m4a", "mka", "mp3", "ogg", "opus", "wav"};
const std::set<std::string> kVideoExts = {"avi", "flv", "mkv", "mov", "mp4", "webm", "3gp"};

class Evaluator {
public:
    Evaluator(const std::vector<FormatEntry> &sorted, const SelectOptions &options) : sorted_(sorted), options_(options) {}

    Selector build_list(const std::vector<Node> &nodes) {
        std::vector<Selector> fs;
        for (const Node &n : nodes) fs.push_back(build(n));
        return [fs](const Context &ctx) {
            std::vector<Pick> out;
            for (const Selector &f : fs) {
                std::vector<Pick> picked = f(ctx);
                out.insert(out.end(), picked.begin(), picked.end());
                if (out.size() > kMaxResults) throw Error(MMRL_ERR_LIMIT, "the format selector picks too many formats");
            }
            return out;
        };
    }

private:
    const Value &fmt(std::size_t i) const { return sorted_[i].format; }

    /* yt-dlp's _check_formats inside the selector: whether format i may be picked, testing it when the mode asks. */
    bool works(std::size_t i) const {
        if (!options_.test || options_.check == SelectOptions::Check::None) return true;
        if (options_.check == SelectOptions::Check::Default) {
            const Value *t = fmt(i).find("__needs_testing");
            if (!(t && t->type() == Value::Type::Bool && t->as_bool())) return true;
        }
        return options_.test(i);
    }

    Pick single(std::size_t i) const {
        Pick p;
        p.single = &fmt(i);
        p.streams = {i};
        return p;
    }

    Selector build(const Node &node) {
        Selector inner;
        switch (node.kind) {
            case Node::Group: inner = build_list(node.rest); break;
            case Node::PickFirst: {
                Selector a = build(*node.first);
                Selector b = build_list(node.rest);
                inner = [a, b](const Context &ctx) {
                    std::vector<Pick> picked = a(ctx);
                    if (!picked.empty()) return picked;
                    return b(ctx);
                };
                break;
            }
            case Node::Merge: {
                Selector a = build(*node.first);
                Selector b = build_list(node.rest);
                inner = [this, a, b](const Context &ctx) {
                    std::vector<Pick> out;
                    std::vector<Pick> left = a(ctx), right = b(ctx);
                    for (const Pick &x : left) {
                        for (const Pick &y : right) {
                            if (std::optional<Pick> m = merge(x, y)) out.push_back(std::move(*m));
                            if (out.size() > kMaxResults) throw Error(MMRL_ERR_LIMIT, "the format selector picks too many formats");
                        }
                    }
                    return out;
                };
                break;
            }
            case Node::Single: inner = build_single(node.spec); break;
        }
        std::vector<FormatTest> filters;
        for (const std::string &f : node.filters) filters.push_back(build_filter(f));
        if (filters.empty()) return inner;
        return [this, inner, filters](const Context &ctx) {
            Context copy = ctx;
            for (const FormatTest &test : filters) {
                std::vector<std::size_t> kept;
                for (std::size_t i : copy.formats) {
                    if (test(fmt(i))) kept.push_back(i);
                }
                copy.formats = std::move(kept);
            }
            return inner(copy);
        };
    }

    Selector build_single(const std::string &spec) {
        if (spec == "all") {
            return [this](const Context &ctx) {
                std::vector<Pick> out;
                for (auto it = ctx.formats.rbegin(); it != ctx.formats.rend(); ++it) {
                    if (works(*it)) out.push_back(single(*it));
                }
                return out;
            };
        }
        if (spec == "mergeall") {
            return [this](const Context &ctx) {
                std::vector<std::size_t> playable;
                for (std::size_t i : ctx.formats) {
                    if ((has_video(fmt(i)) || has_audio(fmt(i))) && works(i)) playable.push_back(i);
                }
                std::vector<Pick> out;
                if (playable.empty()) return out;
                std::optional<Pick> merged = single(playable.back());
                for (std::size_t k = playable.size() - 1; k-- > 0 && merged;) merged = merge(*merged, single(playable[k]));
                if (merged) out.push_back(std::move(*merged));
                return out;
            };
        }

        std::function<bool(const Value &)> filter, separate_fallback;
        bool fallback = false, reverse = true;
        std::size_t index = 1;
        if (!parse_best_worst(spec, filter, fallback, reverse, index)) {
            if (kAudioExts.count(spec)) {
                filter = [spec](const Value &f) { return codec_of(f, "ext") == spec && has_audio(f); };
            } else if (kVideoExts.count(spec)) {
                filter = [spec](const Value &f) { return codec_of(f, "ext") == spec && has_audio(f) && has_video(f); };
                separate_fallback = [spec](const Value &f) { return codec_of(f, "ext") == spec && has_video(f); };
            } else if (spec == "mhtml") {
                filter = [spec](const Value &f) { return codec_of(f, "ext") == spec && !has_audio(f) && !has_video(f); };
            } else {
                filter = [spec](const Value &f) { return codec_of(f, "format_id") == spec; };
            }
        }
        return [this, filter, separate_fallback, fallback, reverse, index](const Context &ctx) {
            std::vector<std::size_t> matches;
            for (std::size_t i : ctx.formats) {
                if (filter(fmt(i))) matches.push_back(i);
            }
            if (matches.empty()) {
                if (fallback && ctx.incomplete_formats) {
                    for (std::size_t i : ctx.formats) {
                        if (has_video(fmt(i)) || has_audio(fmt(i))) matches.push_back(i);
                    }
                } else if (separate_fallback && !ctx.has_merged_format) {
                    for (std::size_t i : ctx.formats) {
                        if (separate_fallback(fmt(i))) matches.push_back(i);
                    }
                }
            }
            if (reverse) std::reverse(matches.begin(), matches.end());
            /* The index-th that works: formats are tested in this order only until it is found, as yt-dlp's LazyList does. */
            std::vector<Pick> out;
            std::size_t found = 0;
            for (std::size_t i : matches) {
                if (works(i) && ++found == index) {
                    out.push_back(single(i));
                    break;
                }
            }
            return out;
        };
    }

    /* best, worst, b, w with video/audio/v/a, "*" and ".N", as yt-dlp's regex reads them. */
    static bool parse_best_worst(const std::string &spec, std::function<bool(const Value &)> &filter, bool &fallback,
                                 bool &reverse, std::size_t &index) {
        for (const char *bw : {"best", "worst", "b", "w"}) {
            std::size_t n = std::char_traits<char>::length(bw);
            if (spec.compare(0, n, bw) != 0) continue;
            for (const char *type : {"video", "audio", "v", "a", ""}) {
                std::size_t t = std::char_traits<char>::length(type);
                if (spec.compare(n, t, type) != 0) continue;
                std::size_t i = n + t;
                bool modified = i < spec.size() && spec[i] == '*';
                if (modified) ++i;
                std::size_t idx = 1;
                if (i < spec.size()) {
                    if (spec[i] != '.' || i + 1 >= spec.size() || spec[i + 1] < '1' || spec[i + 1] > '9') continue;
                    std::string digits = spec.substr(i + 1);
                    if (!std::all_of(digits.begin(), digits.end(), [](char c) { return std::isdigit(static_cast<unsigned char>(c)) != 0; })) continue;
                    idx = digits.size() > 9 ? kMaxResults * 1000 : static_cast<std::size_t>(std::stoul(digits));
                }
                char kind = *type ? type[0] : 0;
                reverse = bw[0] == 'b';
                index = idx;
                fallback = !kind && !modified;
                std::function<bool(const Value &)> base;
                if (kind && modified) {
                    base = kind == 'v' ? std::function<bool(const Value &)>(has_video) : std::function<bool(const Value &)>(has_audio);
                } else if (kind) {
                    base = kind == 'v' ? std::function<bool(const Value &)>([](const Value &f) { return !has_audio(f); })
                                       : std::function<bool(const Value &)>([](const Value &f) { return !has_video(f); });
                } else if (!modified) {
                    base = [](const Value &f) { return has_video(f) && has_audio(f); };
                } else {
                    base = [](const Value &) { return true; };
                }
                filter = [base](const Value &f) { return base(f) && (has_video(f) || has_audio(f)); };
                return true;
            }
        }
        return false;
    }

    /* yt-dlp's _merge. */
    std::optional<Pick> merge(const Pick &a, const Pick &b) const {
        std::vector<std::size_t> info = a.streams;
        info.insert(info.end(), b.streams.begin(), b.streams.end());
        if (!options_.allow_multiple_video || !options_.allow_multiple_audio) {
            std::vector<std::size_t> kept;
            bool got_audio = false, got_video = false;
            for (std::size_t i : info) {
                const Value &f = fmt(i);
                if (!has_video(f) && !has_audio(f)) continue;
                bool drop = false;
                if (!options_.allow_multiple_audio && has_audio(f)) {
                    if (got_audio) drop = true;
                    got_audio = true;
                }
                if (!drop && !options_.allow_multiple_video && has_video(f)) {
                    if (got_video) drop = true;
                    got_video = true;
                }
                if (!drop) kept.push_back(i);
            }
            info = std::move(kept);
        }
        if (info.empty()) return std::nullopt;
        if (info.size() == 1) return single(info[0]);

        std::vector<const Value *> parts, video, audio;
        for (std::size_t i : info) {
            parts.push_back(&fmt(i));
            if (has_video(fmt(i))) video.push_back(&fmt(i));
            if (has_audio(fmt(i))) audio.push_back(&fmt(i));
        }
        std::vector<std::string> preferences = options_.merge_output;
        if (preferences.empty() && options_.prefer_free) preferences = {"webm", "mkv"};

        auto join = [&](const char *key, bool unique) {
            std::vector<std::string> seen;
            std::string out;
            for (const Value *f : parts) {
                const Value *v = f->find(key);
                if (!v || !v->is_string() || v->as_string().empty()) continue;
                if (unique && std::find(seen.begin(), seen.end(), v->as_string()) != seen.end()) continue;
                seen.push_back(v->as_string());
                if (!out.empty()) out += '+';
                out += v->as_string();
            }
            return out;
        };
        auto first_number = [](const Value *f, std::initializer_list<const char *> keys) -> double {
            for (const char *k : keys) {
                const Value *v = f->find(k);
                if (v && v->is_number()) return v->as_double();
            }
            return 0;
        };

        Value m = Value::object();
        Value requested = Value::array();
        for (const Value *f : parts) requested.push(*f);
        m.set("requested_formats", std::move(requested));
        m.set("format", Value::string(join("format", false)));
        m.set("format_id", Value::string(join("format_id", false)));
        m.set("ext", Value::string(compatible_ext(parts, preferences)));
        std::string protocols;
        for (const Value *f : parts) {
            if (!protocols.empty()) protocols += '+';
            protocols += codec_of(*f, "protocol");
        }
        m.set("protocol", Value::string(protocols));
        std::string language = join("language", true);
        m.set("language", language.empty() ? Value() : Value::string(language)); /* yt-dlp: "... or None". */
        std::string note = join("format_note", true);
        m.set("format_note", note.empty() ? Value() : Value::string(note));
        double size = 0, tbr = 0;
        bool whole_tbr = true; /* Python's sum keeps ints as ints. */
        for (const Value *f : parts) {
            size += first_number(f, {"filesize", "filesize_approx"});
            tbr += first_number(f, {"tbr", "vbr", "abr"});
            for (const char *key : {"tbr", "vbr", "abr"}) {
                const Value *v = f->find(key);
                if (!v || !v->is_number()) continue;
                if (v->type() != Value::Type::Int) whole_tbr = false;
                break;
            }
        }
        m.set("filesize_approx", size > 0 ? Value::integer(static_cast<std::int64_t>(size)) : Value());
        m.set("tbr", whole_tbr ? Value::integer(static_cast<std::int64_t>(tbr)) : Value::number(tbr));
        /* yt-dlp copies these with .get(), so a missing one becomes None. */
        auto copy = [&](const Value *from, const char *key) {
            const Value *v = from->find(key);
            m.set(key, v ? *v : Value());
        };
        if (video.size() == 1) {
            for (const char *key : {"width", "height", "resolution", "fps", "dynamic_range", "vcodec", "vbr", "stretched_ratio", "aspect_ratio"}) {
                copy(video[0], key);
            }
            /* yt-dlp: the_only_video.get('resolution') or format_resolution(the_only_video), whose default is
               "unknown" for a video stream with no size. */
            const Value *res = m.find("resolution");
            if (!res || !res->is_string() || res->as_string().empty()) m.set("resolution", Value::string("unknown"));
        }
        if (audio.size() == 1) {
            for (const char *key : {"acodec", "abr", "asr", "audio_channels"}) copy(audio[0], key);
        }
        Pick p;
        p.merged = std::make_shared<Value>(std::move(m));
        p.streams = std::move(info);
        return p;
    }

    const std::vector<FormatEntry> &sorted_;
    const SelectOptions &options_;
};

/* The first codec's name without its profile, as yt-dlp compares them: "avc1.64001F" is "avc1", "vp09.00..." is "vp9". */
std::optional<std::string> codec_family(const std::vector<std::string> &codecs) {
    if (codecs.empty()) return std::nullopt;
    std::string c = codecs[0].substr(0, codecs[0].find('.'));
    c.erase(std::remove(c.begin(), c.end(), '0'), c.end());
    return lower(c);
}

}  // namespace

std::string compatible_ext(const std::vector<const Value *> &formats, const std::vector<std::string> &preferences) {
    std::vector<std::string> vcodecs, acodecs, vexts, aexts;
    for (const Value *f : formats) {
        std::string ext = codec_of(*f, "ext");
        if (has_video(*f)) {
            vcodecs.push_back(codec_of(*f, "vcodec"));
            vexts.push_back(ext);
        }
        if (has_audio(*f)) {
            acodecs.push_back(codec_of(*f, "acodec"));
            aexts.push_back(ext);
        }
    }
    bool allow_mkv = preferences.empty() || std::find(preferences.begin(), preferences.end(), "mkv") != preferences.end();
    if (allow_mkv && std::max(vcodecs.size(), acodecs.size()) > 1) return "mkv";
    static const std::map<std::string, std::set<std::string>> kCodecs = {
        {"mp4", {"av1", "hevc", "avc1", "mp4a", "ac-4", "h264", "aacl", "ec-3"}},
        {"webm", {"av1", "vp9", "vp8", "opus", "vrbs", "vp9x", "vp8x"}},
    };
    std::optional<std::string> vcodec = vcodecs.empty() || vcodecs[0].empty() ? std::nullopt : codec_family(vcodecs);
    std::optional<std::string> acodec = acodecs.empty() || acodecs[0].empty() ? std::nullopt : codec_family(acodecs);
    std::vector<std::string> order = preferences.empty() ? std::vector<std::string>{"mp4", "webm"} : preferences;
    for (const std::string &ext : order) {
        if (ext == "mkv") return ext;
        auto it = kCodecs.find(ext);
        if (it != kCodecs.end() && vcodec && acodec && it->second.count(*vcodec) && it->second.count(*acodec)) return ext;
    }
    static const std::set<std::string> kMp4Family = {"mp3", "mp4", "m4a", "m4p", "m4b", "m4r", "m4v", "ismv", "isma", "mov"};
    static const std::set<std::string> kWebmFamily = {"webm", "weba"};
    const std::vector<std::string> &exts = preferences.empty() ? vexts : preferences;
    for (const std::string &ext : exts) {
        std::set<std::string> current = {ext};
        current.insert(vexts.begin(), vexts.end());
        current.insert(aexts.begin(), aexts.end());
        auto subset = [&](const std::set<std::string> &family) {
            return std::all_of(current.begin(), current.end(), [&](const std::string &e) { return family.count(e) != 0; });
        };
        if (ext == "mkv" || current == std::set<std::string>{ext} || subset(kMp4Family) || subset(kWebmFamily)) return ext;
    }
    return allow_mkv ? "mkv" : preferences.back();
}

std::vector<Selected> select_formats(const std::vector<FormatEntry> &sorted, const std::string &spec, const SelectOptions &options) {
    if (spec.size() > kMaxSpec) throw Error(MMRL_ERR_INVALID_ARGUMENT, "the format selector is too long");
    Parser parser(tokenize(spec));
    std::vector<Node> nodes = parser.parse(false, false, false);
    Evaluator evaluator(sorted, options);
    Selector selector = evaluator.build_list(nodes);

    Context ctx;
    bool all_video_only = true, all_audio_only = true;
    for (std::size_t i = 0; i < sorted.size(); ++i) {
        const Value &f = sorted[i].format;
        const Value *drm = f.find("has_drm");
        if (drm && drm->type() == Value::Type::Bool && drm->as_bool()) continue; /* MMRL never picks DRM-protected formats. */
        ctx.formats.push_back(i);
        if (has_video(f) && has_audio(f)) ctx.has_merged_format = true;
        if (!(has_video(f) && !has_audio(f))) all_video_only = false;
        if (!(!has_video(f) && has_audio(f))) all_audio_only = false;
    }
    ctx.incomplete_formats = all_video_only || all_audio_only;

    std::vector<Selected> out;
    for (Pick &p : selector(ctx)) {
        Selected s;
        s.format = p.format();
        s.streams = std::move(p.streams);
        out.push_back(std::move(s));
    }
    return out;
}

}  // namespace mmrl
