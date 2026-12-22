#include "cookies.hpp"

#include "fileutil.hpp"
#include "internal.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iterator>
#include <regex>

namespace mmrl {
namespace {

std::string lower(std::string s) {
    for (char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string upper(std::string s) {
    for (char &c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

bool starts_with(std::string_view s, std::string_view p) { return s.size() >= p.size() && s.compare(0, p.size(), p) == 0; }
bool ends_with(std::string_view s, std::string_view p) {
    return s.size() >= p.size() && s.compare(s.size() - p.size(), p.size(), p) == 0;
}

/* Python's str.strip() with no argument, for ASCII whitespace. */
std::string strip(std::string_view s) {
    const char *ws = " \t\n\r\f\v";
    std::size_t b = s.find_first_not_of(ws);
    if (b == std::string_view::npos) return {};
    std::size_t e = s.find_last_not_of(ws);
    return std::string(s.substr(b, e - b + 1));
}

/* What Python's urllib.request.Request reveals about a URL to the cookie policy. */
struct Request {
    std::string type;    /* The scheme. */
    std::string host;    /* request_host: lowercase, no port. */
    std::string erhn;    /* eff_request_host: host, with ".local" when it has no dot. */
    std::string port;    /* request_port: the URL's port, or "80" (Python's default, even for https). */
    std::string path;    /* request_path: escaped, starting with "/". */
};

/* urllib.parse.quote(path, HTTP_PATH_SAFE) with escapes uppercased: escape_path. */
std::string escape_path(std::string_view path) {
    static const std::string kSafe = "%/;:@&=+$,!~*'()_.-~";
    std::string out;
    for (unsigned char c : path) {
        if (std::isalnum(c) || kSafe.find(static_cast<char>(c)) != std::string::npos) {
            out += static_cast<char>(c);
        } else {
            static const char *hex = "0123456789ABCDEF";
            out += '%';
            out += hex[c >> 4];
            out += hex[c & 15];
        }
    }
    for (std::size_t i = 0; i + 2 < out.size(); ++i) {
        if (out[i] == '%' && std::isxdigit(static_cast<unsigned char>(out[i + 1])) &&
            std::isxdigit(static_cast<unsigned char>(out[i + 2]))) {
            out[i + 1] = static_cast<char>(std::toupper(static_cast<unsigned char>(out[i + 1])));
            out[i + 2] = static_cast<char>(std::toupper(static_cast<unsigned char>(out[i + 2])));
        }
    }
    return out;
}

std::optional<Request> request_for(const std::string &url) {
    std::optional<Url> u = parse_http_url(url);
    if (!u) return std::nullopt;
    Request r;
    r.type = u->scheme;
    r.host = lower(u->host);
    r.erhn = r.host.find('.') == std::string::npos ? r.host + ".local" : r.host;
    r.port = u->port.empty() ? "80" : u->port;
    r.path = escape_path(u->path);
    if (!starts_with(r.path, "/")) r.path = "/" + r.path;
    return r;
}

/* ---- DefaultCookiePolicy, with Python's defaults (netscape on, rfc2965 off, nothing strict). ---- */

bool set_ok(const Cookie &c, const Request &req) {
    /* set_ok_version */
    if (c.version < 0 || c.version > 0) return false;
    /* set_ok_verifiability and set_ok_name: nothing strict by default. set_ok_path: only for version > 0. */
    /* set_ok_domain */
    if (c.domain_specified) {
        const std::string &domain = c.domain;
        std::string undotted = starts_with(domain, ".") ? domain.substr(1) : domain;
        const bool embedded_dots = undotted.find('.') != std::string::npos;
        if (!embedded_dots && !ends_with(req.erhn, ".local")) return false;
        if (!(ends_with(req.erhn, domain) || ends_with(req.erhn, undotted + ".local")) &&
            (!starts_with(req.erhn, ".") && !ends_with("." + req.erhn, domain))) {
            return false;
        }
    }
    /* set_ok_port */
    if (c.port_specified) {
        const std::string &req_port = req.port;
        std::size_t at = 0;
        const std::string &ports = *c.port;
        bool found = false;
        while (true) {
            std::size_t comma = ports.find(',', at);
            std::string p = ports.substr(at, comma == std::string::npos ? std::string::npos : comma - at);
            if (!parse_python_int(p)) return false;
            if (p == req_port) {
                found = true;
                break;
            }
            if (comma == std::string::npos) break;
            at = comma + 1;
        }
        if (!found) return false;
    }
    return true;
}

bool domain_return_ok(const std::string &domain, const Request &req) {
    std::string req_host = starts_with(req.host, ".") ? req.host : "." + req.host;
    std::string erhn = starts_with(req.erhn, ".") ? req.erhn : "." + req.erhn;
    std::string dotdomain = (!domain.empty() && !starts_with(domain, ".")) ? "." + domain : domain;
    return ends_with(req_host, dotdomain) || ends_with(erhn, dotdomain);
}

bool path_return_ok(const std::string &path, const Request &req) {
    if (req.path == path) return true;
    if (starts_with(req.path, path) && (ends_with(path, "/") || req.path.compare(path.size(), 1, "/") == 0)) return true;
    return false;
}

bool return_ok(const Cookie &c, const Request &req, double now) {
    if (c.version != 0) return false;
    if (c.secure && req.type != "https" && req.type != "wss") return false;
    if (c.is_expired(now)) return false;
    if (c.port && !c.port->empty()) {
        bool found = false;
        std::size_t at = 0;
        const std::string &ports = *c.port;
        while (true) {
            std::size_t comma = ports.find(',', at);
            if (ports.substr(at, comma == std::string::npos ? std::string::npos : comma - at) == req.port) {
                found = true;
                break;
            }
            if (comma == std::string::npos) break;
            at = comma + 1;
        }
        if (!found) return false;
    }
    std::string dotdomain = (!c.domain.empty() && !starts_with(c.domain, ".")) ? "." + c.domain : c.domain;
    if (!ends_with("." + req.erhn, dotdomain)) return false;
    return true;
}

/* ---- Set-Cookie parsing: parse_ns_headers and _normalized_cookie_tuples. ---- */

std::string strip_quotes(std::string text) {
    if (starts_with(text, "\"")) text.erase(0, 1);
    if (ends_with(text, "\"")) text.pop_back();
    return text;
}

/* A Set-Cookie attribute value: text, a time (expires), or nothing. */
struct AttrValue {
    std::optional<std::string> text;
    std::optional<long long> time; /* expires, after http2time; nothing when invalid. */
    bool is_time = false;
};

using Pairs = std::vector<std::pair<std::string, AttrValue>>;

std::vector<Pairs> parse_ns_headers(const std::vector<std::string> &headers, double now) {
    static const char *const kKnown[] = {"expires", "domain", "path", "secure", "version", "port", "max-age"};
    std::vector<Pairs> result;
    for (const std::string &header : headers) {
        Pairs pairs;
        bool version_set = false;
        std::size_t start = 0;
        for (std::size_t ii = 0;; ++ii) {
            std::size_t semi = header.find(';', start);
            std::string param = strip(std::string_view(header).substr(start, semi == std::string::npos ? std::string::npos : semi - start));
            std::size_t eq = param.find('=');
            std::string key = strip(param.substr(0, eq));
            bool done = semi == std::string::npos;
            start = semi + 1;
            if (key.empty()) {
                if (ii == 0) break;
                if (done) break;
                continue;
            }
            AttrValue val;
            if (eq != std::string::npos) val.text = strip(param.substr(eq + 1));
            if (ii != 0) {
                std::string lc = lower(key);
                if (std::find(std::begin(kKnown), std::end(kKnown), lc) != std::end(kKnown)) key = lc;
                if (key == "version") {
                    if (val.text) val.text = strip_quotes(*val.text);
                    version_set = true;
                } else if (key == "expires") {
                    if (val.text) {
                        val.is_time = true;
                        val.time = http2time(strip_quotes(*val.text), now);
                        val.text.reset();
                    }
                }
            }
            pairs.emplace_back(key, val);
            if (done) break;
        }
        if (!pairs.empty()) {
            if (!version_set) {
                AttrValue v;
                v.text = "0";
                pairs.emplace_back("version", v);
            }
            result.push_back(std::move(pairs));
        }
    }
    return result;
}

/* The value of a standard attribute after normalisation: text, a number of seconds, or true. */
struct StdValue {
    std::optional<std::string> text;
    std::optional<long long> number;
    bool flag = false;
};

struct CookieTuple {
    std::string name;
    std::optional<std::string> value;
    std::vector<std::pair<std::string, StdValue>> standard;

    const StdValue *get(const std::string &k) const {
        for (const auto &[key, v] : standard) {
            if (key == k) return &v;
        }
        return nullptr;
    }
};

std::vector<CookieTuple> normalized_cookie_tuples(const std::vector<Pairs> &attrs_set, long long now) {
    static const char *const kBool[] = {"discard", "secure"};
    static const char *const kValue[] = {"version", "expires", "max-age", "domain", "path", "port", "comment", "commenturl"};
    auto is_bool = [](const std::string &k) { return std::find(std::begin(kBool), std::end(kBool), k) != std::end(kBool); };
    auto is_value = [](const std::string &k) { return std::find(std::begin(kValue), std::end(kValue), k) != std::end(kValue); };
    std::vector<CookieTuple> out;
    for (const Pairs &attrs : attrs_set) {
        CookieTuple t;
        t.name = attrs[0].first;
        t.value = attrs[0].second.text;
        bool max_age_set = false;
        bool bad = false;
        for (std::size_t i = 1; i < attrs.size(); ++i) {
            std::string k = attrs[i].first;
            const AttrValue &raw = attrs[i].second;
            const std::string lc = lower(k);
            if (is_value(lc) || is_bool(lc)) k = lc;
            StdValue v;
            bool none = raw.is_time ? !raw.time : !raw.text;
            if (raw.is_time) v.number = raw.time;
            else v.text = raw.text;
            if (is_bool(k) && none) {
                v.flag = true;
                none = false;
            }
            if (t.get(k)) continue; /* Only the first value counts. */
            if (k == "domain") {
                if (none) {
                    bad = true;
                    break;
                }
                v.text = lower(*v.text);
            }
            if (k == "expires") {
                if (max_age_set) continue;
                if (none) continue; /* Missing or invalid: a session cookie. */
            }
            if (k == "max-age") {
                max_age_set = true;
                std::optional<long long> n = v.text ? parse_python_int(*v.text) : std::nullopt;
                if (!n) {
                    bad = true;
                    break;
                }
                k = "expires";
                v.text.reset();
                v.number = now + *n;
                none = false;
            }
            if (is_value(k) || is_bool(k)) {
                if (none && k != "port" && k != "comment" && k != "commenturl") {
                    bad = true;
                    break;
                }
                if (none) v.text.reset();
                auto at = std::find_if(t.standard.begin(), t.standard.end(), [&](const auto &e) { return e.first == k; });
                if (at == t.standard.end()) t.standard.emplace_back(k, v);
                else at->second = v; /* Max-Age replaces an Expires before it. */
            }
        }
        if (!bad) out.push_back(std::move(t));
    }
    return out;
}

}  // namespace

/* ---- http2time ---- */

namespace {

long long days_from_civil(long long y, unsigned m, unsigned d) {
    y -= m <= 2;
    const long long era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + static_cast<long long>(doe) - 719468;
}

std::optional<long long> timegm_checked(long long year, int month, int mday, int hour, int min, int sec) {
    if (!(year >= 1970 && month >= 1 && month <= 12 && mday >= 1 && mday <= 31 && hour >= 0 && hour <= 24 && min >= 0 &&
          min <= 59 && sec >= 0 && sec <= 61)) {
        return std::nullopt;
    }
    /* calendar.timegm counts mday from the first of the month, so 31 February is 3 March. */
    const long long days = days_from_civil(year, static_cast<unsigned>(month), 1) + mday - 1;
    return days * 86400 + hour * 3600 + min * 60 + sec;
}

const char *const kMonths[] = {"jan", "feb", "mar", "apr", "may", "jun", "jul", "aug", "sep", "oct", "nov", "dec"};

int month_index(const std::string &mon) {
    const std::string lc = lower(mon);
    for (int i = 0; i < 12; ++i) {
        if (lc == kMonths[i]) return i + 1;
    }
    return 0;
}

std::optional<long long> offset_from_tz(const std::string &tz) {
    if (tz == "GMT" || tz == "UTC" || tz == "UT" || tz == "Z") return 0;
    static const std::regex re(R"(^([-+])?(\d\d?):?(\d\d)?$)");
    std::smatch m;
    if (!std::regex_search(tz, m, re)) return std::nullopt;
    long long offset = 3600LL * std::stoll(m[2].str());
    if (m[3].matched) offset += 60LL * std::stoll(m[3].str());
    if (m[1].matched && m[1].str() == "-") offset = -offset;
    return offset;
}

int current_year(double now) {
    std::time_t t = static_cast<std::time_t>(now);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    return tm.tm_year + 1900;
}

}  // namespace

std::optional<long long> http2time(const std::string &input, double now) {
    static const std::regex strict(R"(^[SMTWF][a-z][a-z], (\d\d) ([JFMASOND][a-z][a-z]) (\d\d\d\d) (\d\d):(\d\d):(\d\d) GMT$)");
    std::smatch m;
    if (std::regex_search(input, m, strict)) {
        const int mon = month_index(m[2].str());
        if (mon == 0) return std::nullopt;
        return timegm_checked(std::stoll(m[3].str()), mon, std::stoi(m[1].str()), std::stoi(m[4].str()), std::stoi(m[5].str()),
                              std::stoi(m[6].str()));
    }
    std::string text = input;
    text.erase(0, text.find_first_not_of(" \t\n\r\f\v") == std::string::npos ? text.size() : text.find_first_not_of(" \t\n\r\f\v"));
    static const std::regex weekday(R"(^(?:Sun|Mon|Tue|Wed|Thu|Fri|Sat)[a-z]*,?\s*)", std::regex::icase);
    text = std::regex_replace(text, weekday, "", std::regex_constants::format_first_only);
    static const std::regex loose(
        R"(^(\d\d?)(?:\s+|[-\/])(\w+)(?:\s+|[-\/])(\d+)(?:(?:\s+|:)(\d\d?):(\d\d)(?::(\d\d))?)?\s*)"
        R"((?:([-+]?\d{2,4}|(?![APap][Mm]\b)[A-Za-z]+)\s*)?(?:\(\w+\)\s*)?$)");
    if (!std::regex_search(text, m, loose)) return std::nullopt;

    /* _str2time */
    std::optional<long long> yr = parse_python_int(m[3].str());
    if (!yr || *yr > 9999) return std::nullopt;
    int mon = month_index(m[2].str());
    if (mon == 0) {
        std::optional<long long> imon = parse_python_int(m[2].str());
        if (!imon || *imon < 1 || *imon > 12) return std::nullopt;
        mon = static_cast<int>(*imon);
    }
    const int day = std::stoi(m[1].str());
    const int hr = m[4].matched ? std::stoi(m[4].str()) : 0;
    const int min = m[5].matched ? std::stoi(m[5].str()) : 0;
    const int sec = m[6].matched ? std::stoi(m[6].str()) : 0;
    long long year = *yr;
    if (year < 1000) {
        /* The "obvious" century, nearest the current year. */
        const int cur = current_year(now);
        long long mm = cur % 100;
        const long long tmp = year;
        year = year + cur - mm;
        mm = mm - tmp;
        if (std::llabs(mm) > 50) year += mm > 0 ? 100 : -100;
    }
    std::optional<long long> t = timegm_checked(year, mon, day, hr, min, sec);
    if (!t) return std::nullopt;
    std::string tz = m[7].matched ? upper(m[7].str()) : "UTC";
    std::optional<long long> offset = offset_from_tz(tz);
    if (!offset) return std::nullopt;
    return *t - *offset;
}

std::string cookie_value_quote(std::string_view value) {
    auto legal = [](unsigned long c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
               (c < 128 && std::strchr("!#$%&'*+-.^_`|~:", static_cast<int>(c)) != nullptr && c != 0);
    };
    /* Decode UTF-8 as Python sees the str; a byte that is not UTF-8 stands for itself. */
    std::vector<std::pair<unsigned long, std::string_view>> chars;
    for (std::size_t i = 0; i < value.size();) {
        const unsigned char b = static_cast<unsigned char>(value[i]);
        std::size_t len = b < 0x80 ? 1 : (b >> 5) == 6 ? 2 : (b >> 4) == 14 ? 3 : (b >> 3) == 30 ? 4 : 0;
        unsigned long cp = b;
        bool ok = len > 0 && i + len <= value.size();
        if (ok && len > 1) {
            cp = b & (0xFFu >> (len + 1));
            for (std::size_t k = 1; k < len; ++k) {
                const unsigned char c = static_cast<unsigned char>(value[i + k]);
                if ((c >> 6) != 2) {
                    ok = false;
                    break;
                }
                cp = (cp << 6) | (c & 0x3Fu);
            }
        }
        if (!ok) {
            len = 1;
            cp = b;
        }
        chars.emplace_back(cp, value.substr(i, len));
        i += len;
    }
    bool all_legal = !chars.empty();
    for (const auto &c : chars) all_legal = all_legal && legal(c.first);
    if (all_legal) return std::string(value);
    std::string out = "\"";
    for (const auto &[cp, bytes] : chars) {
        if (cp == '"' || cp == '\\') {
            out += '\\';
            out += static_cast<char>(cp);
        } else if (cp < 256 && !legal(cp) && !(cp < 128 && std::strchr(" ()/<=>?@[]{}", static_cast<int>(cp)) && cp != 0)) {
            char buf[8];
            std::snprintf(buf, sizeof buf, "\\%03lo", cp);
            out += buf;
        } else {
            out += bytes;
        }
    }
    return out + "\"";
}

std::string cookies_field(const std::vector<Cookie> &cookies) {
    std::vector<std::string> values;
    for (const Cookie &c : cookies) {
        values.push_back(c.name + "=" + cookie_value_quote(c.value ? *c.value : std::string("None")));
        if (!c.domain.empty()) values.push_back("Domain=" + c.domain);
        if (!c.path.empty()) values.push_back("Path=" + c.path);
        if (c.secure) values.push_back("Secure");
        if (c.expires && *c.expires) values.push_back("Expires=" + std::to_string(*c.expires));
        if (c.version) values.push_back("Version=" + std::to_string(c.version));
    }
    std::string out;
    for (std::size_t i = 0; i < values.size(); ++i) out += (i ? "; " : "") + values[i];
    return out;
}

std::string python_str_repr(std::string_view text) {
    const bool has_single = text.find('\'') != std::string_view::npos;
    const bool has_double = text.find('"') != std::string_view::npos;
    const char quote = has_single && !has_double ? '"' : '\'';
    std::string out(1, quote);
    for (unsigned char c : text) {
        if (c == '\\') out += "\\\\";
        else if (c == static_cast<unsigned char>(quote)) {
            out += '\\';
            out += static_cast<char>(c);
        } else if (c == '\t') out += "\\t";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (c < 0x20 || c == 0x7f) {
            static const char *hex = "0123456789abcdef";
            out += "\\x";
            out += hex[c >> 4];
            out += hex[c & 15];
        } else {
            out += static_cast<char>(c);
        }
    }
    out += quote;
    return out;
}

/* ---- The jar ---- */

CookieJar::CookieJar(Clock now) : now_(std::move(now)) {
    if (!now_) {
        now_ = [] {
            using namespace std::chrono;
            return duration_cast<duration<double>>(system_clock::now().time_since_epoch()).count();
        };
    }
}

bool CookieJar::empty() const {
    std::lock_guard<std::mutex> lock(mu_);
    for (const DomainEntry &d : domains_) {
        for (const PathEntry &p : d.paths) {
            if (!p.cookies.empty()) return false;
        }
    }
    return true;
}

std::size_t CookieJar::size() const {
    std::lock_guard<std::mutex> lock(mu_);
    std::size_t n = 0;
    for (const DomainEntry &d : domains_) {
        for (const PathEntry &p : d.paths) n += p.cookies.size();
    }
    return n;
}

void CookieJar::set_cookie(const Cookie &cookie) {
    std::lock_guard<std::mutex> lock(mu_);
    set_cookie_locked(cookie);
}

void CookieJar::set_cookie_locked(const Cookie &cookie) {
    auto d = std::find_if(domains_.begin(), domains_.end(), [&](const DomainEntry &e) { return e.domain == cookie.domain; });
    if (d == domains_.end()) {
        domains_.push_back({cookie.domain, {}});
        d = std::prev(domains_.end());
    }
    auto p = std::find_if(d->paths.begin(), d->paths.end(), [&](const PathEntry &e) { return e.path == cookie.path; });
    if (p == d->paths.end()) {
        d->paths.push_back({cookie.path, {}});
        p = std::prev(d->paths.end());
    }
    auto c = std::find_if(p->cookies.begin(), p->cookies.end(), [&](const Cookie &e) { return e.name == cookie.name; });
    if (c == p->cookies.end()) p->cookies.push_back(cookie);
    else *c = cookie; /* A dict keeps a key's first place when its value changes. */
}

void CookieJar::clear(const std::string &domain, const std::string &path, const std::string &name) {
    std::lock_guard<std::mutex> lock(mu_);
    clear_locked(domain, path, name);
}

void CookieJar::clear_locked(const std::string &domain, const std::string &path, const std::string &name) {
    /* Python deletes the cookie and leaves its domain and path entries in place. */
    for (DomainEntry &d : domains_) {
        if (d.domain != domain) continue;
        for (PathEntry &p : d.paths) {
            if (p.path != path) continue;
            p.cookies.erase(std::remove_if(p.cookies.begin(), p.cookies.end(), [&](const Cookie &c) { return c.name == name; }),
                            p.cookies.end());
        }
    }
}

std::vector<Cookie> CookieJar::for_request_locked(const std::string &url, double now) const {
    std::vector<Cookie> out;
    std::optional<Request> req = request_for(url);
    if (!req) return out;
    const double inow = std::floor(now);
    for (const DomainEntry &d : domains_) {
        if (!domain_return_ok(d.domain, *req)) continue;
        for (const PathEntry &p : d.paths) {
            if (!path_return_ok(p.path, *req)) continue;
            for (const Cookie &c : p.cookies) {
                if (return_ok(c, *req, inow)) out.push_back(c);
            }
        }
    }
    return out;
}

std::vector<Cookie> CookieJar::cookies_for_url(const std::string &url) const {
    const double now = now_();
    std::lock_guard<std::mutex> lock(mu_);
    return for_request_locked(url, now);
}

std::optional<std::string> CookieJar::cookie_header(const std::string &url) {
    const double now = now_();
    std::lock_guard<std::mutex> lock(mu_);
    std::vector<Cookie> cookies = for_request_locked(url, now);
    std::stable_sort(cookies.begin(), cookies.end(), [](const Cookie &a, const Cookie &b) { return a.path.size() > b.path.size(); });
    std::string header;
    for (const Cookie &c : cookies) {
        if (!header.empty()) header += "; ";
        header += c.name;
        if (c.value) header += "=" + *c.value;
    }
    /* clear_expired_cookies */
    const double later = now_();
    for (DomainEntry &d : domains_) {
        for (PathEntry &p : d.paths) {
            p.cookies.erase(std::remove_if(p.cookies.begin(), p.cookies.end(), [&](const Cookie &c) { return c.is_expired(later); }),
                            p.cookies.end());
        }
    }
    if (cookies.empty()) return std::nullopt;
    return header;
}

void CookieJar::extract(const std::string &url, const std::vector<std::string> &set_cookie) {
    if (set_cookie.empty()) return;
    std::optional<Request> req = request_for(url);
    if (!req) return;
    const long long now = static_cast<long long>(std::floor(now_()));
    std::lock_guard<std::mutex> lock(mu_);
    for (const CookieTuple &t : normalized_cookie_tuples(parse_ns_headers(set_cookie, static_cast<double>(now)), now)) {
        /* _cookie_from_cookie_tuple */
        Cookie c;
        c.name = t.name;
        c.value = t.value;
        const StdValue *version = t.get("version");
        std::optional<long long> v;
        if (version && version->text) {
            v = parse_python_int(*version->text);
            if (!v || *v < 0) continue; /* An invalid version: the cookie is ignored. */
        }
        c.version = static_cast<int>(v.value_or(0));
        if (const StdValue *s = t.get("secure")) c.secure = s->flag || (s->text && !s->text->empty());
        if (const StdValue *s = t.get("discard")) c.discard = s->flag || (s->text && !s->text->empty());
        const StdValue *path = t.get("path");
        if (path && path->text && !path->text->empty()) {
            c.path_specified = true;
            c.path = escape_path(*path->text);
        } else {
            c.path = req->path;
            std::size_t i = c.path.rfind('/');
            if (i != std::string::npos) c.path = c.version == 0 ? c.path.substr(0, i) : c.path.substr(0, i + 1);
            if (c.path.empty()) c.path = "/";
        }
        const StdValue *domain = t.get("domain");
        if (domain) {
            c.domain_specified = true;
            c.domain = *domain->text;
            c.domain_initial_dot = starts_with(c.domain, ".");
            if (!c.domain_initial_dot) c.domain = "." + c.domain;
        } else {
            c.domain = req->erhn;
        }
        if (const StdValue *port = t.get("port")) {
            if (!port->text) {
                c.port = req->port; /* A bare Port attribute: this request's port only. */
            } else {
                c.port_specified = true;
                std::string p;
                for (char ch : *port->text) {
                    if (!std::isspace(static_cast<unsigned char>(ch))) p += ch;
                }
                c.port = p;
            }
        }
        const StdValue *expires = t.get("expires");
        if (!expires) {
            c.discard = true;
        } else {
            const long long when = *expires->number;
            if (when <= now) {
                /* An expiry in the past deletes the cookie. */
                clear_locked(c.domain, c.path, c.name);
                continue;
            }
            c.expires = when;
        }
        /* _process_rfc2109_cookies: RFC 2109 cookies are kept as Netscape ones. */
        if (c.version == 1) c.version = 0;
        if (set_ok(c, *req)) set_cookie_locked(c);
    }
}

/* ---- The Netscape cookie file ---- */

void CookieJar::load_netscape(std::string_view text, const std::string &filename,
                              const std::function<void(const std::string &)> &warn) {
    /* Python reads the file with universal newlines: "\r\n" and "\r" end lines too. */
    std::vector<std::string> lines;
    {
        std::string line;
        for (std::size_t i = 0; i < text.size(); ++i) {
            char ch = text[i];
            if (ch == '\r') {
                line += '\n';
                if (i + 1 < text.size() && text[i + 1] == '\n') ++i;
                lines.push_back(std::move(line));
                line.clear();
            } else if (ch == '\n') {
                line += '\n';
                lines.push_back(std::move(line));
                line.clear();
            } else {
                line += ch;
            }
        }
        if (!line.empty()) lines.push_back(std::move(line));
    }

    /* YoutubeDLCookieJar.load's prepare_line: entries that are not seven fields, or have a bad expiry, are skipped. */
    std::vector<std::string> kept;
    static const std::regex number(R"([0-9]+(?:\.[0-9]+)?)");
    for (const std::string &raw : lines) {
        std::string line = raw;
        if (starts_with(line, "#HttpOnly_")) line = line.substr(10);
        if (starts_with(line, "#") || strip(line).empty()) {
            kept.push_back(line);
            continue;
        }
        std::vector<std::string> fields;
        std::size_t at = 0;
        while (true) {
            std::size_t tab = line.find('\t', at);
            fields.push_back(line.substr(at, tab == std::string::npos ? std::string::npos : tab - at));
            if (tab == std::string::npos) break;
            at = tab + 1;
        }
        std::string problem;
        if (fields.size() != 7) {
            problem = "invalid length " + std::to_string(fields.size());
        } else if (!fields[4].empty() && !std::regex_match(fields[4], number)) {
            problem = "invalid expires at " + fields[4];
        }
        if (!problem.empty()) {
            std::string first = strip(raw) + " ";
            if (first[0] == '[' || first[0] == '{' || first[0] == '"') {
                throw CookieLoadError("Cookies file must be Netscape formatted, not JSON. See  "
                                      "https://github.com/yt-dlp/yt-dlp/wiki/FAQ#how-do-i-pass-cookies-to-yt-dlp");
            }
            if (warn) warn("skipping cookie file entry due to " + problem + ": " + python_str_repr(raw));
            continue;
        }
        kept.push_back(line);
    }

    /* MozillaCookieJar._really_load on what is left (the #HttpOnly_ prefixes are already gone). */
    static const std::regex magic("#( Netscape)? HTTP Cookie File", std::regex::icase);
    if (kept.empty() || !std::regex_search(kept[0], magic, std::regex_constants::match_continuous)) {
        throw CookieLoadError(python_str_repr(filename) + " does not look like a Netscape format cookies file");
    }
    std::vector<Cookie> loaded;
    for (std::size_t i = 1; i < kept.size(); ++i) {
        std::string line = kept[i];
        if (ends_with(line, "\n")) line.pop_back();
        const std::string s = strip(line);
        if (starts_with(s, "#") || starts_with(s, "$") || s.empty()) continue;
        std::vector<std::string> f;
        std::size_t at = 0;
        while (true) {
            std::size_t tab = line.find('\t', at);
            f.push_back(line.substr(at, tab == std::string::npos ? std::string::npos : tab - at));
            if (tab == std::string::npos) break;
            at = tab + 1;
        }
        Cookie c;
        const bool domain_specified = f.size() == 7 && f[1] == "TRUE";
        if (f.size() != 7 || domain_specified != starts_with(f[0], ".")) {
            throw CookieLoadError("invalid Netscape format cookies file " + python_str_repr(filename) + ": " +
                                  python_str_repr(line));
        }
        c.domain = lower(f[0]);
        c.domain_specified = domain_specified;
        c.domain_initial_dot = domain_specified;
        c.path = f[2];
        c.secure = f[3] == "TRUE";
        c.name = f[5];
        c.value = f[6];
        if (c.name.empty()) {
            c.name = f[6];
            c.value.reset();
        }
        if (f[4] == "0" || f[4].empty()) {
            c.discard = true;
        } else {
            /* Cookie() keeps int(float(expires)); the check above took only digits. Session cookies with "0.0" are
               kept as expiring at 0, as Python does, and then become session cookies below. */
            c.expires = static_cast<long long>(std::floor(std::stod(f[4])));
        }
        loaded.push_back(std::move(c));
    }
    std::lock_guard<std::mutex> lock(mu_);
    for (Cookie &c : loaded) {
        if (c.expires && *c.expires == 0) {
            /* load() turns expires=0 into session cookies. */
            c.expires.reset();
            c.discard = true;
        }
        set_cookie_locked(c);
    }
}

namespace {

/* One line of _really_save. empty_session: a session cookie's expiry is left empty, not 0. */
std::string cookie_line(const Cookie &c, bool empty_session) {
    std::string name = c.name, value;
    if (!c.value) {
        value = name;
        name.clear();
    } else {
        value = *c.value;
    }
    const std::string expires = c.expires ? std::to_string(*c.expires) : empty_session ? "" : "0";
    return c.domain + "\t" + (c.domain.rfind('.', 0) == 0 ? "TRUE" : "FALSE") + "\t" + c.path + "\t" +
           (c.secure ? "TRUE" : "FALSE") + "\t" + expires + "\t" + name + "\t" + value + "\n";
}

}  // namespace

std::string CookieJar::netscape_text(const std::string &generator) const {
    std::string out = "# Netscape HTTP Cookie File\n# This file is generated by " + generator + ".  Do not edit.\n\n";
    std::lock_guard<std::mutex> lock(mu_);
    for (const DomainEntry &d : domains_) {
        for (const PathEntry &p : d.paths) {
            for (const Cookie &c : p.cookies) out += cookie_line(c, false);
        }
    }
    return out;
}

std::string CookieJar::save_text(const std::string &generator) {
    {
        std::lock_guard<std::mutex> lock(mu_);
        for (DomainEntry &d : domains_) {
            for (PathEntry &p : d.paths) {
                for (Cookie &c : p.cookies) {
                    if (!c.expires) c.expires = 0;
                }
            }
        }
    }
    return netscape_text(generator);
}

std::string CookieJar::cookie_lines() const {
    std::string out;
    std::lock_guard<std::mutex> lock(mu_);
    for (const DomainEntry &d : domains_) {
        for (const PathEntry &p : d.paths) {
            for (const Cookie &c : p.cookies) out += cookie_line(c, true);
        }
    }
    return out;
}

std::optional<std::string> CookieJar::filename() const {
    std::lock_guard<std::mutex> lock(load_mu_);
    return filename_;
}

bool CookieJar::load_file(const std::string &path, const Warn &warn) {
    std::ifstream in(path_from_utf8(path), std::ios::binary);
    if (!in || is_directory(path)) return false;
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (in.bad()) throw CookieLoadError("cannot read " + python_str_repr(path));
    load_netscape(text, path, warn);
    return true;
}

std::vector<Cookie> CookieJar::all() const {
    std::lock_guard<std::mutex> lock(mu_);
    std::vector<Cookie> out;
    for (const DomainEntry &d : domains_) {
        for (const PathEntry &p : d.paths) out.insert(out.end(), p.cookies.begin(), p.cookies.end());
    }
    return out;
}

void CookieJar::set_pending_file(const std::string &path, Warn warn, Warn error) {
    std::lock_guard<std::mutex> lock(load_mu_);
    pending_ = filename_ = path;
    pending_warn_ = std::move(warn);
    pending_error_ = std::move(error);
}

void CookieJar::set_pending_browser(std::function<std::vector<Cookie>()> extract, Warn error) {
    std::lock_guard<std::mutex> lock(load_mu_);
    pending_browser_ = std::move(extract);
    browser_error_ = std::move(error);
}

void CookieJar::ensure_loaded() {
    std::lock_guard<std::mutex> lock(load_mu_);
    if (!pending_ && !pending_browser_) return;
    if (pending_browser_) {
        std::vector<Cookie> cookies;
        try {
            cookies = pending_browser_();
        } catch (const CookieLoadError &e) {
            if (browser_error_) browser_error_(e.what());
            throw;
        }
        std::lock_guard<std::mutex> lock2(mu_);
        for (const Cookie &c : cookies) set_cookie_locked(c);
    }
    if (pending_) {
        try {
            load_file(*pending_, pending_warn_);
        } catch (const CookieLoadError &e) {
            if (pending_error_) pending_error_(e.what());
            throw;
        }
    }
    pending_.reset();
    pending_browser_ = nullptr;
}

}  // namespace mmrl
