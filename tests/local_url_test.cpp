/*
 * file: and data: URLs. The cases in tests/fixtures/local_url_vectors.json were
 * answered by yt-dlp's own urlopen (tests/tools/gen_local_url_vectors.py), so
 * MMRL must give the same headers, bytes and errors.
 */
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <vector>

#ifdef _WIN32
#include <sys/utime.h>
#else
#include <utime.h>
#endif

#include "fileutil.hpp"
#include "internal.hpp"

using mmrl::Value;

namespace {

int failures = 0;
int checked = 0;

void expect(const std::string &what, const std::string &expected, const std::string &got) {
    ++checked;
    if (expected == got) return;
    ++failures;
    std::fprintf(stderr, "%s\n  expected: [%s]\n  got:      [%s]\n", what.c_str(), expected.c_str(), got.c_str());
}

std::string hex(const std::string &bytes) {
    static const char kHex[] = "0123456789abcdef";
    std::string out;
    for (unsigned char c : bytes) {
        out += kHex[c >> 4];
        out += kHex[c & 15];
    }
    return out;
}

std::string unhex(const std::string &text) {
    std::string out;
    for (std::size_t i = 0; i + 1 < text.size(); i += 2) out += static_cast<char>(std::stoi(text.substr(i, 2), nullptr, 16));
    return out;
}

std::string replace_all(std::string s, const std::string &from, const std::string &to) {
    for (std::size_t at = s.find(from); at != std::string::npos; at = s.find(from, at + to.size())) s.replace(at, from.size(), to);
    return s;
}

/* The folder the file cases name, as a URL path ("/tmp/x", or "/C:/Users/x" on Windows). */
std::string url_dir(const std::filesystem::path &dir) {
    std::string s = mmrl::path_to_utf8(dir);
    for (char &c : s) {
        if (c == '\\') c = '/';
    }
    if (s.empty() || s.front() != '/') s.insert(0, "/");
    return s;
}

/* os.utime(path, (seconds, seconds)), in whole seconds so the time read back is exact. */
void set_mtime(const std::string &path, double seconds) {
#ifdef _WIN32
    struct __utimbuf64 times = {static_cast<__time64_t>(seconds), static_cast<__time64_t>(seconds)};
    _wutime64(mmrl::path_from_utf8(path).c_str(), &times);
#else
    struct utimbuf times = {static_cast<time_t>(seconds), static_cast<time_t>(seconds)};
    utime(path.c_str(), &times);
#endif
}

void run_vectors() {
    std::ifstream in(MMRL_TEST_FIXTURES "/local_url_vectors.json", std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    Value doc;
    if (!mmrl::read_json(text, doc)) {
        std::fprintf(stderr, "cannot read local_url_vectors.json\n");
        ++failures;
        return;
    }

    std::mt19937_64 rng(std::random_device{}());
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / ("mmrl-local-url-" + std::to_string(rng()));
    std::filesystem::create_directories(dir);
    const double mtime = doc.find("mtime")->as_double();
    for (const Value &f : doc.find("files")->items()) {
        const std::string name = f.items()[0].as_string();
        const std::string path = mmrl::path_to_utf8(dir / mmrl::path_from_utf8(name));
        std::ofstream(mmrl::path_from_utf8(path), std::ios::binary) << unhex(f.items()[1].as_string());
        set_mtime(path, mtime);
    }
    for (const Value &d : doc.find("dirs")->items()) std::filesystem::create_directory(dir / d.as_string());

    const std::string where = url_dir(dir);
    for (const Value &c : doc.find("cases")->items()) {
        const std::string url = replace_all(c.find("url")->as_string(), "{dir}", where);
        const bool file_case = url.compare(0, 5, "file:") == 0;
        mmrl::Fetcher fetcher;
        fetcher.enable_file_urls = c.find("file_urls")->as_bool();
        mmrl_fetch_sink sink;
        sink.max_bytes = 1 << 20;
        mmrl_status status = MMRL_OK;
        if (!mmrl::fetch_local_url(fetcher, url, sink, status)) {
            expect(url + ": answered", "yes", "no");
            continue;
        }
        const bool ok = c.find("ok")->as_bool();
        expect(url + ": status", ok ? "ok" : "failed", status == MMRL_OK ? "ok" : "failed");
        if (!ok) {
#ifdef _WIN32
            /* Windows words its own errors, and its paths, differently. */
            if (file_case && fetcher.enable_file_urls && c.find("error")->as_string().compare(0, 6, "[Errno") == 0) continue;
#endif
            /* MMRL names itself where yt-dlp does. */
            const std::string want = replace_all(replace_all(c.find("error")->as_string(), "{dir}", where), "in yt-dlp", "in mmrl");
            expect(url + ": error", want, sink.error);
            continue;
        }
        if (status != MMRL_OK) {
            std::fprintf(stderr, "  %s: %s\n", url.c_str(), sink.error.c_str());
            continue;
        }
        std::string want_headers, got_headers;
        for (const Value &h : c.find("headers")->items()) want_headers += h.items()[0].as_string() + ": " + h.items()[1].as_string() + "\n";
        for (const auto &h : sink.headers) got_headers += h.first + ": " + h.second + "\n";
        expect(url + ": headers", want_headers, got_headers);
        expect(url + ": body", c.find("body")->as_string(), hex(sink.body));
        if (file_case) expect(url + ": final URL", replace_all(c.find("final_url")->as_string(), "{dir}", where), sink.final_url);
    }
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

void run_urls() {
    /* Parsing: what is a local URL, and how it is written back. */
    const std::pair<const char *, const char *> parse_cases[] = {
        {"file:///tmp/a.mp4", "file:///tmp/a.mp4"},
        {"file:/tmp/a.mp4", "file:///tmp/a.mp4"},
        {"FILE://LocalHost/tmp/a.mp4", "file://localhost/tmp/a.mp4"},
        {"file://localhost:80/x", "file://localhost:80/x"},
        {"file:///C:/Users/a.mp4", "file:///C:/Users/a.mp4"},
        {"file:relative", "<none>"},
        {"file://user@host/x", "<none>"},
        {"file:///a b", "<none>"},
        {"data:,x", "data:,x"},
        {"DATA:text/plain,a#b", "data:text/plain,a#b"},
        {"ftp://example.com/x", "<none>"},
        {"https://Example.com/x", "https://example.com/x"},
    };
    for (const auto &c : parse_cases) {
        std::optional<mmrl::Url> u = mmrl::parse_media_url(c.first);
        expect(std::string("parse_media_url ") + c.first, c.second, u ? u->str() : "<none>");
    }
    expect("parse_http_url stays http(s)", "<none>", mmrl::parse_http_url("file:///tmp/a.mp4") ? "file" : "<none>");

    /* Resolving: a local playlist names files beside it; a web page may not name local files. */
    const char *const resolve_cases[][3] = {
        {"file:///tmp/list/a.m3u8", "seg1.ts", "file:///tmp/list/seg1.ts"},
        {"file:///tmp/list/a.m3u8", "../up.ts?x=1", "file:///tmp/up.ts?x=1"},
        {"file:///tmp/list/a.m3u8", "/root.ts", "file:///root.ts"},
        {"file://localhost/tmp/a.m3u8", "b.ts", "file://localhost/tmp/b.ts"},
        {"file:///tmp/a.m3u8", "https://cdn.example/b.ts", "https://cdn.example/b.ts"},
        {"file:///tmp/a.m3u8", "file:///etc/b.ts", "file:///etc/b.ts"},
        {"file:///tmp/a.m3u8", "data:,x", "<none>"},
        {"https://example.com/a.m3u8", "file:///etc/passwd", "<none>"},
        {"https://example.com/a.m3u8", "data:,x", "<none>"},
        {"data:video/mp4,abc", "data:video/mp4,abc", "data:video/mp4,abc"},
        {"data:video/mp4,abc", "other.mp4", "<none>"},
    };
    for (const auto &c : resolve_cases) {
        std::optional<std::string> r = mmrl::resolve_url(c[0], c[1]);
        expect(std::string("resolve_url ") + c[0] + " " + c[1], c[2], r ? *r : "<none>");
    }

    /* Not local: left to the transport. */
    mmrl::Fetcher fetcher;
    mmrl_fetch_sink sink;
    mmrl_status status = MMRL_OK;
    expect("https is not local", "no", mmrl::fetch_local_url(fetcher, "https://example.com/", sink, status) ? "yes" : "no");

    /* A writer gets the bytes, as a download does. */
    std::string written;
    sink.writer = [&](const void *data, std::size_t size) {
        written.append(static_cast<const char *>(data), size);
        return MMRL_OK;
    };
    mmrl::fetch_local_url(fetcher, "data:;base64,aGVsbG8=", sink, status);
    expect("data: to a writer", "hello", status == MMRL_OK ? written : sink.error);

    /* A body past max_bytes is cut and marked, as the transports do. */
    mmrl_fetch_sink small;
    small.max_bytes = 2;
    mmrl::fetch_local_url(fetcher, "data:,hello", small, status);
    expect("data: past max_bytes", "he limit", small.body + (small.overflow && status == MMRL_ERR_LIMIT ? " limit" : " no limit"));
}

}  // namespace

int main() {
    /* The cases were written with Python's own table alone, so they do not depend on this system's. */
    mmrl::use_system_mime_types(false);
    run_vectors();
    run_urls();
    if (failures) {
        std::fprintf(stderr, "%d of %d check(s) failed\n", failures, checked);
        return 1;
    }
    std::printf("all %d local URL checks passed\n", checked);
    return 0;
}
