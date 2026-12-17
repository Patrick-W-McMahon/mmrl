/*
 * The C API for format selection (mmrl_select_formats and friends).
 */
#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstring>
#include <new>
#include <string>
#include <vector>

#include "extras.hpp"
#include "format_select.hpp"
#include "internal.hpp"

namespace mmrl {
namespace {

std::vector<std::string> split_merge_formats(const char *text) {
    std::vector<std::string> out;
    if (!text || !*text) return out;
    std::string s(text);
    std::size_t pos = 0;
    for (;;) {
        std::size_t slash = s.find('/', pos);
        std::string ext = s.substr(pos, slash == std::string::npos ? std::string::npos : slash - pos);
        for (char &c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (ext.empty() || ext.size() > 16 ||
            !std::all_of(ext.begin(), ext.end(), [](char c) { return std::isalnum(static_cast<unsigned char>(c)) != 0; })) {
            throw Error(MMRL_ERR_INVALID_ARGUMENT, "merge_output_format must be extensions separated by \"/\", such as \"mp4/mkv\"");
        }
        out.push_back(ext);
        if (slash == std::string::npos) break;
        pos = slash + 1;
    }
    return out;
}

bool is_live(const mmrl_result &result) {
    const Value *live = result.info.find("is_live");
    if (live && live->type() == Value::Type::Bool && live->as_bool()) return true;
    const Value *status = result.info.find("live_status");
    return status && status->is_string() && status->as_string() == "is_live";
}

std::string string_field(const Value &format, const char *key) {
    const Value *v = format.find(key);
    return v && v->is_string() ? v->as_string() : std::string();
}

/* --parse-metadata and --replace-in-metadata, in the order given. */
std::vector<MetadataAction> metadata_actions(const mmrl_select_options &options) {
    std::vector<MetadataAction> out;
    if (options.metadata_action_count && !options.metadata_actions) {
        throw Error(MMRL_ERR_INVALID_ARGUMENT, "metadata_actions is NULL but metadata_action_count is not 0");
    }
    for (std::size_t i = 0; i < options.metadata_action_count; ++i) {
        const mmrl_metadata_action &a = options.metadata_actions[i];
        if (a.parse) {
            if (a.fields || a.regex || a.replace) {
                throw Error(MMRL_ERR_INVALID_ARGUMENT, "a metadata action is either parse or fields, regex and replace");
            }
            out.push_back(parse_metadata_option(a.parse));
        } else {
            if (!a.fields || !a.regex || !a.replace) {
                throw Error(MMRL_ERR_INVALID_ARGUMENT, "a metadata action needs parse, or fields, regex and replace");
            }
            for (MetadataAction &r : replace_in_metadata_option(a.fields, a.regex, a.replace)) out.push_back(std::move(r));
        }
    }
    return out;
}

MetadataLogger metadata_log(mmrl_log_fn log, void *user_data) {
    if (!log) return {};
    return [log, user_data](MetadataLog level, const std::string &msg) {
        log(user_data, level == MetadataLog::Info ? MMRL_LOG_INFO : level == MetadataLog::Warning ? MMRL_LOG_WARNING : MMRL_LOG_DEBUG,
            msg.c_str());
    };
}

std::unique_ptr<mmrl_selection> select(const mmrl_result &result, const mmrl_select_options &options) {
    if (result.kind != MMRL_RESULT_VIDEO) {
        throw Error(MMRL_ERR_INVALID_ARGUMENT, "formats can only be selected from a video result");
    }
    auto actions = std::make_shared<const std::vector<MetadataAction>>(metadata_actions(options));
    SortOptions sort;
    if (options.format_sort && *options.format_sort) sort.fields = split_sort_string(options.format_sort);
    sort.prefer_free = (options.flags & MMRL_SELECT_PREFER_FREE) != 0;
    sort.force = (options.flags & MMRL_SELECT_SORT_FORCE) != 0;
    std::vector<FormatEntry> sorted = sorted_format_entries(result, sort);
    if (sorted.empty()) throw Error(MMRL_ERR_NO_FORMAT, "no video formats found");

    SelectOptions select;
    select.allow_multiple_video = (options.flags & MMRL_SELECT_VIDEO_MULTISTREAMS) != 0;
    select.allow_multiple_audio = (options.flags & MMRL_SELECT_AUDIO_MULTISTREAMS) != 0;
    select.prefer_free = sort.prefer_free;
    select.merge_output = split_merge_formats(options.merge_output_format);

    std::string spec;
    if (options.format && *options.format) {
        spec = options.format;
    } else {
        bool prefer_best = (options.flags & MMRL_SELECT_NO_MERGE) || (is_live(result) && !(options.flags & MMRL_SELECT_LIVE_FROM_START));
        spec = prefer_best ? "best/bestvideo+bestaudio" : "bestvideo*+bestaudio/best";
    }
    std::vector<Selected> picks = select_formats(sorted, spec, select);
    if (picks.empty()) throw Error(MMRL_ERR_NO_FORMAT, "requested format is not available");

    auto out = std::make_unique<mmrl_selection>();
    const std::size_t n = sorted.size();
    out->candidates.reserve(n);
    for (std::size_t i = n; i-- > 0;) out->candidates.push_back(result.candidates[sorted[i].candidate]);
    out->sorted_media.reserve(n);
    for (const MediaCandidate &c : out->candidates) out->sorted_media.push_back(make_media(c));

    Value info = result_info_json(result);
    if (!actions->empty()) {
        /* yt-dlp runs these on the video's info after sorting its formats and before choosing subtitles. */
        Value formats = Value::array();
        for (const FormatEntry &e : sorted) formats.push(e.format);
        info.set("formats", std::move(formats));
        const MetadataLogger log = metadata_log(options.log, options.log_user_data);
        run_metadata_actions(*actions, "pre_process", info, log);
        run_metadata_actions(*actions, "after_filter", info, log);
    }
    out->metadata_actions = actions;
    {
        SubtitleOptions so;
        so.write_subs = (options.flags & MMRL_SELECT_WRITE_SUBS) != 0;
        so.write_auto_subs = (options.flags & MMRL_SELECT_WRITE_AUTO_SUBS) != 0;
        so.all_subs = (options.flags & MMRL_SELECT_ALL_SUBS) != 0;
        out->subs_requested = so.write_subs || so.write_auto_subs;
        if (options.sub_langs) so.langs = split_sub_langs(options.sub_langs);
        if (options.sub_format) so.format = options.sub_format;
        auto log = [&options](ExtrasLevel level, const std::string &msg) {
            if (!options.log) return;
            mmrl_log_level l = level == ExtrasLevel::Info ? MMRL_LOG_INFO : level == ExtrasLevel::Warning ? MMRL_LOG_WARNING : MMRL_LOG_DEBUG;
            options.log(options.log_user_data, l, msg.c_str());
        };
        const Value *id = info.find("id");
        Value subs = select_subtitles(id && id->is_string() ? id->as_string() : std::string(), info.find("subtitles"),
                                      info.find("automatic_captions"), so, log);
        /* yt-dlp sets requested_subtitles even when it is None, and -J prints it. */
        info.set("requested_subtitles", std::move(subs));
    }
    Value formats = Value::array();
    for (const FormatEntry &e : sorted) formats.push(e.format);
    info.set("formats", std::move(formats));
    Value downloads = Value::array();
    out->live = is_live(result);
    for (const Selected &pick : picks) {
        mmrl_selection::Download d;
        d.format_id = string_field(pick.format, "format_id");
        d.ext = string_field(pick.format, "ext");
        /* What yt-dlp's process_info sees: the video's fields with the picked format's over them. */
        d.info = info;
        for (const auto &member : pick.format.members()) d.info.set(member.first, member.second);
        for (std::size_t s : pick.streams) d.streams.push_back(n - 1 - s);
        out->downloads.push_back(std::move(d));
        downloads.push(pick.format);
    }
    for (const auto &member : picks.back().format.members()) info.set(member.first, member.second);
    info.set("requested_downloads", std::move(downloads));
    info.set("_type", Value::string("video"));
    write_json(info, out->json);
    return out;
}

}  // namespace
}  // namespace mmrl

extern "C" {

void mmrl_select_options_init(mmrl_select_options *options) {
    if (!options) return;
    std::memset(options, 0, sizeof *options);
    options->struct_size = sizeof *options;
}

mmrl_status mmrl_select_formats(mmrl_instance *instance, const mmrl_result *result, const mmrl_select_options *options,
                                mmrl_selection **out_selection) {
    if (out_selection) *out_selection = nullptr;
    if (!instance) return MMRL_ERR_INVALID_ARGUMENT;
    std::string &error = instance->last_error;
    error.clear();
    try {
        if (!result || !out_selection) throw mmrl::Error(MMRL_ERR_INVALID_ARGUMENT, "result and out_selection are required");
        mmrl_select_options o;
        mmrl_select_options_init(&o);
        if (options) {
            /* ABI 5 to 7 options end at flags; the fields after it keep their defaults. */
            const std::size_t old_size = offsetof(mmrl_select_options, sub_langs);
            if (options->struct_size < old_size) {
                throw mmrl::Error(MMRL_ERR_INVALID_ARGUMENT, "options were not set up with mmrl_select_options_init");
            }
            std::memcpy(&o, options, std::min(options->struct_size, sizeof o));
            o.struct_size = sizeof o;
        }
        *out_selection = mmrl::select(*result, o).release();
        return MMRL_OK;
    } catch (const mmrl::Error &e) {
        error = e.what();
        return e.status();
    } catch (const std::bad_alloc &) {
        error = "out of memory";
        return MMRL_ERR_OUT_OF_MEMORY;
    } catch (const std::exception &e) {
        error = e.what();
        return MMRL_ERR_INTERNAL;
    } catch (...) {
        error = "unexpected internal error";
        return MMRL_ERR_INTERNAL;
    }
}

void mmrl_selection_free(mmrl_selection *selection) { delete selection; }

size_t mmrl_selection_count(const mmrl_selection *selection) { return selection ? selection->downloads.size() : 0; }

const char *mmrl_selection_format_id(const mmrl_selection *selection, size_t index) {
    if (!selection || index >= selection->downloads.size()) return nullptr;
    return selection->downloads[index].format_id.c_str();
}

const char *mmrl_selection_ext(const mmrl_selection *selection, size_t index) {
    if (!selection || index >= selection->downloads.size()) return nullptr;
    return selection->downloads[index].ext.c_str();
}

size_t mmrl_selection_stream_count(const mmrl_selection *selection, size_t index) {
    if (!selection || index >= selection->downloads.size()) return 0;
    return selection->downloads[index].streams.size();
}

const mmrl_media *mmrl_selection_stream(const mmrl_selection *selection, size_t index, size_t stream) {
    if (!selection || index >= selection->downloads.size()) return nullptr;
    const auto &streams = selection->downloads[index].streams;
    if (stream >= streams.size()) return nullptr;
    return &selection->sorted_media[streams[stream]];
}

size_t mmrl_selection_sorted_count(const mmrl_selection *selection) { return selection ? selection->sorted_media.size() : 0; }

const mmrl_media *mmrl_selection_sorted(const mmrl_selection *selection, size_t index) {
    if (!selection || index >= selection->sorted_media.size()) return nullptr;
    return &selection->sorted_media[index];
}

const char *mmrl_selection_json(const mmrl_selection *selection) { return selection ? selection->json.c_str() : nullptr; }

}  // extern "C"
