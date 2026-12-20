/*
 * Python's re, as MMRL's own engine. See regex.hpp.
 *
 * The parser follows the grammar Python 3.13 accepts and refuses the same
 * patterns. Patterns compile to a small program for a backtracking machine
 * that keeps its choice points and an undo log for groups on its own stack.
 */
#include "regex.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>
#include <cstring>
#include <functional>
#include <unordered_map>

namespace mmrl {
namespace regex {
namespace {

struct CodeRange {
    char32_t lo, hi;
};

#include "regex_unicode.inc"

template <std::size_t N>
bool in_table(const CodeRange (&table)[N], char32_t c) {
    std::size_t lo = 0, hi = N;
    while (lo < hi) {
        std::size_t mid = (lo + hi) / 2;
        if (c < table[mid].lo) {
            hi = mid;
        } else if (c > table[mid].hi) {
            lo = mid + 1;
        } else {
            return true;
        }
    }
    return false;
}

/* Code points that match c under IGNORECASE, c itself left out. */
const std::vector<char32_t> *fold_of(char32_t c) {
    static const std::unordered_map<char32_t, std::vector<char32_t>> folds = [] {
        std::unordered_map<char32_t, std::vector<char32_t>> m;
        const std::size_t n = sizeof(kFold) / sizeof(kFold[0]);
        std::size_t i = 0;
        while (i < n) {
            char32_t key = kFold[i++];
            std::vector<char32_t> &others = m[key];
            while (i < n && kFold[i] != 0) others.push_back(kFold[i++]);
            ++i;
        }
        return m;
    }();
    auto it = folds.find(c);
    return it == folds.end() ? nullptr : &it->second;
}

bool ascii_alpha(char32_t c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
bool ascii_digit(char32_t c) { return c >= '0' && c <= '9'; }
bool ascii_word(char32_t c) { return ascii_alpha(c) || ascii_digit(c) || c == '_'; }
bool ascii_space(char32_t c) { return c == ' ' || (c >= '\t' && c <= '\r'); }

bool is_word(char32_t c, bool ascii) { return ascii ? ascii_word(c) : is_unicode_word(c); }

/* a and b are the same letter under IGNORECASE. */
bool same_icase(char32_t a, char32_t b, bool ascii) {
    if (a == b) return true;
    if (ascii) return ascii_alpha(a) && ascii_alpha(b) && (a | 0x20) == (b | 0x20);
    const std::vector<char32_t> *others = fold_of(a);
    return others && std::find(others->begin(), others->end(), b) != others->end();
}

enum Cat : std::uint8_t { kCatDigit, kCatNotDigit, kCatWord, kCatNotWord, kCatSpace, kCatNotSpace };

bool cat_has(Cat cat, char32_t c, bool ascii) {
    switch (cat) {
        case kCatDigit: return ascii ? ascii_digit(c) : is_unicode_digit(c);
        case kCatNotDigit: return !(ascii ? ascii_digit(c) : is_unicode_digit(c));
        case kCatWord: return is_word(c, ascii);
        case kCatNotWord: return !is_word(c, ascii);
        case kCatSpace: return ascii ? ascii_space(c) : is_unicode_space(c);
        case kCatNotSpace: return !(ascii ? ascii_space(c) : is_unicode_space(c));
    }
    return false;
}

struct CharSet {
    bool negate = false;
    bool icase = false;
    bool ascii = false;
    std::vector<std::pair<char32_t, char32_t>> ranges;
    std::vector<Cat> cats;

    bool has(char32_t c) const {
        for (const auto &r : ranges) {
            if (c >= r.first && c <= r.second) return true;
        }
        for (Cat cat : cats) {
            if (cat_has(cat, c, ascii)) return true;
        }
        return false;
    }
    bool match(char32_t c) const {
        bool in = has(c);
        if (!in && icase) {
            if (ascii) {
                if (ascii_alpha(c)) in = has(c ^ 0x20);
            } else if (const std::vector<char32_t> *others = fold_of(c)) {
                for (char32_t o : *others) {
                    if (has(o)) {
                        in = true;
                        break;
                    }
                }
            }
        }
        return in != negate;
    }
};

/* ---- Syntax tree ---- */

enum class K { Empty, Lit, Any, Set, Seq, Alt, Group, Repeat, At, Look, Ref, Atomic, Cond, Fail };
enum At : int { kBol, kBolM, kEol, kEolM, kBegin, kEnd, kBound, kNotBound };
enum Greed : int { kGreedy, kLazy, kPossessive };

constexpr long long kInf = -1;
constexpr long long kMaxRepeat = 4294967295LL;
constexpr long long kMaxCount = 100000;   /* MMRL expands counted repeats, so it takes fewer than Python's 4294967295. */
constexpr std::size_t kMaxCode = 500000;
constexpr int kMaxDepth = 200;

struct Node {
    K k = K::Empty;
    char32_t c = 0;
    bool icase = false, ascii = false, dotall = false, multiline = false;
    int set = -1;
    std::vector<int> kids;
    int group = -1;
    long long min = 0, max = 0;
    int greed = kGreedy;
    int at = 0;
    bool behind = false, negate = false;
};

constexpr unsigned kLocale = 4;
constexpr unsigned kTypeFlags = kAscii | kLocale | kUnicode;

unsigned flag_of(char32_t c) {
    switch (c) {
        case 'i': return kIgnoreCase;
        case 'L': return kLocale;
        case 'm': return kMultiline;
        case 's': return kDotAll;
        case 'x': return kVerbose;
        case 'a': return kAscii;
        case 'u': return kUnicode;
        default: return 0;
    }
}

bool is_identifier(const std::u32string &s) {
    if (s.empty()) return false;
    for (std::size_t i = 0; i < s.size(); ++i) {
        char32_t c = s[i];
        bool ok = c == '_' || ascii_alpha(c) || (i > 0 && ascii_digit(c)) ||
                  (c >= 0x80 && is_unicode_word(c) && (i > 0 || !is_unicode_digit(c)));
        if (!ok) return false;
    }
    return true;
}

bool is_decimal_ascii(const std::u32string &s) {
    if (s.empty()) return false;
    for (char32_t c : s) {
        if (!ascii_digit(c)) return false;
    }
    return true;
}

std::string repr(const std::u32string &s) { return "'" + to_utf8(s) + "'"; }

}  // namespace

struct Program {
    enum Op : std::uint8_t { kChar, kCharI, kAny, kAnyAll, kSet, kSplit, kJmp, kSave, kAt, kLook, kRef, kAtomic, kMark, kCheck, kCond, kMatch, kFail };
    struct Inst {
        Op op;
        bool flag = false;
        int x = 0;
        int y = 0;
        char32_t c = 0;
    };
    struct Sub {
        int pc = 0;
        long long width = 0;
        bool behind = false;
        bool negate = false;
    };
    std::vector<Inst> code;
    std::vector<CharSet> sets;
    std::vector<Sub> subs;
    std::size_t groups = 0;
    std::vector<std::pair<std::string, std::size_t>> names;
    int regs = 0;
    std::optional<char32_t> first_char;
};

namespace {

/* ---- Parser: Python's re/_parser.py grammar ---- */

class Parser {
public:
    Parser(std::u32string pattern, unsigned flags, std::vector<Node> &nodes, std::vector<CharSet> &sets)
        : p_(std::move(pattern)), flags_(flags), nodes_(nodes), sets_(sets) {
        widths_.emplace_back(std::make_pair(0LL, 0LL)); /* group 0 */
    }

