/*
 * From parsed options to the settings of a run: the batch file, the
 * --compat-options defaults, the checks on every option, the
 * postprocessors, and the settings themselves. The order of the checks and
 * the messages are yt-dlp's, so the same mistake gets the same answer.
 */
#include "cli.hpp"

#include "chapters.hpp"
#include "ffmpeg.hpp"
#include "internal.hpp"
#include "manifest.hpp"
#include "metadata.hpp"
#include "outtmpl.hpp"
#include "pyregex.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <ctime>
#include <set>
#include <stdexcept>

namespace mmrl::cli {

ParsedOptions finish_options(Parser &parser, Value opts, std::vector<std::string> args, const Environment &env);

namespace {

const char *const kWhen[] = {"pre_process", "after_filter", "video", "before_dl",
                             "post_process", "after_move", "after_video", "playlist"};

/* A failed check: parser.error with this message. */
struct Invalid {
    std::string message;
};

bool truthy(const Value *v) {
    if (!v) return false;
    switch (v->type()) {
        case Value::Type::Null: return false;
        case Value::Type::Bool: return v->as_bool();
        case Value::Type::Int: return v->as_int() != 0;
        case Value::Type::Double: return v->as_double() != 0;
        case Value::Type::String: return !v->as_string().empty();
        case Value::Type::Array: return !v->items().empty();
        case Value::Type::Object: return !v->members().empty();
    }
    return false;
}

std::string pystr(const Value &v) { return python_str(v); }

std::string strip_ws(const std::string &s) {
    const char *ws = " \t\n\r\f\v";
    std::size_t a = s.find_first_not_of(ws);
    if (a == std::string::npos) return {};
    std::size_t b = s.find_last_not_of(ws);
    return s.substr(a, b - a + 1);
}

std::string strip_chars(const std::string &s, char c) {
    std::size_t a = 0, b = s.size();
    while (a < b && s[a] == c) ++a;
    while (b > a && s[b - 1] == c) --b;
    return s.substr(a, b - a);
}

std::string py_repr(const std::string &s) { return python_repr(Value::string(s)); }

/* Python's `in` for a list or set held as an array of strings. */
bool contains(const Value &list, const std::string &s) {
    if (!list.is_array()) return false;
    for (const Value &v : list.items()) {
        if (v.is_string() && v.as_string() == s) return true;
    }
    return false;
}

void discard(Value &list, const std::string &s) {
    Value out = Value::array();
    for (const Value &v : list.items()) {
        if (!(v.is_string() && v.as_string() == s)) out.push(v);
    }
    list = std::move(out);
}

void add(Value &list, const std::string &s) {
    if (!contains(list, s)) list.push(Value::string(s));
}

Value sorted_strings(const Value &list) {
    std::vector<std::string> items;
    if (list.is_array()) {
        for (const Value &v : list.items()) items.push_back(v.as_string());
    }
    std::sort(items.begin(), items.end());
    items.erase(std::unique(items.begin(), items.end()), items.end());
    Value out = Value::array();
    for (auto &s : items) out.push(Value::string(s));
    return out;
}

/* yt-dlp's parse_bytes: "50", "1.5M", "2g" (powers of 1024), rounded half to even. */
std::optional<long long> parse_bytes(const std::string &s) {
    std::size_t i = 0;
    while (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i]))) ++i;
    if (i == 0) return std::nullopt;
    if (i < s.size() && s[i] == '.') {
        std::size_t j = i + 1;
        while (j < s.size() && std::isdigit(static_cast<unsigned char>(s[j]))) ++j;
        if (j == i + 1) return std::nullopt;
        i = j;
    }
    std::string number = s.substr(0, i), rest = s.substr(i);
    if (!rest.empty() && rest.back() == '\n') rest.pop_back(); /* "$" also matches before a final newline. */
    static const std::string units = "bkmgtpezy";
    std::size_t power = 0;
    if (rest.size() == 1) {
        char u = static_cast<char>(std::tolower(static_cast<unsigned char>(rest[0])));
        std::size_t at = units.find(u);
        if (at == std::string::npos || at == 0) return std::nullopt;
        power = at;
    } else if (!rest.empty()) {
        return std::nullopt;
    }
    double v = std::strtod(number.c_str(), nullptr) * std::pow(1024.0, static_cast<double>(power));
    return static_cast<long long>(std::nearbyint(v));
}

/* A whole number from a parse_duration result where it is one, as Python keeps ints. */
Value duration_value(double d) {
    if (std::isfinite(d) && d == std::floor(d) && std::fabs(d) < 9e15) return Value::integer(static_cast<long long>(d));
    return Value::number(d);
}

bool full(const PyRegex &re, const std::string &text, PyRegex::Match &m) {
    auto found = re.search(text);
    if (!found) return false;
    m = *found;
    return true;
}

std::optional<std::string> group(const PyRegex::Match &m, const char *name) {
    for (const auto &[n, v] : m.named()) {
        if (n == name) return v;
    }
    return std::nullopt;
}

/* ---- Dates (DateRange with strict date_from_str) ---- */

struct Date {
    int y = 1, m = 1, d = 1;
};

bool leap(int y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }
int month_days(int y, int m) {
    static const int days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    return m == 2 && leap(y) ? 29 : days[m - 1];
}

std::string iso(const Date &d) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%04d-%02d-%02d", d.y, d.m, d.d);
    return buf;
}

