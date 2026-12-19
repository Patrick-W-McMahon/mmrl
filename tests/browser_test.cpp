/*
 * Browser cookie tests. tests/tools/gen_browser_vectors.py wrote the Firefox
 * profiles and Safari cookie files in tests/fixtures/browser, and what
 * yt-dlp's extract_cookies_from_browser and parse_safari_cookies read from
 * them (cookies, messages and errors) is in tests/fixtures/browser_vectors.json.
 * tests/tools/gen_chromium_vectors.py did the same for the Chromium browsers'
 * Cookies databases in tests/fixtures/chromium, with what yt-dlp read from
 * them on Linux, macOS and Windows in tests/fixtures/chromium_vectors.json.
 */
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <utility>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincrypt.h>
#endif

#include "browser.hpp"
#include "crypto.hpp"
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


void set_env(const std::string &key, const std::string &value) {
#ifdef _WIN32
    _putenv_s(key.c_str(), value.c_str());
#else
    setenv(key.c_str(), value.c_str(), 1);
#endif
}

void unset_env(const std::string &key) {
#ifdef _WIN32
    _putenv_s(key.c_str(), "");
#else
    unsetenv(key.c_str());
#endif
}

std::vector<std::string> split_lines(const std::string &text) {
    std::vector<std::string> out;
    std::size_t at = 0;
    while (at < text.size()) {
        std::size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        out.push_back(text.substr(at, end - at));
        at = end + 1;
    }
    return out;
}

std::string joined(const std::vector<std::string> &lines) {
    std::string out;
    for (const std::string &l : lines) out += l + "\n";
    return out;
}

std::string hex(const std::string &bytes) {
    static const char digits[] = "0123456789abcdef";
    std::string out;
    for (unsigned char b : bytes) {
        out += digits[b >> 4];
        out += digits[b & 15];
    }
    return out;
}

std::string unhex(const std::string &text) {
    std::string out;
    for (std::size_t i = 0; i + 1 < text.size(); i += 2) out += static_cast<char>(std::stoi(text.substr(i, 2), nullptr, 16));
    return out;
}

std::string bytes_upto(int n) {
    std::string out;
    for (int i = 0; i < n; ++i) out += static_cast<char>(i);
    return out;
}

