/* UTF-8 paths on every system, and the few file operations post-processing needs. */
#ifndef MMRL_FILEUTIL_HPP
#define MMRL_FILEUTIL_HPP

#include <chrono>
#include <ctime>
#include <filesystem>
#include <optional>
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

/* os.utime(path, (now, seconds)): the modification time, in seconds since 1970. */
inline void set_file_mtime(const std::string &path, double seconds, std::error_code &ec) {
    using namespace std::chrono;
    const auto since = duration_cast<system_clock::duration>(duration<double>(seconds));
    const auto offset = std::filesystem::file_time_type::clock::now().time_since_epoch() -
                        duration_cast<std::filesystem::file_time_type::duration>(system_clock::now().time_since_epoch());
    const std::filesystem::file_time_type when(duration_cast<std::filesystem::file_time_type::duration>(since) + offset);
    std::filesystem::last_write_time(path_from_utf8(path), when, ec);
}

/* A failed file operation as Python's OSError prints it: "[Errno 13] Permission denied: 'name'". */
struct FileError {
    int err = 0;
    std::string text;
};

/* errno, with to (for a rename) shown as Python shows it: 'from' -> 'to'. */
FileError os_error(int err, const std::string &name, const std::string *to = nullptr);
/* The errno for an error code, on Windows too. */
int errno_of(const std::error_code &ec);
/*
 * os.makedirs of the folder that holds filename, if it is not there. The
 * error, as os_error gives it, names the folder that could not be made, as
 * the path was given.
 */
std::optional<std::string> make_parent_dirs(const std::string &filename);

}  // namespace mmrl

#endif
