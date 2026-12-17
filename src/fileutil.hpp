/* UTF-8 paths on every system, and the few file operations post-processing needs. */
#ifndef MMRL_FILEUTIL_HPP
#define MMRL_FILEUTIL_HPP

#include <filesystem>
#include <string>
#include <system_error>

namespace mmrl {

inline std::filesystem::path path_from_utf8(const std::string &utf8) {
#if defined(__cpp_char8_t)
    return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
#else
    return std::filesystem::u8path(utf8);
#endif
}

inline std::string path_to_utf8(const std::filesystem::path &path) {
    auto s = path.u8string();
    return std::string(s.begin(), s.end());
}

inline bool file_exists(const std::string &path) {
    std::error_code ec;
    return !path.empty() && std::filesystem::exists(path_from_utf8(path), ec);
}

inline bool is_directory(const std::string &path) {
    std::error_code ec;
    return std::filesystem::is_directory(path_from_utf8(path), ec);
}

}  // namespace mmrl

#endif
