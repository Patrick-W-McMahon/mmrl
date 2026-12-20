/* yt-dlp's Cache: JSON files that adapters keep between runs (cache.py). */
#ifndef MMRL_CACHE_HPP
#define MMRL_CACHE_HPP

#include <optional>
#include <string>

#include "internal.hpp"
#include "value.hpp"

namespace mmrl {

/* Whether section is one yt-dlp's assert takes: ^[\w.-]+$. */
bool valid_cache_section(const std::string &section);

/* _get_cache_fn: os.path.join(root, section, quoted key + ".json"). */
std::string cache_file_name(const std::string &root, const std::string &section, const std::string &key);

struct CacheLoad {
    enum class Kind { Missing, Discarded, Found } kind = Kind::Missing;
    std::string json; /* Found: the stored data, as JSON text. */
};

/* Cache.load: Missing when the file can't be opened or can't be read (with yt-dlp's warning), Discarded when
   it is older than min_ver. */
CacheLoad cache_load(const std::string &root, const std::string &section, const std::string &key,
                     const std::optional<std::string> &min_ver, const LogSink &log);

/* Cache.store: written through a temporary file and renamed; a failure is a warning. */
void cache_store(const std::string &root, const std::string &section, const std::string &key, const Value &data,
                 const LogSink &log);

/* Cache.remove's checks and shutil.rmtree. Throws Error: MMRL_ERR_INVALID_ARGUMENT for a folder whose name
   holds neither "cache" nor "tmp", MMRL_ERR_IO for a failed delete. Returns whether the folder was there. */
bool cache_remove(const std::string &root);

}  // namespace mmrl

#endif