    int parse() {
        if (flags_ & kLocale) throw PatternError("cannot use LOCALE flag with a str pattern");
        if ((flags_ & kAscii) && (flags_ & kUnicode)) throw PatternError("ASCII and UNICODE flags are incompatible");
        int root = parse_sub(flags_, (flags_ & kVerbose) != 0, 0, true);
        if (i_ < p_.size()) {
            /* Only ")" stops the top level early. */
            error("unbalanced parenthesis");
        }
        return root;
    }

    unsigned flags() const { return flags_; }
    std::size_t groups() const { return widths_.size() - 1; }
    std::vector<std::pair<std::string, std::size_t>> names() const { return names_; }

private:
    [[noreturn]] void error(const std::string &msg, std::size_t back = 0) const {
        std::size_t pos = i_ >= back ? i_ - back : 0;
        throw PatternError(msg + " at position " + std::to_string(pos));
    }

    bool more() const { return i_ < p_.size(); }
    char32_t peek() const { return more() ? p_[i_] : 0; }
    bool match(char32_t c) {
        if (more() && p_[i_] == c) {
            ++i_;
            return true;
        }
        return false;
    }

    int add(Node n) {
        nodes_.push_back(std::move(n));
        return static_cast<int>(nodes_.size() - 1);
    }

    std::u32string get_until(char32_t end, const char *what) {
        std::size_t start = i_;
        while (more() && p_[i_] != end) ++i_;
        if (!more()) {
            if (i_ == start) error(std::string("missing ") + what);
            error(std::string("missing ") + (end == '>' ? ">" : ")") + ", unterminated name", i_ - start);
        }
        if (i_ == start) error(std::string("missing ") + what);
        std::u32string name = p_.substr(start, i_ - start);
        ++i_;
        return name;
    }

    void check_name(const std::u32string &name) const {
        if (!is_identifier(name)) error("bad character in group name " + repr(name), name.size() + 1);
    }

    bool group_closed(std::size_t gid) const { return gid < widths_.size() && widths_[gid].has_value(); }

    void check_lookbehind_group(std::size_t gid) const {
        if (!lookbehind_groups_) return;
        if (!group_closed(gid)) error("cannot refer to an open group");
        if (gid >= *lookbehind_groups_) error("cannot refer to group defined in the same lookbehind subpattern");
    }

    int parse_sub(unsigned flags, bool verbose, int nested, bool first = false) {
        if (nested > kMaxDepth) error("the pattern is nested too deeply for mmrl");
        std::vector<int> alts;
        for (;;) {
            alts.push_back(parse_seq(flags, verbose, nested, first && alts.empty()));
            if (!match('|')) break;
        }
        if (alts.size() == 1) return alts[0];
        Node n;
        n.k = K::Alt;
        n.kids = std::move(alts);
        return add(std::move(n));
    }

    int seq_of(std::vector<int> items) {
        if (items.size() == 1) return items[0];
        Node n;
        n.k = items.empty() ? K::Empty : K::Seq;
        n.kids = std::move(items);
        return add(std::move(n));
    }

    int parse_seq(unsigned &flags_in, bool verbose, int nested, bool first) {
        unsigned flags = flags_in;
        std::vector<int> items;
        while (more()) {
            char32_t c = p_[i_];
            if (c == '|' || c == ')') break;
            ++i_;
            if (verbose) {
                if (c == ' ' || (c >= '\t' && c <= '\r')) continue;
                if (c == '#') {
                    while (more() && p_[i_++] != '\n') {
                    }
                    continue;
                }
            }
            switch (c) {
                case '\\': items.push_back(parse_escape(flags)); break;
                case '[': items.push_back(parse_class(flags)); break;
                case '.': {
                    Node n;
                    n.k = K::Any;
                    n.dotall = (flags & kDotAll) != 0;
                    items.push_back(add(std::move(n)));
                    break;
                }
                case '^':
                case '$': {
                    Node n;
                    n.k = K::At;
                    bool m = (flags & kMultiline) != 0;
                    n.at = c == '^' ? (m ? kBolM : kBol) : (m ? kEolM : kEol);
                    items.push_back(add(std::move(n)));
                    break;
                }
                case '*':
                case '+':
                case '?':
                case '{': {
                    std::size_t here = i_;
                    long long min = 0, max = kInf;
                    if (c == '?') {
                        max = 1;
                    } else if (c == '+') {
                        min = 1;
                    } else if (c == '{') {
                        if (peek() == '}') {
                            items.push_back(literal('{', flags));
                            continue;
                        }
                        std::u32string lo, hi;
                        while (more() && ascii_digit(p_[i_])) lo += p_[i_++];
                        if (match(',')) {
                            while (more() && ascii_digit(p_[i_])) hi += p_[i_++];
                        } else {
                            hi = lo;
                        }
                        if (!match('}')) {
                            items.push_back(literal('{', flags));
                            i_ = here;
                            continue;
                        }
                        auto number = [&](const std::u32string &digits) {
                            long long v = 0;
                            for (char32_t d : digits) {
                                v = v * 10 + static_cast<long long>(d - '0');
                                if (v >= kMaxRepeat) throw PatternError("the repetition number is too large");
                            }
                            return v;
                        };
                        if (!lo.empty()) min = number(lo);
                        if (!hi.empty()) {
                            max = number(hi);
                            if (max < min) error("min repeat greater than max repeat", i_ - here);
                        }
                    }
                    if (items.empty() || nodes_[items.back()].k == K::At) error("nothing to repeat", i_ - here + 1);
                    if (nodes_[items.back()].k == K::Repeat) error("multiple repeat", i_ - here + 1);
                    Node n;
                    n.k = K::Repeat;
                    n.min = min;
                    n.max = max;
                    n.kids.push_back(items.back());
                    if (match('?')) {
                        n.greed = kLazy;
                    } else if (match('+')) {
                        n.greed = kPossessive;
                    }
                    items.back() = add(std::move(n));
                    break;
                }
                case '(': {
                    int item = parse_group(flags, verbose, nested, first && items.empty());
                    if (item == kGlobalFlags) {
                        /* (?flags) at the start: they apply to the rest of the pattern. */
                        flags = flags_in = effective_global();
                        verbose = (flags & kVerbose) != 0;
                        continue;
                    }
                    if (item >= 0) items.push_back(item);
                    break;
                }
                default: items.push_back(literal(c, flags)); break;
            }
        }
        return seq_of(std::move(items));
    }

    static constexpr int kGlobalFlags = -2;
    static constexpr int kNothing = -1;

    unsigned effective_global() const { return flags_; }

    int literal(char32_t c, unsigned flags) {
        Node n;
        n.k = K::Lit;
        n.c = c;
        n.icase = (flags & kIgnoreCase) != 0;
        n.ascii = (flags & kAscii) != 0;
        return add(std::move(n));
    }

