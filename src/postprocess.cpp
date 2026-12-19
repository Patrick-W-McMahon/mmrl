/* mmrl_postprocess: yt-dlp's process_info after the download, and post_process. */
#include "extras.hpp"
#include "chapters.hpp"
#include "ffmpeg.hpp"
#include "fileutil.hpp"
#include "internal.hpp"
#include "outtmpl.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <functional>
#include <new>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace mmrl {
namespace {

struct PpOptions {
    std::optional<std::string> ffmpeg_location;
    unsigned int flags = 0;
    mmrl_fixup_policy fixup = MMRL_FIXUP_DETECT_OR_WARN;
    int hls_use_mpegts = -1;
    std::string audio_format = "best";
    std::optional<double> audio_quality = 5.0;
    std::string remux_video;
    std::string recode_video;
    std::map<std::string, std::vector<std::string>> pp_args;
    mmrl_log_fn log = nullptr;
    void *log_user_data = nullptr;
    mmrl_pp_hook_fn hook = nullptr;
    void *hook_user_data = nullptr;
    pp::InfoJson add_infojson = pp::InfoJson::No;
    RemoveChapters remove_chapters;
    std::string sponsorblock_chapter_title = "[SponsorBlock]: %(category_names)l";
};

std::string opt_string(const char *s) { return s ? std::string(s) : std::string(); }

std::string strip_chars(std::string s, char c) {
    while (!s.empty() && s.front() == c) s.erase(s.begin());
    while (!s.empty() && s.back() == c) s.pop_back();
    return s;
}

PpOptions read_options(const mmrl_postprocess_options *o) {
    PpOptions out;
    if (!o) return out;
    if (o->struct_size < sizeof(mmrl_postprocess_options)) {
        throw Error(MMRL_ERR_INVALID_ARGUMENT, "mmrl_postprocess_options must be set up with mmrl_postprocess_options_init");
    }
    if (o->ffmpeg_location) out.ffmpeg_location = o->ffmpeg_location;
    out.flags = o->flags;
    if ((out.flags & MMRL_PP_EMBED_INFO_JSON) && (out.flags & MMRL_PP_NO_EMBED_INFO_JSON)) {
        throw Error(MMRL_ERR_INVALID_ARGUMENT, "MMRL_PP_EMBED_INFO_JSON and MMRL_PP_NO_EMBED_INFO_JSON can't be used together");
    }
    /* --embed-metadata attaches an info JSON that was written, unless told otherwise. */
    if (out.flags & MMRL_PP_EMBED_INFO_JSON) out.add_infojson = pp::InfoJson::Yes;
    else if (!(out.flags & MMRL_PP_NO_EMBED_INFO_JSON) && (out.flags & MMRL_PP_EMBED_METADATA)) out.add_infojson = pp::InfoJson::IfExists;
    if (o->fixup < MMRL_FIXUP_DETECT_OR_WARN || o->fixup > MMRL_FIXUP_FORCE) {
        throw Error(MMRL_ERR_INVALID_ARGUMENT, "fixup must be one of the MMRL_FIXUP_* values");
    }
    out.fixup = o->fixup;
    if (o->hls_use_mpegts < -1 || o->hls_use_mpegts > 1) throw Error(MMRL_ERR_INVALID_ARGUMENT, "hls_use_mpegts must be -1, 0 or 1");
    out.hls_use_mpegts = o->hls_use_mpegts;
    if (o->audio_format) {
        out.audio_format = o->audio_format;
        if (!pp::valid_audio_format(out.audio_format)) {
            throw Error(MMRL_ERR_INVALID_ARGUMENT, "invalid audio format \"" + out.audio_format + "\" given");
        }
    }
    if (o->audio_quality) {
        /* .strip('k').strip('K'), then float_or_none. */
        std::string q = strip_chars(strip_chars(o->audio_quality, 'k'), 'K');
        out.audio_quality = parse_python_float(q);
        if (out.audio_quality && std::isfinite(*out.audio_quality) && *out.audio_quality < 0) {
            throw Error(MMRL_ERR_INVALID_ARGUMENT, "audio quality must be positive");
        }
    }
    out.remux_video = opt_string(o->remux_video);
    out.recode_video = opt_string(o->recode_video);
    if (!out.remux_video.empty() && !pp::valid_remux_format(out.remux_video)) {
        throw Error(MMRL_ERR_INVALID_ARGUMENT, "invalid remux video format \"" + out.remux_video + "\" given");
    }
    if (!out.recode_video.empty() && !pp::valid_recode_format(out.recode_video)) {
        throw Error(MMRL_ERR_INVALID_ARGUMENT, "invalid recode video format \"" + out.recode_video + "\" given");
    }
    if (!out.remux_video.empty() && !out.recode_video.empty()) {
        throw Error(MMRL_ERR_INVALID_ARGUMENT, "remux_video and recode_video can't be used together");
    }
    if (o->postprocessor_args_count && !o->postprocessor_args) {
        throw Error(MMRL_ERR_INVALID_ARGUMENT, "postprocessor_args is NULL but postprocessor_args_count is not 0");
    }
    for (std::size_t i = 0; i < o->postprocessor_args_count; ++i) {
        if (!o->postprocessor_args[i]) throw Error(MMRL_ERR_INVALID_ARGUMENT, "a postprocessor_args entry is NULL");
        pp::add_postprocessor_args(out.pp_args, o->postprocessor_args[i]);
    }
    pp::finish_postprocessor_args(out.pp_args);
    out.log = o->log;
    out.log_user_data = o->log_user_data;
    out.hook = o->hook;
    out.hook_user_data = o->hook_user_data;
    if (o->remove_chapters_count && !o->remove_chapters) {
        throw Error(MMRL_ERR_INVALID_ARGUMENT, "remove_chapters is NULL but remove_chapters_count is not 0");
    }
    for (std::size_t i = 0; i < o->remove_chapters_count; ++i) {
        if (!o->remove_chapters[i]) throw Error(MMRL_ERR_INVALID_ARGUMENT, "a remove_chapters entry is NULL");
        add_remove_chapters(out.remove_chapters, o->remove_chapters[i]);
    }
    if (o->sponsorblock_chapter_title) {
        out.sponsorblock_chapter_title = o->sponsorblock_chapter_title;
        /* validate_outtmpl: the template is tried on an empty video. */
        try {
            TemplateOptions t;
            t.sanitize = false;
            evaluate_template(out.sponsorblock_chapter_title, Value::object(), t);
        } catch (const Error &e) {
            std::string why = e.what();
            const std::string prefix = "invalid output template: ";
            if (why.rfind(prefix, 0) == 0) why.erase(0, prefix.size());
            throw Error(MMRL_ERR_INVALID_ARGUMENT, "invalid SponsorBlock chapter title \"" + out.sponsorblock_chapter_title + "\": " + why);
        }
    }
    return out;
}

std::optional<std::string> info_str(const Value &info, const char *key) {
    const Value *v = info.find(key);
    if (!v || v->is_null()) return std::nullopt;
    if (v->is_string()) return v->as_string();
    return python_str(*v);
}

bool truthy(const Value *v) {
    if (!v || v->is_null()) return false;
    switch (v->type()) {
        case Value::Type::Bool: return v->as_bool();
        case Value::Type::Int:
        case Value::Type::Double: return v->as_double() != 0.0;
        case Value::Type::String: return !v->as_string().empty();
        case Value::Type::Array: return !v->items().empty();
        case Value::Type::Object: return !v->members().empty();
        default: return false;
    }
}

/* One postprocessor in the chain. */
struct Step {
    std::string key;
    std::function<pp::Files(pp::Context &, Value &)> run;
};

class Chain {
public:
    Chain(const PpOptions &o, pp::Context &c) : o_(o), c_(c) {}

