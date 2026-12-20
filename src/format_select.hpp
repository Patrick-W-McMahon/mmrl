/*
 * Format sorting and selection, following yt-dlp's -S sort keys and -f
 * selector language. Formats are yt-dlp format dictionaries (the values
 * mmrl_result_json writes under "formats").
 */
#ifndef MMRL_FORMAT_SELECT_HPP
#define MMRL_FORMAT_SELECT_HPP

#include <cstddef>
#include <functional>
#include <string>
#include <vector>

#include "value.hpp"

namespace mmrl {

/* One format and the media candidate it came from. */
struct FormatEntry {
    Value format;
    std::size_t candidate = 0;
};

struct SortOptions {
    std::vector<std::string> fields; /* -S items, in order. */
    std::vector<std::string> extractor_fields; /* The result's _format_sort_fields, after the -S items. */
    bool prefer_free = false;        /* --prefer-free-formats */
    bool force = false;              /* --format-sort-force */
};

/* Splits a -S string at commas. */
std::vector<std::string> split_sort_string(const std::string &sort);

/*
 * Fills in what yt-dlp's sorter derives: video_ext, audio_ext, and missing
 * vbr, abr and tbr.
 */
void prepare_format(Value &format);

/*
 * Sorts formats worst first, as yt-dlp does, keeping the original order
 * among equals. Throws Error(MMRL_ERR_INVALID_ARGUMENT) for a bad sort item.
 */
void sort_formats(std::vector<FormatEntry> &formats, const SortOptions &options);

/*
 * yt-dlp's FormatSorter.print_verbose_info, without "[debug] ": the user's and
 * the extractor's sort orders, when given, then "Formats sorted by: ...".
 * Throws as sort_formats does.
 */
std::vector<std::string> sort_debug_lines(const SortOptions &options);

struct SelectOptions {
    bool allow_multiple_video = false; /* --video-multistreams */
    bool allow_multiple_audio = false; /* --audio-multistreams */
    bool prefer_free = false;          /* Picks webm, then mkv, for merges when merge_output is empty. */
    std::vector<std::string> merge_output; /* --merge-output-format, split at "/". */
    /* --check-formats: which formats are tested before they are picked, and the test (true: it works; called once a format). */
    enum class Check { Default, Selected, None } check = Check::Default;
    std::function<bool(std::size_t)> test;
};

/* One thing to download: a format, or several merged into one file. */
struct Selected {
    Value format;                      /* The format dictionary; a merge carries requested_formats. */
    std::vector<std::size_t> streams;  /* Indexes into the sorted formats, one per stream. */
};

/*
 * Evaluates a -f selector against formats sorted worst first. Returns what
 * to download, in order. Throws Error(MMRL_ERR_INVALID_ARGUMENT) for a bad
 * selector. Formats with has_drm are never selected.
 */
std::vector<Selected> select_formats(const std::vector<FormatEntry> &sorted, const std::string &spec,
                                     const SelectOptions &options);

/* yt-dlp's container choice for merging these formats (get_compatible_ext). */
std::string compatible_ext(const std::vector<const Value *> &formats, const std::vector<std::string> &preferences);

}  // namespace mmrl

#endif
