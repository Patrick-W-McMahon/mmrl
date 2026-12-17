#ifndef MMRL_MATCH_FILTER_HPP
#define MMRL_MATCH_FILTER_HPP

/*
 * The --match-filters language: "like_count>100 & !is_live", with yt-dlp's
 * operators, number units and quoting.
 */

#include "internal.hpp"
#include "value.hpp"

#include <optional>
#include <set>
#include <string>

namespace mmrl {

/* Fields that may be missing: a condition on a missing one passes. */
struct MatchIncomplete {
    bool all = false;
    std::set<std::string> keys;
    bool has(const std::string &k) const { return all || keys.count(k) != 0; }
};

/* A comparison yt-dlp itself would fail on, such as a number compared with
   text by "<". yt-dlp lets an entry that is not fully known yet through. */
class MatchTypeError : public Error {
public:
    explicit MatchTypeError(const std::string &message) : Error(MMRL_ERR_INVALID_ARGUMENT, message) {}
};

/* yt-dlp's parse_filesize: "1.5MiB", "10 kB", "3GB". */
std::optional<double> parse_filesize(const std::string &s);

/* match_str: whether info passes filter. Throws Error ("Invalid filter part
   'x'", "Operator *= only supports string values!") or MatchTypeError. */
bool match_str(const std::string &filter, const Value &info, const MatchIncomplete &incomplete = {});

}  // namespace mmrl

#endif