    int category(Cat cat, unsigned flags) {
        CharSet s;
        s.cats.push_back(cat);
        s.ascii = (flags & kAscii) != 0;
        sets_.push_back(std::move(s));
        Node n;
        n.k = K::Set;
        n.set = static_cast<int>(sets_.size() - 1);
        return add(std::move(n));
    }

    std::optional<char32_t> hex_digits(std::size_t count, const std::u32string &prefix) {
        std::u32string digits;
        auto hex = [](char32_t d) { return ascii_digit(d) || ((d | 0x20) >= 'a' && (d | 0x20) <= 'f'); };
        while (digits.size() < count && more() && hex(p_[i_])) digits += p_[i_++];
        if (digits.size() != count) error("incomplete escape " + to_utf8(prefix + digits), prefix.size() + digits.size());
        char32_t v = 0;
        for (char32_t d : digits) v = v * 16 + static_cast<char32_t>(ascii_digit(d) ? d - '0' : (d | 0x20) - 'a' + 10);
        return v;
    }

    /* \x, \u, \U, \N and the one-letter escapes both kinds share; nullopt when c is none of them. */
    std::optional<char32_t> common_escape(char32_t c) {
        switch (c) {
            case 'a': return 7;
            case 'f': return '\f';
            case 'n': return '\n';
            case 'r': return '\r';
            case 't': return '\t';
            case 'v': return '\v';
            case '\\': return '\\';
            case 'x': return hex_digits(2, U"\\x");
            case 'u': return hex_digits(4, U"\\u");
            case 'U': {
                char32_t v = *hex_digits(8, U"\\U");
                if (v > 0x10FFFF) error("bad escape " + to_utf8(p_.substr(i_ - 10, 10)), 10);
                return v;
            }
            case 'N': {
                if (!match('{')) error("missing {");
                std::u32string name = get_until('}', "character name");
                error("undefined character name " + repr(name) + " (mmrl does not read \\N{...})", name.size() + 4);
            }
            default: return std::nullopt;
        }
    }

    int parse_escape(unsigned flags) {
        if (!more()) error("bad escape (end of pattern)", 1);
        char32_t c = p_[i_++];
        Node n;
        switch (c) {
            case 'A': n.k = K::At; n.at = kBegin; return add(std::move(n));
            case 'Z': n.k = K::At; n.at = kEnd; return add(std::move(n));
            case 'b': n.k = K::At; n.at = kBound; n.ascii = (flags & kAscii) != 0; return add(std::move(n));
            case 'B': n.k = K::At; n.at = kNotBound; n.ascii = (flags & kAscii) != 0; return add(std::move(n));
            case 'd': return category(kCatDigit, flags);
            case 'D': return category(kCatNotDigit, flags);
            case 'w': return category(kCatWord, flags);
            case 'W': return category(kCatNotWord, flags);
            case 's': return category(kCatSpace, flags);
            case 'S': return category(kCatNotSpace, flags);
            default: break;
        }
        if (std::optional<char32_t> v = common_escape(c)) return literal(*v, flags);
        if (c == '0') {
            char32_t v = 0;
            for (int k = 0; k < 2 && more() && p_[i_] >= '0' && p_[i_] <= '7'; ++k) v = v * 8 + (p_[i_++] - '0');
            return literal(v, flags);
        }
        if (ascii_digit(c)) {
            std::u32string digits(1, c);
            if (more() && ascii_digit(p_[i_])) {
                digits += p_[i_++];
                if (digits[0] <= '7' && digits[1] <= '7' && more() && p_[i_] >= '0' && p_[i_] <= '7') {
                    digits += p_[i_++];
                    char32_t v = (digits[0] - '0') * 64 + (digits[1] - '0') * 8 + (digits[2] - '0');
                    if (v > 0377) error("octal escape value \\" + to_utf8(digits) + " outside of range 0-0o377", 4);
                    return literal(v, flags);
                }
            }
            std::size_t group = 0;
            for (char32_t d : digits) group = group * 10 + (d - '0');
            if (group < widths_.size()) {
                if (!group_closed(group)) error("cannot refer to an open group", digits.size() + 1);
                check_lookbehind_group(group);
                return reference(group, flags);
            }
            error("invalid group reference " + std::to_string(group), digits.size());
        }
        if (c < 0x80 && ascii_alpha(c)) error("bad escape \\" + to_utf8(std::u32string(1, c)), 2);
        return literal(c, flags);
    }

    int reference(std::size_t group, unsigned flags) {
        Node n;
        n.k = K::Ref;
        n.group = static_cast<int>(group);
        n.icase = (flags & kIgnoreCase) != 0;
        n.ascii = (flags & kAscii) != 0;
        return add(std::move(n));
    }

    struct ClassItem {
        bool is_cat = false;
        Cat cat = kCatDigit;
        char32_t c = 0;
    };

    ClassItem class_escape() {
        if (!more()) error("bad escape (end of pattern)", 1);
        char32_t c = p_[i_++];
        ClassItem item;
        switch (c) {
            case 'd': item.is_cat = true; item.cat = kCatDigit; return item;
            case 'D': item.is_cat = true; item.cat = kCatNotDigit; return item;
            case 'w': item.is_cat = true; item.cat = kCatWord; return item;
            case 'W': item.is_cat = true; item.cat = kCatNotWord; return item;
            case 's': item.is_cat = true; item.cat = kCatSpace; return item;
            case 'S': item.is_cat = true; item.cat = kCatNotSpace; return item;
            case 'b': item.c = 8; return item;
            default: break;
        }
        if (std::optional<char32_t> v = common_escape(c)) {
            item.c = *v;
            return item;
        }
        if (c >= '0' && c <= '7') {
            char32_t v = c - '0';
            std::size_t len = 1;
            for (int k = 0; k < 2 && more() && p_[i_] >= '0' && p_[i_] <= '7'; ++k, ++len) v = v * 8 + (p_[i_++] - '0');
            if (v > 0377) error("octal escape value \\" + to_utf8(p_.substr(i_ - len, len)) + " outside of range 0-0o377", len + 1);
            item.c = v;
            return item;
        }
        if (ascii_digit(c) || (c < 0x80 && ascii_alpha(c))) error("bad escape \\" + to_utf8(std::u32string(1, c)), 2);
        item.c = c;
        return item;
    }

    int parse_class(unsigned flags) {
        std::size_t here = i_ - 1;
        CharSet set;
        set.icase = (flags & kIgnoreCase) != 0;
        set.ascii = (flags & kAscii) != 0;
        set.negate = match('^');
        bool any = false;
        for (;;) {
            if (!more()) error("unterminated character set", i_ - here);
            char32_t c = p_[i_++];
            if (c == ']' && any) break;
            const std::size_t a_at = i_ - 1;
            ClassItem a;
            if (c == '\\') {
                a = class_escape();
            } else {
                a.c = c;
            }
            if (match('-')) {
                if (!more()) error("unterminated character set", i_ - here);
                char32_t d = p_[i_++];
                if (d == ']') {
                    add_item(set, a);
                    set.ranges.emplace_back('-', '-');
                    break;
                }
                const std::size_t b_at = i_ - 1;
                ClassItem b;
                if (d == '\\') {
                    b = class_escape();
                } else {
                    b.c = d;
                }
                if (a.is_cat || b.is_cat || b.c < a.c) {
                    error("bad character range " + to_utf8(p_.substr(a_at, b_at - 1 - a_at)) + "-" +
                              to_utf8(p_.substr(b_at, i_ - b_at)),
                          i_ - a_at);
                }
                set.ranges.emplace_back(a.c, b.c);
            } else {
                add_item(set, a);
            }
            any = true;
        }
        sets_.push_back(std::move(set));
        Node n;
        n.k = K::Set;
        n.set = static_cast<int>(sets_.size() - 1);
        return add(std::move(n));
    }

