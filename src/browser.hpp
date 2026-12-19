/*
 * Cookies from the user's own browser, as yt-dlp's --cookies-from-browser
 * reads them: Firefox's cookies.sqlite (with its containers) and Safari's
 * Cookies.binarycookies. Nothing here sends a cookie anywhere: the cookies go
 * into the instance's jar, which sends each only to the site that set it.
 */
#ifndef MMRL_BROWSER_HPP
#define MMRL_BROWSER_HPP

#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "cookies.hpp"

namespace mmrl {

struct BrowserSpec {
    std::string browser;               /* Lowercase: firefox, safari, chrome, ... */
    std::optional<std::string> profile; /* A name, or a path (with a path separator). */
    std::optional<std::string> keyring; /* Uppercase: BASICTEXT, GNOMEKEYRING, KWALLET, ... */
    std::optional<std::string> container;
};

/* yt-dlp's YDLLogger: info is to_screen, debug write_debug. */
struct BrowserLog {
    std::function<void(const std::string &)> info, warning, debug, error;
};

/* True for the browsers and keyrings yt-dlp knows. */
bool is_supported_browser(const std::string &name);
bool is_supported_keyring(const std::string &name);

/* extract_cookies_from_browser: the cookies in the order the browser keeps them. Throws
   CookieLoadError, whose message is what yt-dlp's report_error prints for the cause. */
std::vector<Cookie> extract_browser_cookies(const BrowserSpec &spec, const BrowserLog &log);

/* parse_safari_cookies: the cookies of a Cookies.binarycookies file. Throws CookieLoadError. */
std::vector<Cookie> parse_safari_cookies(const std::string &data, const BrowserLog &log);

/* Python's repr() of bytes. */
std::string python_bytes_repr(const std::string &bytes);

}  // namespace mmrl

#endif