    void run(Value &info, const std::vector<Step> &steps) {
        for (const Step &s : steps) {
            hook(s.key, MMRL_PP_STARTED);
            pp::Files files = s.run(c_, info);
            hook(s.key, MMRL_PP_FINISHED);
            pp::finish_files(c_, info, files); /* run_pp */
        }
    }

private:
    void hook(const std::string &key, mmrl_pp_status status) {
        if (o_.hook && o_.hook(o_.hook_user_data, key.c_str(), status)) throw pp::Cancelled{};
    }

    const PpOptions &o_;
    pp::Context &c_;
};

/* The context every postprocessor runs in: logging, ffmpeg and ffprobe, -k and --ppa. */
void setup_context(pp::Context &c, const PpOptions &o, std::string &running_key) {
    if (o.log) {
        c.log = [&o](pp::Level level, const std::string &msg) {
            mmrl_log_level l = level == pp::Level::Info ? MMRL_LOG_INFO : level == pp::Level::Warning ? MMRL_LOG_WARNING : MMRL_LOG_DEBUG;
            o.log(o.log_user_data, l, msg.c_str());
        };
    }
    c.run = [&](const std::vector<std::string> &argv) {
        StopFn stop;
        if (o.hook) {
            stop = [&]() {
                if (c.cancelled) return true;
                if (o.hook(o.hook_user_data, running_key.c_str(), MMRL_PP_RUNNING)) c.cancelled = true;
                return c.cancelled;
            };
        }
        return run_process(argv, stop);
    };
    c.pp_args = o.pp_args;
    c.keep_video = (o.flags & MMRL_PP_KEEP_VIDEO) != 0;
    c.no_post_overwrites = (o.flags & MMRL_PP_NO_POST_OVERWRITES) != 0;
    running_key = "ffmpeg";
    c.tools = pp::find_tools(o.ffmpeg_location, c.run, c.log);
}

void postprocess(mmrl_download &d, const PpOptions &o) {
    if (d.skipped || d.aborted) return; /* yt-dlp runs no postprocessors with --skip-download, or when the download gave up. */
    pp::Context c;
    std::string running_key;
    setup_context(c, o, running_key);
    if (d.prepare_filename) {
        c.infojson_temp_name = [&d](const Value &i) {
            std::string name = d.prepare_filename(i, "infojson");
            if (name.empty()) name = pp::replace_extension(d.prepare_filename(i, ""), "info.json", info_str(i, "ext").value_or(""));
            return name.empty() ? name : name + ".temp";
        };
    }
    if (d.prepare_filename) c.prepare_filename = d.prepare_filename;
    const bool clean = d.clean_info_json;
    c.write_infojson = [clean](Value &i, const std::string &path) {
        write_info_json_file(i, path, clean, static_cast<long long>(std::time(nullptr)), mmrl_version(),
                             "Cannot write the info-json to " + path);
    };

    Value info = d.info;
    if (!info.is_object()) info = Value::object();
    const std::string vid = info_str(info, "id").value_or("");
    auto warn = [&](const std::string &m) {
        if (c.log) c.log(pp::Level::Warning, m);
    };

    std::vector<Step> steps;
    auto wrap = [&running_key](std::string key, std::function<pp::Files(pp::Context &, Value &)> fn) {
        return Step{key, [key, fn, &running_key](pp::Context &ctx, Value &i) {
                        running_key = key;
                        return fn(ctx, i);
                    }};
    };

    bool real_download = d.real_download;
    Value *requested = info.find("requested_formats");
    if (d.needs_merge) {
        if (!requested || requested->type() != Value::Type::Array || requested->items().size() != d.files.size()) {
            throw Error(MMRL_ERR_INTERNAL, "the download's formats don't match its files");
        }
        if (!c.tools.available()) {
            throw pp::PostProcessingError{"You have requested merging of multiple formats but ffmpeg is not installed"};
        }
        Value merge = Value::array();
        for (std::size_t i = 0; i < d.files.size(); ++i) {
            requested->items()[i].set("filepath", Value::string(d.files[i]));
            merge.push(Value::string(d.files[i]));
        }
        info.set("__files_to_merge", std::move(merge));
        steps.push_back(wrap("Merger", pp::merger));
        info.set("filepath", Value::string(d.filename));
    } else {
        info.set("filepath", Value::string(d.files.empty() ? d.filename : d.files.front()));
    }

    /* The fixups yt-dlp's process_info adds. */
    if (o.fixup != MMRL_FIXUP_NEVER) {
        const bool warn_only = o.fixup == MMRL_FIXUP_WARN;
        const bool do_fixup = warn_only || o.fixup == MMRL_FIXUP_FORCE || real_download;
        auto ffmpeg_fixup = [&](bool cond, const std::string &msg, const char *key,
                                std::function<pp::Files(pp::Context &, Value &)> fn) {
            if (!(do_fixup && cond)) return;
            if (warn_only) {
                warn(vid + ": " + msg);
            } else if (c.tools.available()) {
                steps.push_back(wrap(key, std::move(fn)));
            } else {
                warn(vid + ": " + msg + ". Install ffmpeg to fix this automatically");
            }
        };
        const Value *stretched = info.find("stretched_ratio");
        bool stretched_cond = stretched && !stretched->is_null() && !(stretched->is_number() && stretched->as_double() == 1.0);
        ffmpeg_fixup(stretched_cond, "Non-uniform pixel ratio " + (stretched ? python_str(*stretched) : std::string()),
                     "FixupStretched", pp::fixup_stretched);

        const std::string protocol = info_str(info, "protocol").value_or("");
        std::string downloader;
        if (protocol == "m3u8_native" || protocol == "m3u8") downloader = "hlsnative";
        else if (protocol == "http_dash_segments") downloader = "dashsegments";
        else if (protocol == "ism") downloader = "ism";
        else if (protocol == "http" || protocol == "https") downloader = "http";

        const std::string ext = info_str(info, "ext").value_or("");
        bool by_ffmpeg = truthy(info.find("requested_formats"));
        for (const std::string *mapping : {&o.remux_video, &o.recode_video}) {
            if (mapping->empty()) continue;
            auto target = pp::resolve_mapping(ext, *mapping).first;
            if (target && *target != ext) by_ffmpeg = true;
        }
        const bool is_live = truthy(info.find("is_live"));
        if (!by_ffmpeg) {
            ffmpeg_fixup(ext == "m4a" && info_str(info, "container") == std::optional<std::string>("m4a_dash"),
                         "writing DASH m4a. Only some players support this container", "FixupM4a", pp::fixup_m4a);
            ffmpeg_fixup((downloader == "hlsnative" && o.hls_use_mpegts != 1) || (is_live && o.hls_use_mpegts == -1),
                         "Possible MPEG-TS in MP4 container or malformed AAC timestamps", "FixupM3u8", pp::fixup_m3u8);
            ffmpeg_fixup(downloader == "dashsegments" && (is_live || truthy(info.find("is_dash_periods"))),
                         "Possible duplicate MOOV atoms", "FixupDuplicateMoov", pp::fixup_duplicate_moov);
        }
    }

    /* The postprocessors yt-dlp's get_postprocessors sets up, in its order: MetadataParser first. */
    pp::Logger pp_log = c.log;
    auto metadata_log = [pp_log](MetadataLog level, const std::string &msg) {
        if (pp_log) pp_log(level == MetadataLog::Info ? pp::Level::Info : level == MetadataLog::Warning ? pp::Level::Warning : pp::Level::Debug, msg);
    };
    const auto actions = d.metadata_actions;
    const std::string na = d.na_placeholder;
    auto has_stage = [&actions](const char *when) {
        if (!actions) return false;
        for (const MetadataAction &a : *actions) {
            if (a.when == when) return true;
        }
        return false;
    };
    if (has_stage("post_process")) {
        steps.push_back(wrap("MetadataParser", [actions, na, metadata_log](pp::Context &, Value &i) {
            run_metadata_actions(*actions, "post_process", i, metadata_log, na);
            return pp::Files{};
        }));
    }
    if (o.flags & MMRL_PP_EXTRACT_AUDIO) {
        std::string format = o.audio_format;
        auto quality = o.audio_quality;
        steps.push_back(wrap("ExtractAudio", [format, quality](pp::Context &ctx, Value &i) {
            return pp::extract_audio(ctx, i, format, quality);
        }));
    }
    if (!o.remux_video.empty()) {
        std::string m = o.remux_video;
        steps.push_back(wrap("VideoRemuxer", [m](pp::Context &ctx, Value &i) { return pp::video_remuxer(ctx, i, m); }));
    }
    if (!o.recode_video.empty()) {
        std::string m = o.recode_video;
        steps.push_back(wrap("VideoConvertor", [m](pp::Context &ctx, Value &i) { return pp::video_convertor(ctx, i, m); }));
    }
    if (o.flags & MMRL_PP_EMBED_SUBS) {
        const bool keep = (o.flags & MMRL_PP_KEEP_SUBS) != 0;
        steps.push_back(wrap("EmbedSubtitle", [keep](pp::Context &ctx, Value &i) { return pp::embed_subtitle(ctx, i, keep); }));
    }
    const bool force_keyframes = (o.flags & MMRL_PP_FORCE_KEYFRAMES_AT_CUTS) != 0;
    if (!o.remove_chapters.patterns.empty() || !o.remove_chapters.ranges.empty() || d.sponsorblock_query) {
        ChapterRemoval removal;
        removal.patterns = o.remove_chapters.patterns;
        removal.ranges = o.remove_chapters.ranges;
        removal.sponsor_categories = d.sponsorblock_remove;
        removal.chapter_title = o.sponsorblock_chapter_title;
        removal.na_placeholder = d.na_placeholder;
        const bool real = d.real_download;
        steps.push_back(wrap("ModifyChapters", [removal, force_keyframes, real](pp::Context &ctx, Value &i) {
            return pp::modify_chapters(ctx, i, removal, force_keyframes, real);
        }));
    }
    const bool add_metadata = (o.flags & MMRL_PP_EMBED_METADATA) != 0;
    const bool add_chapters = (o.flags & MMRL_PP_EMBED_CHAPTERS) != 0;
    const pp::InfoJson add_infojson = o.add_infojson;
    if (add_metadata || add_chapters || add_infojson != pp::InfoJson::No) {
        steps.push_back(wrap("Metadata", [add_metadata, add_chapters, add_infojson](pp::Context &ctx, Value &i) {
            return pp::embed_metadata(ctx, i, add_metadata, add_chapters, add_infojson);
        }));
    }
    if (o.flags & MMRL_PP_EMBED_THUMBNAIL) {
        const bool keep = (o.flags & MMRL_PP_KEEP_THUMBNAIL) != 0;
        steps.push_back(wrap("EmbedThumbnail", [keep](pp::Context &ctx, Value &i) { return pp::embed_thumbnail(ctx, i, keep); }));
    }
    if (o.flags & MMRL_PP_SPLIT_CHAPTERS) {
        steps.push_back(wrap("SplitChapters", [force_keyframes](pp::Context &ctx, Value &i) {
            return pp::split_chapters(ctx, i, force_keyframes);
        }));
    }
    if (o.flags & MMRL_PP_XATTRS) steps.push_back(wrap("XAttrMetadata", pp::xattr_metadata));

    info.set("__files_to_move", pp::files_to_move_value(d.files_to_move));
    Chain(o, c).run(info, steps);
    d.files_to_move = pp::files_to_move_list(info);
    info.erase("__files_to_move");

    info.erase("__files_to_merge");
    const Value *fp = info.find("filepath");
    d.filename = fp && fp->is_string() ? fp->as_string() : d.filename;
    /* MoveFilesAfterDownloadPP: out of the temporary folder, and the extra files to their own paths. */
    ExtrasLogger move_log = [&c](ExtrasLevel level, const std::string &msg) {
        if (c.log) c.log(level == ExtrasLevel::Info ? pp::Level::Info : level == ExtrasLevel::Warning ? pp::Level::Warning : pp::Level::Debug, msg);
    };
    d.filename = move_files_after_download(d.filename, d.final_dir, d.files_to_move, true,
                                           d.no_overwrites ? Overwrites::Never : Overwrites::Default, move_log);
    d.files_to_move.clear();
    info.set("filepath", Value::string(d.filename));
    d.files = {d.filename};
    d.needs_merge = false;
    /* 'after_move', then 'after_video' once the video is done. */
    for (const char *when : {"after_move", "after_video"}) {
        if (!has_stage(when)) continue;
        if (o.hook && o.hook(o.hook_user_data, "MetadataParser", MMRL_PP_STARTED)) throw pp::Cancelled{};
        run_metadata_actions(*actions, when, info, metadata_log, na);
        if (o.hook && o.hook(o.hook_user_data, "MetadataParser", MMRL_PP_FINISHED)) throw pp::Cancelled{};
    }
    d.info = std::move(info);
}

}  // namespace

