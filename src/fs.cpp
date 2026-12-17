#include "internal.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <system_error>

namespace fs = std::filesystem;

namespace mmrl {
namespace {

fs::path path_from_utf8(const std::string &utf8) {
#if defined(__cpp_char8_t)
    return fs::path(std::u8string(utf8.begin(), utf8.end()));
#else
    return fs::u8path(utf8);
#endif
}

std::string path_to_utf8(const fs::path &path) {
    auto s = path.u8string();
    return std::string(s.begin(), s.end());
}

bool has_lua_extension(const fs::path &path) {
    std::string ext = path_to_utf8(path.extension());
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext == ".lua";
}

}  // namespace

std::vector<SourceFile> read_adapter_dir(const std::string &dir_utf8) {
    fs::path dir = path_from_utf8(dir_utf8);
    if (!dir.is_absolute()) {
        throw Error(MMRL_ERR_INVALID_ARGUMENT, "adapter_dir must be an absolute path");
    }

    std::error_code ec;
    if (!fs::is_directory(dir, ec)) {
        throw Error(MMRL_ERR_IO, "adapter_dir is not a readable directory: " + dir_utf8);
    }

    std::vector<fs::path> paths;
    fs::directory_iterator it(dir, ec);
    if (ec) throw Error(MMRL_ERR_IO, "cannot list adapter_dir: " + ec.message());
    for (; it != fs::directory_iterator(); it.increment(ec)) {
        if (ec) throw Error(MMRL_ERR_IO, "cannot list adapter_dir: " + ec.message());
        const fs::path &p = it->path();
        std::error_code type_ec;
        if (it->is_regular_file(type_ec) && has_lua_extension(p)) paths.push_back(p);
    }
    std::sort(paths.begin(), paths.end(), [](const fs::path &a, const fs::path &b) {
        return path_to_utf8(a.filename()) < path_to_utf8(b.filename());
    });

    std::vector<SourceFile> files;
    for (const fs::path &p : paths) {
        SourceFile file;
        file.name = path_to_utf8(p.filename());
        std::error_code size_ec;
        auto size = fs::file_size(p, size_ec);
        if (size_ec) throw Error(MMRL_ERR_IO, "cannot read adapter " + file.name);
        if (size > kMaxAdapterFileBytes) {
            throw Error(MMRL_ERR_LIMIT, "adapter " + file.name + " is larger than 4 MiB");
        }
        std::ifstream in(p, std::ios::binary);
        if (!in) throw Error(MMRL_ERR_IO, "cannot open adapter " + file.name);
        file.contents.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        if (in.bad()) throw Error(MMRL_ERR_IO, "cannot read adapter " + file.name);
        files.push_back(std::move(file));
    }
    return files;
}

}  // namespace mmrl