long long days_from_civil(int y, int m, int d) {
    y -= m <= 2;
    const long long era = (y >= 0 ? y : y - 399) / 400;
    const long long yoe = y - era * 400;
    const long long doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const long long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

Date civil_from_days(long long z) {
    z += 719468;
    const long long era = (z >= 0 ? z : z - 146096) / 146097;
    const long long doe = z - era * 146097;
    const long long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const long long doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const long long mp = (5 * doy + 2) / 153;
    Date out;
    out.d = static_cast<int>(doy - (153 * mp + 2) / 5 + 1);
    out.m = static_cast<int>(mp < 10 ? mp + 3 : mp - 9);
    out.y = static_cast<int>(yoe + era * 400 + (out.m <= 2));
    return out;
}

Date check_date(long long days) {
    if (days < days_from_civil(1, 1, 1) || days > days_from_civil(9999, 12, 31)) throw Invalid{"date value out of range"};
    return civil_from_days(days);
}

/* datetime.strptime(s, "%Y%m%d") for eight digits. */
Date strptime_ymd(const std::string &s) {
    std::size_t i = 4;
    auto digit = [&](std::size_t at) { return at < s.size() && s[at] >= '0' && s[at] <= '9'; };
    int y = std::stoi(s.substr(0, 4));
    /* %m: 1[0-2]|0[1-9]|[1-9] */
    int m = 0;
    if (s[i] == '1' && digit(i + 1) && s[i + 1] <= '2') {
        m = 10 + (s[i + 1] - '0');
        i += 2;
    } else if (s[i] == '0' && digit(i + 1) && s[i + 1] >= '1') {
        m = s[i + 1] - '0';
        i += 2;
    } else if (s[i] >= '1') {
        m = s[i] - '0';
        i += 1;
    } else {
        throw Invalid{"time data " + py_repr(s) + " does not match format '%Y%m%d'"};
    }
    /* %d: 3[01]|[12]\d|0[1-9]|[1-9] */
    int d = 0;
    if (i < s.size() && s[i] == '3' && digit(i + 1) && s[i + 1] <= '1') {
        d = 30 + (s[i + 1] - '0');
        i += 2;
    } else if (i < s.size() && (s[i] == '1' || s[i] == '2') && digit(i + 1)) {
        d = (s[i] - '0') * 10 + (s[i + 1] - '0');
        i += 2;
    } else if (i < s.size() && s[i] == '0' && digit(i + 1) && s[i + 1] >= '1') {
        d = s[i + 1] - '0';
        i += 2;
    } else if (i < s.size() && s[i] >= '1') {
        d = s[i] - '0';
        i += 1;
    } else {
        throw Invalid{"time data " + py_repr(s) + " does not match format '%Y%m%d'"};
    }
    if (i < s.size()) throw Invalid{"unconverted data remains: " + s.substr(i)};
    if (y < 1) throw Invalid{"year " + std::to_string(y) + " is out of range"};
    if (d > month_days(y, m)) throw Invalid{"day is out of range for month"};
    return {y, m, d};
}

Date today_utc() {
    std::time_t now = std::time(nullptr);
    return civil_from_days(static_cast<long long>(now / 86400) - (now % 86400 < 0 ? 1 : 0));
}

Date date_from_str(const std::string &s) {
    static const PyRegex strict("\\A(?:\\d{8}|(now|today|yesterday)(-\\d+(day|week|month|year)s?)?)\\Z");
    PyRegex::Match m;
    bool ascii_digits = true;
    for (char c : s) {
        if (static_cast<unsigned char>(c) >= 0x80) ascii_digits = false;
    }
    if (!ascii_digits || !full(strict, s, m)) throw Invalid{"Invalid date format \"" + s + "\""};
    if (s[0] >= '0' && s[0] <= '9') return strptime_ymd(s);
    Date base = today_utc();
    std::string word = *m.groups[1];
    long long days = days_from_civil(base.y, base.m, base.d);
    if (word == "yesterday") days -= 1;
    Date start = check_date(days);
    if (!m.groups[2]) return start;
    std::string rest = m.groups[2]->substr(1);
    std::size_t k = 0;
    while (k < rest.size() && std::isdigit(static_cast<unsigned char>(rest[k]))) ++k;
    long long n = -std::stoll(rest.substr(0, k));
    std::string unit = *m.groups[3];
    if (unit == "day" || unit == "week") return check_date(days + n * (unit == "week" ? 7 : 1));
    long long months = n * (unit == "year" ? 12 : 1);
    long long month = start.m + months - 1;
    long long year = start.y + (month >= 0 ? month / 12 : -((-month + 11) / 12));
    month = ((month % 12) + 12) % 12 + 1;
    if (year < 1 || year > 9999) throw Invalid{"year " + std::to_string(year) + " is out of range"};
    int day = std::min(start.d, month_days(static_cast<int>(year), static_cast<int>(month)));
    return {static_cast<int>(year), static_cast<int>(month), day};
}

Value date_range(const Value *start, const Value *end) {
    Date a{1, 1, 1}, b{9999, 12, 31};
    if (start && !start->is_null()) a = date_from_str(start->as_string());
    if (end && !end->is_null()) b = date_from_str(end->as_string());
    if (days_from_civil(a.y, a.m, a.d) > days_from_civil(b.y, b.m, b.d)) {
        throw Invalid{"Date range: \"" + iso(a) + " to " + iso(b) + "\" , the start date must be before the end date"};
    }
    Value out = Value::array();
    out.push(Value::string(iso(a)));
    out.push(Value::string(iso(b)));
    return out;
}

/* ---- Checks ---- */

struct Checker {
    Value &o;
    const Environment &env;
    std::vector<std::string> warnings, deprecations;

    const Value &get(const std::string &k) const {
        static const Value null;
        const Value *v = o.find(k);
        return v ? *v : null;
    }
    bool is(const std::string &k) const { return truthy(o.find(k)); }
    bool none(const std::string &k) const { return get(k).is_null(); }
    void set(const std::string &k, Value v) { o.set(k, std::move(v)); }

    [[noreturn]] static void fail(const std::string &msg) { throw Invalid{msg}; }

    static double num(const Value &v) { return v.is_int() ? static_cast<double>(v.as_int()) : v.as_double(); }

    void positive(const std::string &name, const Value &v, bool strict = false) {
        if (v.is_null()) return;
        double d = num(v);
        if (d > 0 || (!strict && d == 0)) return;
        fail(name + " \"" + pystr(v) + "\" must be positive" + (strict ? "" : " or 0"));
    }

    static void minmax(const Value &min, const Value &max, std::string min_name, std::string max_name = {}) {
        if (max.is_null() || min.is_null() || num(max) >= num(min)) return;
        if (max_name.empty()) {
            max_name = "max " + min_name;
            min_name = "min " + min_name;
        }
        fail(max_name + " \"" + pystr(max) + "\" must be must be greater than or equal to " + min_name + " \"" + pystr(min) + "\"");
    }

    static void invalid(const std::string &name, const Value &v) { fail("invalid " + name + " \"" + pystr(v) + "\" given"); }

    Value retries(const std::string &name, const Value &v) {
        if (v.is_null()) return v;
        if (v.is_int()) {
            positive(name + " retry count", v);
            return v;
        }
        if (v.is_double()) return v;
        const std::string s = v.as_string();
        if (s == "inf" || s == "infinite") return Value::number(HUGE_VAL);
        auto n = parse_python_int(s);
        if (!n) invalid(name + " retry count", v);
        Value out = Value::integer(*n);
        positive(name + " retry count", out);
        return out;
    }

    Value bytes(const std::string &name, const Value &v, bool strict = false) {
        if (v.is_null()) return v;
        if (v.is_int()) return v;
        auto n = parse_bytes(v.as_string());
        if (!n) invalid(name, v);
        Value out = Value::integer(*n);
        if (strict) positive(name, out, true);
        return out;
    }

    static void outtmpl(const std::string &tmpl, const std::string &msg) {
        try {
            TemplateOptions t;
            t.sanitize = false;
            evaluate_template(tmpl, Value::object(), t);
        } catch (const Error &e) {
            std::string why = e.what();
            const std::string prefix = "invalid output template: ";
            if (why.rfind(prefix, 0) == 0) why.erase(0, prefix.size());
            fail("invalid " + msg + " \"" + tmpl + "\": " + why);
        }
    }

    struct Chapters {
        Value patterns = Value::array();
        Value ranges = Value::array();
        bool from_url = false;
    };

    static Chapters chapters(const std::string &name, const Value &value, bool advanced) {
        Chapters out;
        if (!value.is_array()) return out;
        static const PyRegex timestamp("\\A(?:(?P<start_sign>-?)(?P<start>[^-]+))?\\s*-\\s*(?:(?P<end_sign>-?)(?P<end>[^-]+))?\\Z");
        auto stamp = [](const std::string &x) -> std::optional<double> {
            if (x == "inf" || x == "infinite") return HUGE_VAL;
            return parse_duration(x);
        };
        for (const Value &item : value.items()) {
            const std::string regex = item.as_string();
            if (advanced && regex == "*from-url") {
                out.from_url = true;
                continue;
            }
            if (regex.empty() || regex[0] != '*') {
                try {
                    PyRegex check(regex);
                } catch (const Error &e) {
                    fail("invalid " + name + " regex \"" + regex + "\" - " + e.what());
                }
                out.patterns.push(Value::string(regex));
                continue;
            }
            std::size_t pos = 1;
            for (;;) {
                std::size_t comma = regex.find(',', pos);
                std::string range = strip_ws(regex.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos));
                PyRegex::Match m;
                std::string err;
                std::optional<double> start, end;
                bool neg_start = false, neg_end = false;
                if (range != "-" && full(timestamp, range, m)) {
                    start = stamp(group(m, "start").value_or("0"));
                    end = stamp(group(m, "end").value_or("inf"));
                    neg_start = !group(m, "start_sign").value_or("").empty();
                    neg_end = !group(m, "end_sign").value_or("").empty();
                }
                if (!start || !end) {
                    err = "Must be of the form \"*start-end\"";
                } else if (!advanced && (neg_start || neg_end)) {
                    err = "Negative timestamps are not allowed";
                } else {
                    if (neg_start) *start = -*start;
                    if (neg_end) *end = -*end;
                    if (std::isinf(*end) && *end < 0) err = "\"-inf\" is not a valid end";
                }
                if (!err.empty()) fail("invalid " + name + " time range \"" + regex + "\". " + err);
                Value pair = Value::array();
                pair.push(duration_value(*start));
                pair.push(duration_value(*end));
                out.ranges.push(std::move(pair));
                if (comma == std::string::npos) break;
                pos = comma + 1;
            }
        }
        return out;
    }

    /* report_conflict: arg1 is reset to default when arg2 is set. */
    void conflict(const std::string &arg1, const std::string &opt1, const std::string &arg2, const std::string &opt2,
                  Value deflt = Value::boolean(false)) {
        if (!is(opt2)) return;
        if (is(opt1)) warnings.push_back(arg1 + " is ignored since " + arg2 + " was given");
        set(opt1, std::move(deflt));
    }
    void conflict_val(const std::string &arg1, const std::string &opt1, const std::string &arg2, bool val2,
                      Value deflt = Value::boolean(false), std::optional<bool> val1 = std::nullopt) {
        if (!val2) return;
        if (val1 ? *val1 : is(opt1)) warnings.push_back(arg1 + " is ignored since " + arg2 + " was given");
        set(opt1, std::move(deflt));
    }
    void unplayable(const std::string &arg1, const std::string &opt1, Value deflt = Value::boolean(false),
                    std::optional<bool> val1 = std::nullopt) {
        conflict_val(arg1, opt1, "--allow-unplayable-formats", is("allow_unplayable_formats"), std::move(deflt), val1);
    }
};

/* PlaylistEntries' parse error. */
void check_playlist_items(const std::string &spec) {
    try {
        parse_playlist_items(spec);
    } catch (const std::invalid_argument &e) {
        throw Invalid{"Invalid playlist-items " + py_repr(spec) + ": " + e.what()};
    }
}

