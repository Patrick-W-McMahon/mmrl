/*
 * Post-processing with an external ffmpeg and ffprobe, as yt-dlp's
 * postprocessor/ffmpeg.py does it. The argument lists match yt-dlp's so
 * that the files come out the same.
 */
#ifndef MMRL_FFMPEG_HPP
#define MMRL_FFMPEG_HPP

#include "mmrl/mmrl.h"
#include "process.hpp"
#include "value.hpp"

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace mmrl {
struct ChapterRemoval;
namespace pp {

enum class Level { Info, Warning, Debug };
using Logger = std::function<void(Level, const std::string &)>;
using Runner = std::function<ProcessResult(const std::vector<std::string> &)>;

/* What yt-dlp's FFmpegPostProcessor works out about the programs. */
struct Tools {
    std::map<std::string, std::string> paths; /* "ffmpeg" and "ffprobe"; empty when the location is missing. */
    std::string basename;                     /* "ffmpeg", or empty when it can't be run. */
    std::string probe_basename;               /* "ffprobe", or empty. */
    std::string version;
    std::string probe_version;
    bool fdk = false;
    bool setts = false;
    bool needs_adtstoasc = false;

    bool available() const { return !basename.empty(); }
    bool probe_available() const { return !probe_basename.empty(); }
    std::string executable() const;
    std::string probe_executable() const;
};

/*
 * yt-dlp's _determine_executables and version checks. location is
 * --ffmpeg-location (a directory or a program); exists tells whether a path
 * exists and is_dir whether it is a directory.
 */
Tools find_tools(const std::optional<std::string> &location, const Runner &run, const Logger &log);

/* The parts that don't depend on files, exposed for tests. */
std::string version_from_output(const std::string &output); /* detect_exe_version with yt-dlp's distro clean-ups. */
bool is_outdated_version(const std::string &version, const std::string &limit, bool assume_new);
std::string ffmpeg_filename_argument(const std::string &fn);
std::string quote_for_ffmpeg(const std::string &s);
std::vector<std::string> stream_copy_opts(bool copy = true, const std::string &ext = "");
std::optional<std::string> short2long(const std::string &lang); /* ISO 639-1 to 639-2/T, by the first two letters. */
/* resolve_mapping: the target for source in "A>B/C>D/E", or nothing and a message. */
std::pair<std::optional<std::string>, std::string> resolve_mapping(const std::string &source, const std::string &mapping);
/* Parses one --postprocessor-args value ("NAME:ARGS" or just "ARGS") into args. */
void add_postprocessor_args(std::map<std::string, std::vector<std::string>> &args, const std::string &value);
/* Call after the last add_postprocessor_args: moves unnamed arguments to "default", as yt-dlp does. */
void finish_postprocessor_args(std::map<std::string, std::vector<std::string>> &args);

/* Everything a run of postprocessors shares. */
struct Context {
    Tools tools;
    Runner run;
    Logger log;
    std::map<std::string, std::vector<std::string>> pp_args; /* --postprocessor-args, keys in lower case. */
    bool keep_video = false;                                  /* -k */
    bool no_post_overwrites = false;                          /* --no-post-overwrites */
    bool embed_metadata_compat = false;                       /* --compat-options embed-metadata */
    bool cancelled = false;                                   /* Set by run when the caller asked to stop. */
    /* For --embed-info-json without --write-info-json: the name yt-dlp gives the temporary info JSON
       (prepare_filename(info, "infojson") + ".temp"), or empty when there is none, and the writer. */
    std::function<std::string(const Value &)> infojson_temp_name;
    std::function<void(Value &, const std::string &)> write_infojson; /* Sets epoch, _type and _version on info, as sanitize_info does. */
    /* yt-dlp's prepare_filename(info, type) with the download's -o and -P, for --split-chapters. */
    std::function<std::string(const Value &, const std::string &)> prepare_filename;
};

/* Thrown when the caller stopped post-processing. */
struct Cancelled {};

/* Raised as yt-dlp's PostProcessingError. */
struct PostProcessingError {
    std::string message;
};

/* yt-dlp's FFmpegPostProcessor, for one postprocessor (key is its pp_key, such as "Merger"). */
class FFmpeg {
public:
    FFmpeg(Context &context, std::string key) : c_(context), key_(std::move(key)) {}

    const std::string &key() const { return key_; }
    Context &context() { return c_; }
    const Tools &tools() const { return c_.tools; }

    void to_screen(const std::string &text) const;
    void warn(const std::string &text) const;
    void debug(const std::string &text) const;

    void check_version() const;
    std::vector<std::string> configuration_args(const std::string &exe, const std::vector<std::string> &keys) const;

    using PathOpts = std::vector<std::pair<std::string, std::vector<std::string>>>;
    /* Builds the command real_run_ffmpeg runs (exposed for tests). */
    std::vector<std::string> ffmpeg_command(const PathOpts &inputs, const PathOpts &outputs) const;
    std::string real_run_ffmpeg(const PathOpts &inputs, const PathOpts &outputs, const std::vector<int> &expected = {0}) const;
    std::string run_ffmpeg_multiple_files(const std::vector<std::string> &inputs, const std::string &out,
                                          const std::vector<std::string> &opts, const std::vector<int> &expected = {0}) const;
    std::string run_ffmpeg(const std::string &path, const std::string &out, const std::vector<std::string> &opts,
                           const std::vector<int> &expected = {0}) const;

    std::optional<std::string> get_audio_codec(const std::string &path) const;
    Value get_metadata_object(const std::string &path, const std::vector<std::string> &opts = {}) const;
    /* The index of the first stream whose keys (looked up without case) equal value, and the stream count. */
    std::pair<std::optional<int>, int> get_stream_number(const std::string &path, const std::vector<std::string> &keys,
                                                         const Value &value) const;
    double real_video_duration(const std::string &path) const;
    void fixup_chapters(Value &info) const;
    std::string force_keyframes(const std::string &filename, std::vector<double> timestamps) const;
    void concat_files(const std::vector<std::string> &in_files, const std::string &out_file,
                      const std::vector<Value> &concat_opts = {}) const;

private:
    Context &c_;
    std::string key_;
};

/* The concat demuxer's spec for in_files (exposed for tests). */
std::string concat_spec(const std::vector<std::string> &in_files, const std::vector<Value> &concat_opts);

/* ---- Postprocessors. Each returns the files that may be deleted and updates info in place. ---- */

using Files = std::vector<std::string>;

Files merger(Context &c, Value &info);
Files fixup_stretched(Context &c, Value &info);
Files fixup_m4a(Context &c, Value &info);
Files fixup_m3u8(Context &c, Value &info);
Files fixup_timestamp(Context &c, Value &info, double trim = 0.001);
Files fixup_duration(Context &c, Value &info);
Files fixup_duplicate_moov(Context &c, Value &info);
Files extract_audio(Context &c, Value &info, const std::string &codec, const std::optional<double> &quality);
Files video_convertor(Context &c, Value &info, const std::string &mapping);
Files video_remuxer(Context &c, Value &info, const std::string &mapping);
/* --embed-info-json: no, yt-dlp's 'if_exists' (the default with --embed-metadata), or yes. */
enum class InfoJson { No, IfExists, Yes };
Files embed_metadata(Context &c, Value &info, bool add_metadata, bool add_chapters, InfoJson add_infojson = InfoJson::No);
Files subtitles_convertor(Context &c, Value &info, const std::string &format);
Files embed_subtitle(Context &c, Value &info, bool already_have_subtitle);
Files thumbnails_convertor(Context &c, Value &info, const std::string &mapping);
Files embed_thumbnail(Context &c, Value &info, bool already_have_thumbnail);
/* ModifyChaptersPP: --remove-chapters and --sponsorblock-remove cut the file; SponsorBlock chapters are added. */
Files modify_chapters(Context &c, Value &info, const ChapterRemoval &removal, bool force_keyframes, bool real_download);
/* FFmpegSplitChaptersPP: --split-chapters, one file per chapter named by the "chapter" output template. */
Files split_chapters(Context &c, Value &info, bool force_keyframes);
/* XAttrMetadataPP: --xattrs, the Dublin Core and XDG extended attributes. */
Files xattr_metadata(Context &c, Value &info);
/* FFmpegConcatPP: --concat-playlist. info is the playlist, its entries as downloaded; the
   output is named by c.prepare_filename(..., "pl_video"). Sets info["requested_downloads"]. */
Files concat_playlist(Context &c, Value &info, bool only_multi_video);
/* YoutubeDL._playlist_infodict(ie_result): the playlist_* fields a playlist's templates see. */
Value playlist_infodict(const Value &playlist);

/* YoutubeDL._delete_downloaded_files: removes each file once, in order, and drops it from
   info["__files_to_move"]. With message, says "Deleting original file X (pass -k to keep)". */
void delete_downloaded_files(Context &c, Value &info, const Files &files, bool message);

/* What run_pp does with a postprocessor's files to delete: with -k they are moved with the rest. */
void finish_files(Context &c, Value &info, const Files &files);

/* info["__files_to_move"] from a list of (file, where it belongs), and back. */
Value files_to_move_value(const std::vector<std::pair<std::string, std::string>> &files);
std::vector<std::pair<std::string, std::string>> files_to_move_list(const Value &info);

/* yt-dlp's utils.dfxp2srt. Throws PostProcessingError on a file that isn't TTML. */
std::string dfxp2srt(std::string data);

/* File helpers with yt-dlp's names. */
std::string prepend_extension(const std::string &filename, const std::string &ext, const std::string &expected_real_ext = "");
std::string replace_extension(const std::string &filename, const std::string &ext, const std::string &expected_real_ext = "");

/* Extension tables from yt-dlp. */
extern const std::vector<std::string> kCommonVideo;
extern const std::vector<std::string> kCommonAudio;
bool valid_audio_format(const std::string &mapping);
bool valid_recode_format(const std::string &mapping);
bool valid_remux_format(const std::string &mapping);
bool valid_subtitle_format(const std::string &format);    /* --convert-subs: srt, vtt, ass or lrc. */
bool valid_thumbnail_format(const std::string &mapping);  /* --convert-thumbnails: a mapping of jpg, png and webp. */
std::string path_ext(const std::string &path);           /* os.path.splitext(path)[1]. */

}  // namespace pp
}  // namespace mmrl

#endif