/* The hashes and ciphers, against hashlib, hmac, the cryptography package and base64 (Python 3.13). */
void crypto_checks() {
    expect("sha1 abc", "a9993e364706816aba3e25717850c26c9cd0d89d", hex(mmrl::sha1("abc")));
    expect("sha1 1000 bytes", "291e9a6c66994949b57ba5e650361e98fc36b1ba", hex(mmrl::sha1(std::string(1000, 'a'))));
    expect("hmac sha1", "de7c9b85b8b78aa6bc8a7a36f70a90701c9db4d9",
           hex(mmrl::hmac_sha1("key", "The quick brown fox jumps over the lazy dog")));
    expect("pbkdf2 peanuts", "fd621fe5a2b402539dfa147ca9272778", hex(mmrl::pbkdf2_hmac_sha1("peanuts", "saltysalt", 1, 16)));
    expect("pbkdf2 1003", "5e80c2bdaf7b4351d974d40a3ca64df6", hex(mmrl::pbkdf2_hmac_sha1("macpass", "saltysalt", 1003, 16)));
    expect("pbkdf2 45 bytes",
           "ea6c014dc72d6f8ccd1ed92ace1d41f0d8de8957cae93136266537a8d7bf4b76c51094cc1ae010b19923ddc439",
           hex(mmrl::pbkdf2_hmac_sha1("password", "salt", 2, 45)));
    struct Gcm {
        std::string key, nonce, plain, cipher, tag;
    };
    const Gcm gcms[] = {
        {bytes_upto(32), bytes_upto(12), "hello gcm world, seventeen+", "2f67ba77aac5a578e061e0e4c3851c41a3a5e24295152b195d09ce",
         "1588a57043c9e834e497d94af93489f5"},
        {bytes_upto(16), bytes_upto(10).substr(1), "odd nonce", "e8d271ad2636b5dc7d", "81335c16356db4e8b53e9594e420c25d"},
    };
    for (const Gcm &g : gcms) {
        const std::string what = "gcm " + std::to_string(g.key.size() * 8) + "/" + std::to_string(g.nonce.size());
        std::string tag;
        expect(what + " encrypt", g.cipher, hex(mmrl::aes_gcm_encrypt(g.plain, g.key, g.nonce, &tag)));
        expect(what + " tag", g.tag, hex(tag));
        expect(what + " decrypt", g.plain, mmrl::aes_gcm_decrypt_and_verify(unhex(g.cipher), g.key, unhex(g.tag), g.nonce).value_or("<failed>"));
        std::string bad = unhex(g.tag);
        bad[0] = static_cast<char>(bad[0] ^ 1);
        expect(what + " wrong tag", "<failed>", mmrl::aes_gcm_decrypt_and_verify(unhex(g.cipher), g.key, bad, g.nonce).value_or("<failed>"));
    }
    const std::pair<const char *, const char *> b64[] = {
        {"aGVsbG8=", "hello"},
        {"aGVs bG8=", "hello"},
        {"a=GVsbG8=", "hello"},
        {"****", ""},
        {"aGVsbG8", "error: Incorrect padding"},
        {"aGVsbA==x", "error: Incorrect padding"},
        {"aGVsb", "error: Invalid base64-encoded string: number of data characters (5) cannot be 1 more than a multiple of 4"},
    };
    for (const auto &b : b64) {
        std::string got;
        try {
            got = mmrl::python_b64decode(b.first);
        } catch (const mmrl::Base64Error &e) {
            got = std::string("error: ") + e.what();
        }
        expect(std::string("b64decode ") + b.first, b.second, got);
    }
#ifdef _WIN32
    {
        /* The real CryptUnprotectData, on data this user's CryptProtectData made. */
        const std::string secret = std::string("chromium key\0bytes", 18);
        DATA_BLOB in{static_cast<DWORD>(secret.size()), reinterpret_cast<BYTE *>(const_cast<char *>(secret.data()))}, out{};
        if (CryptProtectData(&in, nullptr, nullptr, nullptr, nullptr, 0, &out)) {
            const std::string blob(reinterpret_cast<const char *>(out.pbData), out.cbData);
            LocalFree(out.pbData);
            expect("dpapi round trip", hex(secret), hex(mmrl::windows_dpapi_decrypt(blob).value_or("<failed>")));
            expect("dpapi damaged", "<failed>", mmrl::windows_dpapi_decrypt(blob.substr(0, blob.size() / 2)).value_or("<failed>"));
        } else {
            ++failures;
            std::fprintf(stderr, "CryptProtectData failed\n");
        }
    }
#else
    expect("dpapi elsewhere", "<failed>", mmrl::windows_dpapi_decrypt("anything").value_or("<failed>"));
#endif
}

/* The DPAPI stand-in that gen_chromium_vectors.py gives yt-dlp. */
std::optional<std::string> fake_dpapi(const std::string &data) {
    const std::string mark = "FAKEDPAPI:";
    if (data.compare(0, mark.size(), mark) == 0) return data.substr(mark.size());
    return std::nullopt;
}

/* The Chromium cases: a copy of tests/fixtures/chromium in a temporary folder, with the file
   times the generator set and, but on Windows, the stand-in programs on PATH. */
