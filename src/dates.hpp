#ifndef MMRL_DATES_HPP
#define MMRL_DATES_HPP

#include <optional>
#include <string>

/*
 * yt-dlp's date readers: unified_strdate, unified_timestamp and
 * parse_iso8601, with Python's strptime and email.utils.parsedate_tz
 * underneath. Each gives nothing where yt-dlp gives None, and also where
 * yt-dlp would stop with an error (a date outside years 1 to 9999).
 */
namespace mmrl {
namespace dates {

struct Civil {
    long long year = 1900, month = 1, day = 1, hour = 0, minute = 0, second = 0, microsecond = 0;
};

/* datetime.strptime for the directives yt-dlp's date formats use: %Y %y %m %B %b %d %H %I %M %S %f %%. */
std::optional<Civil> strptime(const std::string &text, const std::string &format);

/* email.utils.parsedate_tz: the fields as read, not checked, and the zone's offset in seconds if one was given. */
struct ParsedDate {
    long long year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0;
    std::optional<long long> offset;
};
std::optional<ParsedDate> parsedate_tz(const std::string &text);

/* Days from 1970-01-01 to the given day, months and days outside their ranges carried over. */
long long days_from_civil(long long year, long long month, long long day);

std::optional<std::string> unified_strdate(const std::string &text, bool day_first = true);
std::optional<long long> unified_timestamp(const std::string &text, bool day_first = true, double tz_offset_hours = 0);
/* timezone: seconds east of UTC to assume when the text names no zone; none means UTC. */
std::optional<long long> parse_iso8601(const std::string &text, const std::string &delimiter = "T",
                                       std::optional<double> timezone = std::nullopt);

}  // namespace dates
}  // namespace mmrl

#endif
