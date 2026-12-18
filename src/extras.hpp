/*
 * The files yt-dlp writes beside a video: subtitles, thumbnails, the
 * description, the info JSON and internet shortcuts, and the subtitle
 * choice (process_subtitles) that decides which subtitles those are.
 */
#ifndef MMRL_EXTRAS_HPP
#define MMRL_EXTRAS_HPP

#include "outtmpl.hpp"
#include "value.hpp"

#include <functional>
#include <map>
#include <optional>
#include <utility>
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

/* How file names are made: -o TYPE:TEMPLATE and -P TYPE:PATH. */
struct OutputNaming {
    std::map<std::string, std::string> templates; /* "default" and per type: "subtitle", "infojson", ... */
    std::string home;                              /* -P home. */
    std::map<std::string, std::string> paths;      /* -P TYPE:PATH, such as "temp" or "subtitle". */
    TemplateOptions template_options;
    bool windows = false;                          /* sanitize_path's Windows rules. */
    unsigned int trim_file_name = 0;               /* --trim-filenames: characters before the extension. 0: no limit. */
};

/* The output types yt-dlp knows (OUTTMPL_TYPES and "temp"); true for name. */
bool is_output_type(const std::string &name);

/*
 * yt-dlp's prepare_filename(info, type): type "" is the video. The typed
 * file names get their forced extensions (".description", ".info.json").
 * Returns "" when the type's template gives an empty name.
 */
std::string prepare_output_filename(const Value &info, const std::string &type, const OutputNaming &naming);

/* yt-dlp's timeconvert: an RFC 2822 date (a Last-Modified header) as seconds since 1970, or nothing. */
std::optional<long long> parse_rfc2822_time(const std::string &text);

/* yt-dlp's iri_to_uri for http(s) links: nullopt when yt-dlp would refuse the URL. */
std::optional<std::string> iri_to_uri(const std::string &iri);

/* Python's urllib.parse.quote_plus. */
std::string quote_plus(const std::string &s, const std::string &safe);

/* RFC 3492 punycode of one label (no "xn--"); nullopt for bad UTF-8. */
std::optional<std::string> punycode_encode(const std::string &utf8);

/*
 * yt-dlp's sanitize_info for the info JSON: sets epoch, _type and _version
 * when missing and, when clean, drops nulls, "__" keys and the private keys.
 */
Value sanitize_info(Value info, bool clean, long long epoch, const std::string &version);

/*
 * Writes info as the info JSON at path, as yt-dlp's write_json_file of
 * sanitize_info: epoch, _type and _version are set on info itself when
 * missing. Throws Error (MMRL_ERR_IO) with error_message.
 */
void write_info_json_file(Value &info, const std::string &path, bool clean, long long epoch, const std::string &version,
                          const std::string &error_message);

/* A fetched extra file: status 0 when the request failed before any answer. */
struct ExtraResponse {
    int status = 0;
    std::string body;
    std::string error; /* Why the request failed, when status is 0. */
    bool written = false; /* The body went straight to the file. */
};
using ExtraFetcher = std::function<ExtraResponse(const std::string &url, const Value *http_headers)>;

enum class Overwrites { Default, Force, Never }; /* yt-dlp's overwrites: unset, True, False. */

struct ExtraFilesOptions {
    bool write_description = false;    /* --write-description */
    bool write_info_json = false;      /* --write-info-json */
    bool clean_info_json = true;       /* --no-clean-info-json turns it off. */
    bool write_thumbnail = false;      /* --write-thumbnail */
    bool write_all_thumbnails = false; /* --write-all-thumbnails */
    bool write_subs = false;           /* --write-subs or --write-auto-subs */
    bool write_url_link = false;       /* --write-url-link */
    bool write_webloc_link = false;    /* --write-webloc-link */
    bool write_desktop_link = false;   /* --write-desktop-link */
    Overwrites overwrites = Overwrites::Default;
    double sleep_subtitles = 0; /* --sleep-subtitles: seconds before each subtitle that is downloaded. */
    long long epoch = 0;
    std::string version; /* MMRL's version, for the info JSON's _version. */
    /* yt-dlp's prepare_filename(info, type): the path, or "" when its template is empty. */
    std::function<std::string(const std::string &type)> output_path;
    /* yt-dlp downloads subtitles with its downloader: to the file, with progress. Unset: fetch them. */
    std::function<ExtraResponse(const std::string &url, const Value *http_headers, const std::string &filename)>
        download_subtitle;
};

struct ExtraFiles {
    std::vector<std::pair<std::string, std::string>> files_to_move; /* Written beside the video -> where they belong. */
};

/*
 * The files yt-dlp's process_info writes before the download: the
 * description, subtitles, thumbnails, the info JSON and internet
 * shortcuts, in that order. info is updated as yt-dlp updates it
 * ("format", filepaths, thumbnails that do not exist). full_filename is
 * where the video belongs and temp_filename where it is downloaded. Throws Error when yt-dlp would stop.
 */
ExtraFiles write_extra_files(Value &info, const std::string &full_filename, const std::string &temp_filename, const ExtraFilesOptions &options,
                             const ExtraFetcher &fetch, const ExtrasLogger &log);

/*
 * The files yt-dlp's process_playlist writes before the entries: the
 * playlist's info JSON, description and thumbnails, named by the
 * pl_infojson, pl_description and pl_thumbnail templates. Returns whether
 * the info JSON was written (not skipped or already there). Throws Error.
 */
bool write_playlist_files(Value &info, const ExtraFilesOptions &options, const ExtraFetcher &fetch,
                          const ExtrasLogger &log);

/* The "updated playlist" info JSON written over the first once the entries are done. */
void rewrite_playlist_info_json(Value &info, const ExtraFilesOptions &options, const ExtrasLogger &log);

/*
 * yt-dlp's MoveFilesAfterDownloadPP: moves files_to_move (and the video,
 * when downloaded) to where they belong, logging as "[MoveFiles]".
 * Returns the video's final path.
 */
std::string move_files_after_download(const std::string &filepath, const std::string &final_dir,
                                      std::vector<std::pair<std::string, std::string>> files_to_move, bool downloaded,
                                      Overwrites overwrites, const ExtrasLogger &log);

}  // namespace mmrl

#endif
