/*
 * Cookies from the user's own browser, as yt-dlp's --cookies-from-browser
 * reads them: Firefox's cookies.sqlite (with its containers), Safari's
 * Cookies.binarycookies, and the Cookies database of the Chromium browsers,
 * whose values Chromium encrypts with a key the user's system keeps for them
 * (a keyring on Linux, the Keychain on macOS, DPAPI on Windows). Nothing here sends a cookie anywhere: the cookies go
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

/* How the Chromium reader runs; the defaults are this system's own. Tests set them to read a
   store as another system would. */
struct ChromiumOptions {
    std::string platform; /* sys.platform: "win32", "darwin", "linux", ...; empty for this system's. */
    /* CryptUnprotectData: the data, or nothing when it fails. Empty for this system's own. */
    std::function<std::optional<std::string>(const std::string &)> dpapi;
};

/* _extract_chrome_cookies for brave, chrome, chromium, edge, opera, vivaldi and whale. */
std::vector<Cookie> extract_chromium_cookies(const BrowserSpec &spec, const BrowserLog &log, const ChromiumOptions &options = {});

/* Windows' CryptUnprotectData for the current user; nothing on other systems or when it fails. */
std::optional<std::string> windows_dpapi_decrypt(const std::string &data);

/* parse_safari_cookies: the cookies of a Cookies.binarycookies file. Throws CookieLoadError. */
std::vector<Cookie> parse_safari_cookies(const std::string &data, const BrowserLog &log);

/* Python's repr() of bytes. */
std::string python_bytes_repr(const std::string &bytes);

}  // namespace mmrl

#endif
