/*
 * The tables that `mmrl -F`, `--list-thumbnails` and `--list-subs` print,
 * laid out and colored as yt-dlp lays them out.
 */
#ifndef MMRL_CLI_LISTING_HPP
#define MMRL_CLI_LISTING_HPP

#include "style.hpp"
#include "value.hpp"

#include <optional>
#include <string>
#include <vector>

namespace mmrl::cli {

/* One table: text after a tab is right aligned in its column. With hide_empty, columns empty in every row go. */
std::string render_table(const std::vector<std::string> &header, const std::vector<std::vector<std::string>> &rows,
                         const std::string &delim = "", int extra_gap = 0, bool hide_empty = false);

/* How a table is written: the colors of standard output, and table is false for --list-formats-old. */
struct ListStyle {
    TextStyle out;
    bool table = true;
};

/* The format table for a video's info, or nullopt when it has no formats. */
std::optional<std::string> render_formats_table(const Value &info, const ListStyle &style);
std::optional<std::string> render_thumbnails_table(const Value &info, const ListStyle &style);
/* subtitles is a language -> tracks object, such as info["subtitles"]. */
std::optional<std::string> render_subtitles_table(const Value *subtitles, const ListStyle &style);

/* yt-dlp's format_resolution. */
std::string format_resolution(const Value &format, const std::string &fallback = "unknown");

} // namespace mmrl::cli

#endif
