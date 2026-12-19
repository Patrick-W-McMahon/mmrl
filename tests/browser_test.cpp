/*
 * Browser cookie tests. tests/tools/gen_browser_vectors.py wrote the Firefox
 * profiles and Safari cookie files in tests/fixtures/browser, and what
 * yt-dlp's extract_cookies_from_browser and parse_safari_cookies read from
 * them (cookies, messages and errors) is in tests/fixtures/browser_vectors.json.
 */
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "browser.hpp"
#include "internal.hpp"
#include "value.hpp"

using mmrl::Value;

namespace {

int failures = 0;
int checked = 0;

void expect(const std::string &what, const std::string &want, const std::string &got) {
    ++checked;
    if (want == got) return;
    ++failures;
    std::fprintf(stderr, "%s\n  want: [%s]\n  got:  [%s]\n", what.c_str(), want.c_str(), got.c_str());
}

std::string read_file(const std::string &path) {
    std::ifstream f(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(f), {});
}

void replace_all(std::string &s, const std::string &from, const std::string &to) {
    if (from.empty()) return;
    for (std::size_t at = 0; (at = s.find(from, at)) != std::string::npos; at += to.size()) s.replace(at, from.size(), to);
}

std::string show_expires(const Value &v) {
    if (v.is_null()) return "None";
    if (v.is_double()) return "f:" + mmrl::python_float(v.as_double());
    return "i:" + std::to_string(v.as_int());
}

std::string show(const mmrl::Cookie &c) {
    std::string e = "None";
    if (c.expires) {
        e = "i:" + std::to_string(*c.expires);
    }
    return c.domain + "|" + c.name + "|" + c.value.value_or("<none>") + "|" + c.path + "|" + e + "|" + (c.secure ? "S" : "-") +
           (c.domain_initial_dot ? "D" : "-") + (c.domain_specified ? "d" : "-") + (c.path_specified ? "p" : "-");
}

std::string show_want(const Value &c) {
    auto s = [&](const char *k) { return c.find(k)->as_string(); };
    auto b = [&](const char *k) { return c.find(k)->as_bool(); };
    return s("domain") + "|" + s("name") + "|" + s("value") + "|" + s("path") + "|" + show_expires(*c.find("expires")) + "|" +
           (b("secure") ? "S" : "-") + (b("initial_dot") ? "D" : "-") + (b("domain_specified") ? "d" : "-") +
           (b("path_specified") ? "p" : "-");
}

}  // namespace