    static void add_item(CharSet &set, const ClassItem &item) {
        if (item.is_cat) {
            set.cats.push_back(item.cat);
        } else {
            set.ranges.emplace_back(item.c, item.c);
        }
    }

    /* Returns a node, kNothing for a comment, or kGlobalFlags after (?flags) at the start. */
    int parse_group(unsigned flags, bool verbose, int nested, bool first) {
        std::size_t start = i_ - 1;
        bool capture = true;
        bool atomic = false;
        std::optional<std::u32string> name;
        unsigned add_flags = 0, del_flags = 0;
        if (match('?')) {
            if (!more()) error("unexpected end of pattern");
            char32_t c = p_[i_++];
            if (c == 'P') {
                if (match('<')) {
                    name = get_until('>', "group name");
                    check_name(*name);
                } else if (match('=')) {
                    std::u32string ref = get_until(')', "group name");
                    check_name(ref);
                    std::optional<std::size_t> gid = find_name(ref);
                    if (!gid) error("unknown group name " + repr(ref), ref.size() + 1);
                    if (!group_closed(*gid)) error("cannot refer to an open group", ref.size() + 1);
                    check_lookbehind_group(*gid);
                    return reference(*gid, flags);
                } else {
                    if (!more()) error("unexpected end of pattern");
                    error("unknown extension ?P" + to_utf8(std::u32string(1, p_[i_])), 3);
                }
            } else if (c == ':') {
                capture = false;
            } else if (c == '#') {
                for (;;) {
                    if (!more()) error("missing ), unterminated comment", i_ - start);
                    if (p_[i_++] == ')') break;
                }
                return kNothing;
            } else if (c == '=' || c == '!' || c == '<') {
                bool behind = false;
                if (c == '<') {
                    if (!more()) error("unexpected end of pattern");
                    c = p_[i_++];
                    if (c != '=' && c != '!') error("unknown extension ?<" + to_utf8(std::u32string(1, c)), 3);
                    behind = true;
                }
                std::optional<std::size_t> saved = lookbehind_groups_;
                if (behind && !lookbehind_groups_) lookbehind_groups_ = widths_.size();
                int body = parse_sub(flags, verbose, nested + 1);
                if (behind && !saved) lookbehind_groups_.reset();
                if (!match(')')) error("missing ), unterminated subpattern", i_ - start);
                Node n;
                n.k = K::Look;
                n.behind = behind;
                n.negate = c == '!';
                n.kids.push_back(body);
                if (behind) lookbehinds_.push_back(body);
                if (n.negate && nodes_[body].k == K::Empty) {
                    Node fail;
                    fail.k = K::Fail;
                    return add(std::move(fail));
                }
                return add(std::move(n));
            } else if (c == '(') {
                std::u32string cond = get_until(')', "group name");
                std::size_t gid = 0;
                if (!is_decimal_ascii(cond)) {
                    check_name(cond);
                    std::optional<std::size_t> found = find_name(cond);
                    if (!found) error("unknown group name " + repr(cond), cond.size() + 1);
                    gid = *found;
                } else {
                    for (char32_t d : cond) {
                        gid = gid * 10 + (d - '0');
                        if (gid > 1073741823) error("invalid group reference", cond.size() + 1);
                    }
                    if (!gid) error("bad group number", cond.size() + 1);
                    if (std::find_if(cond_refs_.begin(), cond_refs_.end(),
                                     [gid](const auto &r) { return r.first == gid; }) == cond_refs_.end())
                        cond_refs_.emplace_back(gid, i_ - cond.size() - 1);
                }
                check_lookbehind_group(gid);
                unsigned f = flags;
                int yes = parse_seq(f, verbose, nested + 1, false);
                int no = -1;
                if (match('|')) {
                    f = flags;
                    no = parse_seq(f, verbose, nested + 1, false);
                    if (peek() == '|') error("conditional backref with more than two branches");
                }
                if (!match(')')) error("missing ), unterminated subpattern", i_ - start);
                Node n;
                n.k = K::Cond;
                n.group = static_cast<int>(gid);
                n.kids.push_back(yes);
                if (no >= 0) n.kids.push_back(no);
                return add(std::move(n));
            } else if (c == '>') {
                capture = false;
                atomic = true;
            } else if (flag_of(c) || c == '-') {
                bool global = parse_flags(c, add_flags, del_flags);
                if (global) {
                    if (!first) error("global flags not at the start of the expression", i_ - start);
                    flags_ |= add_flags;
                    if ((flags_ & kAscii) && (flags_ & kUnicode)) error("bad inline flags: flags 'a', 'u' and 'L' are incompatible");
                    return kGlobalFlags;
                }
                capture = false;
            } else {
                error("unknown extension ?" + to_utf8(std::u32string(1, c)), 2);
            }
        }
        std::size_t gid = 0;
        if (capture) {
            gid = widths_.size();
            widths_.emplace_back(std::nullopt);
            if (name) {
                if (std::optional<std::size_t> old = find_name(*name)) {
                    error("redefinition of group name " + repr(*name) + " as group " + std::to_string(gid) + "; was group " +
                          std::to_string(*old), name->size() + 1);
                }
                names_.emplace_back(to_utf8(*name), gid);
            }
        }
        unsigned sub_flags = (flags | add_flags) & ~del_flags;
        bool sub_verbose = (verbose || (add_flags & kVerbose)) && !(del_flags & kVerbose);
        int body = parse_sub(sub_flags, sub_verbose, nested + 1);
        if (!match(')')) error("missing ), unterminated subpattern", i_ - start);
        if (capture) {
            widths_[gid] = width(body);
            Node n;
            n.k = K::Group;
            n.group = static_cast<int>(gid);
            n.kids.push_back(body);
            return add(std::move(n));
        }
        if (atomic) {
            Node n;
            n.k = K::Atomic;
            n.kids.push_back(body);
            return add(std::move(n));
        }
        /* A plain or flags-only group: a node of its own, so a repeat after it repeats all of it. */
        Node n;
        n.k = K::Group;
        n.group = -1;
        n.kids.push_back(body);
        return add(std::move(n));
    }

