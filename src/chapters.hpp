/*
 * Chapters and SponsorBlock: yt-dlp's --remove-chapters, --sponsorblock-mark,
 * --sponsorblock-remove and --sponsorblock-chapter-title, the SponsorBlock
 * query and its segments, and the way ModifyChapters cuts and renames
 * chapters.
 */
#ifndef MMRL_CHAPTERS_HPP
#define MMRL_CHAPTERS_HPP

#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "value.hpp"

namespace mmrl {

/* SponsorBlockPP.CATEGORIES, in yt-dlp's order, with their names. */
struct SponsorCategory {
    const char *key;
    const char *name;
};
extern const SponsorCategory kSponsorCategories[11];
bool sponsor_category_skippable(const std::string &key); /* Not poi_highlight or chapter. */
std::string sponsor_category_name(const std::string &key);

/*
 * Adds one --sponsorblock-mark (remove false) or --sponsorblock-remove value
 * ("all,-preview") to set, as yt-dlp's option parser does. Throws
 * Error(MMRL_ERR_INVALID_ARGUMENT) with yt-dlp's message.
 */
void add_sponsorblock_categories(std::vector<std::string> &set, const std::string &value, bool remove);
/* The categories in yt-dlp's order. */
std::vector<std::string> sorted_sponsor_categories(const std::vector<std::string> &set);

/* --remove-chapters: regexes, and "*start-end" time ranges (end may be infinite). */
struct RemoveChapters {
    std::vector<std::string> patterns;
    std::vector<std::pair<double, double>> ranges;
};
/* Adds one --remove-chapters value. Throws Error(MMRL_ERR_INVALID_ARGUMENT) with yt-dlp's message. */
void add_remove_chapters(RemoveChapters &out, const std::string &value);

/* SHA-256 of bytes, as lower-case hex. */
std::string sha256_hex(const std::string &bytes);

/* The skipSegments URL SponsorBlockPP asks for. api is --sponsorblock-api. */
std::string sponsorblock_url(const std::string &api, const std::string &video_id, const std::vector<std::string> &categories);

enum class ChapterLog { Info, Warning, Debug };
using ChapterLogger = std::function<void(ChapterLog, const std::string &)>;

/*
 * SponsorBlockPP._get_sponsor_chapters: the API's segments for one video
 * (the "segments" array of its entry) as chapters, with the messages
 * yt-dlp prints. duration is the video's, if known.
 */
Value sponsor_chapters(const Value &segments, const Value *duration, const ChapterLogger &log);

/* What ModifyChaptersPP removes. */
struct ChapterRemoval {
    std::vector<std::string> patterns;               /* --remove-chapters regexes. */
    std::vector<std::string> sponsor_categories;     /* --sponsorblock-remove. */
    std::vector<std::pair<double, double>> ranges;   /* --remove-chapters "*start-end". */
    std::string chapter_title = "[SponsorBlock]: %(category_names)l"; /* --sponsorblock-chapter-title */
    std::string na_placeholder = "NA";
};

/* Marks what to remove (_mark_chapters_to_remove) and returns the chapters and the SponsorBlock chapters with marks. */
struct MarkedChapters {
    Value chapters = Value::array();
    Value sponsors = Value::array();
};
MarkedChapters mark_chapters_to_remove(const ChapterRemoval &r, const Value &chapters, const Value &sponsors,
                                       const ChapterLogger &log);

/* _remove_marked_arrange_sponsors and _remove_tiny_rename_sponsors: the new chapters and the cuts, merged. */
struct ArrangedChapters {
    Value chapters = Value::array();
    std::vector<std::pair<Value, Value>> cuts; /* start_time and end_time, as yt-dlp's numbers. */
};
ArrangedChapters arrange_chapters(const ChapterRemoval &r, const Value &marked_chapters, const Value &marked_sponsors);

/* _make_concat_opts: the concat demuxer's inpoint and outpoint for each part kept. */
std::vector<Value> make_concat_opts(const std::vector<std::pair<Value, Value>> &cuts, double duration);

}  // namespace mmrl

#endif