void chromium_vectors(const std::string &fixtures) {
    namespace fs = std::filesystem;
    Value doc;
    if (!mmrl::read_json(read_file(fixtures + "/chromium_vectors.json"), doc)) {
        ++failures;
        std::fprintf(stderr, "cannot read chromium_vectors.json\n");
        return;
    }
    const fs::path root_path = fs::temp_directory_path() / ("mmrl-chromium-" + std::to_string(std::rand()));
    fs::remove_all(root_path);
    fs::copy(fs::path(fixtures) / "chromium", root_path, fs::copy_options::recursive);
    const auto file_now = fs::file_time_type::clock::now();
    const auto system_now = std::chrono::system_clock::now();
    for (const auto &entry : doc.find("mtimes")->members()) {
        const auto when = std::chrono::system_clock::time_point(std::chrono::seconds(entry.second.as_int()));
        fs::last_write_time(root_path / fs::u8path(entry.first),
                            file_now + std::chrono::duration_cast<fs::file_time_type::duration>(when - system_now));
    }
#ifndef _WIN32
    for (const char *dir : {"bin", "bin_kq"}) {
        for (const auto &f : fs::directory_iterator(root_path / dir)) {
            if (f.path().filename() != ".keep") fs::permissions(f.path(), fs::perms::owner_all | fs::perms::group_read | fs::perms::group_exec);
        }
    }
#endif
    /* Forward slashes, as the generator joined its paths. */
    std::string root = root_path.string();
#ifdef _WIN32
    replace_all(root, "\\", "/");
#endif
    const std::string tools_log = root + "/tools.log";
    std::vector<std::pair<std::string, std::optional<std::string>>> saved;
    for (const Value &k : doc.find("env_keys")->items()) {
        const char *v = std::getenv(k.as_string().c_str());
        saved.emplace_back(k.as_string(), v ? std::optional<std::string>(v) : std::nullopt);
    }
    for (const Value &c : doc.find("cases")->items()) {
        const std::string name = "chromium " + c.find("name")->as_string();
#ifdef _WIN32
        /* The stand-in programs are shell scripts. */
        if (c.find("tools")->as_bool()) continue;
#endif
        for (const auto &k : saved) unset_env(k.first);
        for (const auto &e : c.find("env")->members()) {
            std::string v = e.second.as_string();
            replace_all(v, "{ROOT}", root);
#ifdef _WIN32
            if (e.first == "PATH") continue;
#endif
            set_env(e.first, v);
        }
        fs::remove(fs::u8path(tools_log));
        set_env("MMRL_FAKE_LOG", tools_log);

        mmrl::BrowserSpec spec;
        spec.browser = c.find("browser")->as_string();
        const Value *profile = c.find("profile");
        if (profile && profile->is_string()) {
            const std::string p = profile->as_string();
            spec.profile = p.find('/') == std::string::npos ? p : root + "/" + p;
        }
        const Value *keyring = c.find("keyring");
        if (keyring && keyring->is_string()) spec.keyring = keyring->as_string();
        mmrl::ChromiumOptions options;
        options.platform = c.find("platform")->as_string();
        options.dpapi = fake_dpapi;

        std::vector<std::string> lines;
        mmrl::BrowserLog log;
        log.info = [&](const std::string &m) { lines.push_back("info: " + m); };
        log.warning = [&](const std::string &m) { lines.push_back("warning: " + m); };
        log.debug = [&](const std::string &m) { lines.push_back("debug: " + m); };
        log.error = [&](const std::string &m) { lines.push_back("error: " + m); };
        std::vector<mmrl::Cookie> cookies;
        std::string error = "<none>";
        try {
            cookies = mmrl::extract_chromium_cookies(spec, log, options);
        } catch (const mmrl::CookieLoadError &e) {
            error = e.what();
        }
        auto unroot = [&](std::string s) {
#ifdef _WIN32
            if (s.find(root) != std::string::npos || s.find(root_path.string()) != std::string::npos) replace_all(s, "\\", "/");
#endif
            replace_all(s, root, "{ROOT}");
            return s;
        };
        const Value *want_error = c.find("error");
        expect(name + ": error", want_error ? want_error->as_string() : "<none>", unroot(error));
        std::string want_log, got_log;
        for (const Value &l : c.find("log")->items()) want_log += l.items()[0].as_string() + ": " + l.items()[1].as_string() + "\n";
        for (const std::string &l : lines) got_log += unroot(l) + "\n";
        expect(name + ": log", want_log, got_log);
        std::string want_cookies, got_cookies;
        if (const Value *wc = c.find("cookies")) {
            for (const Value &w : wc->items()) want_cookies += show_want(w) + "\n";
        }
        /* The generator lists yt-dlp's jar, where a later cookie of the same domain, path and name
           takes the place of an earlier one. */
        mmrl::CookieJar jar;
        for (const mmrl::Cookie &k : cookies) jar.set_cookie(k);
        for (const mmrl::Cookie &k : jar.all()) got_cookies += show(k) + "\n";
        expect(name + ": cookies", want_cookies, got_cookies);
        /* yt-dlp reads the GNOME keyring through its secretstorage module; MMRL runs secret-tool. */
        std::vector<std::string> want_calls, got_calls;
        for (const Value &l : c.find("calls")->items()) want_calls.push_back(l.as_string());
        for (const std::string &l : split_lines(read_file(tools_log))) {
            if (l.rfind("secret-tool|", 0) != 0) got_calls.push_back(unroot(l));
        }
        expect(name + ": programs run", joined(want_calls), joined(got_calls));
    }
#ifndef _WIN32
    {
        /* A secret-tool that prints the item details on stderr and only the secret on stdout, as
           some versions do, and none at all. */
        const fs::path err_bin = root_path / "bin_stderr";
        fs::create_directories(err_bin);
        {
            std::ofstream f(err_bin / "secret-tool", std::ios::binary);
            f << "#!/bin/sh\nif [ \"$1\" = search ]; then\n"
                 "printf '[/org/freedesktop/secrets/collection/login/1]\\nlabel = Chrome Safe Storage\\n"
                 "created = 2026-01-01 00:00:00\\nschema = chrome_libsecret_os_crypt_password_v2\\n' >&2\n"
                 "printf 'secret = kwpass\\n'\nfi\n";
        }
        fs::permissions(err_bin / "secret-tool", fs::perms::owner_all);
        mmrl::BrowserSpec spec;
        spec.browser = "chrome";
        spec.profile = root + "/linux/Default/";
        spec.keyring = std::string("GNOMEKEYRING");
        mmrl::ChromiumOptions options;
        options.platform = "linux";
        auto attempt = [&](const std::string &path) {
            set_env("PATH", path);
            std::string infos;
            mmrl::BrowserLog log;
            log.info = [&](const std::string &m) { infos += "info: " + m + "\n"; };
            log.error = [&](const std::string &m) { infos += "error: " + m + "\n"; };
            log.warning = log.debug = [](const std::string &) {};
            for (const mmrl::Cookie &c : mmrl::extract_chromium_cookies(spec, log, options)) {
                if (c.name == "kw") infos += "kw: " + hex(c.value.value_or("")) + "\n";
            }
            return infos;
        };
        expect("gnome keyring details on stderr",
               "info: Extracting cookies from chrome\ninfo: Extracted 9 cookies from chrome (2 could not be decrypted)\nkw: " +
                   hex("from the wallet") + "\n",
               attempt(err_bin.string()));
        /* yt-dlp then derives the v11 key from an empty password, as it does here. */
        std::string without = attempt(root + "/nobin");
        without = without.substr(0, without.find("kw: "));
        expect("no secret-tool",
               "info: Extracting cookies from chrome\nerror: secret-tool command not found. secret-tool (in the libsecret "
               "tools package of your distribution) must be installed to read from the GNOME keyring\n"
               "info: Extracted 9 cookies from chrome (2 could not be decrypted)\n",
               without);
    }
#endif
    unset_env("MMRL_FAKE_LOG");
    for (const auto &k : saved) {
        if (k.second) set_env(k.first, *k.second);
        else unset_env(k.first);
    }
    fs::remove_all(root_path);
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
    crypto_checks();
    chromium_vectors(fixtures);
    std::printf("%d checks, %d failures\n", checked, failures);
    return failures ? 1 : 0;
}
