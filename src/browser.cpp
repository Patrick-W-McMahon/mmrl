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
#include <memory>
#include <set>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincrypt.h>
#else
#include <pwd.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "aes.hpp"
#include "crypto.hpp"
#include "fileutil.hpp"
#include "internal.hpp"
#include "process.hpp"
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
                } else if (version >= 16) {
                    throw CookieLoadError(std::string("unsupported operand type(s) for /=: '") +
                                          (e.type == sqlite::Value::Text ? "str" : "bytes") + "' and 'int'");
                } else {
                    f = python_float_from_text(e.bytes, e.type == sqlite::Value::Blob);
                }
                {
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

/* ---- Chromium (Chrome, Chromium, Brave, Edge, Opera, Vivaldi, Whale) ---- */

/* os.path.expandvars as Windows reads it: %NAME%, left as it is when NAME is not set. */
std::string expand_percent_vars(const std::string &text) {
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

struct ChromiumSettings {
    std::string browser_dir;
    std::string keyring_name;
    bool supports_profiles = true;
};

/* _get_chromium_based_browser_settings. */
ChromiumSettings chromium_settings(const std::string &browser, const std::string &platform) {
    ChromiumSettings s;
    if (platform == "win32" || platform == "cygwin") {
        const std::string local = expand_percent_vars("%LOCALAPPDATA%"), roaming = expand_percent_vars("%APPDATA%");
        if (browser == "brave") s.browser_dir = join(local, "BraveSoftware\\Brave-Browser\\User Data");
        else if (browser == "chrome") s.browser_dir = join(local, "Google\\Chrome\\User Data");
        else if (browser == "chromium") s.browser_dir = join(local, "Chromium\\User Data");
        else if (browser == "edge") s.browser_dir = join(local, "Microsoft\\Edge\\User Data");
        else if (browser == "opera") s.browser_dir = join(roaming, "Opera Software\\Opera Stable");
        else if (browser == "vivaldi") s.browser_dir = join(local, "Vivaldi\\User Data");
        else s.browser_dir = join(local, "Naver\\Naver Whale\\User Data");
    } else if (platform == "darwin") {
        const std::string appdata = expanduser("~/Library/Application Support");
        if (browser == "brave") s.browser_dir = join(appdata, "BraveSoftware/Brave-Browser");
        else if (browser == "chrome") s.browser_dir = join(appdata, "Google/Chrome");
        else if (browser == "chromium") s.browser_dir = join(appdata, "Chromium");
        else if (browser == "edge") s.browser_dir = join(appdata, "Microsoft Edge");
        else if (browser == "opera") s.browser_dir = join(appdata, "com.operasoftware.Opera");
        else if (browser == "vivaldi") s.browser_dir = join(appdata, "Vivaldi");
        else s.browser_dir = join(appdata, "Naver/Whale");
    } else {
        const std::string config = env("XDG_CONFIG_HOME").value_or(expanduser("~/.config"));
        if (browser == "brave") s.browser_dir = join(config, "BraveSoftware/Brave-Browser");
        else if (browser == "chrome") s.browser_dir = join(config, "google-chrome");
        else if (browser == "chromium") s.browser_dir = join(config, "chromium");
        else if (browser == "edge") s.browser_dir = join(config, "microsoft-edge");
        else if (browser == "opera") s.browser_dir = join(config, "opera");
        else if (browser == "vivaldi") s.browser_dir = join(config, "vivaldi");
        else s.browser_dir = join(config, "naver-whale");
    }
    const bool mac = platform == "darwin";
    if (browser == "brave") s.keyring_name = "Brave";
    else if (browser == "chrome") s.keyring_name = "Chrome";
    else if (browser == "chromium") s.keyring_name = "Chromium";
    else if (browser == "edge") s.keyring_name = mac ? "Microsoft Edge" : "Chromium";
    else if (browser == "opera") s.keyring_name = mac ? "Opera" : "Chromium";
    else if (browser == "vivaldi") s.keyring_name = mac ? "Vivaldi" : "Chrome";
    else s.keyring_name = "Whale";
    s.supports_profiles = browser != "opera";
    return s;
}

/* os.path.dirname. */
std::string dirname(const std::string &path) {
#ifdef _WIN32
    const char *seps = "\\/";
#else
    const char *seps = "/";
#endif
    const std::size_t cut = path.find_last_of(seps);
    std::string head = cut == std::string::npos ? std::string() : path.substr(0, cut + 1);
    if (!head.empty() && head.find_first_not_of(seps) != std::string::npos) {
        while (!head.empty() && std::strchr(seps, head.back())) head.pop_back();
    }
    return head;
}

/* _find_files: os.walk(root) from the top down, every file named filename. The folder's entries
   are taken in name order (os.scandir gives the file system's order). Links to folders are not followed. */
void find_files(const std::string &dir, const std::string &filename, std::vector<std::string> &out) {
    std::vector<std::pair<std::string, bool>> entries; /* name, is a folder */
    std::error_code ec;
    for (fs::directory_iterator it(path_from_utf8(dir), ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code dec;
        entries.emplace_back(it->path().filename().u8string(), fs::is_directory(it->path(), dec));
    }
    if (ec) return;
    std::sort(entries.begin(), entries.end());
    for (const auto &e : entries) {
        if (!e.second && e.first == filename) out.push_back(join(dir, e.first));
    }
    for (const auto &e : entries) {
        if (!e.second) continue;
        const std::string sub = join(dir, e.first);
        std::error_code lec;
        if (fs::is_symlink(path_from_utf8(sub), lec)) continue;
        find_files(sub, filename, out);
    }
}

std::vector<std::string> find_files(const std::string &root, const std::string &filename) {
    std::vector<std::string> out;
    find_files(root, filename, out);
    return out;
}

/* shutil.which for a bare program name. */
bool on_path(const std::string &program) {
    const std::string path = env("PATH").value_or("/bin:/usr/bin");
#ifdef _WIN32
    const char sep = ';';
#else
    const char sep = ':';
#endif
    std::size_t start = 0;
    while (start <= path.size()) {
        std::size_t end = path.find(sep, start);
        if (end == std::string::npos) end = path.size();
        const std::string dir = path.substr(start, end - start);
        start = end + 1;
        if (dir.empty()) continue;
#ifdef _WIN32
        for (const char *ext : {"", ".exe", ".bat", ".cmd", ".com"}) {
            if (is_file(join(dir, program + ext))) return true;
        }
#else
        const std::string p = join(dir, program);
        struct stat st;
        if (::stat(p.c_str(), &st) == 0 && !S_ISDIR(st.st_mode) && ::access(p.c_str(), X_OK) == 0) return true;
#endif
    }
    return false;
}

std::string rstrip_newlines(std::string s) {
    while (!s.empty() && s.back() == '\n') s.pop_back();
    return s;
}

std::string strip_space(const std::string &s) {
    std::size_t b = 0, e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

std::string not_found(const std::string &program) {
    return "[Errno 2] No such file or directory: '" + program + "'";
}

/* The message of the UnicodeDecodeError bytes.decode() raises for invalid UTF-8. */
std::string utf8_decode_error(const std::string &s) {
    auto at = [&](std::size_t i) { return static_cast<unsigned char>(s[i]); };
    auto one = [&](std::size_t pos, const char *reason) {
        char buf[96];
        std::snprintf(buf, sizeof buf, "'utf-8' codec can't decode byte 0x%02x in position %zu: %s", at(pos), pos, reason);
        return std::string(buf);
    };
    auto span = [&](std::size_t from, std::size_t to, const char *reason) {
        if (to == from + 1) return one(from, reason);
        return "'utf-8' codec can't decode bytes in position " + std::to_string(from) + "-" + std::to_string(to - 1) + ": " + reason;
    };
    std::size_t i = 0;
    while (i < s.size()) {
        const unsigned char c = at(i);
        if (c < 0x80) {
            ++i;
            continue;
        }
        std::size_t n;
        unsigned char lo = 0x80, hi = 0xbf;
        if (c >= 0xc2 && c <= 0xdf) n = 1;
        else if (c >= 0xe0 && c <= 0xef) {
            n = 2;
            if (c == 0xe0) lo = 0xa0;
            if (c == 0xed) hi = 0x9f;
        } else if (c >= 0xf0 && c <= 0xf4) {
            n = 3;
            if (c == 0xf0) lo = 0x90;
            if (c == 0xf4) hi = 0x8f;
        } else {
            return one(i, "invalid start byte");
        }
        for (std::size_t k = 1; k <= n; ++k) {
            if (i + k >= s.size()) return span(i, s.size(), "unexpected end of data");
            const unsigned char d = at(i + k);
            const unsigned char l = k == 1 ? lo : 0x80, h = k == 1 ? hi : 0xbf;
            if (d < l || d > h) return span(i, i + k, "invalid continuation byte");
        }
        i += n + 1;
    }
    return "'utf-8' codec can't decode";
}

const char *python_type(const sqlite::Value &v) {
    switch (v.type) {
    case sqlite::Value::Null: return "NoneType";
    case sqlite::Value::Integer: return "int";
    case sqlite::Value::Real: return "float";
    default: return "bytes";
    }
}

/* A text column read with text_factory=bytes, then .decode(). */
std::string decode_column(const sqlite::Value &v) {
    if (v.type != sqlite::Value::Text && v.type != sqlite::Value::Blob)
        throw CookieLoadError(std::string("'") + python_type(v) + "' object has no attribute 'decode'");
    if (!valid_utf8(v.bytes)) throw CookieLoadError(utf8_decode_error(v.bytes));
    return v.bytes;
}

/* int(value) for the meta table's version. */
long long python_int(const sqlite::Value &v) {
    switch (v.type) {
    case sqlite::Value::Null:
        throw CookieLoadError("int() argument must be a string, a bytes-like object or a real number, not 'NoneType'");
    case sqlite::Value::Integer: return v.integer;
    case sqlite::Value::Real:
        if (std::isnan(v.real)) throw CookieLoadError("cannot convert float NaN to integer");
        if (std::isinf(v.real)) throw CookieLoadError("cannot convert float infinity to integer");
        return v.real >= 9.2e18 ? LLONG_MAX : v.real <= -9.2e18 ? LLONG_MIN : static_cast<long long>(std::trunc(v.real));
    default: break;
    }
    const std::string t = strip_space(v.bytes);
    std::size_t i = 0;
    bool negative = false;
    if (i < t.size() && (t[i] == '+' || t[i] == '-')) negative = t[i++] == '-';
    bool ok = i < t.size() && std::isdigit(static_cast<unsigned char>(t[i]));
    long long n = 0;
    for (; ok && i < t.size(); ++i) {
        if (t[i] == '_' && i + 1 < t.size() && std::isdigit(static_cast<unsigned char>(t[i + 1])) &&
            std::isdigit(static_cast<unsigned char>(t[i - 1]))) continue;
        if (!std::isdigit(static_cast<unsigned char>(t[i]))) ok = false;
        else if (n < LLONG_MAX / 10) n = n * 10 + (t[i] - '0');
    }
    if (!ok)
        throw CookieLoadError("invalid literal for int() with base 10: " +
                              (v.type == sqlite::Value::Text ? python_str_repr(v.bytes) : python_bytes_repr(v.bytes)));
    return negative ? -n : n;
}

/* yt-dlp's logger.warning(message, only_once=True). */
struct OnceLog {
    const BrowserLog &log;
    std::set<std::string> said;
    void warning_once(const std::string &m) {
        if (said.insert(m).second) log.warning(m);
    }
};

/* _decrypt_aes_cbc_multi. Like yt-dlp's own AES code, a short last block is padded with zeros. */
std::optional<std::string> decrypt_aes_cbc_multi(const std::string &ciphertext, const std::vector<std::string> &keys,
                                                 bool hash_prefix, OnceLog &log) {
    for (const std::string &key : keys) {
        std::string padded = ciphertext;
        padded.resize((padded.size() + 15) / 16 * 16, '\0');
        std::string plain = aes_cbc_decrypt(padded, key, std::string(16, ' ')).substr(0, ciphertext.size());
        if (plain.empty()) throw CookieLoadError("index out of range");
        plain = unpad_pkcs7(plain);
        if (hash_prefix) plain = plain.size() > 32 ? plain.substr(32) : std::string();
        if (valid_utf8(plain)) return plain;
    }
    log.warning_once("failed to decrypt cookie (AES-CBC) because UTF-8 decoding failed. Possibly the key is wrong?");
    return std::nullopt;
}

class ChromeDecryptor {
public:
    virtual ~ChromeDecryptor() = default;
    virtual std::optional<std::string> decrypt(const std::string &encrypted) = 0;
    std::vector<std::pair<std::string, long long>> counts;

protected:
    void bump(const std::string &name) {
        for (auto &c : counts) {
            if (c.first == name) ++c.second;
        }
    }
};

/* ---- Linux keyrings ---- */

/* _get_linux_desktop_environment. */
std::string linux_desktop_environment(const BrowserLog &log) {
    const std::optional<std::string> xdg = env("XDG_CURRENT_DESKTOP");
    const std::string session = env("DESKTOP_SESSION").value_or("");
    const bool has_kde_version = env("KDE_SESSION_VERSION").has_value();
    if (xdg) {
        std::size_t start = 0;
        while (true) {
            const std::size_t end = xdg->find(':', start);
            const std::string part = strip_space(xdg->substr(start, end == std::string::npos ? std::string::npos : end - start));
            if (part == "Unity") return session.find("gnome-fallback") != std::string::npos ? "GNOME" : "UNITY";
            if (part == "Deepin") return "DEEPIN";
            if (part == "GNOME") return "GNOME";
            if (part == "X-Cinnamon") return "CINNAMON";
            if (part == "KDE") {
                const std::optional<std::string> v = env("KDE_SESSION_VERSION");
                if (v && *v == "5") return "KDE5";
                if (v && *v == "6") return "KDE6";
                if (v && *v == "4") return "KDE4";
                log.info("unknown KDE version: \"" + (v ? *v : std::string("None")) + "\". Assuming KDE4");
                return "KDE4";
            }
            if (part == "Pantheon") return "PANTHEON";
            if (part == "XFCE") return "XFCE";
            if (part == "UKUI") return "UKUI";
            if (part == "LXQt") return "LXQT";
            if (end == std::string::npos) break;
            start = end + 1;
        }
        log.debug("XDG_CURRENT_DESKTOP is set to an unknown value: \"" + *xdg + "\"");
    }
    if (session == "deepin") return "DEEPIN";
    if (session == "mate" || session == "gnome") return "GNOME";
    if (session == "kde4" || session == "kde-plasma") return "KDE4";
    if (session == "kde") return has_kde_version ? "KDE4" : "KDE3";
    if (session.find("xfce") != std::string::npos || session == "xubuntu") return "XFCE";
    if (session == "ukui") return "UKUI";
    log.debug("DESKTOP_SESSION is set to an unknown value: \"" + session + "\"");
    if (env("GNOME_DESKTOP_SESSION_ID")) return "GNOME";
    if (env("KDE_FULL_SESSION")) return has_kde_version ? "KDE4" : "KDE3";
    return "OTHER";
}

/* _choose_linux_keyring. */
std::string choose_linux_keyring(const BrowserLog &log) {
    const std::string de = linux_desktop_environment(log);
    log.debug("detected desktop environment: " + de);
    if (de == "KDE4") return "KWALLET";
    if (de == "KDE5") return "KWALLET5";
    if (de == "KDE6") return "KWALLET6";
    if (de == "KDE3" || de == "LXQT" || de == "OTHER") return "BASICTEXT";
    return "GNOMEKEYRING";
}

/* _get_kwallet_network_wallet. */
std::string kwallet_network_wallet(const std::string &keyring, const BrowserLog &log) {
    const std::string suffix = keyring == "KWALLET5" ? "5" : keyring == "KWALLET6" ? "6" : "";
    const ProcessResult r = run_process({"dbus-send", "--session", "--print-reply=literal", "--dest=org.kde.kwalletd" + suffix,
                                         "/modules/kwalletd" + suffix, "org.kde.KWallet.networkWallet"});
    if (!r.started) {
        log.warning("exception while obtaining NetworkWallet: " + not_found("dbus-send"));
        return "kdewallet";
    }
    if (r.exit_code != 0) {
        log.warning("failed to read NetworkWallet");
        return "kdewallet";
    }
    const std::string wallet = strip_space(r.out);
    log.debug("NetworkWallet = \"" + wallet + "\"");
    return wallet;
}

/* _get_kwallet_password. */
std::string kwallet_password(const std::string &name, const std::string &keyring, const BrowserLog &log) {
    log.debug("using kwallet-query to obtain password from " + keyring);
    if (!on_path("kwallet-query")) {
        log.error("kwallet-query command not found. KWallet and kwallet-query must be installed to read from KWallet. "
                  "kwallet-query should beincluded in the kwallet package for your distribution");
        return "";
    }
    const std::string wallet = kwallet_network_wallet(keyring, log);
    const ProcessResult r =
        run_process({"kwallet-query", "--read-password", name + " Safe Storage", "--folder", name + " Keys", wallet});
    if (!r.started) {
        log.warning("exception running kwallet-query: FileNotFoundError: " + not_found("kwallet-query"));
        return "";
    }
    if (r.exit_code != 0) {
        log.error("kwallet-query failed with return code " + std::to_string(r.exit_code) +
                  ". Please consult the kwallet-query man page for details");
        return "";
    }
    std::string lower = r.out.substr(0, 14);
    for (char &c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (lower == "failed to read") {
        log.debug("failed to read password from kwallet. Using empty string instead");
        return "";
    }
    log.debug("password found");
    return rstrip_newlines(r.out);
}

/* One item secret-tool search prints: "[path]" and then "key = value" lines. */
struct SecretItem {
    std::string label, secret, application;
    bool has_secret = false;
};

std::vector<SecretItem> parse_secret_tool(const std::string &text) {
    std::vector<SecretItem> items;
    std::size_t start = 0;
    while (start < text.size()) {
        std::size_t end = text.find('\n', start);
        if (end == std::string::npos) end = text.size();
        const std::string line = text.substr(start, end - start);
        start = end + 1;
        if (!line.empty() && line[0] == '[') {
            items.emplace_back();
            continue;
        }
        const std::size_t eq = line.find(" = ");
        if (eq == std::string::npos) continue;
        if (items.empty()) items.emplace_back();
        const std::string key = line.substr(0, eq), value = line.substr(eq + 3);
        if (key == "label") items.back().label = value;
        else if (key == "secret") {
            /* Where the details go to stderr, stdout has only the secret lines, one for each item. */
            if (items.back().has_secret) items.emplace_back();
            items.back().secret = value;
            items.back().has_secret = true;
        } else if (key == "attribute.application") {
            items.back().application = value;
        }
    }
    return items;
}

/* The GNOME keyring through libsecret's secret-tool, where yt-dlp uses the secretstorage module: the
   secret of the item labelled "NAME Safe Storage" that Chromium keeps under its libsecret schema. */
std::string gnome_keyring_password(const std::string &name, const BrowserLog &log) {
    if (!on_path("secret-tool")) {
        log.error("secret-tool command not found. secret-tool (in the libsecret tools package of your distribution) "
                  "must be installed to read from the GNOME keyring");
        return "";
    }
    const std::string label = name + " Safe Storage";
    for (const char *schema : {"chrome_libsecret_os_crypt_password_v2", "chrome_libsecret_os_crypt_password"}) {
        const ProcessResult r = run_process({"secret-tool", "search", "--all", "--unlock", "xdg:schema", schema});
        if (!r.started) break;
        /* Some versions print the item details on stderr and only the secret on stdout. */
        std::vector<SecretItem> out = parse_secret_tool(r.out), err = parse_secret_tool(r.err);
        for (std::size_t i = 0; i < std::max(out.size(), err.size()); ++i) {
            SecretItem item = i < out.size() ? out[i] : SecretItem{};
            if (i < err.size()) {
                if (item.label.empty()) item.label = err[i].label;
                if (item.application.empty()) item.application = err[i].application;
                if (!item.has_secret && err[i].has_secret) {
                    item.secret = err[i].secret;
                    item.has_secret = true;
                }
            }
            if (item.label != label) continue;
            if (item.has_secret) return item.secret;
            if (item.application.empty()) continue;
            const ProcessResult l =
                run_process({"secret-tool", "lookup", "xdg:schema", schema, "application", item.application});
            if (l.started && l.exit_code == 0) return rstrip_newlines(l.out);
        }
    }
    log.error("failed to read from keyring");
    return "";
}

/* _get_linux_keyring_password: nothing for BASICTEXT. */
std::optional<std::string> linux_keyring_password(const std::string &name, const std::optional<std::string> &keyring,
                                                  const BrowserLog &log) {
    const std::string chosen = keyring ? *keyring : choose_linux_keyring(log);
    log.debug("Chosen keyring: " + chosen);
    if (chosen == "KWALLET" || chosen == "KWALLET5" || chosen == "KWALLET6") return kwallet_password(name, chosen, log);
    if (chosen == "GNOMEKEYRING") return gnome_keyring_password(name, log);
    return std::nullopt;
}

class LinuxDecryptor : public ChromeDecryptor {
public:
    LinuxDecryptor(std::string keyring_name, std::optional<std::string> keyring, long long meta, OnceLog &log)
        : name_(std::move(keyring_name)), keyring_(std::move(keyring)), hash_prefix_(meta >= 24), log_(log) {
        v10_key_ = derive("peanuts");
        empty_key_ = derive("");
        counts = {{"v10", 0}, {"v11", 0}, {"other", 0}};
    }
    std::optional<std::string> decrypt(const std::string &encrypted) override {
        const std::string version = encrypted.substr(0, 3), ciphertext = encrypted.size() > 3 ? encrypted.substr(3) : "";
        if (version == "v10") {
            bump("v10");
            return decrypt_aes_cbc_multi(ciphertext, {v10_key_, empty_key_}, hash_prefix_, log_);
        }
        if (version == "v11") {
            bump("v11");
            if (!v11_loaded_) {
                v11_loaded_ = true;
                const std::optional<std::string> password = linux_keyring_password(name_, keyring_, log_.log);
                if (password) v11_key_ = derive(*password);
            }
            if (!v11_key_) {
                log_.warning_once("cannot decrypt v11 cookies: no key found");
                return std::nullopt;
            }
            return decrypt_aes_cbc_multi(ciphertext, {*v11_key_, empty_key_}, hash_prefix_, log_);
        }
        log_.warning_once("unknown cookie version: \"" + python_bytes_repr(version) + "\"");
        bump("other");
        return std::nullopt;
    }

private:
    static std::string derive(const std::string &password) { return pbkdf2_hmac_sha1(password, "saltysalt", 1, 16); }
    std::string name_;
    std::optional<std::string> keyring_;
    bool hash_prefix_;
    OnceLog &log_;
    std::string v10_key_, empty_key_;
    bool v11_loaded_ = false;
    std::optional<std::string> v11_key_;
};

/* ---- macOS ---- */

class MacDecryptor : public ChromeDecryptor {
public:
    MacDecryptor(const std::string &keyring_name, long long meta, OnceLog &log) : hash_prefix_(meta >= 24), log_(log) {
        counts = {{"v10", 0}, {"other", 0}};
        log.log.debug("using find-generic-password to obtain password from OSX keychain");
        const ProcessResult r = run_process(
            {"security", "find-generic-password", "-w", "-a", keyring_name, "-s", keyring_name + " Safe Storage"});
        if (!r.started) {
            log.log.warning("exception running find-generic-password: FileNotFoundError: " + not_found("security"));
        } else if (r.exit_code != 0) {
            log.log.warning("find-generic-password failed");
        } else {
            v10_key_ = pbkdf2_hmac_sha1(rstrip_newlines(r.out), "saltysalt", 1003, 16);
        }
    }
    std::optional<std::string> decrypt(const std::string &encrypted) override {
        if (encrypted.compare(0, 3, "v10") == 0) {
            bump("v10");
            if (!v10_key_) {
                log_.warning_once("cannot decrypt v10 cookies: no key found");
                return std::nullopt;
            }
            return decrypt_aes_cbc_multi(encrypted.substr(3), {*v10_key_}, hash_prefix_, log_);
        }
        bump("other");
        /* Old data, kept as plain text. yt-dlp keeps these bytes as they are, so its jar holds a bytes
           value; MMRL keeps them as the value's text. */
        return encrypted;
    }

private:
    bool hash_prefix_;
    OnceLog &log_;
    std::optional<std::string> v10_key_;
};

/* ---- Windows ---- */

/* A name for a JSON value's Python type. */
const char *json_type(const Value &v) {
    if (v.is_null()) return "NoneType";
    if (v.is_bool()) return "bool";
    if (v.is_int()) return "int";
    if (v.is_double()) return "float";
    if (v.is_string()) return "str";
    if (v.is_array()) return "list";
    return "dict";
}

/* v[key] in Python: the member, nothing for a KeyError, or a CookieLoadError for a TypeError. */
const Value *subscript(const Value &v, const std::string &key) {
    if (v.is_object()) return v.find(key);
    if (v.is_array()) throw CookieLoadError("list indices must be integers or slices, not str");
    if (v.is_string()) throw CookieLoadError("string indices must be integers, not 'str'");
    throw CookieLoadError(std::string("'") + json_type(v) + "' object is not subscriptable");
}

const std::string kDpapiError =
    "Failed to decrypt with DPAPI. See  https://github.com/yt-dlp/yt-dlp/issues/10927  for more info";

class WindowsDecryptor : public ChromeDecryptor {
public:
    using Dpapi = std::function<std::optional<std::string>(const std::string &)>;
    WindowsDecryptor(const std::string &browser_root, long long meta, OnceLog &log, Dpapi dpapi)
        : hash_prefix_(meta >= 24), log_(log), dpapi_(std::move(dpapi)) {
        counts = {{"v10", 0}, {"other", 0}};
        v10_key_ = windows_v10_key(browser_root);
    }
    std::optional<std::string> decrypt(const std::string &encrypted) override {
        if (encrypted.compare(0, 3, "v10") != 0) {
            bump("other");
            const std::string plain = unprotect(encrypted);
            if (!valid_utf8(plain)) throw CookieLoadError(utf8_decode_error(plain));
            return plain;
        }
        bump("v10");
        if (!v10_key_) {
            log_.warning_once("cannot decrypt v10 cookies: no key found");
            return std::nullopt;
        }
        /* The 12-byte nonce, the data and the 16-byte tag, cut as Python's slices cut them. */
        const std::string raw = encrypted.substr(3);
        const std::size_t n = raw.size();
        const std::string nonce = raw.substr(0, std::min<std::size_t>(12, n));
        const std::size_t ct_end = n > 16 ? n - 16 : 0;
        const std::string ciphertext = ct_end > 12 ? raw.substr(12, ct_end - 12) : std::string();
        const std::string tag = raw.substr(n > 16 ? n - 16 : 0);
        std::optional<std::string> plain;
        try {
            plain = aes_gcm_decrypt_and_verify(ciphertext, *v10_key_, tag, nonce);
        } catch (const std::invalid_argument &) {
            plain.reset();
        }
        if (!plain) {
            log_.warning_once("failed to decrypt cookie (AES-GCM) because the MAC check failed. Possibly the key is wrong?");
            return std::nullopt;
        }
        std::string text = *plain;
        if (hash_prefix_) text = text.size() > 32 ? text.substr(32) : std::string();
        if (!valid_utf8(text)) {
            log_.warning_once("failed to decrypt cookie (AES-GCM) because UTF-8 decoding failed. Possibly the key is wrong?");
            return std::nullopt;
        }
        return text;
    }

private:
    std::string unprotect(const std::string &data) {
        std::optional<std::string> out = dpapi_(data);
        if (!out) {
            log_.log.error(kDpapiError);
            throw CookieLoadError(kDpapiError);
        }
        return *out;
    }

    /* _get_windows_v10_key. */
    std::optional<std::string> windows_v10_key(const std::string &browser_root) {
        const std::optional<std::string> path = newest(find_files(browser_root, "Local State"));
        if (!path) {
            log_.log.error("could not find local state file");
            return std::nullopt;
        }
        log_.log.debug("Found local state file at \"" + *path + "\"");
        const std::string text = read_bytes(*path);
        if (!valid_utf8(text)) throw CookieLoadError(utf8_decode_error(text));
        Value doc;
        if (!read_json(text, doc)) throw CookieLoadError("Local State is not valid JSON");
        const Value *os_crypt = subscript(doc, "os_crypt");
        const Value *key = os_crypt ? subscript(*os_crypt, "encrypted_key") : nullptr;
        if (!key) {
            log_.log.error("no encrypted key in Local State");
            return std::nullopt;
        }
        if (!key->is_string())
            throw CookieLoadError(std::string("argument should be a bytes-like object or ASCII string, not '") + json_type(*key) + "'");
        std::string encrypted_key;
        try {
            encrypted_key = python_b64decode(key->as_string());
        } catch (const std::exception &e) {
            throw CookieLoadError(e.what());
        }
        if (encrypted_key.compare(0, 5, "DPAPI") != 0) {
            log_.log.error("invalid key");
            return std::nullopt;
        }
        return unprotect(encrypted_key.substr(5));
    }

    bool hash_prefix_;
    OnceLog &log_;
    Dpapi dpapi_;
    std::optional<std::string> v10_key_;
};

std::string python_dict_repr(const std::vector<std::pair<std::string, long long>> &counts) {
    std::string out = "{";
    for (std::size_t i = 0; i < counts.size(); ++i)
        out += (i ? ", '" : "'") + counts[i].first + "': " + std::to_string(counts[i].second);
    return out + "}";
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

std::optional<std::string> windows_dpapi_decrypt(const std::string &data) {
#ifdef _WIN32
    DATA_BLOB in;
    in.cbData = static_cast<DWORD>(data.size());
    in.pbData = reinterpret_cast<BYTE *>(const_cast<char *>(data.data()));
    DATA_BLOB out{};
    if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, 0, &out)) return std::nullopt;
    std::string result(reinterpret_cast<const char *>(out.pbData), out.cbData);
    LocalFree(out.pbData);
    return result;
#else
    (void)data;
    return std::nullopt;
#endif
}

std::vector<Cookie> extract_chromium_cookies(const BrowserSpec &spec, const BrowserLog &log, const ChromiumOptions &options) {
    const std::string platform = options.platform.empty() ? platform_name() : options.platform;
    const std::string &browser = spec.browser;
    log.info("Extracting cookies from " + browser);
    ChromiumSettings config = chromium_settings(browser, platform);
    std::string search_root;
    if (!spec.profile) {
        search_root = config.browser_dir;
    } else if (is_path(*spec.profile)) {
        search_root = *spec.profile;
        config.browser_dir = config.supports_profiles ? dirname(*spec.profile) : *spec.profile;
    } else if (config.supports_profiles) {
        search_root = join(config.browser_dir, *spec.profile);
    } else {
        log.error(browser + " does not support profiles");
        search_root = config.browser_dir;
    }
    const std::optional<std::string> db_path = newest(find_files(search_root, "Cookies"));
    if (!db_path) throw CookieLoadError("could not find " + browser + " cookies database in \"" + search_root + "\"");
    log.debug("Extracting cookies from: \"" + *db_path + "\"");

    OnceLog once{log, {}};
    std::vector<Cookie> cookies;
    std::size_t failed = 0, unencrypted = 0;
    std::vector<std::pair<std::string, long long>> counts;
    try {
        sqlite::Database db(read_bytes(*db_path));

        /* SELECT value FROM meta WHERE key = 'version', then int() of it. */
        const std::vector<sqlite::Column> meta_columns = db.columns("meta");
        if (meta_columns.empty()) throw sqlite::DatabaseError("no such table: meta");
        const std::size_t key_col = column_index(meta_columns, "key"), value_col = column_index(meta_columns, "value");
        std::optional<sqlite::Value> version_value;
        db.scan("meta", [&](const std::vector<sqlite::Value> &row) {
            if (!version_value && row[key_col].type == sqlite::Value::Text && row[key_col].bytes == "version")
                version_value = row[value_col];
        });
        if (!version_value) throw CookieLoadError("'NoneType' object is not subscriptable");
        const long long meta_version = python_int(*version_value);

        std::unique_ptr<ChromeDecryptor> decryptor;
        if (platform == "darwin") {
            decryptor = std::make_unique<MacDecryptor>(config.keyring_name, meta_version, once);
        } else if (platform == "win32" || platform == "cygwin") {
            decryptor = std::make_unique<WindowsDecryptor>(config.browser_dir, meta_version, once,
                                                           options.dpapi ? options.dpapi : windows_dpapi_decrypt);
        } else {
            decryptor = std::make_unique<LinuxDecryptor>(config.keyring_name, spec.keyring, meta_version, once);
        }

        const std::vector<sqlite::Column> columns = db.columns("cookies");
        bool has_is_secure = false;
        for (const sqlite::Column &c : columns) has_is_secure = has_is_secure || c.name == "is_secure";
        if (columns.empty()) throw sqlite::DatabaseError("no such table: cookies");
        const std::size_t host = column_index(columns, "host_key"), name = column_index(columns, "name"),
                          value = column_index(columns, "value"), encrypted = column_index(columns, "encrypted_value"),
                          path = column_index(columns, "path"), expires = column_index(columns, "expires_utc"),
                          secure = column_index(columns, has_is_secure ? "is_secure" : "secure");
        db.scan("cookies", [&](const std::vector<sqlite::Value> &row) {
            /* _process_chrome_cookie. */
            const std::string host_key = decode_column(row[host]), cookie_name = decode_column(row[name]);
            std::string cookie_value = decode_column(row[value]);
            const std::string cookie_path = decode_column(row[path]);
            const sqlite::Value &ev = row[encrypted];
            bool is_encrypted = false;
            if (cookie_value.empty()) {
                if (ev.type == sqlite::Value::Integer || ev.type == sqlite::Value::Real) {
                    if (truthy(ev)) throw CookieLoadError(std::string("'") + python_type(ev) + "' object is not subscriptable");
                } else {
                    is_encrypted = truthy(ev);
                }
            }
            if (is_encrypted) {
                std::optional<std::string> plain = decryptor->decrypt(ev.bytes);
                if (!plain) {
                    ++failed;
                    return;
                }
                cookie_value = std::move(*plain);
            } else {
                ++unencrypted;
            }
            Cookie c = make_cookie(host_key, cookie_name, cookie_value, cookie_path, truthy(row[secure]));
            /* Chrome gives session cookies an expires_utc of 0; the value is kept as Chrome stores it
               (microseconds since 1601), as yt-dlp keeps it, through http.cookiejar.Cookie's
               int(float(expires)), which rounds these 17-digit numbers to a double's precision. */
            const sqlite::Value &e = row[expires];
            if (truthy(e)) {
                {
                    double f = e.type == sqlite::Value::Integer ? static_cast<double>(e.integer)
                               : e.type == sqlite::Value::Real  ? e.real
                                                                : python_float_from_text(e.bytes, true);
                    if (std::isnan(f)) throw CookieLoadError("cannot convert float NaN to integer");
                    if (std::isinf(f)) throw CookieLoadError("cannot convert float infinity to integer");
                    f = std::trunc(f);
                    c.expires = f >= 9.2e18 ? LLONG_MAX : f <= -9.2e18 ? LLONG_MIN : static_cast<long long>(f);
                }
            }
            cookies.push_back(std::move(c));
        });
        counts = decryptor->counts;
    } catch (const sqlite::DatabaseError &e) {
        throw CookieLoadError(e.what());
    } catch (const std::invalid_argument &e) {
        throw CookieLoadError(e.what());
    }
    log.info("Extracted " + std::to_string(unique_count(cookies)) + " cookies from " + browser +
             (failed ? " (" + std::to_string(failed) + " could not be decrypted)" : std::string()));
    counts.emplace_back("unencrypted", static_cast<long long>(unencrypted));
    log.debug("cookie version breakdown: " + python_dict_repr(counts));
    return cookies;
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
        return extract_chromium_cookies(spec, log);
    }
    throw CookieLoadError("unknown browser: " + spec.browser);
}

}  // namespace mmrl