int main() {
    const std::string fixtures = MMRL_TEST_FIXTURES;
    Value doc;
    if (!mmrl::read_json(read_file(fixtures + "/browser_vectors.json"), doc)) {
        std::fprintf(stderr, "cannot read browser_vectors.json\n");
        return 1;
    }
    for (const Value &c : doc.find("cases")->items()) {
        const std::string kind = c.find("kind")->as_string();
        std::string name, profile;
        std::vector<std::string> lines;
        mmrl::BrowserLog log;
        log.info = [&](const std::string &m) { lines.push_back("info: " + m); };
        log.warning = [&](const std::string &m) { lines.push_back("warning: " + m); };
        log.debug = [&](const std::string &m) { lines.push_back("debug: " + m); };
        log.error = [&](const std::string &m) { lines.push_back("error: " + m); };
        std::vector<mmrl::Cookie> cookies;
        std::string error = "<none>";
        try {
            if (kind == "firefox") {
                mmrl::BrowserSpec spec;
                spec.browser = "firefox";
                profile = fixtures + "/browser/" + c.find("profile")->as_string() + "/";
                spec.profile = profile;
                const Value *container = c.find("container");
                if (container && container->is_string()) spec.container = container->as_string();
                name = "firefox " + c.find("profile")->as_string() + (spec.container ? " ::" + *spec.container : "");
                cookies = mmrl::extract_browser_cookies(spec, log);
            } else {
                name = "safari " + c.find("file")->as_string();
                cookies = mmrl::parse_safari_cookies(read_file(fixtures + "/browser/safari/" + c.find("file")->as_string() + ".binarycookies"), log);
            }
        } catch (const mmrl::CookieLoadError &e) {
            error = e.what();
        }
        auto unprofile = [&](std::string s) {
#ifdef _WIN32
            /* os.path.abspath gives backslashes on Windows. */
            std::string native = profile;
            replace_all(native, "/", "\\");
            replace_all(s, native, "{PROFILE}");
            /* The rest of the database's path has backslashes too, as os.path.abspath gives them there. */
            if (s.rfind("debug: Extracting cookies from: ", 0) == 0) replace_all(s, "\\", "/");
#endif
            replace_all(s, profile, "{PROFILE}");
            return s;
        };
        const Value *want_error = c.find("error");
        expect(name + ": error", want_error ? want_error->as_string() : "<none>", unprofile(error));
        std::string want_log, got_log;
        for (const Value &l : c.find("log")->items()) want_log += l.items()[0].as_string() + ": " + l.items()[1].as_string() + "\n";
        for (const std::string &l : lines) got_log += unprofile(l) + "\n";
        expect(name + ": log", want_log, got_log);
        if (const Value *want = c.find("cookies")) {
            std::string w, g;
            for (const Value &v : want->items()) w += show_want(v) + "\n";
            /* yt-dlp's jar keeps one cookie per domain, path and name, in its own order. */
            mmrl::CookieJar jar;
            for (const mmrl::Cookie &k : cookies) jar.set_cookie(k);
            for (const mmrl::Cookie &k : jar.all()) g += show(k) + "\n";
            expect(name + ": cookies", w, g);
        }
    }
    {
        /* Names: the browsers and keyrings yt-dlp knows. */
        expect("firefox", "1", std::to_string(mmrl::is_supported_browser("firefox")));
        expect("netscape", "0", std::to_string(mmrl::is_supported_browser("netscape")));
        expect("KWALLET6", "1", std::to_string(mmrl::is_supported_keyring("KWALLET6")));
        expect("kwallet", "0", std::to_string(mmrl::is_supported_keyring("kwallet")));
        expect("bytes repr", "b'\\x00a\\'\"\\\\\\n'", mmrl::python_bytes_repr(std::string("\0a'\"\\\n", 6)));
        expect("bytes repr quote", "b\"'\"", mmrl::python_bytes_repr("'"));
    }
#if !defined(_WIN32) && !defined(__APPLE__)
    {
        /* Firefox's own folders on Linux, as yt-dlp 2026.12.12 lists them for HOME=/tmp/ffhome. */
        namespace fs = std::filesystem;
        const fs::path home = fs::temp_directory_path() / ("mmrl-ffhome-" + std::to_string(std::rand()));
        fs::remove_all(home);
        fs::create_directories(home);
        const std::string h = home.string();
        setenv("HOME", h.c_str(), 1);
        unsetenv("XDG_CONFIG_HOME");
        mmrl::BrowserLog quiet;
        std::vector<std::string> infos;
        quiet.info = [&](const std::string &m) { infos.push_back(m); };
        quiet.warning = quiet.debug = quiet.error = [](const std::string &) {};
        auto attempt = [&](const std::optional<std::string> &profile) {
            mmrl::BrowserSpec spec;
            spec.browser = "firefox";
            spec.profile = profile;
            try {
                return std::to_string(mmrl::extract_browser_cookies(spec, quiet).size()) + " cookies";
            } catch (const mmrl::CookieLoadError &e) {
                std::string m = e.what();
                replace_all(m, h, "{HOME}");
                return m;
            }
        };
        const std::string dirs[] = {"{HOME}/.config/mozilla/firefox", "{HOME}/.mozilla/firefox",
                                    "{HOME}/.var/app/org.mozilla.firefox/config/mozilla/firefox",
                                    "{HOME}/.var/app/org.mozilla.firefox/.mozilla/firefox", "{HOME}/snap/firefox/common/.mozilla/firefox"};
        std::string all, named;
        for (const std::string &d : dirs) {
            all += (all.empty() ? "'" : ", '") + d + "'";
            named += (named.empty() ? "'" : ", '") + d + "/abc'";
        }
        expect("default folders", "could not find firefox cookies database in " + all, attempt(std::nullopt));
        expect("profile name", "could not find firefox cookies database in " + named, attempt(std::string("abc")));
        fs::create_directories(home / ".mozilla" / "firefox" / "abc");
        fs::copy_file(fixtures + "/browser/ff17/cookies.sqlite", home / ".mozilla" / "firefox" / "abc" / "cookies.sqlite");
        expect("profile name found", "9 cookies", attempt(std::string("abc")));
        expect("default profile found", "9 cookies", attempt(std::nullopt));
        fs::remove_all(home);
    }
#endif
    std::printf("%d checks, %d failures\n", checked, failures);
    return failures ? 1 : 0;
}
