/* yt-dlp's Cache (cache.py), for mmrl.cache_load and mmrl.cache_store. */
#include "cache.hpp"

#include <cerrno>
#include <fstream>
#include <random>
#include <sstream>
#include <system_error>
#include <vector>

#include "fileutil.hpp"
#include "outtmpl.hpp"

namespace mmrl {

namespace fs = std::filesystem;

namespace {

#ifdef _WIN32
constexpr bool kWindows = true;
#else
constexpr bool kWindows = false;
#endif

bool is_sep(char c) { return c == '/' || (kWindows && c == '\\'); }

/* os.path.join of a root and a plain name (one with no separator and no drive). */
std::string join(const std::string &root, const std::string &name) {
    if (root.empty()) return name;
    if (is_sep(root.back())) return root + name;
    if (kWindows && root.size() == 2 && root[1] == ':') return root + name;
    return root + (kWindows ? "\\" : "/") + name;
}

/* os.path.dirname. */
std::string dirname_of(const std::string &path) {
    std::size_t cut = path.size();
    while (cut > 0 && !is_sep(path[cut - 1])) --cut;
    std::string head = path.substr(0, cut);
    /* Trailing separators go, unless the head is all separators. */
    std::size_t end = head.size();
    while (end > 0 && is_sep(head[end - 1])) --end;
    if (end == 0) return head;
    if (kWindows && end == 2 && head[1] == ':') return head;
    return head.substr(0, end);
}

/* urllib.parse.quote(key, safe='') with % as ",". */
std::string quote_key(const std::string &key) {
    static const char hex[] = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : key) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '.' ||
            c == '-' || c == '~') {
            out += static_cast<char>(c);
        } else {
            out += ',';
            out += hex[c >> 4];
            out += hex[c & 15];
        }
    }
    return out;
}

/* version_tuple: integers split on - and .; nullopt where a part is not a number (int() raises). */
std::optional<std::vector<long long>> version_tuple(const std::string &v) {
    std::vector<long long> out;
    std::string part;
    auto take = [&]() -> bool {
        /* int(): optional sign, digits, surrounding whitespace. */
        std::size_t a = part.find_first_not_of(" \t\n\r\f\v");
        std::size_t b = part.find_last_not_of(" \t\n\r\f\v");
        if (a == std::string::npos) return false;
        std::string s = part.substr(a, b - a + 1);
        std::size_t i = 0;
        bool neg = false;
        if (s[0] == '+' || s[0] == '-') {
            neg = s[0] == '-';
            i = 1;
        }
        if (i >= s.size()) return false;
        long long n = 0;
        for (; i < s.size(); ++i) {
            if (s[i] == '_' && i + 1 < s.size() && s[i - 1] >= '0' && s[i - 1] <= '9') continue;
            if (s[i] < '0' || s[i] > '9') return false;
            if (n < 100000000000000000LL) n = n * 10 + (s[i] - '0');
        }
        out.push_back(neg ? -n : n);
        return true;
    };
    for (char c : v) {
        if (c == '-' || c == '.') {
            if (!take()) return std::nullopt;
            part.clear();
        } else {
            part += c;
        }
    }
    if (!take()) return std::nullopt;
    return out;
}

bool python_truthy(const Value &v) {
    switch (v.type()) {
        case Value::Type::Null: return false;
        case Value::Type::Bool: return v.as_bool();
        case Value::Type::String: return !v.as_string().empty();
        case Value::Type::Array: return !v.items().empty();
        case Value::Type::Object: return !v.members().empty();
        default: return v.as_double() != 0;
    }
}

std::string file_size_text(const std::string &fn) {
    std::error_code ec;
    std::uintmax_t size = fs::file_size(path_from_utf8(fn), ec);
    if (ec) return os_error(errno_of(ec), fn).text;
    return std::to_string(size);
}

}  // namespace

bool valid_cache_section(const std::string &section) {
    std::string s = section;
    /* $ also matches before a final newline. */
    if (!s.empty() && s.back() == '\n') s.pop_back();
    if (s.empty()) return false;
    for (unsigned char c : s) {
        if (c >= 0x80) continue; /* \w takes letters of any script. */
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '-') continue;
        return false;
    }
    return true;
}

std::string cache_file_name(const std::string &root, const std::string &section, const std::string &key) {
    return join(join(root, section), quote_key(key) + ".json");
}

