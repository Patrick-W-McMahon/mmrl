#include "dates.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <mutex>
#include <string_view>
#include <vector>

#include "pyconv.hpp"
#include "regex.hpp"

namespace mmrl {
namespace dates {

namespace rx = mmrl::regex;
using rx::Pattern;
using rx::Text;

namespace {

constexpr long long kMicro = 1000000;

/* A match together with the text it was made on, for reading groups as UTF-8. */
struct Found {
    Text text;
    Pattern::Match match;
    const Pattern *pattern = nullptr;
    std::string utf8;

    bool has(std::size_t g) const { return match.matched(g); }
    std::size_t byte_start(std::size_t g) const { return text.offsets[static_cast<std::size_t>(match.start(g))]; }
    std::size_t byte_end(std::size_t g) const { return text.offsets[static_cast<std::size_t>(match.end(g))]; }
    std::string group(std::size_t g) const {
        if (!has(g)) return std::string();
        return utf8.substr(byte_start(g), byte_end(g) - byte_start(g));
    }
    std::string group(std::string_view name) const { return group(*pattern->group_index(name)); }
    bool has(std::string_view name) const { return has(*pattern->group_index(name)); }
    std::size_t byte_start(std::string_view name) const { return byte_start(*pattern->group_index(name)); }
};

std::optional<Found> exec(const Pattern &p, const std::string &s, Pattern::Mode mode = Pattern::Mode::kSearch) {
    Found f;
    f.text = Text::from_utf8(s);
    std::optional<Pattern::Match> m = p.exec(f.text, 0, mode);
    if (!m) return std::nullopt;
    f.match = std::move(*m);
    f.pattern = &p;
    f.utf8 = s;
    return f;
}

std::string sub(const Pattern &p, const std::string &s, const std::string &with) {
    return rx::substitute(p, Text::from_utf8(s), [&](const Pattern::Match &) { return with; });
}

std::string rstrip(const std::string &s) {
    Text t = Text::from_utf8(s);
    std::u32string_view v = py::rstrip(t.chars);
    return s.substr(0, t.offsets[v.size()]);
}

std::string strip(const std::string &s) {
    Text t = Text::from_utf8(s);
    std::u32string_view all(t.chars);
    std::u32string_view v = py::strip(all);
    std::size_t from = static_cast<std::size_t>(v.data() - all.data());
    return s.substr(t.offsets[from], t.offsets[from + v.size()] - t.offsets[from]);
}

std::string ascii_lower(std::string s) {
    for (char &c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    }
    return s;
}

const char *const kMonths[] = {"january", "february", "march",     "april",   "may",      "june",
                               "july",    "august",   "september", "october", "november", "december"};
const char *const kMonthsShort[] = {"jan", "feb", "mar", "apr", "may", "jun",
                                    "jul", "aug", "sep", "oct", "nov", "dec"};

/* _strptime's __seqToRE: the longest names first, so a short one never wins over a long one. */
std::string names_pattern(const char *const *names, const char *group) {
    std::vector<std::string> list(names, names + 12);
    std::stable_sort(list.begin(), list.end(), [](const std::string &a, const std::string &b) { return a.size() > b.size(); });
    std::string out = std::string("(?P<") + group + ">";
    for (std::size_t i = 0; i < list.size(); ++i) out += (i ? "|" : "") + rx::escape(list[i]);
    return out + ")";
}

bool is_leap(long long y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }

int days_in_month(long long y, long long m) {
    static const int kDays[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    return m == 2 && is_leap(y) ? 29 : kDays[m - 1];
}

/* datetime's own checks on a date and time. */
bool valid(const Civil &c) {
    return c.year >= 1 && c.year <= 9999 && c.month >= 1 && c.month <= 12 && c.day >= 1 &&
           c.day <= days_in_month(c.year, c.month) && c.hour >= 0 && c.hour <= 23 && c.minute >= 0 && c.minute <= 59 &&
           c.second >= 0 && c.second <= 59;
}

long long floor_div(long long a, long long b) { return a / b - ((a % b != 0) && ((a < 0) != (b < 0))); }

/* A datetime as microseconds since 1970, and back; back fails outside years 1 to 9999. */
long long to_micro(const Civil &c) {
    return ((days_from_civil(c.year, c.month, c.day) * 86400 + c.hour * 3600 + c.minute * 60 + c.second) * kMicro) +
           c.microsecond;
}

bool in_range(long long micro) {
    static const long long kFirst = days_from_civil(1, 1, 1) * 86400 * kMicro;
    static const long long kEnd = (days_from_civil(9999, 12, 31) + 1) * 86400 * kMicro;
    return micro >= kFirst && micro < kEnd;
}

class FormatCache {
public:
    /* Python's TimeRE.compile(format), kept like _strptime's own cache. */
    const Pattern *get(const std::string &format) {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = cache_.find(format);
        if (it != cache_.end()) return it->second ? &*it->second : nullptr;
        if (cache_.size() > 100) cache_.clear();
        std::optional<Pattern> compiled = build(format);
        auto &slot = cache_[format];
        slot = std::move(compiled);
        return slot ? &*slot : nullptr;
    }

private:
    static std::optional<Pattern> build(const std::string &format) {
        static const Pattern kSpecial = Pattern::compile(R"(([\\.^$*+?\(\){}\[\]|]))");
        static const Pattern kSpace = Pattern::compile(R"(\s+)");
        static const Pattern kQuote = Pattern::compile("'");
        static const Pattern kDirective = Pattern::compile(R"(%[-_0^#]*[0-9]*([OE]?\\?.?))");
        static const std::map<std::string, std::string> kMap = {
            {"d", R"((?P<d>3[0-1]|[1-2]\d|0[1-9]|[1-9]| [1-9]))"},
            {"f", R"((?P<f>[0-9]{1,6}))"},
            {"H", R"((?P<H>2[0-3]|[0-1]\d|\d| \d))"},
            {"I", R"((?P<I>1[0-2]|0[1-9]|[1-9]| [1-9]))"},
            {"m", R"((?P<m>1[0-2]|0[1-9]|[1-9]))"},
            {"M", R"((?P<M>[0-5]\d|\d))"},
            {"S", R"((?P<S>6[0-1]|[0-5]\d|\d))"},
            {"y", R"((?P<y>\d\d))"},
            {"Y", R"((?P<Y>\d\d\d\d))"},
            {"B", names_pattern(kMonths, "B")},
            {"b", names_pattern(kMonthsShort, "b")},
            {"%", "%"},
        };
        std::string p;
        {
            Text t = Text::from_utf8(format);
            std::string done;
            std::size_t last = 0;
            for (const Pattern::Match &m : rx::find_all(kSpecial, t)) {
                std::size_t b = t.offsets[static_cast<std::size_t>(m.start())], e = t.offsets[static_cast<std::size_t>(m.end())];
                done += format.substr(last, b - last) + "\\" + format.substr(b, e - b);
                last = e;
            }
            done += format.substr(last);
            p = done;
        }
        p = sub(kSpace, p, "\\s+");
        p = sub(kQuote, p, "['\xCA\xBC]");
        bool bad = false;
        {
            Text t = Text::from_utf8(p);
            std::string done;
            std::size_t last = 0;
            for (const Pattern::Match &m : rx::find_all(kDirective, t)) {
                std::size_t b = t.offsets[static_cast<std::size_t>(m.start())], e = t.offsets[static_cast<std::size_t>(m.end())];
                std::size_t gb = t.offsets[static_cast<std::size_t>(m.start(1))];
                std::string key = p.substr(gb, e - gb);
                auto it = kMap.find(key);
                if (it == kMap.end()) {
                    bad = true;
                    break;
                }
                done += p.substr(last, b - last) + it->second;
                last = e;
            }
            done += p.substr(last);
            p = done;
        }
        if (bad) return std::nullopt;
        try {
            return Pattern::compile(p, rx::kIgnoreCase);
        } catch (const rx::PatternError &) {
            return std::nullopt; /* A format whose directives repeat a group name, say. */
        }
    }

    std::mutex mutex_;
    std::map<std::string, std::optional<Pattern>> cache_;
};

FormatCache &format_cache() {
    static FormatCache cache;
    return cache;
}

int month_index(const std::string &name, const char *const *names) {
    std::string lower = ascii_lower(name);
    for (int i = 0; i < 12; ++i) {
        if (lower == names[i]) return i + 1;
    }
    return 0;
}

/* extract_timezone: the zone, in microseconds east of UTC, and the text before it. */
struct Zone {
    std::optional<long long> offset;
    std::string rest;
    std::size_t name_at = std::string::npos;
};

const Pattern &timezone_name_re() {
    static const Pattern p = Pattern::compile(R"((?P<tz>(?<=[\d\s])[A-Za-z]+|(?<=\.)Z)$)");
    return p;
}

Zone extract_timezone(const std::string &text) {
    static const Pattern kOffset = Pattern::compile(R"((?x)
            ^.{8,}?                                              # At least 8 characters before the timezone
            (?P<tz>
                (?:(?<=.\b\d{4}|\b\d{2}:\d\d)|                   # preceded by 4 digits or hh:mm or
                   (?<!.\b[a-zA-Z]{3}|[a-zA-Z]{4}|..\b\d\d))     # not preceded by 3 alpha word or >= 4 alpha or 2 digits
                   [ ]?                                          # optional space
                (?P<sign>[+-])                                   # +/-
                (?P<hours>[0-9]{2}):?(?P<minutes>[0-9]{2})       # hh[:]mm
            )$
        )");
    static const std::map<std::string, long long> kNames = {
        {"UT", 0},   {"UTC", 0},  {"GMT", 0},  {"Z", 0},    {"AST", -4}, {"ADT", -3}, {"EST", -5},
        {"EDT", -4}, {"CST", -6}, {"CDT", -5}, {"MST", -7}, {"MDT", -6}, {"PST", -8}, {"PDT", -7},
    };
    Zone z;
    z.rest = text;
    if (std::optional<Found> m = exec(kOffset, text)) {
        long long sign = m->group("sign") == "+" ? 1 : -1;
        long long hours = *py::to_int(m->group("hours")), minutes = *py::to_int(m->group("minutes"));
        z.offset = sign * (hours * 3600 + minutes * 60) * kMicro;
        z.rest = rstrip(text.substr(0, m->byte_start("tz")));
        return z;
    }
    if (std::optional<Found> m = exec(timezone_name_re(), text)) {
        std::string name = m->group("tz");
        for (char &c : name) {
            if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 32);
        }
        auto it = kNames.find(name);
        if (it != kNames.end()) {
            z.offset = it->second * 3600 * kMicro;
            z.rest = rstrip(text.substr(0, m->byte_start("tz")));
        }
    }
    return z;
}

const std::vector<std::string> &date_formats(bool day_first) {
    static const std::vector<std::string> kCommon = {
        "%d %B %Y",
        "%d %b %Y",
        "%B %d %Y",
        "%B %dst %Y",
        "%B %dnd %Y",
        "%B %drd %Y",
        "%B %dth %Y",
        "%b %d %Y",
        "%b %dst %Y",
        "%b %dnd %Y",
        "%b %drd %Y",
        "%b %dth %Y",
        "%b %dst %Y %I:%M",
        "%b %dnd %Y %I:%M",
        "%b %drd %Y %I:%M",
        "%b %dth %Y %I:%M",
        "%Y %m %d",
        "%Y-%m-%d",
        "%Y.%m.%d.",
        "%Y/%m/%d",
        "%Y/%m/%d %H:%M",
        "%Y/%m/%d %H:%M:%S",
        "%Y%m%d%H%M",
        "%Y%m%d%H%M%S",
        "%Y%m%d",
        "%Y-%m-%d %H:%M",
        "%Y-%m-%d %H:%M:%S",
        "%Y-%m-%d %H:%M:%S.%f",
        "%Y-%m-%d %H:%M:%S:%f",
        "%d.%m.%Y %H:%M",
        "%d.%m.%Y %H.%M",
        "%Y-%m-%dT%H:%M:%SZ",
        "%Y-%m-%dT%H:%M:%S.%fZ",
        "%Y-%m-%dT%H:%M:%S.%f0Z",
        "%Y-%m-%dT%H:%M:%S",
        "%Y-%m-%dT%H:%M:%S.%f",
        "%Y-%m-%dT%H:%M",
        "%b %d %Y at %H:%M",
        "%b %d %Y at %H:%M:%S",
        "%B %d %Y at %H:%M",
        "%B %d %Y at %H:%M:%S",
        "%H:%M %d-%b-%Y",
    };
    static const std::vector<std::string> kDayFirst = [] {
        std::vector<std::string> v = kCommon;
        for (const char *f : {"%d-%m-%Y", "%d.%m.%Y", "%d.%m.%y", "%d/%m/%Y", "%d/%m/%y", "%d/%m/%Y %H:%M:%S",
                              "%d-%m-%Y %H:%M", "%H:%M %d/%m/%Y"}) {
            v.emplace_back(f);
        }
        return v;
    }();
    static const std::vector<std::string> kMonthFirst = [] {
        std::vector<std::string> v = kCommon;
        for (const char *f : {"%m-%d-%Y", "%m.%d.%Y", "%m/%d/%Y", "%m/%d/%y", "%m/%d/%Y %H:%M:%S"}) v.emplace_back(f);
        return v;
    }();
    return day_first ? kDayFirst : kMonthFirst;
}

std::string yyyymmdd(long long y, long long m, long long d) {
    char buf[32];
    /* strftime("%Y%m%d") as glibc writes it: the year without leading zeros. */
    std::snprintf(buf, sizeof buf, "%lld%02lld%02lld", y, m, d);
    return buf;
}

}  // namespace

long long days_from_civil(long long y, long long m, long long d) {
    /* Carry months outside 1 to 12 into the year first. */
    y += floor_div(m - 1, 12);
    m = m - 1 - floor_div(m - 1, 12) * 12 + 1;
    y -= m <= 2;
    const long long era = (y >= 0 ? y : y - 399) / 400;
    const long long yoe = y - era * 400;
    const long long doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + 1 - 1;
    const long long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468 + (d - 1);
}

std::optional<Civil> strptime(const std::string &text, const std::string &format) {
    const Pattern *p = format_cache().get(format);
    if (!p) return std::nullopt;
    std::optional<Found> m = exec(*p, text, Pattern::Mode::kMatch);
    if (!m || static_cast<std::size_t>(m->match.end()) != m->text.size()) return std::nullopt;
    Civil c;
    bool have_year = false;
    auto num = [&](std::string_view g) { return py::to_int(m->group(g)); };
    for (const auto &[name, index] : p->names()) {
        if (!m->has(index)) continue;
        std::optional<long long> v;
        if (name == "y") {
            v = num("y");
            if (v) c.year = *v <= 68 ? *v + 2000 : *v + 1900;
            have_year = true;
        } else if (name == "Y") {
            v = num("Y");
            if (v) c.year = *v;
            have_year = true;
        } else if (name == "m") {
            v = num("m");
            if (v) c.month = *v;
        } else if (name == "B" || name == "b") {
            int month = month_index(m->group(name), name == "B" ? kMonths : kMonthsShort);
            if (!month) return std::nullopt; /* Python's .index() fails on a name that only case-folds to a month. */
            c.month = month;
            v = month;
        } else if (name == "d") {
            v = num("d");
            if (v) c.day = *v;
        } else if (name == "H") {
            v = num("H");
            if (v) c.hour = *v;
        } else if (name == "I") {
            v = num("I");
            if (v) c.hour = *v == 12 ? 0 : *v; /* No %p in yt-dlp's formats: read as AM. */
        } else if (name == "M") {
            v = num("M");
            if (v) c.minute = *v;
        } else if (name == "S") {
            v = num("S");
            if (v) c.second = *v;
        } else if (name == "f") {
            std::string s = m->group("f");
            s.append(6 - std::min<std::size_t>(6, Text::from_utf8(s).size()), '0');
            v = py::to_int(s);
            if (v) c.microsecond = *v;
        } else {
            continue;
        }
        if (!v) return std::nullopt;
    }
    (void)have_year;
    if (!valid(c)) return std::nullopt;
    return c;
}

std::optional<ParsedDate> parsedate_tz(const std::string &input) {
    static const char *const kDays[] = {"mon", "tue", "wed", "thu", "fri", "sat", "sun"};
    static const char *const kMonthNames[] = {"jan", "feb", "mar", "apr", "may", "jun", "jul", "aug",
                                              "sep", "oct", "nov", "dec", "january", "february", "march", "april",
                                              "may", "june", "july", "august", "september", "october", "november",
                                              "december"};
    /* str.split(): runs of whitespace of any script. */
    Text t = Text::from_utf8(input);
    std::vector<std::string> data;
    {
        std::size_t i = 0;
        while (i < t.size()) {
            while (i < t.size() && rx::is_unicode_space(t.chars[i])) ++i;
            std::size_t start = i;
            while (i < t.size() && !rx::is_unicode_space(t.chars[i])) ++i;
            if (i > start) data.push_back(input.substr(t.offsets[start], t.offsets[i] - t.offsets[start]));
        }
    }
    if (data.empty()) return std::nullopt;
    auto lower_in = [](const std::string &w, const char *const *list, int n) {
        std::string l = ascii_lower(w);
        for (int i = 0; i < n; ++i) {
            if (l == list[i]) return i;
        }
        return -1;
    };
    if (data[0].back() == ',' || lower_in(data[0], kDays, 7) >= 0) {
        data.erase(data.begin());
    } else if (std::size_t i = data[0].rfind(','); i != std::string::npos) {
        data[0] = data[0].substr(i + 1);
    }
    auto split = [](const std::string &s, char sep) {
        std::vector<std::string> parts;
        std::size_t pos = 0;
        for (;;) {
            std::size_t at = s.find(sep, pos);
            parts.push_back(s.substr(pos, at == std::string::npos ? std::string::npos : at - pos));
            if (at == std::string::npos) return parts;
            pos = at + 1;
        }
    };
    if (data.size() == 3) {
        std::vector<std::string> stuff = split(data[0], '-');
        if (stuff.size() == 3) {
            stuff.push_back(data[1]);
            stuff.push_back(data[2]);
            data = stuff;
        }
    }
    if (data.size() == 4) {
        const std::string s = data[3];
        std::size_t i = s.find('+');
        if (i == std::string::npos) i = s.find('-');
        if (i != std::string::npos && i > 0) {
            data[3] = s.substr(0, i);
            data.push_back(s.substr(i));
        } else {
            data.emplace_back();
        }
    }
    if (data.size() < 5) return std::nullopt;
    std::string dd = data[0], mm = data[1], yy = data[2], tm = data[3], tz = data[4];
    if (dd.empty() || mm.empty() || yy.empty()) return std::nullopt;
    int month = lower_in(mm, kMonthNames, 24);
    if (month < 0) {
        std::string swapped = dd;
        dd = mm;
        month = lower_in(swapped, kMonthNames, 24);
        if (month < 0) return std::nullopt;
    }
    ParsedDate out;
    out.month = month % 12 + 1;
    if (dd.back() == ',') dd.pop_back();
    if (std::size_t i = yy.find(':'); i != std::string::npos && i > 0) std::swap(yy, tm);
    if (yy.back() == ',') {
        yy.pop_back();
        if (yy.empty()) return std::nullopt;
    }
    {
        Text first = Text::from_utf8(yy);
        if (first.chars.empty() || py::digit_value(first.chars[0]) < 0) std::swap(yy, tz);
    }
    if (tm.empty()) return std::nullopt;
    if (tm.back() == ',') tm.pop_back();
    std::vector<std::string> parts = split(tm, ':');
    std::string thh, tmm, tss;
    if (parts.size() == 2) {
        thh = parts[0], tmm = parts[1], tss = "0";
    } else if (parts.size() == 3) {
        thh = parts[0], tmm = parts[1], tss = parts[2];
    } else if (parts.size() == 1 && tm.find('.') != std::string::npos) {
        parts = split(tm, '.');
        if (parts.size() == 2) {
            thh = parts[0], tmm = parts[1], tss = "0";
        } else if (parts.size() == 3) {
            thh = parts[0], tmm = parts[1], tss = parts[2];
        } else {
            return std::nullopt;
        }
    } else {
        return std::nullopt;
    }
    std::optional<long long> y = py::to_int(yy), d = py::to_int(dd), hh = py::to_int(thh), mi = py::to_int(tmm),
                             ss = py::to_int(tss);
    if (!y || !d || !hh || !mi || !ss) return std::nullopt;
    if (*y < 100) *y += *y > 68 ? 1900 : 2000;
    out.year = *y, out.day = *d, out.hour = *hh, out.minute = *mi, out.second = *ss;
    static const std::map<std::string, long long> kZones = {
        {"UT", 0},     {"UTC", 0},    {"GMT", 0},    {"Z", 0},      {"AST", -400}, {"ADT", -300}, {"EST", -500},
        {"EDT", -400}, {"CST", -600}, {"CDT", -500}, {"MST", -700}, {"MDT", -600}, {"PST", -800}, {"PDT", -700}};
    std::string zone = tz;
    for (char &c : zone) {
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 32);
    }
    std::optional<long long> offset;
    if (auto it = kZones.find(zone); it != kZones.end()) {
        offset = it->second;
    } else {
        offset = py::to_int(zone);
        if (offset && *offset == 0 && !zone.empty() && zone[0] == '-') offset.reset();
    }
    if (offset && *offset) {
        long long sign = *offset < 0 ? -1 : 1, v = *offset < 0 ? -*offset : *offset;
        offset = sign * ((v / 100) * 3600 + (v % 100) * 60);
    }
    out.offset = offset;
    return out;
}

std::optional<std::string> unified_strdate(const std::string &input, bool day_first) {
    static const Pattern kAmPm = Pattern::compile(R"((?i)\s*(?:AM|PM)(?:\s+[A-Z]+)?)");
    std::string s = input;
    std::replace(s.begin(), s.end(), ',', ' ');
    s = sub(kAmPm, s, "");
    s = extract_timezone(s).rest;
    std::optional<std::string> date;
    for (const std::string &format : date_formats(day_first)) {
        /* Every format is tried, and the last one that reads the text wins, as in yt-dlp. */
        if (std::optional<Civil> c = strptime(s, format)) date = yyyymmdd(c->year, c->month, c->day);
    }
    if (!date) {
        if (std::optional<ParsedDate> p = parsedate_tz(s)) {
            Civil c;
            c.year = p->year, c.month = p->month, c.day = p->day, c.hour = p->hour, c.minute = p->minute, c.second = p->second;
            if (valid(c)) date = yyyymmdd(c.year, c.month, c.day);
        }
    }
    return date;
}

std::optional<long long> unified_timestamp(const std::string &input, bool day_first, double tz_offset_hours) {
    static const Pattern kWeekdays = Pattern::compile(R"((?i)[,|]|(mon|tues?|wed(nes)?|thu(rs)?|fri|sat(ur)?|sun)(day)?)");
    static const Pattern kSpaces = Pattern::compile(R"(\s+)");
    static const Pattern kAmPm = Pattern::compile(R"((?i)(?<=\d)\s*(AM|PM)\b)");
    static const Pattern kNanoseconds =
        Pattern::compile(R"(^([0-9]{4,}-[0-9]{1,2}-[0-9]{1,2}T[0-9]{1,2}:[0-9]{1,2}:[0-9]{1,2}\.[0-9]{6})[0-9]+$)");
    std::string s = strip(sub(kSpaces, sub(kWeekdays, input, ""), " "));
    int am_pm = 0; /* 1: am, 2: pm */
    if (std::optional<Found> m = exec(kAmPm, s)) {
        am_pm = ascii_lower(m->group(1)) == "pm" ? 2 : 1;
        s = s.substr(0, m->byte_start(0)) + s.substr(m->byte_end(0));
    }
    auto am_pm_delta = [&](long long hour) -> long long {
        if (am_pm == 2 && hour != 12) return 12;
        if (am_pm == 1 && hour == 12) return -12;
        return 0;
    };
    Zone zone = extract_timezone(s);
    long long timezone = zone.offset ? *zone.offset : std::llround(tz_offset_hours * 3600.0 * kMicro);
    s = rstrip(sub(timezone_name_re(), zone.rest, ""));
    if (std::optional<Found> m = exec(kNanoseconds, s)) s = m->group(1);
    for (const std::string &format : date_formats(day_first)) {
        std::optional<Civil> c = strptime(s, format);
        if (!c) continue;
        long long when = to_micro(*c) + am_pm_delta(c->hour) * 3600 * kMicro;
        if (!in_range(when)) return std::nullopt; /* OverflowError in yt-dlp */
        when -= timezone;
        if (!in_range(when)) return std::nullopt;
        return floor_div(when, kMicro);
    }
    std::optional<ParsedDate> p = parsedate_tz(s);
    if (!p) return std::nullopt;
    if (p->year < 1 || p->year > 9999) return std::nullopt; /* calendar.timegm raises */
    long long seconds = days_from_civil(p->year, p->month, 1) * 86400 + (p->day - 1) * 86400 + p->hour * 3600 +
                        p->minute * 60 + p->second;
    /* int(timezone.total_seconds()): toward zero. */
    long long zone_seconds = timezone / kMicro;
    return seconds + am_pm_delta(p->hour) * 3600 - zone_seconds;
}

std::optional<long long> parse_iso8601(const std::string &input, const std::string &delimiter, std::optional<double> tz) {
    static const Pattern kFraction = Pattern::compile(R"(\.[0-9]+)");
    std::string s = sub(kFraction, input, "");
    Zone zone = extract_timezone(s);
    long long timezone = zone.offset ? *zone.offset : (tz ? std::llround(*tz * kMicro) : 0);
    std::optional<Civil> c = strptime(zone.rest, "%Y-%m-%d" + delimiter + "%H:%M:%S");
    if (!c) return std::nullopt;
    long long when = to_micro(*c) - timezone;
    if (!in_range(when)) return std::nullopt;
    return floor_div(when, kMicro);
}

}  // namespace dates
}  // namespace mmrl