    /* Python's _parse_flags. Returns true for global flags, "(?i)". */
    bool parse_flags(char32_t c, unsigned &add_flags, unsigned &del_flags) {
        if (c != '-') {
            for (;;) {
                unsigned flag = flag_of(c);
                if (flag == kLocale) error("bad inline flags: cannot use 'L' flag with a str pattern");
                add_flags |= flag;
                if ((flag & kTypeFlags) && (add_flags & kTypeFlags) != flag) {
                    error("bad inline flags: flags 'a', 'u' and 'L' are incompatible");
                }
                if (!more()) error("missing -, : or )");
                c = p_[i_++];
                if (c == ')' || c == '-' || c == ':') break;
                if (!flag_of(c)) error(c < 0x80 && ascii_alpha(c) ? "unknown flag" : "missing -, : or )", 1);
            }
        }
        if (c == ')') return true;
        if (c == '-') {
            if (!more()) error("missing flag");
            c = p_[i_++];
            if (!flag_of(c)) error(c < 0x80 && ascii_alpha(c) ? "unknown flag" : "missing flag", 1);
            for (;;) {
                unsigned flag = flag_of(c);
                if (flag & kTypeFlags) error("bad inline flags: cannot turn off flags 'a', 'u' and 'L'");
                del_flags |= flag;
                if (!more()) error("missing :");
                c = p_[i_++];
                if (c == ':') break;
                if (!flag_of(c)) error(c < 0x80 && ascii_alpha(c) ? "unknown flag" : "missing :", 1);
            }
        }
        if (add_flags & del_flags) error("bad inline flags: flag turned on and off", 1);
        return false;
    }

    std::optional<std::size_t> find_name(const std::u32string &name) const {
        std::string n = to_utf8(name);
        for (const auto &entry : names_) {
            if (entry.first == n) return entry.second;
        }
        return std::nullopt;
    }

public:
    /* Python's getwidth: the shortest and longest text a node matches; kInf for no bound. */
    std::pair<long long, long long> width(int id) const {
        const Node &n = nodes_[id];
        auto add_w = [](long long a, long long b) { return a == kInf || b == kInf ? kInf : std::min(a + b, kMaxRepeat); };
        auto mul_w = [](long long a, long long b) {
            if (a == 0 || b == 0) return 0LL;
            if (a == kInf || b == kInf) return kInf;
            return a > kMaxRepeat / b ? kMaxRepeat : a * b;
        };
        auto max_w = [](long long a, long long b) { return a == kInf || b == kInf ? kInf : std::max(a, b); };
        switch (n.k) {
            case K::Empty:
            case K::At:
            case K::Look:
            case K::Fail: return {0, 0};
            case K::Lit:
            case K::Any:
            case K::Set: return {1, 1};
            case K::Seq: {
                long long lo = 0, hi = 0;
                for (int kid : n.kids) {
                    auto w = width(kid);
                    lo = add_w(lo, w.first);
                    hi = add_w(hi, w.second);
                }
                return {lo, hi};
            }
            case K::Alt: {
                long long lo = kMaxRepeat, hi = 0;
                for (int kid : n.kids) {
                    auto w = width(kid);
                    lo = std::min(lo, w.first);
                    hi = max_w(hi, w.second);
                }
                return {lo, hi};
            }
            case K::Group:
            case K::Atomic: return width(n.kids[0]);
            case K::Repeat: {
                auto w = width(n.kids[0]);
                return {mul_w(w.first, n.min), n.max == kInf ? (w.second == 0 ? 0 : kInf) : mul_w(w.second, n.max)};
            }
            case K::Ref: {
                if (n.group >= 0 && static_cast<std::size_t>(n.group) < widths_.size() && widths_[n.group]) {
                    return *widths_[n.group];
                }
                return {0, kInf};
            }
            case K::Cond: {
                auto yes = width(n.kids[0]);
                if (n.kids.size() > 1) {
                    auto no = width(n.kids[1]);
                    return {std::min(yes.first, no.first), max_w(yes.second, no.second)};
                }
                return {0, yes.second};
            }
        }
        return {0, 0};
    }

    /* Conditions that name group numbers: checked once the whole pattern is read. */
    void check_conditions() const {
        for (const auto &r : cond_refs_) {
            if (r.first >= widths_.size())
                throw PatternError("invalid group reference " + std::to_string(r.first) + " at position " +
                                   std::to_string(r.second));
        }
        /* Python checks lookbehind widths when it compiles, after the whole pattern parsed. */
        for (int body : lookbehinds_) {
            auto w = width(body);
            if (w.first != w.second) throw PatternError("look-behind requires fixed-width pattern");
        }
    }

private:
    std::u32string p_;
    std::size_t i_ = 0;
    unsigned flags_;
    std::vector<Node> &nodes_;
    std::vector<CharSet> &sets_;
    std::vector<std::optional<std::pair<long long, long long>>> widths_;
    std::vector<std::pair<std::string, std::size_t>> names_;
    std::optional<std::size_t> lookbehind_groups_;
    std::vector<std::pair<std::size_t, std::size_t>> cond_refs_; /* group number, where it was named */
    std::vector<int> lookbehinds_;
};

/* ---- Compiler ---- */

class Compiler {
public:
    Compiler(const std::vector<Node> &nodes, Program &prog) : nodes_(nodes), prog_(prog) {}

    void emit(int id) {
        const Node &n = nodes_[id];
        switch (n.k) {
            case K::Empty: break;
            case K::Lit: {
                bool folds = n.icase && (n.ascii ? ascii_alpha(n.c) : fold_of(n.c) != nullptr);
                push({folds ? Program::kCharI : Program::kChar, n.ascii, 0, 0, n.c});
                break;
            }
            case K::Any: push({n.dotall ? Program::kAnyAll : Program::kAny}); break;
            case K::Set: push({Program::kSet, false, n.set}); break;
            case K::Seq:
                for (int kid : n.kids) emit(kid);
                break;
            case K::Alt: {
                std::vector<std::size_t> to_end;
                for (std::size_t k = 0; k < n.kids.size(); ++k) {
                    if (k + 1 < n.kids.size()) {
                        std::size_t split = push({Program::kSplit});
                        prog_.code[split].x = here();
                        emit(n.kids[k]);
                        to_end.push_back(push({Program::kJmp}));
                        prog_.code[split].y = here();
                    } else {
                        emit(n.kids[k]);
                    }
                }
                for (std::size_t j : to_end) prog_.code[j].x = here();
                break;
            }
            case K::Group:
                if (n.group >= 0) push({Program::kSave, false, 2 * n.group});
                emit(n.kids[0]);
                if (n.group >= 0) push({Program::kSave, false, 2 * n.group + 1});
                break;
            case K::Repeat: emit_repeat(n); break;
            case K::At: push({Program::kAt, n.ascii, n.at}); break;
            case K::Look: {
                int sub = sub_program(n.kids[0]);
                Program::Sub &s = prog_.subs[sub];
                s.behind = n.behind;
                s.negate = n.negate;
                if (n.behind) s.width = width_of(n.kids[0]);
                push({Program::kLook, false, sub});
                break;
            }
            case K::Ref: push({Program::kRef, n.icase, n.group, n.ascii ? 1 : 0}); break;
            case K::Atomic: push({Program::kAtomic, false, sub_program(n.kids[0])}); break;
            case K::Cond: {
                std::size_t cond = push({Program::kCond, false, n.group});
                emit(n.kids[0]);
                std::size_t jmp = push({Program::kJmp});
                prog_.code[cond].y = here();
                if (n.kids.size() > 1) emit(n.kids[1]);
                prog_.code[jmp].x = here();
                break;
            }
            case K::Fail: push({Program::kFail}); break;
        }
    }