void concat_playlist(Value &playlist, const mmrl_postprocess_options *options, const PrepareFilename &prepare_filename,
                     bool only_multi_video) {
    if (only_multi_video) {
        /* The default policy: most playlists aren't multi_video, so look for no ffmpeg then. */
        const Value *type = playlist.find("_type");
        if (!type || !type->is_string() || type->as_string() != "multi_video") return;
    }
    PpOptions o = read_options(options);
    pp::Context c;
    std::string running_key;
    setup_context(c, o, running_key);
    c.prepare_filename = prepare_filename;
    /* run_pp for FFmpegConcat. */
    running_key = "Concat";
    if (o.hook && o.hook(o.hook_user_data, "Concat", MMRL_PP_STARTED)) throw pp::Cancelled{};
    pp::Files files = pp::concat_playlist(c, playlist, only_multi_video);
    if (o.hook && o.hook(o.hook_user_data, "Concat", MMRL_PP_FINISHED)) throw pp::Cancelled{};
    pp::finish_files(c, playlist, files);
}

}  // namespace mmrl

extern "C" {

void mmrl_postprocess_options_init(mmrl_postprocess_options *options) {
    if (!options) return;
    std::memset(options, 0, sizeof *options);
    options->struct_size = sizeof *options;
    options->fixup = MMRL_FIXUP_DETECT_OR_WARN;
    options->hls_use_mpegts = -1;
}

mmrl_status mmrl_postprocess(mmrl_instance *instance, mmrl_download *download, const mmrl_postprocess_options *options) {
    if (!instance) return MMRL_ERR_INVALID_ARGUMENT;
    std::string &error = instance->last_error;
    error.clear();
    if (!download) {
        error = "download must not be NULL";
        return MMRL_ERR_INVALID_ARGUMENT;
    }
    try {
        mmrl::PpOptions o = mmrl::read_options(options);
        mmrl::postprocess(*download, o);
        return MMRL_OK;
    } catch (const mmrl::pp::PostProcessingError &e) {
        error = e.message;
        return MMRL_ERR_POSTPROCESS;
    } catch (const mmrl::pp::Cancelled &) {
        error = "post-processing was cancelled";
        return MMRL_ERR_CANCELLED;
    } catch (const mmrl::Error &e) {
        error = e.what();
        return e.status();
    } catch (const std::bad_alloc &) {
        error = "out of memory";
        return MMRL_ERR_OUT_OF_MEMORY;
    } catch (const std::filesystem::filesystem_error &e) {
        error = e.what();
        return MMRL_ERR_IO;
    } catch (const std::exception &e) {
        error = e.what();
        return MMRL_ERR_INTERNAL;
    }
}

}  // extern "C"
