/* Cookies from the user's browser; see browser.hpp. */
#include "browser.hpp"

#include <algorithm>
#include <cerrno>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>

#ifndef _WIN32
#include <pwd.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "fileutil.hpp"
#include "internal.hpp"
#include "sqlite.hpp"

namespace mmrl {

namespace fs = std::filesystem;

namespace {

const char *const kChromium[] = {"brave", "chrome", "chromium", "edge", "opera", "vivaldi", "whale"};
const char *const kKeyrings[] = {"KWALLET", "KWALLET5", "KWALLET6", "GNOMEKEYRING", "BASICTEXT"};

const char *platform_name() {
#if defined(_WIN32)
    return "win32";
#elif defined(__APPLE__)
    return "darwin";
#elif defined(__linux__)
    return "linux";
#elif defined(__FreeBSD__)
    return "freebsd";
#else
    return "unknown";
#endif
}

std::optional<std::string> env(const char *name) {
    const char *v = std::getenv(name);
    if (!v) return std::nullopt;
    return std::string(v);
}

/* os.path.expanduser. */
std::string expanduser(const std::string &path) {
    if (path.empty() || path[0] != '~') return path;
#ifdef _WIN32
    std::size_t i = 1;
    while (i < path.size() && path[i] != '/' && path[i] != '\\') ++i;
    std::string home;
    if (auto p = env("USERPROFILE")) {
        home = *p;
    } else if (auto d = env("HOMEPATH")) {
        home = env("HOMEDRIVE").value_or("") + *d;
    } else {
        return path;
    }
    if (i != 1) {
        /* ~user: a folder beside the user's own. */
        const std::string target = path.substr(1, i - 1);
        const std::size_t cut = home.find_last_of("/\\");
        if (cut == std::string::npos) return path;
        home = home.substr(0, cut + 1) + target;
    }
    return home + path.substr(i);
#else
    std::size_t i = path.find('/');
    if (i == std::string::npos) i = path.size();
    std::string home;
    if (i == 1) {
        if (auto h = env("HOME")) {
            home = *h;
        } else {
            const passwd *pw = getpwuid(getuid());
            if (!pw || !pw->pw_dir) return path;
            home = pw->pw_dir;
        }
    } else {
        const passwd *pw = getpwnam(path.substr(1, i - 1).c_str());
        if (!pw || !pw->pw_dir) return path;
        home = pw->pw_dir;
    }
    while (home.size() > 1 && home.back() == '/') home.pop_back();
    return (home.empty() ? std::string("/") : home) + path.substr(i);
#endif
}

#ifdef _WIN32
/* os.path.expandvars on Windows: %NAME%, left as it is when NAME is not set. */
std::string expandvars(const std::string &text) {
    std::string out;
    std::size_t i = 0;
    while (i < text.size()) {
        if (text[i] == '%') {
            const std::size_t e = text.find('%', i + 1);
            if (e != std::string::npos && e > i + 1) {
                if (auto v = env(text.substr(i + 1, e - i - 1).c_str())) {
                    out += *v;
                    i = e + 1;
                    continue;
                }
            }
        }
        out += text[i++];
    }
    return out;
}
const char kSep = '\\';
#else
const char kSep = '/';
#endif

std::string join(const std::string &a, const std::string &b) {
    if (a.empty()) return b;
    if (b.empty()) return a.back() == '/' || a.back() == kSep ? a : a + kSep;
    if (a.back() == '/' || a.back() == kSep) return a + b;
    return a + kSep + b;
}

/* _is_path: a path separator in the value. */
bool is_path(const std::string &value) {
#ifdef _WIN32
    return value.find_first_of("\\/") != std::string::npos;
#else
    return value.find('/') != std::string::npos;
#endif
}

/* os.path.abspath. */
std::string abspath(const std::string &path) {
    std::error_code ec;
    fs::path p = fs::absolute(path_from_utf8(path), ec);
    if (ec) p = path_from_utf8(path);
    std::string out = p.lexically_normal().u8string();
    while (out.size() > 1 && (out.back() == '/' || out.back() == kSep)) {
#ifdef _WIN32
        if (out.size() == 3 && out[1] == ':') break;
#endif
        out.pop_back();
    }
    return out;
}

bool is_file(const std::string &path) {
    std::error_code ec;
    return fs::is_regular_file(path_from_utf8(path), ec);
}

/* os.lstat(path).st_mtime, or nothing. */
std::optional<double> lstat_mtime(const std::string &path) {
#ifndef _WIN32
    struct stat st;
    if (::lstat(path.c_str(), &st) != 0) return std::nullopt;
#if defined(__APPLE__)
    return static_cast<double>(st.st_mtimespec.tv_sec) + st.st_mtimespec.tv_nsec / 1e9;
#else
    return static_cast<double>(st.st_mtim.tv_sec) + st.st_mtim.tv_nsec / 1e9;
#endif
#else
    std::error_code ec;
    const auto t = fs::last_write_time(path_from_utf8(path), ec);
    if (ec) return std::nullopt;
    return std::chrono::duration<double>(t.time_since_epoch()).count();
#endif
}

/* _newest: the most recently changed path, the first of those changed at the same time. */
std::optional<std::string> newest(const std::vector<std::string> &paths) {
    std::optional<std::string> best;
    double when = 0;
    for (const std::string &p : paths) {
        const auto t = lstat_mtime(p);
        if (!t) continue;
        if (!best || *t > when) {
            best = p;
            when = *t;
        }
    }
    return best;
}

/* The names in a folder, without the hidden ones glob's * leaves out, sorted. */
std::vector<std::string> glob_dirs(const std::string &dir) {
    std::vector<std::string> out;
    std::error_code ec;
    for (fs::directory_iterator it(path_from_utf8(dir), ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = it->path().filename().u8string();
        if (name.empty() || name[0] == '.') continue;
        std::error_code dec;
        if (fs::is_directory(it->path(), dec)) out.push_back(name);
    }
    std::sort(out.begin(), out.end());
    return out;
}

bool exists(const std::string &path) {
    std::error_code ec;
    return fs::exists(path_from_utf8(path), ec);
}

/* The file's bytes, as shutil.copy reads them. */
std::string read_bytes(const std::string &path) {
    std::ifstream in(path_from_utf8(path), std::ios::binary);
    if (!in) {
        const int err = exists(path) ? EACCES : ENOENT;
        throw CookieLoadError(os_error(err, path).text);
    }
    std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (in.bad()) throw CookieLoadError(os_error(EIO, path).text);
    return data;
}

std::string repr_list(const std::vector<std::string> &items) {
    std::string out;
    for (std::size_t i = 0; i < items.size(); ++i) out += (i ? ", " : "") + python_str_repr(items[i]);
    return out;
}

/* ---- Firefox ---- */

std::vector<std::string> firefox_browser_dirs() {
    std::vector<std::string> out;
#ifdef _WIN32
    out.push_back(expandvars("%APPDATA%\\Mozilla\\Firefox\\Profiles"));
    out.push_back(expandvars(
        "%LOCALAPPDATA%\\Packages\\Mozilla.Firefox_n80bbvh6b1yt2\\LocalCache\\Roaming\\Mozilla\\Firefox\\Profiles"));
#elif defined(__APPLE__)
    out.push_back(expanduser("~/Library/Application Support/Firefox/Profiles"));
#else
    const std::string config = env("XDG_CONFIG_HOME").value_or(expanduser("~/.config"));
    for (const char *p : {"", "~/.mozilla/firefox", "~/.var/app/org.mozilla.firefox/config/mozilla/firefox",
                          "~/.var/app/org.mozilla.firefox/.mozilla/firefox", "~/snap/firefox/common/.mozilla/firefox"}) {
        out.push_back(expanduser(*p ? std::string(p) : join(config, "mozilla/firefox")));
    }
#endif
    return out;
}

std::vector<std::string> firefox_cookie_dbs(const std::vector<std::string> &roots) {
    std::vector<std::string> out;
    for (const std::string &given : roots) {
        const std::string root = abspath(given);
        const std::string direct = join(root, "cookies.sqlite");
        if (exists(direct)) out.push_back(direct);
        for (const std::string &d : glob_dirs(root)) {
            const std::string p = join(join(root, d), "cookies.sqlite");
            if (exists(p)) out.push_back(p);
        }
        const std::string profiles = join(root, "Profiles");
        for (const std::string &d : glob_dirs(profiles)) {
            const std::string p = join(join(profiles, d), "cookies.sqlite");
            if (exists(p)) out.push_back(p);
        }
    }
    return out;
}

bool truthy(const sqlite::Value &v) {
    switch (v.type) {
    case sqlite::Value::Null: return false;
    case sqlite::Value::Integer: return v.integer != 0;
    case sqlite::Value::Real: return v.real != 0;
    default: return !v.bytes.empty();
    }
}

std::string text_of(const sqlite::Value &v) {
    switch (v.type) {
    case sqlite::Value::Integer: return std::to_string(v.integer);
    case sqlite::Value::Real: return python_float(v.real);
    case sqlite::Value::Null: return "";
    default: return v.bytes;
    }
}

std::size_t column_index(const std::vector<sqlite::Column> &columns, const std::string &name) {
    auto lower = [](std::string s) {
        for (char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return s;
    };
    for (std::size_t i = 0; i < columns.size(); ++i) {
        if (lower(columns[i].name) == lower(name)) return i;
    }
    throw sqlite::DatabaseError("no such column: " + name);
}

std::size_t unique_count(const std::vector<Cookie> &cookies) {
    CookieJar jar;
    for (const Cookie &c : cookies) jar.set_cookie(c);
    return jar.size();
}

Cookie make_cookie(const std::string &domain, const std::string &name, std::optional<std::string> value,
                   const std::string &path, bool secure) {
    Cookie c;
    c.name = name;
    c.value = std::move(value);
    c.domain = domain;
    c.domain_specified = !domain.empty();
    c.domain_initial_dot = !domain.empty() && domain[0] == '.';
    c.path = path;
    c.path_specified = !path.empty();
    c.secure = secure;
    return c;
}

/* float(text) for a str or bytes value, or yt-dlp's ValueError. */
double python_float_from_text(const std::string &text, bool bytes) {
    std::size_t b = 0, e = text.size();
    while (b < e && std::isspace(static_cast<unsigned char>(text[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(text[e - 1]))) --e;
    std::string t = text.substr(b, e - b);
    bool ok = !t.empty() && t.find_first_not_of("0123456789+-.eEinfatyINFATY_") == std::string::npos;
    double v = 0;
    if (ok) {
        std::string u;
        for (char c : t) if (c != '_') u += c;
        char *end = nullptr;
        v = std::strtod(u.c_str(), &end);
        ok = end && *end == 0 && u.find("0x") == std::string::npos && u.find("0X") == std::string::npos;
    }
    if (!ok) {
        throw CookieLoadError("could not convert string to float: " + (bytes ? python_bytes_repr(text) : python_str_repr(text)));
    }
    return v;
}

std::vector<Cookie> extract_firefox(const BrowserSpec &spec, const BrowserLog &log) {
    const int kMaxSupportedSchema = 17;
    log.info("Extracting cookies from firefox");
    std::vector<std::string> roots;
    if (!spec.profile) {
        roots = firefox_browser_dirs();
    } else if (is_path(*spec.profile)) {
        roots.push_back(*spec.profile);
    } else {
        for (const std::string &d : firefox_browser_dirs()) roots.push_back(join(d, *spec.profile));
    }
    const std::string search_root = repr_list(roots);
    const std::optional<std::string> db_path = newest(firefox_cookie_dbs(roots));
    if (!db_path) throw CookieLoadError("could not find firefox cookies database in " + search_root);
    log.debug("Extracting cookies from: \"" + *db_path + "\"");

    std::optional<std::string> container_id;
    const bool by_container = spec.container && *spec.container != "none";
    if (by_container) {
        const std::string dir = fs::path(path_from_utf8(*db_path)).parent_path().u8string();
        const std::string containers = join(dir, "containers.json");
        std::ifstream in(path_from_utf8(containers), std::ios::binary);
        if (!is_file(containers) || !in) throw CookieLoadError("could not read containers.json in " + search_root);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        Value doc;
        if (!read_json(text, doc)) throw CookieLoadError("containers.json is not valid JSON");
        const Value *identities = doc.is_object() ? doc.find("identities") : nullptr;
        bool found = false;
        if (identities && identities->is_array()) {
            for (const Value &ctx : identities->items()) {
                if (!ctx.is_object()) continue;
                bool match = false;
                if (const Value *n = ctx.find("name"); n && n->is_string() && n->as_string() == *spec.container) match = true;
                if (const Value *l = ctx.find("l10nID"); !match && l && l->is_string()) {
                    const std::string &id = l->as_string();
                    /* re.fullmatch(r'userContext([^\.]+)\.label', l10nID).group() is the whole l10nID. */
                    if (id == *spec.container && id.size() > 17 && id.rfind("userContext", 0) == 0 &&
                        id.compare(id.size() - 6, 6, ".label") == 0 &&
                        id.substr(11, id.size() - 17).find('.') == std::string::npos)
                        match = true;
                }
                if (!match) continue;
                found = true;
                const Value *uid = ctx.find("userContextId");
                if (uid && uid->is_bool()) {
                    container_id = uid->as_bool() ? "True" : "False";
                } else if (uid && uid->is_int()) {
                    container_id = std::to_string(uid->as_int());
                }
                break;
            }
        }
        if (!found || !container_id)
            throw CookieLoadError("could not find firefox container \"" + *spec.container + "\" in containers.json");
    }

    std::vector<Cookie> cookies;
    try {
        sqlite::Database db(read_bytes(*db_path));
        const int version = db.user_version();
        if (version > kMaxSupportedSchema) {
            log.warning("Possibly unsupported firefox cookies database version: " + std::to_string(version));
        } else {
            log.debug("Firefox cookies database version: " + std::to_string(version));
        }
        const std::vector<sqlite::Column> columns = db.columns("moz_cookies");
        if (columns.empty()) throw sqlite::DatabaseError("no such table: moz_cookies");
        const std::size_t host = column_index(columns, "host"), name = column_index(columns, "name"),
                          value = column_index(columns, "value"), path = column_index(columns, "path"),
                          expiry = column_index(columns, "expiry"), secure = column_index(columns, "isSecure");
        std::optional<std::size_t> origin;
        if (by_container) {
            log.debug("Only loading cookies from firefox container \"" + *spec.container + "\", ID " + *container_id);
            origin = column_index(columns, "originAttributes");
        } else if (spec.container) {
            log.debug("Only loading cookies not belonging to any container");
            origin = column_index(columns, "originAttributes");
        }
        db.scan("moz_cookies", [&](const std::vector<sqlite::Value> &row) {
            if (origin) {
                const sqlite::Value &o = row[*origin];
                if (o.type == sqlite::Value::Null) return;
                const std::string attrs = text_of(o);
                if (by_container) {
                    if (!sqlite::like(attrs, "%userContextId=" + *container_id) &&
                        !sqlite::like(attrs, "%userContextId=" + *container_id + "&%"))
                        return;
                } else if (attrs.find("userContextId=") != std::string::npos) {
                    return;
                }
            }
            const sqlite::Value &h = row[host];
            if (h.type != sqlite::Value::Text) {
                throw CookieLoadError(std::string("'") + (h.type == sqlite::Value::Null ? "NoneType" : h.type == sqlite::Value::Integer ? "int" : h.type == sqlite::Value::Real ? "float" : "bytes") +
                                      "' object has no attribute 'startswith'");
            }
            std::optional<std::string> v;
            if (row[value].type != sqlite::Value::Null) v = text_of(row[value]);
            Cookie c = make_cookie(h.bytes, text_of(row[name]), v, text_of(row[path]), truthy(row[secure]));
            /* http.cookiejar.Cookie keeps int(float(expires)); from schema 16 (Firefox 142) yt-dlp first
               divides the milliseconds by 1000. */
            const sqlite::Value &e = row[expiry];
            if (e.type != sqlite::Value::Null) {
                double f = 0;
                if (e.type == sqlite::Value::Integer || e.type == sqlite::Value::Real) {
                    f = e.type == sqlite::Value::Integer ? static_cast<double>(e.integer) : e.real;
                    if (version < 16 && e.type == sqlite::Value::Integer) {
                        c.expires = e.integer;
                    }
                } else if (version >= 16) {
                    throw CookieLoadError(std::string("unsupported operand type(s) for /=: '") +
                                          (e.type == sqlite::Value::Text ? "str" : "bytes") + "' and 'int'");
                } else {
                    f = python_float_from_text(e.bytes, e.type == sqlite::Value::Blob);
                }
                if (!c.expires) {
                    if (version >= 16) f /= 1000;
                    if (std::isnan(f)) throw CookieLoadError("cannot convert float NaN to integer");
                    if (std::isinf(f)) throw CookieLoadError("cannot convert float infinity to integer");
                    f = std::trunc(f);
                    c.expires = f >= 9.2e18 ? LLONG_MAX : f <= -9.2e18 ? LLONG_MIN : static_cast<long long>(f);
                }
            }
            cookies.push_back(std::move(c));
        });
    } catch (const sqlite::DatabaseError &e) {
        throw CookieLoadError(e.what());
    }
    log.info("Extracted " + std::to_string(unique_count(cookies)) + " cookies from firefox");
    return cookies;
}

/* ---- Safari ---- */

class ParserError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

class DataParser {
public:
    DataParser(const std::string &data, std::size_t start, std::size_t end, const BrowserLog &log)
        : data_(data), base_(start), end_(end), log_(log) {}
    std::size_t cursor = 0;

    std::string read_bytes(long long n) {
        if (n < 0) throw ParserError("invalid read of " + std::to_string(n) + " bytes");
        if (base_ + cursor + static_cast<std::size_t>(n) > end_) throw ParserError("reached end of input");
        std::string out = data_.substr(base_ + cursor, static_cast<std::size_t>(n));
        cursor += static_cast<std::size_t>(n);
        return out;
    }
    void expect_bytes(const std::string &want, const std::string &message) {
        const std::string got = read_bytes(static_cast<long long>(want.size()));
        if (got != want)
            throw ParserError("unexpected value: " + python_bytes_repr(got) + " != " + python_bytes_repr(want) + " (" +
                              message + ")");
    }
    std::uint32_t read_uint(bool big_endian = false) {
        const std::string b = read_bytes(4);
        std::uint32_t v = 0;
        for (int i = 0; i < 4; ++i) {
            const unsigned char c = static_cast<unsigned char>(b[big_endian ? i : 3 - i]);
            v = (v << 8) | c;
        }
        return v;
    }
    double read_double() {
        const std::string b = read_bytes(8);
        std::uint64_t v = 0;
        for (int i = 7; i >= 0; --i) v = (v << 8) | static_cast<unsigned char>(b[static_cast<std::size_t>(i)]);
        double d;
        std::memcpy(&d, &v, 8);
        return d;
    }
    /* The bytes up to a NUL; decoding them is the caller's. */
    std::string read_cstring() {
        std::string out;
        for (;;) {
            const std::string c = read_bytes(1);
            if (c[0] == '\0') return out;
            out += c;
        }
    }
    void skip(long long n, const std::string &description = "unknown") {
        if (n > 0) {
            const std::string b = read_bytes(n);
            log_.debug("skipping " + std::to_string(n) + " bytes (" + description + "): " + python_bytes_repr(b));
        } else if (n < 0) {
            throw ParserError("invalid skip of " + std::to_string(n) + " bytes");
        }
    }
    void skip_to(std::size_t offset, const std::string &description = "unknown") {
        skip(static_cast<long long>(offset) - static_cast<long long>(cursor), description);
    }
    void skip_to_end(const std::string &description = "unknown") { skip_to(end_ - base_, description); }

private:
    const std::string &data_;
    std::size_t base_, end_;
    const BrowserLog &log_;
};

bool valid_utf8(const std::string &s) {
    std::size_t i = 0;
    while (i < s.size()) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        std::size_t n;
        std::uint32_t cp;
        if (c < 0x80) {
            ++i;
            continue;
        } else if (c >= 0xc2 && c <= 0xdf) {
            n = 1;
            cp = c & 0x1f;
        } else if (c >= 0xe0 && c <= 0xef) {
            n = 2;
            cp = c & 0x0f;
        } else if (c >= 0xf0 && c <= 0xf4) {
            n = 3;
            cp = c & 0x07;
        } else {
            return false;
        }
        for (std::size_t k = 1; k <= n; ++k) {
            if (i + k >= s.size()) return false;
            const unsigned char d = static_cast<unsigned char>(s[i + k]);
            if ((d & 0xc0) != 0x80) return false;
            cp = (cp << 6) | (d & 0x3f);
        }
        if ((n == 2 && cp < 0x800) || (n == 3 && (cp < 0x10000 || cp > 0x10ffff)) || (cp >= 0xd800 && cp < 0xe000))
            return false;
        i += n + 1;
    }
    return true;
}

/* _mac_absolute_time_to_posix: seconds after 2001-01-01 as a whole number of Unix seconds. */
long long mac_absolute_time_to_posix(double timestamp) {
    /* timedelta(seconds=x) keeps microseconds, rounding half to even, as CPython's accum does. */
    const double prod = timestamp * 1e6;
    if (!std::isfinite(prod) || std::fabs(prod) > 8.64e19) throw ParserError("date value out of range");
    double ip;
    const double frac = std::modf(prod, &ip);
    double r = 0;
    if (std::fabs(frac) > 0.5) {
        r = frac > 0 ? 1 : -1;
    } else if (std::fabs(frac) == 0.5) {
        const double half = std::fmod(ip, 2.0);
        if (half != 0) r = frac > 0 ? 1 : -1;
    }
    const long double micros = static_cast<long double>(ip) + r + 978307200.0L * 1e6L;
    /* datetime's years 1 to 9999. */
    if (micros < -62135596800.0L * 1e6L || micros > 253402300799.999999L * 1e6L) throw ParserError("date value out of range");
    /* timestamp() divides the microseconds by 10**6 as floats; int() drops the fraction. */
    const double seconds = static_cast<double>(static_cast<long long>(micros)) / 1e6;
    return static_cast<long long>(seconds);
}

std::size_t parse_safari_record(const std::string &data, std::size_t start, std::size_t end,
                                std::vector<Cookie> &out, const BrowserLog &log, bool &warned) {
    DataParser p(data, start, end, log);
    const std::uint32_t record_size = p.read_uint();
    p.skip(4, "unknown record field 1");
    const std::uint32_t flags = p.read_uint();
    const bool is_secure = flags & 0x0001;
    p.skip(4, "unknown record field 2");
    const std::uint32_t domain_offset = p.read_uint(), name_offset = p.read_uint(), path_offset = p.read_uint(),
                        value_offset = p.read_uint();
    p.skip(8, "unknown record field 3");
    const long long expiration = mac_absolute_time_to_posix(p.read_double());
    mac_absolute_time_to_posix(p.read_double());

    p.skip_to(domain_offset);
    const std::string domain = p.read_cstring();
    bool bad = !valid_utf8(domain);
    std::string name, path, value;
    if (!bad) {
        p.skip_to(name_offset);
        name = p.read_cstring();
        bad = !valid_utf8(name);
    }
    if (!bad) {
        p.skip_to(path_offset);
        path = p.read_cstring();
        bad = !valid_utf8(path);
    }
    if (!bad) {
        p.skip_to(value_offset);
        value = p.read_cstring();
        bad = !valid_utf8(value);
    }
    if (bad) {
        if (!warned) log.warning("failed to parse Safari cookie because UTF-8 decoding failed");
        warned = true;
        return record_size;
    }
    p.skip_to(record_size, "space at the end of the record");
    Cookie c = make_cookie(domain, name, value, path, is_secure);
    c.expires = expiration;
    out.push_back(std::move(c));
    return record_size;
}

}  // namespace

std::string python_bytes_repr(const std::string &bytes) {
    const bool dq = bytes.find('\'') != std::string::npos && bytes.find('"') == std::string::npos;
    const char q = dq ? '"' : '\'';
    std::string out = "b";
    out += q;
    static const char hex[] = "0123456789abcdef";
    for (unsigned char c : bytes) {
        if (c == static_cast<unsigned char>(q) || c == '\\') {
            out += '\\';
            out += static_cast<char>(c);
        } else if (c == '\t') {
            out += "\\t";
        } else if (c == '\n') {
            out += "\\n";
        } else if (c == '\r') {
            out += "\\r";
        } else if (c < 0x20 || c >= 0x7f) {
            out += "\\x";
            out += hex[c >> 4];
            out += hex[c & 15];
        } else {
            out += static_cast<char>(c);
        }
    }
    out += q;
    return out;
}

bool is_supported_browser(const std::string &name) {
    if (name == "firefox" || name == "safari") return true;
    for (const char *c : kChromium) {
        if (name == c) return true;
    }
    return false;
}

bool is_supported_keyring(const std::string &name) {
    for (const char *k : kKeyrings) {
        if (name == k) return true;
    }
    return false;
}

std::vector<Cookie> parse_safari_cookies(const std::string &data, const BrowserLog &log) {
    std::vector<Cookie> out;
    bool warned = false;
    try {
        DataParser header(data, 0, data.size(), log);
        header.expect_bytes("cook", "database signature");
        const std::uint32_t pages = header.read_uint(true);
        std::vector<std::uint32_t> sizes;
        for (std::uint32_t i = 0; i < pages; ++i) sizes.push_back(header.read_uint(true));
        DataParser body(data, header.cursor, data.size(), log);
        for (std::uint32_t size : sizes) {
            const std::size_t page_start = header.cursor + body.cursor;
            body.read_bytes(size);
            DataParser p(data, page_start, page_start + size, log);
            p.expect_bytes(std::string("\x00\x00\x01\x00", 4), "page signature");
            const std::uint32_t count = p.read_uint();
            std::vector<std::uint32_t> offsets;
            for (std::uint32_t i = 0; i < count; ++i) offsets.push_back(p.read_uint());
            if (count == 0) {
                log.debug("a cookies page of size " + std::to_string(size) + " has no cookies");
                continue;
            }
            p.skip_to(offsets[0], "unknown page header field");
            for (std::uint32_t offset : offsets) {
                p.skip_to(offset, "space between records");
                if (offset > size) throw ParserError("reached end of input");
                const std::size_t len = parse_safari_record(data, page_start + offset, page_start + size, out, log, warned);
                p.read_bytes(static_cast<long long>(len));
            }
            p.skip_to_end("space in between pages");
        }
        body.skip_to_end("footer");
    } catch (const ParserError &e) {
        throw CookieLoadError(e.what());
    }
    return out;
}

std::vector<Cookie> extract_browser_cookies(const BrowserSpec &spec, const BrowserLog &log) {
    if (spec.browser == "firefox") return extract_firefox(spec, log);
    if (spec.browser == "safari") {
        if (std::string(platform_name()) != "darwin")
            throw CookieLoadError(std::string("unsupported platform: ") + platform_name());
        std::string path;
        if (spec.profile && !spec.profile->empty()) {
            path = expanduser(*spec.profile);
            if (!is_file(path)) throw CookieLoadError("custom safari cookies database not found");
        } else {
            path = expanduser("~/Library/Cookies/Cookies.binarycookies");
            if (!is_file(path)) {
                log.debug("Trying secondary cookie location");
                path = expanduser("~/Library/Containers/com.apple.Safari/Data/Library/Cookies/Cookies.binarycookies");
                if (!is_file(path)) throw CookieLoadError("could not find safari cookies database");
            }
        }
        std::vector<Cookie> cookies = parse_safari_cookies(read_bytes(path), log);
        log.info("Extracted " + std::to_string(unique_count(cookies)) + " cookies from safari");
        return cookies;
    }
    if (is_supported_browser(spec.browser)) {
        log.info("Extracting cookies from " + spec.browser);
        throw CookieLoadError("MMRL cannot read cookies from " + spec.browser + " yet");
    }
    throw CookieLoadError("unknown browser: " + spec.browser);
}

}  // namespace mmrl