CacheLoad cache_load(const std::string &root, const std::string &section, const std::string &key,
                     const std::optional<std::string> &min_ver, const LogSink &log) {
    CacheLoad out;
    const std::string fn = cache_file_name(root, section, key);
    std::ifstream in(path_from_utf8(fn), std::ios::binary);
    if (!in) return out;
    std::error_code ec;
    if (fs::is_directory(path_from_utf8(fn), ec)) return out; /* open() raises IsADirectoryError, an OSError. */
    log(MMRL_LOG_DEBUG, "Loading " + section + "." + key + " from cache");
    std::stringstream ss;
    ss << in.rdbuf();
    std::string text = ss.str();
    auto failed = [&] {
        log(MMRL_LOG_WARNING, "Cache retrieval from " + fn + " failed (" + file_size_text(fn) + ")");
        return CacheLoad{};
    };
    if (text.size() >= 3 && text.compare(0, 3, "\xEF\xBB\xBF") == 0) return failed(); /* json.load refuses a BOM. */
    Value data;
    if (!read_json(text, data)) return failed();
    /* _validate: a file with no version is the data itself, as from before versions were kept. */
    const Value *version = data.is_object() ? data.find("mmrl_version") : nullptr;
    Value wrapped;
    const Value *holder = &data;
    if (!version || !python_truthy(*version)) {
        wrapped = Value::object();
        wrapped.set("data", data);
        holder = &wrapped;
    }
    if (min_ver) {
        const std::string version_text = holder == &wrapped ? std::string("0") : version->is_string() ? version->as_string() : std::string();
        if (holder != &wrapped && !version->is_string()) return failed();
        auto have = version_tuple(version_text);
        auto need = version_tuple(*min_ver);
        if (!have || !need) return failed();
        if (*have < *need) {
            log(MMRL_LOG_DEBUG, "Discarding old cache from version " + version_text + " (needs " + *min_ver + ")");
            out.kind = CacheLoad::Kind::Discarded;
            return out;
        }
    }
    const Value *payload = holder->find("data");
    if (!payload) return failed();
    out.kind = CacheLoad::Kind::Found;
    out.json = python_json(*payload, false);
    return out;
}

void cache_store(const std::string &root, const std::string &section, const std::string &key, const Value &data,
                 const LogSink &log) {
    const std::string fn = cache_file_name(root, section, key);
    auto warn = [&](const std::string &why) {
        log(MMRL_LOG_WARNING, "Writing cache to " + python_repr(Value::string(fn)) + " failed: " + why);
    };
    const std::string dir = dirname_of(fn);
    if (!dir.empty()) {
        std::error_code ec;
        fs::create_directories(path_from_utf8(dir), ec);
        if (ec && !fs::is_directory(path_from_utf8(dir))) return warn(os_error(errno_of(ec), dir).text);
    }
    log(MMRL_LOG_DEBUG, "Saving " + section + "." + key + " to cache");
    Value file = Value::object();
    file.set("mmrl_version", Value::string(MMRL_VERSION_STRING));
    file.set("data", data);
    const std::string text = python_json(file, false);
    std::random_device rd;
    static const char letters[] = "abcdefghijklmnopqrstuvwxyz0123456789_";
    std::string name;
    for (int i = 0; i < 8; ++i) name += letters[rd() % (sizeof letters - 1)];
    std::size_t cut = fn.size();
    while (cut > 0 && !is_sep(fn[cut - 1])) --cut;
    const std::string tmp = fn.substr(0, cut) + fn.substr(cut) + "." + name + ".tmp";
    {
        std::ofstream out(path_from_utf8(tmp), std::ios::binary | std::ios::trunc);
        if (!out) return warn(os_error(errno ? errno : EACCES, tmp).text);
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        out.close();
        if (!out) {
            std::error_code ec;
            fs::remove(path_from_utf8(tmp), ec);
            return warn(os_error(EIO, tmp).text);
        }
    }
    std::error_code ec;
    if (kWindows) fs::remove(path_from_utf8(fn), ec);
    ec.clear();
    fs::rename(path_from_utf8(tmp), path_from_utf8(fn), ec);
    if (ec) {
        std::error_code ignored;
        fs::remove(path_from_utf8(tmp), ignored);
        return warn(os_error(errno_of(ec), tmp, &fn).text);
    }
}

bool cache_remove(const std::string &root) {
    if (root.find("cache") == std::string::npos && root.find("tmp") == std::string::npos) {
        throw Error(MMRL_ERR_INVALID_ARGUMENT, "Not removing directory " + root + " - this does not look like a cache dir");
    }
    std::error_code ec;
    /* os.path.exists: false for a broken link or one that can't be checked. */
    if (!fs::exists(path_from_utf8(root.empty() ? std::string(".") : root), ec) || ec) return false;
    fs::remove_all(path_from_utf8(root), ec);
    if (ec) throw Error(MMRL_ERR_IO, os_error(errno_of(ec), root).text);
    return true;
}

}  // namespace mmrl
