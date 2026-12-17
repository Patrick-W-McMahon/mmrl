/* The --match-filters language, written to behave like yt-dlp's match_str. */
#include "match_filter.hpp"

#include "manifest.hpp"
#include "outtmpl.hpp"
#include "pyregex.hpp"

#include <array>
#include <cctype>
#include <cmath>
#include <utility>
#include <vector>

namespace mmrl {
namespace {

bool space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v'; }

std::string strip(const std::string &s) {
    std::size_t a = 0, b = s.size();
    while (a < b && space(s[a])) ++a;
    while (b > a && space(s[b - 1])) --b;
    return s.substr(a, b - a);
}

std::size_t skip_spaces(const std::string &s, std::size_t i) {
    while (i < s.size() && space(s[i])) ++i;
    return i;
}

bool key_char(char c) { return (c >= 'a' && c <= 'z') || c == '_'; }

bool word_char(unsigned char c) { return std::isalnum(c) || c == '_' || c >= 0x80; }

/* The unit names parse_filesize takes, with their sizes, in the order it tries them. */
const std::vector<std::pair<std::string, double>> &unit_table() {
    static const std::vector<std::pair<std::string, double>> table = [] {
        std::vector<std::pair<std::string, double>> t = {{"B", 1}, {"b", 1}, {"bytes", 1}};
        const char *const prefixes = "KMGTPEZY";
        const char *const decimal[] = {"kilo", "mega", "giga", "tera", "peta", "exa", "zetta", "yotta"};
        const char *const binary[] = {"kibi", "mebi", "gibi", "tebi", "pebi", "exbi", "zebi", "yobi"};
        for (int i = 0; i < 8; ++i) {
            double si = std::pow(1000.0, i + 1), bin = std::pow(1024.0, i + 1);
            char up = prefixes[i], low = static_cast<char>(std::tolower(static_cast<unsigned char>(up)));
            t.push_back({std::string(1, up) + "iB", bin});
            t.push_back({std::string(1, up) + "B", si});
            t.push_back({std::string(1, low) + "B", bin});
            t.push_back({std::string(1, up) + "b", si});
            t.push_back({std::string(1, low) + "b", si});
            t.push_back({std::string(decimal[i]) + "bytes", si});
            t.push_back({std::string(binary[i]) + "bytes", bin});
        }
        return t;
    }();
    return table;
}

/* Text that is neither a number nor a known unit. */
std::optional<double> numeric_value(const std::string &text) {
    if (auto i = parse_python_int(text)) return static_cast<double>(*i);
    if (auto f = parse_filesize(text)) return f;
    if (auto f = parse_filesize(text + "B")) return f;
    if (auto d = parse_duration(text)) return d;
    return std::nullopt;
}

enum class Op { Contains, StartsWith, EndsWith, Search, Le, Lt, Ge, Gt, Eq };

struct OpName {
    const char *text;
    Op op;
};

constexpr std::array<OpName, 9> kOps = {{{"*=", Op::Contains},
                                          {"^=", Op::StartsWith},
                                          {"$=", Op::EndsWith},
                                          {"~=", Op::Search},
                                          {"<=", Op::Le},
                                          {"<", Op::Lt},
                                          {">=", Op::Ge},
                                          {">", Op::Gt},
                                          {"=", Op::Eq}}};

bool string_op(Op op) { return op == Op::Contains || op == Op::StartsWith || op == Op::EndsWith || op == Op::Search; }

struct Comparison {
    std::string key;
    bool negated = false;
    const OpName *op = nullptr;
    bool none_inclusive = false;
    std::string value;
};

/* The value part: a quoted string running to the end, or the rest. */
std::optional<std::pair<std::string, char>> parse_value(const std::string &s, std::size_t i) {
    if (i >= s.size()) return std::nullopt;
    char q = s[i];
    if ((q == '"' || q == '\'') && s.size() - i >= 3 && s.back() == q) {
        std::string inner = s.substr(i + 1, s.size() - i - 2);
        if (inner.find('\n') == std::string::npos) return std::make_pair(inner, q);
    }
    std::string rest = s.substr(i);
    if (rest.find('\n') != std::string::npos) return std::nullopt;
    return std::make_pair(rest, '\0');
}

std::optional<Comparison> parse_comparison(const std::string &s) {
    std::size_t i = 0;
    while (i < s.size() && key_char(s[i])) ++i;
    if (i == 0) return std::nullopt;
    Comparison c;
    c.key = s.substr(0, i);
    i = skip_spaces(s, i);
    std::size_t at_op = i;
    for (int negation = 1; negation >= 0; --negation) {
        std::size_t j = at_op;
        if (negation) {
            if (j >= s.size() || s[j] != '!') continue;
            j = skip_spaces(s, j + 1);
        }
        for (const OpName &op : kOps) {
            std::size_t n = std::char_traits<char>::length(op.text);
            if (s.compare(j, n, op.text) != 0) continue;
            std::size_t k = j + n;
            for (int inclusive = 1; inclusive >= 0; --inclusive) {
                std::size_t m = k;
                if (inclusive) {
                    m = skip_spaces(s, m);
                    if (m >= s.size() || s[m] != '?') continue;
                    ++m;
                }
                m = skip_spaces(s, m);
                if (auto v = parse_value(s, m)) {
                    c.negated = negation != 0;
                    c.op = &op;
                    c.none_inclusive = inclusive != 0;
                    c.value = v->first;
                    if (v->second) {
                        std::string escaped = std::string("\\") + v->second, plain(1, v->second);
                        for (std::size_t p = 0; (p = c.value.find(escaped, p)) != std::string::npos; p += 1)
                            c.value.replace(p, 2, plain);
                    }
                    return c;
                }
            }
        }
    }
    return std::nullopt;
}

bool is_number(const Value &v) { return v.is_number() || v.is_bool(); }
double number_of(const Value &v) { return v.is_bool() ? (v.as_bool() ? 1.0 : 0.0) : v.as_double(); }

[[noreturn]] void type_error(const std::string &key) {
    throw MatchTypeError("cannot compare field " + key + " this way");
}

bool compare(const Comparison &c, const Value &actual, const std::optional<double> &number) {
    const Op op = c.op->op;
    if (number) {
        double a = number_of(actual), b = *number;
        switch (op) {
        case Op::Le: return a <= b;
        case Op::Lt: return a < b;
        case Op::Ge: return a >= b;
        case Op::Gt: return a > b;
        case Op::Eq: return a == b;
        default: type_error(c.key);
        }
    }
    const std::string &want = c.value;
    if (actual.is_string()) {
        const std::string &a = actual.as_string();
        switch (op) {
        case Op::Contains: return a.find(want) != std::string::npos;
        case Op::StartsWith: return a.compare(0, want.size(), want) == 0;
        case Op::EndsWith: return a.size() >= want.size() && a.compare(a.size() - want.size(), want.size(), want) == 0;
        case Op::Search: {
            std::optional<PyRegex> re;
            try {
                re.emplace(want);
            } catch (const Error &e) {
                throw MatchTypeError(e.what());
            }
            return re->search(a).has_value();
        }
        case Op::Le: return a <= want;
        case Op::Lt: return a < want;
        case Op::Ge: return a >= want;
        case Op::Gt: return a > want;
        case Op::Eq: return a == want;
        }
    }
    if (op == Op::Eq) return false;
    if (op == Op::Contains && actual.is_array()) {
        for (const Value &item : actual.items())
            if (item.is_string() && item.as_string() == want) return true;
        return false;
    }
    if (op == Op::Contains && actual.is_object()) return actual.find(want) != nullptr;
    type_error(c.key);
}

bool match_one(const std::string &raw, const Value &info, const MatchIncomplete &incomplete) {
    const std::string part = strip(raw);
    if (auto c = parse_comparison(part)) {
        const Value *found = info.find(c->key);
        Value null_value;
        const Value &actual = found ? *found : null_value;
        std::optional<double> number;
        if (is_number(actual)) number = numeric_value(c->value);
        if (number && string_op(c->op->op))
            throw Error(MMRL_ERR_INVALID_ARGUMENT, std::string("Operator ") + c->op->text + " only supports string values!");
        if (actual.is_null()) return incomplete.has(c->key) || c->none_inclusive;
        bool result = compare(*c, actual, number);
        return c->negated ? !result : result;
    }
    std::size_t i = 0;
    bool negated = false;
    if (!part.empty() && part[0] == '!') {
        negated = true;
        i = skip_spaces(part, 1);
    }
    std::size_t k = i;
    while (i < part.size() && key_char(part[i])) ++i;
    if (i > k && i == part.size() && (negated || k == 0)) {
        std::string key = part.substr(k);
        const Value *found = info.find(key);
        bool missing = !found || found->is_null();
        if (missing && incomplete.has(key)) return true;
        if (found && found->is_bool()) return negated ? !found->as_bool() : found->as_bool();
        return negated ? missing : !missing;
    }
    throw Error(MMRL_ERR_INVALID_ARGUMENT, "Invalid filter part " + python_repr(Value::string(raw)));
}

}  // namespace

std::optional<double> parse_filesize(const std::string &s) {
    std::size_t i = 0;
    while (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i]))) ++i;
    if (i == 0) return std::nullopt;
    std::string number = s.substr(0, i);
    if (i + 1 < s.size() && (s[i] == '.' || s[i] == ',') && std::isdigit(static_cast<unsigned char>(s[i + 1]))) {
        std::size_t j = i + 1;
        while (j < s.size() && std::isdigit(static_cast<unsigned char>(s[j]))) ++j;
        number += "." + s.substr(i + 1, j - i - 1);
        i = j;
    }
    i = skip_spaces(s, i);
    for (const auto &[unit, size] : unit_table()) {
        if (s.compare(i, unit.size(), unit) != 0) continue;
        std::size_t end = i + unit.size();
        bool boundary = end >= s.size() || !word_char(static_cast<unsigned char>(s[end]));
        if (!boundary) continue;
        return std::nearbyint(std::strtod(number.c_str(), nullptr) * size);
    }
    return std::nullopt;
}

bool match_str(const std::string &filter, const Value &info, const MatchIncomplete &incomplete) {
    std::size_t start = 0;
    for (std::size_t i = 0;; ++i) {
        if (i == filter.size() || (filter[i] == '&' && (i == 0 || filter[i - 1] != '\\'))) {
            std::string part = filter.substr(start, i - start);
            for (std::size_t p = 0; (p = part.find("\\&", p)) != std::string::npos; ++p) part.replace(p, 2, "&");
            if (!match_one(part, info, incomplete)) return false;
            if (i == filter.size()) break;
            start = i + 1;
        }
    }
    return true;
}

}  // namespace mmrl