    std::function<std::pair<long long, long long>(int)> widths;

private:
    long long width_of(int id) const { return widths(id).first; }

    int here() const { return static_cast<int>(prog_.code.size()); }

    std::size_t push(Program::Inst inst) {
        if (prog_.code.size() >= kMaxCode) throw PatternError("the pattern is too large for mmrl");
        prog_.code.push_back(inst);
        return prog_.code.size() - 1;
    }

    /* Code for id, out of line: JMP over it, then the code, then MATCH. Returns the sub's index. */
    int sub_program(int id) {
        std::size_t jmp = push({Program::kJmp});
        Program::Sub s;
        s.pc = here();
        emit(id);
        push({Program::kMatch, false});
        prog_.code[jmp].x = here();
        prog_.subs.push_back(s);
        return static_cast<int>(prog_.subs.size() - 1);
    }

    bool nullable(int id) const {
        const Node &n = nodes_[id];
        switch (n.k) {
            case K::Lit:
            case K::Any:
            case K::Set:
            case K::Fail: return false;
            case K::Seq:
                for (int kid : n.kids) {
                    if (!nullable(kid)) return false;
                }
                return true;
            case K::Alt:
                for (int kid : n.kids) {
                    if (nullable(kid)) return true;
                }
                return false;
            case K::Group:
            case K::Atomic: return nullable(n.kids[0]);
            case K::Repeat: return n.min == 0 || nullable(n.kids[0]);
            default: return true;
        }
    }

    void emit_repeat(const Node &n) {
        if (n.greed == kPossessive) {
            Node greedy = n;
            greedy.greed = kGreedy;
            std::size_t jmp = push({Program::kJmp});
            Program::Sub s;
            s.pc = here();
            emit_repeat(greedy);
            push({Program::kMatch, false});
            prog_.code[jmp].x = here();
            prog_.subs.push_back(s);
            push({Program::kAtomic, false, static_cast<int>(prog_.subs.size() - 1)});
            return;
        }
        if (n.min > kMaxCount || (n.max != kInf && n.max > kMaxCount)) {
            throw PatternError("the repetition number is too large for mmrl");
        }
        const int body = n.kids[0];
        const bool lazy = n.greed == kLazy;
        for (long long k = 0; k < n.min; ++k) emit(body);
        if (n.max == kInf) {
            const bool guard = nullable(body);
            int loop = here();
            std::size_t split = push({Program::kSplit});
            int reg = guard ? prog_.regs++ : -1;
            int start = here();
            if (guard) push({Program::kMark, false, reg});
            emit(body);
            std::size_t check = guard ? push({Program::kCheck, false, reg}) : 0;
            push({Program::kJmp, false, loop});
            int out = here();
            prog_.code[split].x = lazy ? out : start;
            prog_.code[split].y = lazy ? start : out;
            if (guard) prog_.code[check].y = out;
            return;
        }
        std::vector<std::size_t> splits;
        for (long long k = n.min; k < n.max; ++k) {
            std::size_t split = push({Program::kSplit});
            splits.push_back(split);
            int start = here();
            if (lazy) {
                prog_.code[split].y = start;
            } else {
                prog_.code[split].x = start;
            }
            emit(body);
        }
        int out = here();
        for (std::size_t split : splits) {
            if (lazy) {
                prog_.code[split].x = out;
            } else {
                prog_.code[split].y = out;
            }
        }
    }

    const std::vector<Node> &nodes_;
    Program &prog_;
};

std::optional<char32_t> first_char(const std::vector<Node> &nodes, int id) {
    for (int depth = 0; depth < 64; ++depth) {
        const Node &n = nodes[id];
        switch (n.k) {
            case K::Lit:
                if (n.icase && (n.ascii ? ascii_alpha(n.c) : fold_of(n.c) != nullptr)) return std::nullopt;
                return n.c;
            case K::Seq: {
                std::size_t k = 0;
                while (k < n.kids.size() && (nodes[n.kids[k]].k == K::At || nodes[n.kids[k]].k == K::Look)) ++k;
                if (k == n.kids.size()) return std::nullopt;
                id = n.kids[k];
                break;
            }
            case K::Group:
            case K::Atomic: id = n.kids[0]; break;
            case K::Repeat:
                if (n.min < 1) return std::nullopt;
                id = n.kids[0];
                break;
            default: return std::nullopt;
        }
    }
    return std::nullopt;
}

/* ---- Matcher ---- */

/* Saved choices and undo entries one run may hold (16 bytes each), so a pattern cannot take all memory. */
constexpr std::size_t kMaxBacktrack = 8'000'000;

class Matcher {
public:
    Matcher(const Program &prog, const char32_t *s, std::size_t n, std::uint64_t budget)
        : prog_(prog), s_(s), n_(static_cast<std::ptrdiff_t>(n)), budget_(budget) {
        caps.assign(2 * (prog.groups + 1), -1);
        regs.assign(static_cast<std::size_t>(prog.regs), -1);
    }

    std::vector<std::ptrdiff_t> caps;
    std::vector<std::ptrdiff_t> regs;

