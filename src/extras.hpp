/*
 * The files yt-dlp writes beside a video: subtitles, thumbnails, the
 * description, the info JSON and internet shortcuts, and the subtitle
 * choice (process_subtitles) that decides which subtitles those are.
 */
#ifndef MMRL_EXTRAS_HPP
#define MMRL_EXTRAS_HPP

#include "value.hpp"

#include <functional>
#include <string>
#include <vector>

namespace mmrl {

enum class ExtrasLevel { Info, Warning, Debug };
using ExtrasLogger = std::function<void(ExtrasLevel, const std::string &)>;

struct SubtitleOptions {
    bool write_subs = false;          /* --write-subs */
    bool write_auto_subs = false;     /* --write-auto-subs */
    bool all_subs = false;            /* --all-subs */
    std::vector<std::string> langs;   /* --sub-langs, split at commas */
    std::string format = "best";      /* --sub-format */
};

/* Splits a --sub-langs value as yt-dlp's option parser does: at commas, trimmed, empty parts dropped. */
std::vector<std::string> split_sub_langs(const std::string &value);

/*
 * yt-dlp's process_subtitles: lang -> the chosen subtitle, in order, or
 * null when no subtitles were asked for or none exist. Throws Error
 * (MMRL_ERR_INVALID_ARGUMENT) for a bad regular expression.
 */
Value select_subtitles(const std::string &video_id, const Value *subtitles, const Value *automatic_captions,
                       const SubtitleOptions &options, const ExtrasLogger &log);

}  // namespace mmrl

#endif
