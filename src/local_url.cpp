/*
 * file: and data: URLs, answered without a transport, as urllib's FileHandler
 * and DataHandler answer them for yt-dlp. data: URLs always work; file: URLs
 * only with --enable-file-urls (Fetcher::enable_file_urls).
 */
#include "crypto.hpp"
#include "fileutil.hpp"
#include "internal.hpp"

#include <cerrno>
#include <cstdio>
#include <ctime>
#include <cctype>
#include <fstream>
#include <map>
#include <utility>
#include <vector>

#include <sys/stat.h>
#include <sys/types.h>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace mmrl {
namespace {

#include "mime_types.inc"

#ifdef _WIN32
std::string utf8_of(const std::wstring &w) {
    if (w.empty()) return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<std::size_t>(n > 0 ? n : 0), '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), &out[0], n, nullptr, nullptr);
    return out;
}
#endif

char lower_char(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

std::string lower(std::string s) {
    for (char &c : s) c = lower_char(c);
    return s;
}

int hex_value(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    c = lower_char(c);
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

/* urllib.parse.unquote_to_bytes: a "%" not followed by two hex digits stays as it is. */
std::string unquote_to_bytes(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size()) {
            int hi = hex_value(s[i + 1]), lo = hex_value(s[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out += static_cast<char>(hi * 16 + lo);
                i += 2;
                continue;
            }
        }
        out += s[i];
    }
    return out;
}

/* posixpath.splitext: the suffix from the last dot of the last component, unless only dots come before it. */
std::pair<std::string, std::string> splitext(const std::string &path) {
    std::size_t slash = path.rfind('/');
#ifdef _WIN32
    std::size_t back = path.find_last_of("\\:");
    if (back != std::string::npos && (slash == std::string::npos || back > slash)) slash = back;
#endif
    std::size_t start = slash == std::string::npos ? 0 : slash + 1;
    std::size_t dot = path.rfind('.');
    if (dot == std::string::npos || dot < start) return {path, ""};
    for (std::size_t i = start; i < dot; ++i) {
        if (path[i] != '.') return {path.substr(0, dot), path.substr(dot)};
    }
    return {path, ""};
}

bool g_system_types = true;

/* mimetypes.init(): Python's own table, then the Windows registry's "Content Type" values, then each
   mime.types file in mimetypes.knownfiles, each replacing what came before. Read once. */
const std::map<std::string, std::string> &type_table() {
    static const std::map<std::string, std::string> table = [] {
        std::map<std::string, std::string> t;
        for (const auto &e : kTypes) t[e.first] = e.second;
        if (!g_system_types) return t;
#ifdef _WIN32
        wchar_t name[256];
        for (DWORD i = 0;; ++i) {
            DWORD len = sizeof name / sizeof name[0];
            const LONG rc = RegEnumKeyExW(HKEY_CLASSES_ROOT, i, name, &len, nullptr, nullptr, nullptr, nullptr);
            if (rc == ERROR_MORE_DATA) continue;
            if (rc != ERROR_SUCCESS) break;
            if (len == 0 || name[0] != L'.') continue;
            wchar_t value[512];
            DWORD bytes = sizeof value;
            if (RegGetValueW(HKEY_CLASSES_ROOT, name, L"Content Type", RRF_RT_REG_SZ | RRF_NOEXPAND, nullptr, value, &bytes) !=
                ERROR_SUCCESS) {
                continue;
            }
            const std::string ext = utf8_of(std::wstring(name, len)), type = utf8_of(value);
            if (!type.empty()) t[ext] = type;
        }
#endif
        static const char *const kKnownFiles[] = {
            "/etc/mime.types", "/etc/httpd/mime.types", "/etc/httpd/conf/mime.types", "/etc/apache/mime.types",
            "/etc/apache2/mime.types", "/usr/local/etc/httpd/conf/mime.types", "/usr/local/lib/netscape/mime.types",
            "/usr/local/etc/httpd/conf/mime.types", "/usr/local/etc/mime.types",
        };
        for (const char *file : kKnownFiles) {
            std::error_code ec;
            if (!std::filesystem::is_regular_file(file, ec)) continue;
            std::ifstream in(file, std::ios::binary);
            std::string line;
            /* MimeTypes.readfp: the first word is the type, the rest its suffixes, up to a word that starts with "#". */
            while (std::getline(in, line)) {
                std::vector<std::string> words;
                std::size_t i = 0;
                while (i < line.size()) {
                    while (i < line.size() && std::isspace(static_cast<unsigned char>(line[i]))) ++i;
                    std::size_t start = i;
                    while (i < line.size() && !std::isspace(static_cast<unsigned char>(line[i]))) ++i;
                    if (i > start) words.push_back(line.substr(start, i - start));
                }
                for (std::size_t w = 0; w < words.size(); ++w) {
                    if (words[w][0] == '#') {
                        words.resize(w);
                        break;
                    }
                }
                for (std::size_t w = 1; w < words.size(); ++w) t["." + words[w]] = words[0];
            }
        }
        return t;
    }();
    return table;
}

/* mimetypes.guess_type(path)[0], as FileHandler names a file's type. */
std::optional<std::string> guess_type(const std::string &path) {
    auto [base, ext] = splitext(path);
    for (;;) {
        const std::string key = lower(ext);
        const char *full = nullptr;
        for (const auto &s : kSuffixes) {
            if (key == s.first) full = s.second;
        }
        if (!full) break;
        std::tie(base, ext) = splitext(base + full);
    }
    for (const char *e : kEncodings) {
        if (ext == e) {
            std::tie(base, ext) = splitext(base);
            break;
        }
    }
    const std::map<std::string, std::string> &table = type_table();
    auto found = table.find(lower(ext));
    if (found != table.end()) return found->second;
    return std::nullopt;
}

/* email.utils.formatdate(seconds, usegmt=True). */
std::string http_date(std::time_t when) {
    std::tm tm{};
#ifdef _WIN32
    gmtime_s(&tm, &when);
#else
    gmtime_r(&when, &tm);
#endif
    static const char *const kDays[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    static const char *const kMonths[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                          "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    char buf[40];
    std::snprintf(buf, sizeof buf, "%s, %02d %s %04d %02d:%02d:%02d GMT", kDays[tm.tm_wday], tm.tm_mday,
                  kMonths[tm.tm_mon], tm.tm_year + 1900, tm.tm_hour, tm.tm_min, tm.tm_sec);
    return buf;
}

mmrl_status fail(mmrl_fetch_sink &sink, const std::string &message) {
    mmrl_fetch_sink_set_error(&sink, message.c_str());
    return MMRL_ERR_FETCH;
}

void add_header(mmrl_fetch_sink &sink, const char *name, const std::string &value) {
    sink.headers.emplace_back(name, value);
}

mmrl_status write_all(mmrl_fetch_sink &sink, const char *data, std::size_t size) {
    mmrl_status status = mmrl_fetch_sink_write(&sink, data, size);
    /* A body past max_bytes is kept up to it and marked, as the transports do. */
    if (status == MMRL_ERR_LIMIT && sink.overflow) return MMRL_ERR_LIMIT;
    return status;
}

/* DataHandler.data_open. */
mmrl_status fetch_data(const Url &url, mmrl_fetch_sink &sink) {
    const std::string &rest = url.path;
    std::size_t comma = rest.find(',');
    if (comma == std::string::npos) return fail(sink, "not enough values to unpack (expected 2, got 1)");
    std::string mediatype = rest.substr(0, comma);
    std::string data = unquote_to_bytes(std::string_view(rest).substr(comma + 1));
    const std::string suffix = ";base64";
    if (mediatype.size() >= suffix.size() && mediatype.compare(mediatype.size() - suffix.size(), suffix.size(), suffix) == 0) {
        try {
            data = python_b64decode(data);
        } catch (const Base64Error &e) {
            return fail(sink, e.what());
        }
        mediatype.resize(mediatype.size() - suffix.size());
    }
    if (mediatype.empty()) mediatype = "text/plain;charset=US-ASCII";
    sink.status = 200;
    add_header(sink, "Content-type", mediatype);
    add_header(sink, "Content-length", std::to_string(data.size()));
    return write_all(sink, data.data(), data.size());
}

/* nturl2path.url2pathname on Windows, unquote elsewhere. */
std::string local_path(const std::string &selector) {
    std::string path = unquote_to_bytes(selector);
#ifdef _WIN32
    if (path.size() >= 3 && path[0] == '/' && ((path[1] >= 'a' && path[1] <= 'z') || (path[1] >= 'A' && path[1] <= 'Z')) &&
        (path[2] == ':' || path[2] == '|')) {
        path = path.substr(1);
        path[1] = ':';
    }
    for (char &c : path) {
        if (c == '/') c = '\\';
    }
#endif
    return path;
}

bool local_host(const std::string &host) {
    if (host.empty() || host == "localhost") return true;
    if (host.find(':') != std::string::npos) return false; /* A port: urllib takes it as another host. */
    return host == "127.0.0.1";
}

/* FileHandler.open_local_file. */
mmrl_status fetch_file(const Url &url, mmrl_fetch_sink &sink) {
    const std::string selector = url.path + (url.has_query ? "?" + url.query : std::string());
    const std::string path = local_path(selector);
    const std::filesystem::path fs_path = path_from_utf8(path);
#ifdef _WIN32
    struct _stat64 st;
    if (_wstat64(fs_path.c_str(), &st) != 0) return fail(sink, os_error(errno ? errno : ENOENT, path).text);
    const bool directory = (st.st_mode & _S_IFMT) == _S_IFDIR;
#else
    struct stat st;
    if (::stat(fs_path.c_str(), &st) != 0) return fail(sink, os_error(errno ? errno : ENOENT, path).text);
    const bool directory = S_ISDIR(st.st_mode);
#endif
    if (!local_host(url.host)) return fail(sink, "<urlopen error file not on local host>");
    if (directory) {
#ifdef _WIN32
        return fail(sink, os_error(EACCES, path).text);
#else
        return fail(sink, os_error(EISDIR, path).text);
#endif
    }

#ifdef _WIN32
    std::FILE *file = _wfopen(fs_path.c_str(), L"rb");
#else
    std::FILE *file = std::fopen(fs_path.c_str(), "rb");
#endif
    if (!file) return fail(sink, os_error(errno ? errno : EIO, path).text);
    struct Closer {
        std::FILE *f;
        ~Closer() { std::fclose(f); }
    } closer{file};

    sink.status = 200;
    add_header(sink, "Content-type", guess_type(selector).value_or("text/plain"));
    add_header(sink, "Content-length", std::to_string(static_cast<unsigned long long>(st.st_size)));
    add_header(sink, "Last-modified", http_date(static_cast<std::time_t>(st.st_mtime)));
    char buf[65536];
    for (;;) {
        const std::size_t got = std::fread(buf, 1, sizeof buf, file);
        if (got) {
            mmrl_status status = write_all(sink, buf, got);
            if (status != MMRL_OK) return status;
        }
        if (got < sizeof buf) {
            if (std::ferror(file)) return fail(sink, os_error(EIO, path).text);
            return MMRL_OK;
        }
    }
}

}  // namespace

void use_system_mime_types(bool use) { g_system_types = use; }

bool fetch_local_url(const Fetcher &fetcher, const std::string &url_text, mmrl_fetch_sink &sink, mmrl_status &status) {
    if (!is_local_url(url_text)) return false;
    std::optional<Url> url = parse_media_url(url_text);
    if (!url) {
        status = fail(sink, "not a valid URL: " + url_text);
        return true;
    }
    sink.body.clear();
    sink.headers.clear();
    sink.error.clear();
    sink.overflow = false;
    sink.write_status = MMRL_OK;
    Url shown = *url;
    shown.has_fragment = false; /* Never part of the request, as urllib's Request drops it. */
    shown.fragment.clear();
    sink.final_url = shown.str();
    if (url->scheme == "data") {
        status = fetch_data(*url, sink);
    } else if (!fetcher.enable_file_urls) {
        status = fail(sink, "file:// URLs are disabled by default in mmrl for security reasons. "
                            "Use --enable-file-urls to enable at your own risk.");
    } else {
        status = fetch_file(*url, sink);
    }
    return true;
}

}  // namespace mmrl