    /* Runs from pc at pos; returns where the match ends, or -1. */
    std::ptrdiff_t run(int pc, std::ptrdiff_t pos, bool top, std::ptrdiff_t start, bool must_advance, bool full) {
        struct Entry {
            int kind; /* 0 choice, 1 group slot, 2 loop register */
            int a;
            std::ptrdiff_t b;
        };
        std::vector<Entry> stack;
        auto backtrack = [&]() -> bool {
            while (!stack.empty()) {
                Entry e = stack.back();
                stack.pop_back();
                if (e.kind == 1) {
                    caps[static_cast<std::size_t>(e.a)] = e.b;
                } else if (e.kind == 2) {
                    regs[static_cast<std::size_t>(e.a)] = e.b;
                } else {
                    pc = e.a;
                    pos = e.b;
                    return true;
                }
            }
            return false;
        };
        auto keep_changes = [&](const std::vector<std::ptrdiff_t> &before) {
            for (std::size_t k = 0; k < before.size(); ++k) {
                if (before[k] != caps[k]) stack.push_back({1, static_cast<int>(k), before[k]});
            }
        };
        const std::vector<Program::Inst> &code = prog_.code;
        for (;;) {
            if (++steps_ > budget_ || stack.size() > kMaxBacktrack) throw TooSlow();
            const Program::Inst &in = code[static_cast<std::size_t>(pc)];
            bool ok = false;
            switch (in.op) {
                case Program::kChar:
                    if (pos < n_ && s_[pos] == in.c) {
                        ++pos;
                        ++pc;
                        continue;
                    }
                    break;
                case Program::kCharI:
                    if (pos < n_ && same_icase(in.c, s_[pos], in.flag)) {
                        ++pos;
                        ++pc;
                        continue;
                    }
                    break;
                case Program::kAny:
                    if (pos < n_ && s_[pos] != '\n') {
                        ++pos;
                        ++pc;
                        continue;
                    }
                    break;
                case Program::kAnyAll:
                    if (pos < n_) {
                        ++pos;
                        ++pc;
                        continue;
                    }
                    break;
                case Program::kSet:
                    if (pos < n_ && prog_.sets[static_cast<std::size_t>(in.x)].match(s_[pos])) {
                        ++pos;
                        ++pc;
                        continue;
                    }
                    break;
                case Program::kSplit:
                    stack.push_back({0, in.y, pos});
                    pc = in.x;
                    continue;
                case Program::kJmp: pc = in.x; continue;
                case Program::kSave:
                    stack.push_back({1, in.x, caps[static_cast<std::size_t>(in.x)]});
                    caps[static_cast<std::size_t>(in.x)] = pos;
                    ++pc;
                    continue;
                case Program::kAt:
                    if (at(in.x, pos, in.flag)) {
                        ++pc;
                        continue;
                    }
                    break;
                case Program::kLook: {
                    const Program::Sub &sub = prog_.subs[static_cast<std::size_t>(in.x)];
                    std::vector<std::ptrdiff_t> before = caps;
                    bool found;
                    if (sub.behind) {
                        found = pos >= sub.width && run(sub.pc, pos - sub.width, false, 0, false, false) >= 0;
                    } else {
                        found = run(sub.pc, pos, false, 0, false, false) >= 0;
                    }
                    if (sub.negate) {
                        caps = before;
                        ok = !found;
                    } else {
                        if (found) keep_changes(before);
                        ok = found;
                    }
                    if (ok) {
                        ++pc;
                        continue;
                    }
                    break;
                }
                case Program::kAtomic: {
                    const Program::Sub &sub = prog_.subs[static_cast<std::size_t>(in.x)];
                    std::vector<std::ptrdiff_t> before = caps;
                    std::ptrdiff_t end = run(sub.pc, pos, false, 0, false, false);
                    if (end >= 0) {
                        keep_changes(before);
                        pos = end;
                        ++pc;
                        continue;
                    }
                    break;
                }
                case Program::kRef: {
                    std::ptrdiff_t gs = caps[2 * static_cast<std::size_t>(in.x)], ge = caps[2 * static_cast<std::size_t>(in.x) + 1];
                    if (gs < 0 || ge < 0) break;
                    std::ptrdiff_t len = ge - gs;
                    if (pos + len > n_) break;
                    bool same = true;
                    for (std::ptrdiff_t k = 0; k < len && same; ++k) {
                        same = in.flag ? same_icase(s_[gs + k], s_[pos + k], in.y != 0) : s_[gs + k] == s_[pos + k];
                    }
                    if (same) {
                        pos += len;
                        ++pc;
                        continue;
                    }
                    break;
                }
                case Program::kMark:
                    stack.push_back({2, in.x, regs[static_cast<std::size_t>(in.x)]});
                    regs[static_cast<std::size_t>(in.x)] = pos;
                    ++pc;
                    continue;
                case Program::kCheck:
                    pc = pos == regs[static_cast<std::size_t>(in.x)] ? in.y : pc + 1;
                    continue;
                case Program::kCond:
                    pc = caps[2 * static_cast<std::size_t>(in.x) + 1] >= 0 ? pc + 1 : in.y;
                    continue;
                case Program::kMatch:
                    if (!top) return pos;
                    if (must_advance && pos == start) break;
                    if (full && pos != n_) break;
                    return pos;
                case Program::kFail: break;
            }
            if (!backtrack()) return -1;
        }
    }

private:
    bool at(int kind, std::ptrdiff_t pos, bool ascii) const {
        switch (kind) {
            case kBol:
            case kBegin: return pos == 0;
            case kBolM: return pos == 0 || s_[pos - 1] == '\n';
            case kEol: return pos == n_ || (pos + 1 == n_ && s_[pos] == '\n');
            case kEolM: return pos == n_ || s_[pos] == '\n';
            case kEnd: return pos == n_;
            case kBound:
            case kNotBound: {
                if (n_ == 0) return false;
                bool before = pos > 0 && is_word(s_[pos - 1], ascii);
                bool after = pos < n_ && is_word(s_[pos], ascii);
                return (before != after) == (kind == kBound);
            }
        }
        return false;
    }

