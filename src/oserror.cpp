/* File errors worded as Python's, for yt-dlp's messages. */
#include <cerrno>
#include <cstring>
#include <mutex>

#include "fileutil.hpp"
#include "outtmpl.hpp"

namespace mmrl {

namespace fs = std::filesystem;

FileError os_error(int err, const std::string &name, const std::string *to) {
    static std::mutex m; /* strerror's buffer is shared. */
    std::string text;
    {
        std::lock_guard<std::mutex> lock(m);
        text = std::strerror(err);
    }
    text = "[Errno " + std::to_string(err) + "] " + text + ": " + python_repr(Value::string(name));
    if (to) text += " -> " + python_repr(Value::string(*to));
    return {err, text};
}

int errno_of(const std::error_code &ec) {
    if (ec.category() == std::generic_category()) return ec.value();
    int err = ec.default_error_condition().value();
    return err ? err : EIO;
}

std::optional<std::string> make_parent_dirs(const std::string &filename) {
#ifdef _WIN32
    const char *separators = "/\\";
#else
    const char *separators = "/";
#endif
    std::size_t cut = filename.find_last_of(separators);
    if (cut == std::string::npos || cut == 0) return std::nullopt;
    const std::string dir = filename.substr(0, cut);
    std::error_code ec;
    if (fs::is_directory(path_from_utf8(dir), ec)) return std::nullopt;
    for (std::size_t at = 0;;) {
        std::size_t next = dir.find_first_of(separators, at);
        std::string part = dir.substr(0, next);
        bool root = part.empty() || (part.size() == 2 && part[1] == ':');
        if (!root && !fs::is_directory(path_from_utf8(part), ec)) {
            fs::create_directory(path_from_utf8(part), ec);
            if (ec && !fs::is_directory(path_from_utf8(part))) return os_error(errno_of(ec), part).text;
        }
        if (next == std::string::npos) return std::nullopt;
        at = next + 1;
    }
}

}  // namespace mmrl