const char *const kBrowsers[] = {"brave", "chrome", "chromium", "edge", "firefox", "opera", "safari", "vivaldi", "whale"};
const char *const kKeyrings[] = {"BASICTEXT", "GNOMEKEYRING", "KWALLET", "KWALLET5", "KWALLET6"};

Value cookies_from_browser(const std::string &spec) {
    static const PyRegex re(
        "\\A(?P<name>[^+:]+)(?:\\s*\\+\\s*(?P<keyring>[^:]+))?(?:\\s*:\\s*(?!:)(?P<profile>.+?))?(?:\\s*::\\s*(?P<container>.+))?\\Z");
    PyRegex::Match m;
    if (!full(re, spec, m)) throw Invalid{"invalid cookies from browser arguments: " + spec};
    std::string browser = *group(m, "name");
    std::transform(browser.begin(), browser.end(), browser.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (std::find(std::begin(kBrowsers), std::end(kBrowsers), browser) == std::end(kBrowsers)) {
        throw Invalid{"unsupported browser specified for cookies: \"" + browser +
                      "\". Supported browsers are: brave, chrome, chromium, edge, firefox, opera, safari, vivaldi, whale"};
    }
    auto keyring = group(m, "keyring");
    if (keyring) {
        std::transform(keyring->begin(), keyring->end(), keyring->begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
        if (std::find(std::begin(kKeyrings), std::end(kKeyrings), *keyring) == std::end(kKeyrings)) {
            throw Invalid{"unsupported keyring specified for cookies: \"" + *keyring +
                          "\". Supported keyrings are: BASICTEXT, GNOMEKEYRING, KWALLET, KWALLET5, KWALLET6"};
        }
    }
    auto opt = [](const std::optional<std::string> &s) { return s ? Value::string(*s) : Value(); };
    Value out = Value::array();
    out.push(Value::string(browser));
    out.push(opt(group(m, "profile")));
    out.push(opt(keyring));
    out.push(opt(group(m, "container")));
    return out;
}

/* ImpersonateTarget.from_str, as text: CLIENT[-VERSION][:OS[-OS_VERSION]]. */
Value impersonate_target(std::string spec) {
    std::transform(spec.begin(), spec.end(), spec.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    static const PyRegex re(
        "\\A(?:(?P<client>[^:-]+)(?:-(?P<version>[^:-]+))?)?(?::(?:(?P<os>[^:-]+)(?:-(?P<os_version>[^:-]+))?)?)?\\Z");
    PyRegex::Match m;
    if (!full(re, spec, m)) throw Invalid{"Invalid impersonate target \"" + spec + "\""};
    auto join = [](const std::optional<std::string> &a, const std::optional<std::string> &b) {
        std::string out = a.value_or("");
        if (b && !b->empty()) out += (out.empty() ? "" : "-") + *b;
        return out;
    };
    std::string text = join(group(m, "client"), group(m, "version")) + ":" + join(group(m, "os"), group(m, "os_version"));
    while (!text.empty() && text.back() == ':') text.pop_back();
    return Value::string(text);
}

/* get_external_downloader: the downloader's name, or empty. */
std::string external_downloader(const std::string &path) {
    std::size_t cut = path.find_last_of("/\\");
    std::string base = cut == std::string::npos ? path : path.substr(cut + 1);
    std::size_t dot = base.rfind('.');
    std::size_t lead = base.find_first_not_of('.');
    if (dot != std::string::npos && lead != std::string::npos && dot > lead) base = base.substr(0, dot);
    static const std::pair<const char *, const char *> kinds[] = {
        {"curl", "curl"}, {"axel", "axel"}, {"wget", "wget"}, {"aria2c", "aria2c"}, {"httpie", "http"}, {"ffmpeg", "ffmpeg"}};
    for (const auto &[name, exe] : kinds) {
        if (base == name) return name;
    }
    for (const auto &[name, exe] : kinds) {
        if (base.find(exe) != std::string::npos) return name;
    }
    return {};
}

std::vector<std::string> split(const std::string &s, char sep, int max = -1) {
    std::vector<std::string> out;
    std::size_t pos = 0;
    for (;;) {
        std::size_t at = s.find(sep, pos);
        if (at == std::string::npos || (max >= 0 && static_cast<int>(out.size()) >= max)) {
            out.push_back(s.substr(pos));
            break;
        }
        out.push_back(s.substr(pos, at - pos));
        pos = at + 1;
    }
    return out;
}

/* set_compat_opts */
void set_compat_opts(Value &o) {
    Value &compat = *o.find("compat_opts");
    auto unused = [&](const std::string &name) {
        if (!contains(compat, name)) return false;
        discard(compat, name);
        add(compat, "*" + name);
        return true;
    };
    /* Returns 1 (set from compat), 0 (compat unused), -1 (no compat). */
    auto set_default = [&](const std::string &compat_name, const std::string &opt, Value deflt, bool remove_compat = true) {
        const Value *attr = o.find(opt);
        bool is_none = !attr || attr->is_null();
        if (contains(compat, compat_name)) {
            if (is_none) {
                o.set(opt, Value::boolean(!truthy(&deflt)));
                return 1;
            }
            if (remove_compat) unused(compat_name);
            return 0;
        }
        if (is_none) o.set(opt, std::move(deflt));
        return -1;
    };
    set_default("abort-on-error", "ignoreerrors", Value::string("only_download"));
    set_default("no-playlist-metafiles", "allow_playlist_files", Value::boolean(true));
    set_default("no-clean-infojson", "clean_infojson", Value::boolean(true));
    if (contains(compat, "no-attach-info-json")) {
        if (truthy(o.find("embed_infojson"))) unused("no-attach-info-json");
        else o.set("embed_infojson", Value::boolean(false));
    }
    if (contains(compat, "format-sort")) {
        Value &sort = *o.find("format_sort");
        for (const char *f : {"hasaud", "lang", "quality", "tbr", "filesize", "vbr", "height", "width", "proto", "vext",
                              "abr", "aext", "fps", "fs_approx", "source", "id"}) {
            sort.push(Value::string(f));
        }
    }
    if (contains(compat, "mtime-by-default")) {
        const Value *u = o.find("updatetime");
        if (!u || u->is_null()) o.set("updatetime", Value::boolean(true));
        else unused("mtime-by-default");
    }
    int video = set_default("multistreams", "allow_multiple_video_streams", Value::boolean(false), false);
    int audio = set_default("multistreams", "allow_multiple_audio_streams", Value::boolean(false), false);
    if (video == 0 && audio == 0) unused("multistreams");
    if (contains(compat, "filename")) {
        Value &outtmpl = *o.find("outtmpl");
        const Value *d = outtmpl.find("default");
        if (!d || d->is_null()) outtmpl.set("default", Value::string("%(title)s-%(id)s.%(ext)s"));
        else unused("filename");
    }
}

Value metadata_actions(const std::string &when, const Value &entries) {
    Value out = Value::array();
    for (const Value &f : entries.items()) {
        std::vector<MetadataAction> actions;
        try {
            if (f.is_string()) {
                actions.push_back(parse_metadata_option(when + ":" + f.as_string()));
            } else {
                const auto &a = f.items();
                actions = replace_in_metadata_option(when + ":" + a[0].as_string(), a[1].as_string(), a[2].as_string());
            }
        } catch (const Error &e) {
            throw Invalid{e.what()};
        }
        for (const auto &a : actions) {
            Value item = Value::array();
            if (a.kind == MetadataAction::Kind::Interpret) {
                item.push(Value::string("interpretter"));
                item.push(Value::string(a.a));
                item.push(Value::string(a.b));
            } else {
                item.push(Value::string("replacer"));
                item.push(Value::string(a.a));
                item.push(Value::string(a.b));
                item.push(Value::string(a.c));
            }
            out.push(std::move(item));
        }
    }
    return out;
}

Value retry_sleep_function(const std::string &key, const std::string &expr) {
    static const PyRegex re("\\A(?:(linear|exp)=)?(\\d+(?:\\.\\d+)?)(?::(\\d+(?:\\.\\d+)?)?)?(?::(\\d+(?:\\.\\d+)?))?\\Z");
    PyRegex::Match m;
    std::string stripped = strip_ws(expr);
    if (!full(re, stripped, m)) throw Invalid{"invalid " + key + " retry sleep expression " + py_repr(expr)};
    const auto &op = m.groups[1], &start = m.groups[2], &limit = m.groups[3], &step = m.groups[4];
    auto f = [](const std::string &s) { return std::strtod(s.c_str(), nullptr); };
    Value out = Value::object();
    double start_v = f(*start);
    double limit_v = limit && !limit->empty() ? f(*limit) : HUGE_VAL;
    double step_v;
    if (op && *op == "exp") {
        step_v = step && !step->empty() ? f(*step) : 2.0;
        out.set("kind", Value::string("exp"));
    } else {
        double default_step = (op || (limit && !limit->empty())) ? start_v : 0.0;
        step_v = step && !step->empty() ? f(*step) : default_step;
        out.set("kind", Value::string("linear"));
    }
    out.set("start", Value::number(start_v));
    out.set("step", Value::number(step_v));
    out.set("limit", Value::number(limit_v));
    return out;
}

void validate_options_first(Checker &c) {
    Value &o = c.o;
    /* Usernames and passwords */
    int logins = (c.is("usenetrc") ? 1 : 0) + (c.is("netrc_cmd") ? 1 : 0) + (c.is("username") ? 1 : 0);
    if (logins > 1) Checker::fail(".netrc, netrc command and username/password are mutually exclusive options");
    if (!c.none("password") && c.none("username")) Checker::fail("account username missing");
    if (!c.none("ap_password") && c.none("ap_username")) Checker::fail("TV Provider account username missing");
    if (!c.none("ap_mso")) {
        /* MMRL has no TV provider sign-ins. */
        Checker::fail("Unsupported TV Provider \"" + pystr(c.get("ap_mso")) +
                      "\", use --ap-list-mso to get a list of supported TV Providers");
    }

    /* Numbers */
    c.positive("autonumber start", c.get("autonumber_start"));
    c.positive("autonumber size", c.get("autonumber_size"), true);
    c.positive("concurrent fragments", c.get("concurrent_fragment_downloads"), true);
    c.positive("playlist start", c.get("playliststart"), true);
    const Value &end = c.get("playlistend");
    if (!(end.is_int() && end.as_int() == -1)) Checker::minmax(c.get("playliststart"), end, "playlist start", "playlist end");

    /* Time ranges */
    c.positive("subtitles sleep interval", c.get("sleep_interval_subtitles"));
    c.positive("requests sleep interval", c.get("sleep_interval_requests"));
    c.positive("sleep interval", c.get("sleep_interval"));
    c.positive("max sleep interval", c.get("max_sleep_interval"));
    if (c.none("sleep_interval")) {
        if (!c.none("max_sleep_interval")) Checker::fail("min sleep interval must be specified; use --min-sleep-interval");
    } else if (c.none("max_sleep_interval")) {
        c.set("max_sleep_interval", c.get("sleep_interval"));
    } else {
        Checker::minmax(c.get("sleep_interval"), c.get("max_sleep_interval"), "sleep interval");
    }

    if (!c.none("wait_for_video")) {
        const std::string w = c.get("wait_for_video").as_string();
        auto parts = split(w, '-', 1);
        std::optional<double> min_wait = parse_duration(parts[0]);
        std::optional<double> max_wait = parts.size() > 1 ? parse_duration(parts[1]) : std::nullopt;
        if (!min_wait || (!max_wait && w.find('-') != std::string::npos)) {
            Checker::invalid("time range to wait for video", c.get("wait_for_video"));
        }
        Value lo = duration_value(*min_wait), hi = max_wait ? duration_value(*max_wait) : Value();
        Checker::minmax(lo, hi, "time range to wait for video");
        Value pair = Value::array();
        pair.push(lo);
        pair.push(hi);
        c.set("wait_for_video", std::move(pair));
    }

    /* Format sort */
    static const PyRegex sort_re("\\A *((?P<reverse>\\+)?(?P<field>[a-zA-Z0-9_]+)((?P<separator>[~:])(?P<limit>.*?))?)? *$");
    for (const Value &f : c.get("format_sort").items()) {
        PyRegex::Match m;
        if (!full(sort_re, f.as_string(), m)) Checker::invalid("format sorting", f);
    }

    /* Postprocessor formats */
    if (c.get("convertsubtitles").is_string() && c.get("convertsubtitles").as_string() == "none") c.set("convertsubtitles", Value());
    if (c.get("convertthumbnails").is_string() && c.get("convertthumbnails").as_string() == "none") c.set("convertthumbnails", Value());

    if (!c.none("merge_output_format")) {
        const std::string m = c.get("merge_output_format").as_string();
        bool ok = false;
        for (const char *ext : {"avi", "flv", "mkv", "mov", "mp4", "webm"}) {
            if (m.rfind(ext, 0) == 0) ok = true;
        }
        if (!ok) Checker::invalid("merge output format", c.get("merge_output_format"));
    }
    if (!c.none("audioformat") && !pp::valid_audio_format(c.get("audioformat").as_string())) Checker::invalid("audio format", c.get("audioformat"));
    if (!c.none("convertsubtitles") && !pp::valid_subtitle_format(c.get("convertsubtitles").as_string())) {
        Checker::invalid("subtitle format", c.get("convertsubtitles"));
    }
    if (!c.none("convertthumbnails") && !pp::valid_thumbnail_format(c.get("convertthumbnails").as_string())) {
        Checker::invalid("thumbnail format", c.get("convertthumbnails"));
    }
    if (!c.none("recodevideo") && !pp::valid_recode_format(c.get("recodevideo").as_string())) {
        Checker::invalid("recode video format", c.get("recodevideo"));
    }
    if (!c.none("remuxvideo") && !pp::valid_remux_format(c.get("remuxvideo").as_string())) {
        Checker::invalid("remux video format", c.get("remuxvideo"));
    }
    if (c.is("audioquality")) {
        std::string q = strip_chars(strip_chars(c.get("audioquality").as_string(), 'k'), 'K');
        c.set("audioquality", Value::string(q));
        long long n = 0;
        if (auto f = parse_python_float(q); f && std::isfinite(*f) && std::fabs(*f) < 9.2e18) n = static_cast<long long>(*f);
        c.positive("audio quality", Value::integer(n));
    }

    /* Retries */
    c.set("retries", c.retries("download", c.get("retries")));
    c.set("fragment_retries", c.retries("fragment", c.get("fragment_retries")));
    c.set("extractor_retries", c.retries("extractor", c.get("extractor_retries")));
    c.set("file_access_retries", c.retries("file access", c.get("file_access_retries")));

    /* Retry sleep functions */
    Value sleeps = Value::object();
    for (const auto &[key, expr] : c.get("retry_sleep").members()) {
        if (!truthy(&expr)) continue;
        sleeps.set(key, retry_sleep_function(key, expr.as_string()));
    }
    c.set("retry_sleep", std::move(sleeps));

    /* Bytes */
    c.set("ratelimit", c.bytes("rate limit", c.get("ratelimit"), true));
    c.set("throttledratelimit", c.bytes("throttled rate limit", c.get("throttledratelimit")));
    c.set("min_filesize", c.bytes("min filesize", c.get("min_filesize")));
    c.set("max_filesize", c.bytes("max filesize", c.get("max_filesize")));
    c.set("buffersize", c.bytes("buffer size", c.get("buffersize"), true));
    c.set("http_chunk_size", c.bytes("http chunk size", c.get("http_chunk_size")));

    /* Output templates */
    for (const auto &[k, t] : c.get("outtmpl").members()) Checker::outtmpl(t.as_string(), k + " output template");
    for (const auto &[k, list] : c.get("forceprint").members()) {
        for (const Value &t : list.items()) Checker::outtmpl(t.as_string(), k + " print template");
    }
    for (const auto &[k, list] : c.get("print_to_file").members()) {
        for (const Value &pair : list.items()) {
            Checker::outtmpl(pair.items()[0].as_string(), k + " print to file template");
            Checker::outtmpl(pair.items()[1].as_string(), k + " print to file filename");
        }
    }
    Checker::outtmpl(c.get("sponsorblock_chapter_title").as_string(), "SponsorBlock chapter title");
    for (const auto &[k, t] : c.get("progress_template").members()) {
        std::string name = k.find("-title") != std::string::npos ? k.substr(0, k.size() >= 6 ? k.size() - 6 : 0) + " console title"
                                                                 : k + " progress";
        Checker::outtmpl(t.as_string(), name + " template");
    }
    {
        Value &outtmpl = *o.find("outtmpl");
        const Value *d = outtmpl.find("default");
        if (d && d->is_string() && d->as_string().empty()) {
            c.set("skip_download", Value());
            outtmpl.erase("default");
        }
    }

    /* Chapters and sections */
    {
        auto removed = Checker::chapters("--remove-chapters", c.get("remove_chapters"), false);
        c.set("remove_chapters", removed.patterns);
        c.set("remove_ranges", removed.ranges);
        auto sections = Checker::chapters("--download-sections", c.get("download_ranges"), true);
        Value ranges = Value::object();
        ranges.set("chapters", sections.patterns);
        ranges.set("ranges", sections.ranges);
        ranges.set("from_url", Value::boolean(sections.from_url));
        c.set("download_ranges", std::move(ranges));
    }

    /* Cookies from browser */
    if (c.is("cookiesfrombrowser")) c.set("cookiesfrombrowser", cookies_from_browser(c.get("cookiesfrombrowser").as_string()));

    if (!c.none("impersonate")) c.set("impersonate", impersonate_target(c.get("impersonate").as_string()));

    /* MetadataParser */
    {
        Value &pm = *o.find("parse_metadata");
        if (!c.none("metafromtitle")) {
            Value *pre = pm.find("pre_process");
            if (!pre) {
                pm.set("pre_process", Value::array());
                pre = pm.find("pre_process");
            }
            pre->push(Value::string("title:" + c.get("metafromtitle").as_string()));
        }
        Value actions = Value::object();
        for (const auto &[when, entries] : pm.members()) actions.set(when, metadata_actions(when, entries));
        c.set("parse_metadata", std::move(actions));
    }

    /* Other options */
    if (c.none("plugin_dirs")) {
        Value d = Value::array();
        d.push(Value::string("default"));
        c.set("plugin_dirs", std::move(d));
    }
    if (!c.none("playlist_items")) check_playlist_items(c.get("playlist_items").as_string());

    {
        std::string xff = c.get("geo_bypass").is_string() ? c.get("geo_bypass").as_string() : "default";
        std::string lower = xff;
        std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        c.set("geo_bypass_country", Value());
        c.set("geo_bypass_ip_block", Value());
        if (lower != "default" && lower != "never") {
            /* A country code or an IP block would fake the address requests come from, which MMRL does not do. */
            Checker::fail("Unsupported --xff \"" + xff + "\"; MMRL takes only \"default\" or \"never\"");
        }
        c.set("geo_bypass", Value::boolean(lower != "never"));
    }

    if (c.is("match_filter") || c.is("breaking_match_filter")) {
        Value mf = Value::object();
        mf.set("filters", c.get("match_filter"));
        mf.set("breaking", c.get("breaking_match_filter"));
        c.set("match_filter", std::move(mf));
    } else {
        c.set("match_filter", Value());
    }

    if (!c.none("download_archive")) c.set("download_archive", Value::string(expand_path(c.get("download_archive").as_string(), c.env)));
    if (!c.none("ffmpeg_location")) c.set("ffmpeg_location", Value::string(expand_path(c.get("ffmpeg_location").as_string(), c.env)));
}


void validate_options_rest(Checker &c) {
    Value &o = c.o;
    if (!c.none("user_agent")) {
        Value &h = *o.find("headers");
        if (!h.find("User-Agent")) h.set("User-Agent", c.get("user_agent"));
    }
    if (!c.none("referer")) {
        Value &h = *o.find("headers");
        if (!h.find("Referer")) h.set("Referer", c.get("referer"));
    }

    if (c.is("no_sponsorblock")) {
        c.set("sponsorblock_mark", Value::array());
        c.set("sponsorblock_remove", Value::array());
    }

    std::string default_downloader;
    for (const auto &[proto, path] : c.get("external_downloader").members()) {
        const std::string p = path.as_string();
        if (p == "native") continue;
        std::string ed = external_downloader(p);
        if (ed.empty()) Checker::fail("No such " + (proto == "default" ? std::string() : proto + " ") + "external downloader \"" + p + "\"");
        if (proto == "default") default_downloader = ed;
    }

    for (const auto &[stream, policy] : c.get("color").members()) {
        const std::string p = policy.as_string();
        if (p != "always" && p != "auto" && p != "auto-tty" && p != "no_color" && p != "no_color-tty" && p != "never") {
            Checker::fail("\"" + p + "\" is not a valid color policy");
        }
    }

    auto &warnings = c.warnings;
    const std::string sep = ".\n         ";
    if (c.get("format").is_string() && c.get("format").as_string() == "best") {
        warnings.push_back("\"-f best\" selects the best pre-merged format which is often not the best option" + sep +
                           "To let MMRL download and merge the best available formats, simply do not pass any format selection" + sep +
                           "If you know what you are doing and want only the best pre-merged format, use \"-f b\" instead to suppress this warning");
    }
    if (c.get("format").is_string() && c.get("format").as_string() == "mp4") {
        warnings.push_back("\"-f mp4\" selects the best pre-merged mp4 format which is often not what's intended" + sep +
                           "Pre-merged mp4 formats are not available from all sites, or may only be available in lower quality" + sep +
                           "To prioritize the best h264 video and aac audio in an mp4 container, use \"-t mp4\" instead" + sep +
                           "If you know what you are doing and want a pre-merged mp4 format, use \"-f b[ext=mp4]\" instead to suppress this warning");
    }

    {
        Value &ed_args = *o.find("external_downloader_args");
        if (ed_args.find("default")) {
            warnings.push_back("External Downloader arguments given without specifying name. The arguments will be given to " +
                               (default_downloader.empty() ? std::string("all external downloaders") : default_downloader));
            if (!default_downloader.empty()) {
                Value moved = *ed_args.find("default");
                ed_args.erase("default");
                if (!ed_args.find(default_downloader)) ed_args.set(default_downloader, std::move(moved));
            }
        }
        Value &pp_args = *o.find("postprocessor_args");
        if (pp_args.find("default-compat") && !pp_args.find("default")) {
            warnings.push_back("Post-Processor arguments given without specifying name. The arguments will be given to all post-processors");
            Value moved = *pp_args.find("default-compat");
            pp_args.erase("default-compat");
            pp_args.set("default", std::move(moved));
        }
    }

    c.conflict("--playlist-reverse", "playlist_reverse", "--playlist-random", "playlist_random");
    c.conflict("--playlist-reverse", "playlist_reverse", "--lazy-playlist", "lazy_playlist");
    c.conflict("--playlist-random", "playlist_random", "--lazy-playlist", "lazy_playlist");
    c.conflict("--dateafter", "dateafter", "--date", "date", Value());
    c.conflict("--datebefore", "datebefore", "--date", "date", Value());
    c.conflict_val("--exec-before-download", "exec_before_dl_cmd", "\"--exec before_dl:\"", truthy(c.get("exec_cmd").find("before_dl")));
    c.conflict_val("--id", "useid", "--output", truthy(c.get("outtmpl").find("default")));
    c.conflict("--remux-video", "remuxvideo", "--recode-video", "recodevideo");

    c.unplayable("--embed-metadata", "addmetadata");
    c.unplayable("--embed-chapters", "addchapters");
    c.unplayable("--embed-info-json", "embed_infojson");
    c.unplayable("--embed-subs", "embedsubtitles");
    c.unplayable("--embed-thumbnail", "embedthumbnail");
    c.unplayable("--extract-audio", "extractaudio");
    {
        const Value &fixup = c.get("fixup");
        bool val1 = !(fixup.is_null() || (fixup.is_string() && (fixup.as_string() == "never" || fixup.as_string() == "ignore")));
        c.unplayable("--fixup", "fixup", Value::string("never"), val1);
    }
    c.unplayable("--recode-video", "recodevideo");
    c.unplayable("--remove-chapters", "remove_chapters", Value::array());
    c.unplayable("--remux-video", "remuxvideo");
    c.unplayable("--sponsorblock-remove", "sponsorblock_remove", Value::array());
    c.unplayable("--xattrs", "xattrs");

    if (const Value *dep = o.find("_deprecated_options")) {
        std::string names;
        for (const Value &n : dep->items()) {
            if (!names.empty()) names += ", ";
            names += n.as_string();
        }
        c.deprecations.push_back("The following options have been deprecated: " + names +
                                 "\nPlease remove them from your command/configuration to avoid future errors.\n"
                                 "See  https://github.com/yt-dlp/yt-dlp/issues/14198  for more details");
        o.erase("_deprecated_options");
    }

    /* Dependent options */
    if (c.is("date")) c.set("date", date_range(&c.get("date"), &c.get("date")));
    else c.set("date", date_range(&c.get("dateafter"), &c.get("datebefore")));

    if (c.is("exec_before_dl_cmd")) o.find("exec_cmd")->set("before_dl", c.get("exec_before_dl_cmd"));
    if (c.is("useid")) o.find("outtmpl")->set("default", Value::string("%(id)s.%(ext)s"));
    if (c.is("overwrites")) c.set("continue_dl", Value::boolean(false));
    if ((c.is("addmetadata") || c.is("sponsorblock_mark")) && c.none("addchapters")) c.set("addchapters", Value::boolean(true));
    if (c.is("extractaudio") && !c.is("keepvideo") && c.none("format")) c.set("format", Value::string("bestaudio/best"));
    if (c.is("getcomments") && c.none("writeinfojson") && !c.is("embed_infojson")) {
        if (!c.is("dumpjson") || c.is("print_json") || c.is("dump_single_json")) c.set("writeinfojson", Value::boolean(true));
    }
    if (c.is("allsubtitles") && !(c.is("embedsubtitles") || c.is("writeautomaticsub"))) c.set("writesubtitles", Value::boolean(true));
    if (c.is("addmetadata") && c.none("embed_infojson")) c.set("embed_infojson", Value::string("if_exists"));

    if (!c.none("username") && c.none("password")) {
        c.set("password", Value::string(c.env.get_password("Type account password and press [Return]: ")));
    }
    if (!c.none("ap_username") && c.none("ap_password")) {
        c.set("ap_password", Value::string(c.env.get_password("Type TV provider account password and press [Return]: ")));
    }

    if (contains(c.get("compat_opts"), "allow-unsafe-ext")) {
        warnings.push_back("Using allow-unsafe-ext opens you up to potential attacks. Use with great care!");
    }
}

Value postprocessor(std::initializer_list<std::pair<const char *, Value>> fields) {
    Value v = Value::object();
    for (const auto &[k, x] : fields) v.set(k, x);
    return v;
}

Value get_postprocessors(Checker &c) {
    Value &o = c.o;
    Value out = Value::array();
    for (const Value &pp : c.get("add_postprocessors").items()) out.push(pp);
    for (const auto &[when, actions] : c.get("parse_metadata").members()) {
        out.push(postprocessor({{"key", Value::string("MetadataParser")}, {"actions", actions}, {"when", Value::string(when)}}));
    }
    Value query = c.get("sponsorblock_mark");
    for (const Value &v : c.get("sponsorblock_remove").items()) add(query, v.as_string());
    query = sorted_strings(query);
    const bool sponsorblock = !query.items().empty();
    if (sponsorblock) {
        out.push(postprocessor({{"key", Value::string("SponsorBlock")}, {"categories", query},
                                {"api", c.get("sponsorblock_api")}, {"when", Value::string("after_filter")}}));
    }
    if (c.is("convertsubtitles")) {
        out.push(postprocessor({{"key", Value::string("FFmpegSubtitlesConvertor")}, {"format", c.get("convertsubtitles")},
                                {"when", Value::string("before_dl")}}));
    }
    if (c.is("convertthumbnails")) {
        out.push(postprocessor({{"key", Value::string("FFmpegThumbnailsConvertor")}, {"format", c.get("convertthumbnails")},
                                {"when", Value::string("before_dl")}}));
    }
    if (c.is("extractaudio")) {
        out.push(postprocessor({{"key", Value::string("FFmpegExtractAudio")}, {"preferredcodec", c.get("audioformat")},
                                {"preferredquality", c.get("audioquality")}, {"nopostoverwrites", c.get("nopostoverwrites")}}));
    }
    if (c.is("remuxvideo")) out.push(postprocessor({{"key", Value::string("FFmpegVideoRemuxer")}, {"preferedformat", c.get("remuxvideo")}}));
    if (c.is("recodevideo")) out.push(postprocessor({{"key", Value::string("FFmpegVideoConvertor")}, {"preferedformat", c.get("recodevideo")}}));
    if (c.is("embedsubtitles")) {
        const bool keep_subs = !contains(c.get("compat_opts"), "no-keep-subs");
        out.push(postprocessor({{"key", Value::string("FFmpegEmbedSubtitle")},
                                {"already_have_subtitle", Value::boolean(c.is("writesubtitles") && keep_subs)}}));
        if (!c.is("writeautomaticsub") && keep_subs) c.set("writesubtitles", Value::boolean(true));
    }
    if (c.is("remove_chapters") || sponsorblock) {
        out.push(postprocessor({{"key", Value::string("ModifyChapters")},
                                {"remove_chapters_patterns", c.get("remove_chapters")},
                                {"remove_sponsor_segments", sorted_strings(c.get("sponsorblock_remove"))},
                                {"remove_ranges", c.get("remove_ranges")},
                                {"sponsorblock_chapter_title", c.get("sponsorblock_chapter_title")},
                                {"force_keyframes", c.get("force_keyframes_at_cuts")}}));
    }
    if (c.is("addmetadata") || c.is("addchapters") || c.is("embed_infojson")) {
        out.push(postprocessor({{"key", Value::string("FFmpegMetadata")}, {"add_chapters", c.get("addchapters")},
                                {"add_metadata", c.get("addmetadata")}, {"add_infojson", c.get("embed_infojson")}}));
    }
    if (c.is("embedthumbnail")) {
        out.push(postprocessor({{"key", Value::string("EmbedThumbnail")}, {"already_have_thumbnail", c.get("writethumbnail")}}));
        if (!c.is("writethumbnail")) {
            c.set("writethumbnail", Value::boolean(true));
            o.find("outtmpl")->set("pl_thumbnail", Value::string(""));
        }
    }
    if (c.is("split_chapters")) {
        out.push(postprocessor({{"key", Value::string("FFmpegSplitChapters")}, {"force_keyframes", c.get("force_keyframes_at_cuts")}}));
    }
    if (c.is("xattrs")) out.push(postprocessor({{"key", Value::string("XAttrMetadata")}}));
    const std::string concat = c.get("concat_playlist").as_string();
    if (concat != "never") {
        out.push(postprocessor({{"key", Value::string("FFmpegConcat")}, {"only_multi_video", Value::boolean(concat != "always")},
                                {"when", Value::string("playlist")}}));
    }
    for (const auto &[when, cmd] : c.get("exec_cmd").members()) {
        out.push(postprocessor({{"key", Value::string("Exec")}, {"exec_cmd", cmd}, {"when", Value::string(when)}}));
    }
    return out;
}

/* get_urls: the batch file's URLs, then the command line's, stripped. */
std::vector<std::string> get_urls(const std::vector<std::string> &urls, const Value &batchfile, int verbose,
                                  const Environment &env, std::string &debug) {
    std::vector<std::string> batch;
    if (!batchfile.is_null()) {
        const std::string name = batchfile.as_string();
        std::string text;
        if (name == "-") {
            text = env.read_stdin(verbose == -1 ? "" : "URLs");
        } else {
            auto data = env.read_file(expand_path(name, env));
            if (!data) throw ExitRequest{1, "ERROR: batch file " + name + " could not be read"};
            text = *data;
        }
        /* Text read as UTF-8, dropping bytes that are not. */
        std::string clean;
        for (std::size_t i = 0; i < text.size();) {
            unsigned char ch = static_cast<unsigned char>(text[i]);
            std::size_t len = ch < 0x80 ? 1 : (ch >> 5) == 6 ? 2 : (ch >> 4) == 14 ? 3 : (ch >> 3) == 30 ? 4 : 0;
            bool ok = len > 0 && i + len <= text.size();
            for (std::size_t k = 1; ok && k < len; ++k) ok = (static_cast<unsigned char>(text[i + k]) >> 6) == 2;
            if (ok) {
                clean.append(text, i, len);
                i += len;
            } else {
                ++i;
            }
        }
        std::vector<std::string> lines;
        std::string line;
        for (std::size_t i = 0; i < clean.size(); ++i) {
            char ch = clean[i];
            line += ch;
            if (ch == '\n' || ch == '\r') {
                if (ch == '\r' && i + 1 < clean.size() && clean[i + 1] == '\n') {
                    line += '\n';
                    ++i;
                }
                lines.push_back(line);
                line.clear();
            }
        }
        if (!line.empty()) lines.push_back(line);
        for (std::string url : lines) {
            if (url.rfind("\xEF\xBB\xBF", 0) == 0) url.erase(0, 3);
            std::size_t a = url.find_first_not_of(" \t\n\r\f\v");
            url = a == std::string::npos ? std::string() : url.substr(a);
            if (url.empty() || url[0] == '#' || url[0] == ';' || url[0] == ']') continue;
            for (std::size_t i = 0; i + 1 < url.size(); ++i) {
                if (std::isspace(static_cast<unsigned char>(url[i])) && url[i + 1] == '#') {
                    url.resize(i);
                    break;
                }
            }
            std::size_t b = url.find_last_not_of(" \t\n\r\f\v");
            url = b == std::string::npos ? std::string() : url.substr(0, b + 1);
            if (!url.empty()) batch.push_back(url);
        }
        if (verbose == 1) {
            Value list = Value::array();
            for (const auto &u : batch) list.push(Value::string(u));
            debug += "[debug] Batch file urls: " + python_repr(list) + "\n";
        }
    }
    std::vector<std::string> out;
    for (const auto &u : batch) out.push_back(strip_ws(u));
    for (const auto &u : urls) out.push_back(strip_ws(u));
    return out;
}

Value build_settings(Checker &c, const Value &postprocessors) {
    const Value &o = c.o;
    auto get = [&](const char *k) -> const Value & { return c.get(k); };
    auto is = [&](const char *k) { return c.is(k); };

    const Value &forceprint = get("forceprint");
    bool print_only = truthy(&forceprint);
    for (int i = 3; i < 8; ++i) {
        if (forceprint.find(kWhen[i])) print_only = false;
    }
    bool any_getting = false;
    for (const char *k : {"dumpjson", "dump_single_json", "getdescription", "getduration", "getfilename", "getformat", "getid",
                          "getthumbnail", "gettitle", "geturl"}) {
        any_getting = any_getting || is(k);
    }
    if (c.none("quiet")) c.set("quiet", Value::boolean(any_getting || is("print_json") || truthy(&forceprint)));

    std::vector<const Value *> playlist_pps;
    for (const Value &pp : postprocessors.items()) {
        const Value *when = pp.find("when");
        if (when && when->is_string() && when->as_string() == "playlist") playlist_pps.push_back(&pp);
    }
    const Value *pl_infojson = get("outtmpl").find("pl_infojson");
    bool write_playlist_infojson = is("writeinfojson") && !is("clean_infojson") && is("allow_playlist_files") &&
                                   !(pl_infojson && pl_infojson->is_string() && pl_infojson->as_string().empty());
    if (!(is("extract_flat") || is("dump_single_json") || truthy(forceprint.find("playlist")) ||
          truthy(get("print_to_file").find("playlist")) || write_playlist_infojson)) {
        if (playlist_pps.empty()) {
            c.set("extract_flat", Value::string("discard"));
        } else if (playlist_pps.size() == 1 && playlist_pps[0]->members().size() == 3) {
            const Value &pp = *playlist_pps[0];
            const Value *key = pp.find("key"), *only = pp.find("only_multi_video");
            if (key && key->is_string() && key->as_string() == "FFmpegConcat" && only && only->is_bool() && only->as_bool()) {
                c.set("extract_flat", Value::string("discard_in_playlist"));
            }
        }
    }

    static const std::set<std::string> conv = {"avi", "flv", "gif", "mkv", "mov", "mp4", "webm", "aac", "aiff",
                                               "alac", "flac", "m4a", "mka", "mp3", "ogg", "opus", "vorbis", "wav"};
    static const std::set<std::string> audio = {"mp3", "aac", "m4a", "opus", "vorbis", "flac", "alac", "wav"};
    auto str_in = [&](const char *k, const std::set<std::string> &set) {
        const Value &v = get(k);
        return v.is_string() && set.count(v.as_string()) > 0;
    };
    Value final_ext = str_in("recodevideo", conv)                       ? get("recodevideo")
                      : str_in("remuxvideo", conv)                      ? get("remuxvideo")
                      : (is("extractaudio") && str_in("audioformat", audio)) ? get("audioformat")
                                                                         : Value();

    Value js = Value::object();
    if (get("js_runtimes").is_array()) {
        for (const Value &arg : get("js_runtimes").items()) {
            auto parts = split(arg.as_string(), ':', 1);
            std::string name = parts[0];
            std::transform(name.begin(), name.end(), name.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
            Value entry = Value::object();
            entry.set("path", parts.size() > 1 ? Value::string(parts[1]) : Value());
            js.set(name, std::move(entry));
        }
    }

    auto or_value = [](const Value &a, const Value &b) { return truthy(&a) ? a : b; };
    const Value *outtmpl_default = get("outtmpl").find("default");
    Value allowed = get("allowed_extractors");
    if (!truthy(&allowed)) {
        allowed = Value::array();
        allowed.push(Value::string("default"));
    }
    Value simulate = get("simulate");
    if (simulate.is_null()) simulate = (print_only || any_getting) ? Value::boolean(true) : Value();
    const Value &wt = get("writethumbnail");

    Value s = Value::object();
    auto put = [&](const char *k, Value v) { s.set(k, std::move(v)); };
    put("usenetrc", get("usenetrc"));
    put("netrc_location", get("netrc_location"));
    put("netrc_cmd", get("netrc_cmd"));
    put("username", get("username"));
    put("password", get("password"));
    put("twofactor", get("twofactor"));
    put("videopassword", get("videopassword"));
    put("ap_mso", get("ap_mso"));
    put("ap_username", get("ap_username"));
    put("ap_password", get("ap_password"));
    put("client_certificate", get("client_certificate"));
    put("client_certificate_key", get("client_certificate_key"));
    put("client_certificate_password", get("client_certificate_password"));
    put("quiet", get("quiet"));
    put("no_warnings", get("no_warnings"));
    put("forceurl", get("geturl"));
    put("forcetitle", get("gettitle"));
    put("forceid", get("getid"));
    put("forcethumbnail", get("getthumbnail"));
    put("forcedescription", get("getdescription"));
    put("forceduration", get("getduration"));
    put("forcefilename", get("getfilename"));
    put("forceformat", get("getformat"));
    put("forceprint", forceprint);
    put("print_to_file", get("print_to_file"));
    put("forcejson", or_value(get("dumpjson"), get("print_json")));
    put("dump_single_json", get("dump_single_json"));
    put("force_write_download_archive", get("force_write_download_archive"));
    put("simulate", simulate);
    put("skip_download", get("skip_download"));
    put("format", get("format"));
    put("allow_unplayable_formats", get("allow_unplayable_formats"));
    put("ignore_no_formats_error", get("ignore_no_formats_error"));
    put("format_sort", get("format_sort"));
    put("format_sort_force", get("format_sort_force"));
    put("allow_multiple_video_streams", get("allow_multiple_video_streams"));
    put("allow_multiple_audio_streams", get("allow_multiple_audio_streams"));
    put("check_formats", get("check_formats"));
    put("listformats", get("listformats"));
    put("listformats_table", get("listformats_table"));
    put("outtmpl", get("outtmpl"));
    put("outtmpl_na_placeholder", get("outtmpl_na_placeholder"));
    put("paths", get("paths"));
    put("autonumber_size", get("autonumber_size"));
    put("autonumber_start", get("autonumber_start"));
    put("restrictfilenames", get("restrictfilenames"));
    put("windowsfilenames", get("windowsfilenames"));
    put("ignoreerrors", get("ignoreerrors"));
    put("force_generic_extractor", get("force_generic_extractor"));
    put("allowed_extractors", allowed);
    put("ratelimit", get("ratelimit"));
    put("throttledratelimit", get("throttledratelimit"));
    put("overwrites", get("overwrites"));
    put("retries", get("retries"));
    put("file_access_retries", get("file_access_retries"));
    put("fragment_retries", get("fragment_retries"));
    put("extractor_retries", get("extractor_retries"));
    put("retry_sleep_functions", get("retry_sleep"));
    put("skip_unavailable_fragments", get("skip_unavailable_fragments"));
    put("keep_fragments", get("keep_fragments"));
    put("concurrent_fragment_downloads", get("concurrent_fragment_downloads"));
    put("buffersize", get("buffersize"));
    put("noresizebuffer", get("noresizebuffer"));
    put("http_chunk_size", get("http_chunk_size"));
    put("continuedl", get("continue_dl"));
    put("noprogress", c.none("noprogress") ? get("quiet") : get("noprogress"));
    put("progress_with_newline", get("progress_with_newline"));
    put("progress_template", get("progress_template"));
    put("progress_delta", get("progress_delta"));
    put("playliststart", get("playliststart"));
    put("playlistend", get("playlistend"));
    put("playlistreverse", get("playlist_reverse"));
    put("playlistrandom", get("playlist_random"));
    put("lazy_playlist", get("lazy_playlist"));
    put("noplaylist", get("noplaylist"));
    put("logtostderr", Value::boolean(outtmpl_default && outtmpl_default->is_string() && outtmpl_default->as_string() == "-"));
    put("consoletitle", get("consoletitle"));
    put("nopart", get("nopart"));
    put("updatetime", get("updatetime"));
    put("writedescription", get("writedescription"));
    put("writeinfojson", get("writeinfojson"));
    put("allow_playlist_files", get("allow_playlist_files"));
    put("clean_infojson", get("clean_infojson"));
    put("getcomments", get("getcomments"));
    put("writethumbnail", Value::boolean(wt.is_bool() && wt.as_bool()));
    put("write_all_thumbnails", Value::boolean(wt.is_string() && wt.as_string() == "all"));
    put("writelink", get("writelink"));
    put("writeurllink", get("writeurllink"));
    put("writewebloclink", get("writewebloclink"));
    put("writedesktoplink", get("writedesktoplink"));
    put("writesubtitles", get("writesubtitles"));
    put("writeautomaticsub", get("writeautomaticsub"));
    put("allsubtitles", get("allsubtitles"));
    put("listsubtitles", get("listsubtitles"));
    put("subtitlesformat", get("subtitlesformat"));
    put("subtitleslangs", get("subtitleslangs"));
    put("matchtitle", get("matchtitle"));
    put("rejecttitle", get("rejecttitle"));
    put("max_downloads", get("max_downloads"));
    put("prefer_free_formats", get("prefer_free_formats"));
    put("trim_file_name", get("trim_file_name"));
    put("verbose", get("verbose"));
    put("dump_intermediate_pages", get("dump_intermediate_pages"));
    put("write_pages", get("write_pages"));
    put("load_pages", get("load_pages"));
    put("test", get("test"));
    put("keepvideo", get("keepvideo"));
    put("min_filesize", get("min_filesize"));
    put("max_filesize", get("max_filesize"));
    put("min_views", get("min_views"));
    put("max_views", get("max_views"));
    put("daterange", get("date"));
    put("cachedir", get("cachedir"));
    put("age_limit", get("age_limit"));
    put("download_archive", get("download_archive"));
    put("break_on_existing", get("break_on_existing"));
    put("break_on_reject", get("break_on_reject"));
    put("break_per_url", get("break_per_url"));
    put("skip_playlist_after_errors", get("skip_playlist_after_errors"));
    put("cookiefile", get("cookiefile"));
    put("cookiesfrombrowser", get("cookiesfrombrowser"));
    put("legacyserverconnect", get("legacy_server_connect"));
    put("nocheckcertificate", get("no_check_certificate"));
    put("prefer_insecure", get("prefer_insecure"));
    put("enable_file_urls", get("enable_file_urls"));
    put("http_headers", get("headers"));
    put("proxy", get("proxy"));
    put("socket_timeout", get("socket_timeout"));
    put("bidi_workaround", get("bidi_workaround"));
    put("debug_printtraffic", get("debug_printtraffic"));
    put("default_search", get("default_search"));
    put("dynamic_mpd", get("dynamic_mpd"));
    put("extractor_args", get("extractor_args"));
    put("encoding", get("encoding"));
    put("extract_flat", get("extract_flat"));
    put("live_from_start", get("live_from_start"));
    put("wait_for_video", get("wait_for_video"));
    put("mark_watched", get("mark_watched"));
    put("merge_output_format", get("merge_output_format"));
    put("final_ext", final_ext);
    put("postprocessors", postprocessors);
    put("fixup", get("fixup"));
    put("source_address", get("source_address"));
    put("impersonate", get("impersonate"));
    put("sleep_interval_requests", get("sleep_interval_requests"));
    put("sleep_interval", get("sleep_interval"));
    put("max_sleep_interval", get("max_sleep_interval"));
    put("sleep_interval_subtitles", get("sleep_interval_subtitles"));
    put("external_downloader", get("external_downloader"));
    put("download_ranges", get("download_ranges"));
    put("force_keyframes_at_cuts", get("force_keyframes_at_cuts"));
    put("list_thumbnails", get("list_thumbnails"));
    put("playlist_items", get("playlist_items"));
    put("match_filter", get("match_filter"));
    put("color", get("color"));
    put("ffmpeg_location", get("ffmpeg_location"));
    put("hls_prefer_native", get("hls_prefer_native"));
    put("hls_use_mpegts", get("hls_use_mpegts"));
    put("hls_split_discontinuity", get("hls_split_discontinuity"));
    put("external_downloader_args", get("external_downloader_args"));
    put("postprocessor_args", get("postprocessor_args"));
    put("geo_verification_proxy", get("geo_verification_proxy"));
    put("geo_bypass", get("geo_bypass"));
    put("geo_bypass_country", get("geo_bypass_country"));
    put("geo_bypass_ip_block", get("geo_bypass_ip_block"));
    put("useid", is("useid") ? get("useid") : Value());
    put("js_runtimes", js);
    put("remote_components", get("remote_components"));
    put("warn_when_outdated", Value::boolean(c.none("update_self")));
    put("compat_opts", sorted_strings(get("compat_opts")));
    (void)o;
    return s;
}

}  // namespace

std::vector<PlaylistItem> parse_playlist_items(const std::string &spec) {
    static const PyRegex re("\\A(?P<start>[+-]?\\d+)?(?P<range>[:-](?P<end>[+-]?\\d+|inf(?:inite)?)?(?::(?P<step>[+-]?\\d+))?)?\\Z");
    std::vector<PlaylistItem> out;
    for (const std::string &segment : split(spec, ',')) {
        if (segment.empty()) throw std::invalid_argument("There is two or more consecutive commas");
        PyRegex::Match m;
        if (!full(re, segment, m)) throw std::invalid_argument(py_repr(segment) + " is not a valid specification");
        auto start = group(m, "start"), end = group(m, "end"), step = group(m, "step"), range = group(m, "range");
        if (step && *parse_python_int(*step) == 0) throw std::invalid_argument("Step in " + py_repr(segment) + " cannot be zero");
        PlaylistItem item;
        if (range) {
            item.is_slice = true;
            if (start) item.start = parse_python_int(*start);
            if (end) item.end = (end->rfind("inf", 0) == 0) ? HUGE_VAL : static_cast<double>(*parse_python_int(*end));
            if (step) item.step = parse_python_int(*step);
        } else {
            if (!start) throw std::invalid_argument(py_repr(segment) + " is not a valid specification");
            item.index = *parse_python_int(*start);
        }
        out.push_back(item);
    }
    return out;
}


std::unique_ptr<Parser> make_parser() {
    auto p = std::make_unique<Parser>();
#ifdef MMRL_VERSION_STRING
    p->version = MMRL_VERSION_STRING;
#endif
    add_options(*p);
    return p;
}

ParsedOptions finish_options(Parser &parser, Value opts, std::vector<std::string> args, const Environment &env) {
    ParsedOptions out;
    const bool quiet = truthy(opts.find("quiet")), verbose = truthy(opts.find("verbose"));
    const Value *batch = opts.find("batchfile");
    out.urls = get_urls(args, batch ? *batch : Value(), quiet && !verbose ? -1 : (verbose ? 1 : 0), env, out.debug_text);
    set_compat_opts(opts);
    Checker c{opts, env, {}, {}};
    try {
        validate_options_first(c);
        validate_options_rest(c);
    } catch (const Invalid &e) {
        throw UsageError{parser.usage_error(e.message + "\n")};
    }
    Value pps = get_postprocessors(c);
    out.ydl_opts = build_settings(c, pps);
    /* Cache._get_root_dir: --cache-dir, or ${XDG_CACHE_HOME}/mmrl (~/.cache/mmrl); --no-cache-dir keeps none. */
    if (const Value *dir = out.ydl_opts.find("cachedir"); !(dir && dir->is_bool() && !dir->as_bool())) {
        std::string root;
        if (dir && dir->is_string()) {
            root = dir->as_string();
        } else {
            root = join_path(env.getenv("XDG_CACHE_HOME").value_or("~/.cache"), "mmrl", env.windows);
        }
        out.cache_dir = expand_path(root, env);
    }
    if (const Value *rm = opts.find("rm_cachedir"); rm && rm->is_bool() && rm->as_bool()) out.rm_cache_dir = true;
    if (const Value *file = out.ydl_opts.find("cookiefile"); file && file->is_string()) {
        out.cookie_file = expand_path(file->as_string(), env);
    }
    if (const Value *spec = out.ydl_opts.find("cookiesfrombrowser"); spec && spec->is_array() && spec->items().size() == 4) {
        auto text = [&](size_t i) -> std::optional<std::string> {
            const Value &v = spec->items()[i];
            return v.is_string() ? std::optional<std::string>(v.as_string()) : std::nullopt;
        };
        ParsedOptions::BrowserCookies b;
        b.browser = spec->items()[0].as_string();
        b.profile = text(1);
        b.keyring = text(2);
        b.container = text(3);
        if (b.profile) {
            /* _is_path(expand_path(profile)): os.path.sep or os.path.altsep. */
            std::string expanded = expand_path(*b.profile, env);
#ifdef _WIN32
            if (expanded.find_first_of("\\/") != std::string::npos) b.profile = expanded;
#else
            if (expanded.find('/') != std::string::npos) b.profile = expanded;
#endif
        }
        out.cookies_from_browser = std::move(b);
    }
    out.warnings = std::move(c.warnings);
    out.deprecations = std::move(c.deprecations);
    out.options = std::move(opts);
    return out;
}

}  // namespace mmrl::cli
