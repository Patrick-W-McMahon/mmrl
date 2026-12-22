/*
 * The cookie jar.
 *
 * yt-dlp keeps one cookie jar for a whole run: Python's http.cookiejar with
 * its default policy (Netscape cookies only; RFC 2109 cookies are treated as
 * Netscape ones), loaded from and saved to a Netscape cookie file by its
 * YoutubeDLCookieJar. This jar follows the same rules for which Set-Cookie
 * headers it keeps, which cookies a request gets and in what order, and how
 * the file is read and written, so a run of MMRL and a run of yt-dlp send the
 * same Cookie headers and leave the same cookie file behind.
 */
#ifndef MMRL_COOKIES_HPP
#define MMRL_COOKIES_HPP

#include <functional>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace mmrl {

struct Cookie {
    int version = 0;
    std::string name;
    std::optional<std::string> value; /* Nothing for "Set-Cookie: name" with no "=". */
    std::optional<std::string> port;
    bool port_specified = false;
    std::string domain; /* Lowercase. A leading "." covers subdomains. */
    bool domain_specified = false;
    bool domain_initial_dot = false;
    std::string path;
    bool path_specified = false;
    bool secure = false;
    std::optional<long long> expires; /* Seconds since the epoch; nothing for a session cookie. */
    bool discard = false;

    bool is_expired(double now) const {
        return expires && static_cast<double>(*expires) <= now;
    }
};

/* A cookie file that cannot be used; what() reads as yt-dlp's error. */
class CookieLoadError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

class CookieJar {
public:
    using Clock = std::function<double()>;

    /* now: seconds since the epoch. Tests pass a fixed clock. */
    explicit CookieJar(Clock now = {});

    /* Reads a Netscape cookie file's text, as YoutubeDLCookieJar.load. Lines it
       skips are passed to warn as yt-dlp prints them ("skipping cookie file entry
       due to ..."). filename is only for messages. Throws CookieLoadError. */
    void load_netscape(std::string_view text, const std::string &filename,
                       const std::function<void(const std::string &)> &warn);

    using Warn = std::function<void(const std::string &)>;

    /* load_cookies for a file: false when it cannot be opened (os.access), which
       leaves the jar as it is. Throws CookieLoadError. */
    bool load_file(const std::string &path, const Warn &warn);

    /* A file read on first use, as yt-dlp's cookiejar is a cached_property:
       ensure_loaded reads it until a read works. A failed read passes the error
       to error and throws CookieLoadError, and the next call tries again. */
    void set_pending_file(const std::string &path, Warn warn, Warn error);
    void ensure_loaded();

    /* Cookies from a browser, read on first use before the pending file, as
       load_cookies reads them: extract gives them or throws CookieLoadError,
       whose message goes to error. Until the file is read too, each
       ensure_loaded reads the browser again, as yt-dlp does. */
    void set_pending_browser(std::function<std::vector<Cookie>()> extract, Warn error);

    /* The file YoutubeDLCookieJar.save writes, with this header line. */
    std::string netscape_text(const std::string &generator = "MMRL") const;

    /* YoutubeDLCookieJar.save: as netscape_text, after giving each session
       cookie an expiry of 0, as save does. Those cookies count as expired
       from then on, so later requests no longer send them, as in yt-dlp. */
    std::string save_text(const std::string &generator = "MMRL");

    /* _really_save alone: the cookie lines with no header, and an empty
       expiry for a session cookie. curl reads these on its input. */
    std::string cookie_lines() const;

    /* The file set_pending_file named, read or not (the cookiejar's filename). */
    std::optional<std::string> filename() const;

    /* The Cookie header for a request to url, as add_cookie_header makes it.
       Clears expired cookies afterwards, as Python does. */
    std::optional<std::string> cookie_header(const std::string &url);

    /* Keeps the cookies of a response's Set-Cookie header values, as
       extract_cookies does for a request to url. */
    void extract(const std::string &url, const std::vector<std::string> &set_cookie);

    /* The cookies a request to url would get, in jar order (get_cookies_for_url). */
    std::vector<Cookie> cookies_for_url(const std::string &url) const;

    /* Sets a cookie without checks, as set_cookie. */
    void set_cookie(const Cookie &cookie);

    /* Removes the cookie with this domain, path and name, if there is one, as YoutubeDLCookieJar.clear. */
    void clear(const std::string &domain, const std::string &path, const std::string &name);

    /* Every cookie, in jar order (iterating the jar). */
    std::vector<Cookie> all() const;

    bool empty() const;
    std::size_t size() const;

private:
    struct PathEntry {
        std::string path;
        std::vector<Cookie> cookies; /* By name, in the order they were first set. */
    };
    struct DomainEntry {
        std::string domain;
        std::vector<PathEntry> paths;
    };

    void set_cookie_locked(const Cookie &cookie);
    void clear_locked(const std::string &domain, const std::string &path, const std::string &name);
    std::vector<Cookie> for_request_locked(const std::string &url, double now) const;

    Clock now_;
    mutable std::mutex mu_;
    mutable std::mutex load_mu_; /* Held while the pending file is read; taken before mu_. */
    std::optional<std::string> pending_, filename_;
    Warn pending_warn_, pending_error_;
    std::function<std::vector<Cookie>()> pending_browser_;
    Warn browser_error_;
    std::vector<DomainEntry> domains_; /* Python's dict of dicts of dicts, in insertion order. */
};

/* Python's http.cookiejar.http2time: seconds since the epoch, or nothing. */
std::optional<long long> http2time(const std::string &text, double now);

/* Python's repr() of a str. */
std::string python_str_repr(std::string_view text);

/* http.cookies' _quote, as SimpleCookie.value_encode quotes a cookie's value. */
std::string cookie_value_quote(std::string_view value);

/* The "cookies" field yt-dlp's _calc_headers gives a format: each cookie as
   "name=value; Domain=...; Path=...; Secure; Expires=...; Version=...",
   joined with "; ". Empty when there are none. */
std::string cookies_field(const std::vector<Cookie> &cookies);

}  // namespace mmrl

#endif