    const Program &prog_;
    const char32_t *s_;
    std::ptrdiff_t n_;
    std::uint64_t budget_;
    std::uint64_t steps_ = 0;
};

}  // namespace

bool is_unicode_digit(char32_t c) { return c < 0x80 ? ascii_digit(c) : in_table(kDigit, c); }
bool is_unicode_word(char32_t c) { return c < 0x80 ? ascii_word(c) : in_table(kWord, c); }
bool is_unicode_space(char32_t c) { return in_table(kSpace, c); }

void append_utf8(std::string &out, char32_t cp) {
    if (cp >= 0xDC80 && cp <= 0xDCFF) {
        out += static_cast<char>(cp - 0xDC00); /* surrogateescape: the byte it stood for */
    } else if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

std::string to_utf8(std::u32string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char32_t c : s) append_utf8(out, c);
    return out;
}

Text Text::from_utf8(std::string_view s) {
    Text t;
    t.chars.reserve(s.size());
    t.offsets.reserve(s.size() + 1);
    std::size_t i = 0;
    while (i < s.size()) {
        unsigned char b = static_cast<unsigned char>(s[i]);
        char32_t cp = 0;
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
        t.offsets.push_back(i);
        if (ok) {
            t.chars.push_back(cp);
            i += len;
        } else {
            t.chars.push_back(0xDC00 + b);
            ++i;
        }
    }
    t.offsets.push_back(s.size());
    return t;
}

Pattern Pattern::compile(std::string_view pattern, unsigned flags) {
    Text text = Text::from_utf8(pattern);
    std::vector<Node> nodes;
    auto prog = std::make_shared<Program>();
    Parser parser(std::move(text.chars), flags, nodes, prog->sets);
    int root = parser.parse();
    parser.check_conditions();
    prog->groups = parser.groups();
    prog->names = parser.names();
    Compiler compiler(nodes, *prog);
    compiler.widths = [&parser](int id) { return parser.width(id); };
    compiler.emit(root);
    prog->code.push_back({Program::kMatch, true});
    prog->first_char = first_char(nodes, root);
    Pattern p;
    p.program_ = std::move(prog);
    return p;
}

std::size_t Pattern::groups() const { return program_->groups; }

const std::vector<std::pair<std::string, std::size_t>> &Pattern::names() const { return program_->names; }

std::optional<std::size_t> Pattern::group_index(std::string_view name) const {
    for (const auto &entry : program_->names) {
        if (entry.first == name) return entry.second;
    }
    return std::nullopt;
}

std::optional<Pattern::Match> Pattern::exec(const Text &text, std::size_t pos, Mode mode, bool must_advance,
                                            std::size_t endpos) const {
    const Program &prog = *program_;
    std::size_t n = std::min(endpos, text.size());
    if (pos > n) return std::nullopt;
    Matcher m(prog, text.chars.data(), n, budget_);
    for (std::size_t start = pos; start <= n; ++start) {
        if (mode == Mode::kSearch && prog.first_char) {
            const char32_t *b = text.chars.data();
            const char32_t *hit = std::find(b + start, b + n, *prog.first_char);
            if (hit == b + n) return std::nullopt;
            start = static_cast<std::size_t>(hit - b);
        }
        std::fill(m.caps.begin(), m.caps.end(), -1);
        std::ptrdiff_t end = m.run(0, static_cast<std::ptrdiff_t>(start), true, static_cast<std::ptrdiff_t>(start),
                                   must_advance && start == pos, mode == Mode::kFullMatch);
        if (end >= 0) {
            Match match;
            match.spans = m.caps;
            match.spans[0] = static_cast<std::ptrdiff_t>(start);
            match.spans[1] = end;
            for (std::size_t g = 1; g <= prog.groups; ++g) {
                if (match.spans[2 * g] < 0 || match.spans[2 * g + 1] < 0) match.spans[2 * g] = match.spans[2 * g + 1] = -1;
            }
            return match;
        }
        if (mode != Mode::kSearch) break;
    }
    return std::nullopt;
}

Template Template::parse(std::string_view repl, const Pattern &pattern) {
    Text t = Text::from_utf8(repl);
    const std::u32string &s = t.chars;
    Template out;
    std::string literal;
    std::size_t i = 0;
    auto error = [&](const std::string &msg, std::size_t back = 0) {
        throw PatternError(msg + " at position " + std::to_string(i - back));
    };
    auto add_group = [&](std::size_t index, std::size_t back) {
        if (index > pattern.groups()) error("invalid group reference " + std::to_string(index), back);
        out.pieces_.push_back({literal, -1});
        literal.clear();
        out.pieces_.push_back({"", static_cast<std::ptrdiff_t>(index)});
    };
    auto octal = [](char32_t c) { return c >= '0' && c <= '7'; };
    while (i < s.size()) {
        char32_t c = s[i++];
        if (c != '\\') {
            append_utf8(literal, c);
            continue;
        }
        if (i >= s.size()) error("bad escape (end of pattern)", 1);
        c = s[i++];
        if (c == 'g') {
            if (i >= s.size() || s[i] != '<') error("missing <");
            ++i;
            std::size_t start = i;
            while (i < s.size() && s[i] != '>') ++i;
            if (i == start) error("missing group name");
            if (i >= s.size()) error("missing >, unterminated name", i - start);
            std::u32string name = s.substr(start, i - start);
            ++i;
            if (is_decimal_ascii(name)) {
                std::size_t index = 0;
                for (char32_t d : name) {
                    index = index * 10 + (d - '0');
                    if (index > 1073741823) error("invalid group reference " + to_utf8(name), name.size() + 1);
                }
                add_group(index, name.size() + 1);
            } else {
                if (!is_identifier(name)) error("bad character in group name " + repr(name), name.size() + 1);
                std::optional<std::size_t> index = pattern.group_index(to_utf8(name));
                if (!index) throw PatternError("unknown group name " + repr(name));
                add_group(*index, name.size() + 1);
            }
        } else if (c == '0') {
            unsigned v = 0;
            for (int k = 0; k < 2 && i < s.size() && octal(s[i]); ++k) v = v * 8 + (s[i++] - '0');
            append_utf8(literal, v & 0xFF);
        } else if (ascii_digit(c)) {
            std::u32string digits(1, c);
            bool is_octal = false;
            if (i < s.size() && ascii_digit(s[i])) {
                digits += s[i++];
                if (octal(c) && octal(digits[1]) && i < s.size() && octal(s[i])) {
                    digits += s[i++];
                    is_octal = true;
                    unsigned v = (digits[0] - '0') * 64 + (digits[1] - '0') * 8 + (digits[2] - '0');
                    if (v > 0377) error("octal escape value \\" + to_utf8(digits) + " outside of range 0-0o377", digits.size() + 1);
                    append_utf8(literal, v);
                }
            }
            if (!is_octal) {
                std::size_t index = 0;
                for (char32_t d : digits) index = index * 10 + (d - '0');
                add_group(index, digits.size());
            }
        } else {
            switch (c) {
                case 'a': literal += '\a'; break;
                case 'b': literal += '\b'; break;
                case 'f': literal += '\f'; break;
                case 'n': literal += '\n'; break;
                case 'r': literal += '\r'; break;
                case 't': literal += '\t'; break;
                case 'v': literal += '\v'; break;
                case '\\': literal += '\\'; break;
                default:
                    if (c < 0x80 && ascii_alpha(c)) error("bad escape \\" + to_utf8(std::u32string(1, c)), 2);
                    literal += '\\';
                    append_utf8(literal, c);
            }
        }
    }
    out.pieces_.push_back({literal, -1});
    return out;
}

std::string Template::expand(const Text &text, const Pattern::Match &m) const {
    std::string out;
    for (const Piece &piece : pieces_) {
        if (piece.group < 0) {
            out += piece.literal;
        } else if (m.matched(static_cast<std::size_t>(piece.group))) {
            std::size_t g = static_cast<std::size_t>(piece.group);
            out += to_utf8(std::u32string_view(text.chars).substr(static_cast<std::size_t>(m.start(g)),
                                                                  static_cast<std::size_t>(m.end(g) - m.start(g))));
        }
    }
    return out;
}

std::string escape(std::string_view s) {
    /* Python 3.7+ escapes only the characters that mean something in a pattern. */
    static const char special[] = "()[]{}?*+-|^$\\.&~# \t\n\r\v\f";
    std::string out;
    for (char c : s) {
        if (c != '\0' && std::strchr(special, c)) out += '\\';
        out += c;
    }
    return out;
}

std::vector<Pattern::Match> find_all(const Pattern &pattern, const Text &text, std::size_t pos) {
    std::vector<Pattern::Match> out;
    bool must_advance = false;
    while (pos <= text.size()) {
        auto m = pattern.exec(text, pos, Pattern::Mode::kSearch, must_advance);
        if (!m) break;
        must_advance = m->end() == m->start();
        pos = static_cast<std::size_t>(m->end());
        out.push_back(std::move(*m));
    }
    return out;
}

std::string substitute(const Pattern &pattern, const Text &text,
                       const std::function<std::string(const Pattern::Match &)> &repl, std::size_t count,
                       std::size_t *made) {
    std::string out;
    std::size_t pos = 0, last = 0, n = 0;
    bool must_advance = false;
    while (pos <= text.size() && (count == 0 || n < count)) {
        auto m = pattern.exec(text, pos, Pattern::Mode::kSearch, must_advance);
        if (!m) break;
        std::size_t b = static_cast<std::size_t>(m->start()), e = static_cast<std::size_t>(m->end());
        out.append(to_utf8(std::u32string_view(text.chars).substr(last, b - last)));
        out += repl(*m);
        ++n;
        last = e;
        must_advance = e == b;
        pos = e;
    }
    out.append(to_utf8(std::u32string_view(text.chars).substr(last)));
    if (made) *made = n;
    return out;
}

}  // namespace regex
}  // namespace mmrl
