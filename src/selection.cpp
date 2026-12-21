/*
 * The C API for format selection (mmrl_select_formats and friends).
 */
#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <new>
#include <optional>
#include <string>
#include <vector>

#include "chapters.hpp"
#include "cookies.hpp"
#include "extras.hpp"
#include "format_select.hpp"
#include "internal.hpp"

namespace mmrl {
namespace {

std::string json_text(const Value &v) {
    std::string s;
    write_json(v, s);
    return s;
}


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

/* yt-dlp's _calc_headers gives each format a "cookies" field, when the jar has any for its
   URL, and then its "http_headers". Both come before the "format" field that is filled in later. */
void add_request_fields(mmrl_instance &instance, const mmrl_result &result, std::vector<FormatEntry> &formats) {
    if (instance.fetcher.cookies) load_pending_cookies(instance.fetcher);
    const bool any_cookies = instance.fetcher.cookies && !instance.fetcher.cookies->empty();
    for (FormatEntry &e : formats) {
        auto &members = e.format.members();
        auto before_format = [&] {
            return std::find_if(members.begin(), members.end(), [](const auto &m) { return m.first == "format"; });
        };
        const std::string url = string_field(e.format, "url");
        if (any_cookies && !url.empty()) {
            const std::string field = cookies_field(instance.fetcher.cookies->cookies_for_url(url));
            if (!field.empty()) members.insert(before_format(), {"cookies", Value::string(field)});
        }
        Value headers = Value::object();
        for (auto &[name, value] : format_request_headers(instance.fetcher, result.candidates[e.candidate])) {
            headers.set(name, Value::string(value));
        }
        members.insert(before_format(), {"http_headers", std::move(headers)});
    }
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


std::vector<std::string> string_list(const char *const *values, std::size_t count, const char *name) {
    std::vector<std::string> out;
    if (count && !values) throw Error(MMRL_ERR_INVALID_ARGUMENT, std::string(name) + " is NULL but its count is not 0");
    for (std::size_t i = 0; i < count; ++i) {
        if (!values[i]) throw Error(MMRL_ERR_INVALID_ARGUMENT, std::string(name) + " has a NULL entry");
        out.emplace_back(values[i]);
    }
    return out;
}

void log_to(const mmrl_select_options &options, mmrl_log_level level, const std::string &msg) {
    if (options.log) options.log(options.log_user_data, level, msg.c_str());
}

/* PostProcessor._download_json: three retries, then the error; a 404 is no answer. */
std::optional<Value> sponsorblock_json(mmrl_instance &instance, const std::string &url, const mmrl_select_options &options) {
    log_to(options, MMRL_LOG_DEBUG, "SponsorBlock query: " + url);
    if (!instance.fetcher.fetch) throw Error(MMRL_ERR_FETCH, "no fetch callback was given and this build has no built-in transport");
    const std::optional<Url> parsed = parse_http_url(url);
    if (!parsed) throw Error(MMRL_ERR_INVALID_ARGUMENT, "the SponsorBlock API is not an http(s) URL: " + url);
    const std::string target = wire_url(parsed->str());
    constexpr int kRetries = 3;
    std::string error;
    for (int attempt = 0;; ++attempt) {
        if (attempt > 0) {
            log_to(options, MMRL_LOG_WARNING, error + ". Retrying (" + std::to_string(attempt) + "/" + std::to_string(kRetries) + ")...");
        }
        mmrl_fetch_sink sink;
        sink.max_bytes = 16u * 1024u * 1024u;
        const mmrl_status st = perform_fetch(instance.fetcher, instance.fetcher.user_data, target, sink);
        if (st == MMRL_OK && sink.status == 404) return std::nullopt;
        if (st == MMRL_OK && sink.status >= 200 && sink.status < 300) {
            Value answer;
            if (!read_json(sink.body, answer)) throw Error(MMRL_ERR_FETCH, "the SponsorBlock API did not answer with JSON");
            return answer;
        }
        if (st == MMRL_ERR_CANCELLED) throw Error(MMRL_ERR_CANCELLED, "cancelled");
        if (st == MMRL_ERR_COOKIES) throw Error(MMRL_ERR_COOKIES, sink.error);
        const std::string why = st == MMRL_OK ? "HTTP Error " + std::to_string(sink.status)
                                              : (sink.error.empty() ? std::string("the fetch failed") : sink.error);
        error = "Unable to communicate with SponsorBlock API: " + why;
        if (attempt == kRetries) throw Error(MMRL_ERR_FETCH, error);
    }
}

/* SponsorBlockPP.run, in the after_filter stage. */
void run_sponsorblock(mmrl_instance &instance, Value &info, const std::vector<std::string> &categories, const std::string &api,
                      const mmrl_select_options &options) {
    const Value *key = info.find("extractor_key");
    const std::string extractor = key && key->is_string() ? key->as_string() : std::string("None");
    if (extractor != "Youtube") {
        log_to(options, MMRL_LOG_INFO, "[SponsorBlock] SponsorBlock is not supported for " + extractor);
        return;
    }
    log_to(options, MMRL_LOG_INFO, "[SponsorBlock] Fetching SponsorBlock segments");
    const Value *idv = info.find("id");
    const std::string id = idv && idv->is_string() ? idv->as_string() : std::string();
    Value segments = Value::array();
    if (std::optional<Value> answer = sponsorblock_json(instance, sponsorblock_url(api, id, categories), options)) {
        if (answer->type() == Value::Type::Array) {
            for (const Value &d : answer->items()) {
                const Value *vid = d.find("videoID");
                if (vid && vid->is_string() && vid->as_string() == id) {
                    if (const Value *segs = d.find("segments")) segments = *segs;
                    break;
                }
            }
        }
    }
    ChapterLogger log = [&options](ChapterLog level, const std::string &msg) {
        log_to(options, level == ChapterLog::Info ? MMRL_LOG_INFO : level == ChapterLog::Warning ? MMRL_LOG_WARNING : MMRL_LOG_DEBUG,
               msg);
    };
    info.set("sponsorblock_chapters", sponsor_chapters(segments, info.find("duration"), log));
}

std::unique_ptr<mmrl_selection> select(mmrl_instance &instance, const mmrl_result &result, const mmrl_select_options &options) {
    if (result.kind != MMRL_RESULT_VIDEO) {
        throw Error(MMRL_ERR_INVALID_ARGUMENT, "formats can only be selected from a video result");
    }
    auto actions = std::make_shared<const std::vector<MetadataAction>>(metadata_actions(options));
    std::vector<std::string> sponsor_mark, sponsor_remove;
    for (const std::string &v : string_list(options.sponsorblock_mark, options.sponsorblock_mark_count, "sponsorblock_mark")) {
        add_sponsorblock_categories(sponsor_mark, v, false);
    }
    for (const std::string &v : string_list(options.sponsorblock_remove, options.sponsorblock_remove_count, "sponsorblock_remove")) {
        add_sponsorblock_categories(sponsor_remove, v, true);
    }
    std::vector<std::string> sponsor_query = sponsor_mark;
    for (const std::string &c : sponsor_remove) {
        if (std::find(sponsor_query.begin(), sponsor_query.end(), c) == sponsor_query.end()) sponsor_query.push_back(c);
    }
    const std::string sponsor_api = options.sponsorblock_api && *options.sponsorblock_api ? options.sponsorblock_api
                                                                                            : "https://sponsor.ajay.app";
    SortOptions sort;
    if (options.format_sort && *options.format_sort) sort.fields = split_sort_string(options.format_sort);
    sort.prefer_free = (options.flags & MMRL_SELECT_PREFER_FREE) != 0;
    sort.force = (options.flags & MMRL_SELECT_SORT_FORCE) != 0;
    std::vector<FormatEntry> sorted = sorted_format_entries(result, sort);
    add_request_fields(instance, result, sorted);
    if (sorted.empty()) throw Error(MMRL_ERR_NO_FORMAT, "no video formats found");
    /* process_video_result: a live stream keeps only the formats that download from its start with
       --live-from-start, and only the others without it. */
    if (is_live(result)) {
        const bool from_start = (options.flags & MMRL_SELECT_LIVE_FROM_START) != 0;
        sorted.erase(std::remove_if(sorted.begin(), sorted.end(),
                                    [&](const FormatEntry &e) { return result.candidates[e.candidate].is_from_start != from_start; }),
                     sorted.end());
        if (sorted.empty()) {
            throw Error(MMRL_ERR_NO_FORMAT, from_start ? "--live-from-start is passed, but there are no formats that can be "
                                                         "downloaded from the start. If you want to download from the "
                                                         "current time, use --no-live-from-start"
                                                       : "no video formats found");
        }
    }
    /* Each format's fragments, as yt-dlp's info and its chosen formats carry them. */
    for (FormatEntry &e : sorted) {
        const MediaCandidate &c = result.candidates[e.candidate];
        if (c.fragments) e.format.set("fragments", fragments_json(*c.fragments));
    }

    /* yt-dlp's _check_formats: each format is tested once, and a format already tested is not tested again. */
    if (options.check_formats > MMRL_CHECK_FORMATS_NONE) throw Error(MMRL_ERR_INVALID_ARGUMENT, "check_formats is not a mmrl_check_formats value");
    const std::string check_dir = options.check_formats_dir ? options.check_formats_dir : "";
    std::vector<std::optional<bool>> tested(sorted.size());
    auto test_one = [&](std::size_t i, bool warning) {
        if (tested[i]) return *tested[i];
        const MediaCandidate &media = result.candidates[sorted[i].candidate];
        bool ok;
        if (media.working) {
            ok = *media.working;
        } else {
            const std::string id = string_field(sorted[i].format, "format_id");
            log_to(options, MMRL_LOG_INFO, "[info] Testing format " + id);
            ok = test_format(instance, media, check_dir, [&options](mmrl_log_level level, const std::string &msg) { log_to(options, level, msg); });
            if (!ok) {
                const std::string msg = "Unable to download format " + id + ". Skipping...";
                if (warning) log_to(options, MMRL_LOG_WARNING, msg);
                else log_to(options, MMRL_LOG_INFO, "[info] " + msg);
            }
        }
        tested[i] = ok;
        sorted[i].format.set("__working", Value::boolean(ok));
        if (ok) sorted[i].format.erase("__needs_testing");
        return ok;
    };
    if (options.check_formats == MMRL_CHECK_FORMATS_ALL) {
        /* --check-all-formats: every format, best first, before anything is chosen; mmrl_check_all_formats has usually done it. */
        for (std::size_t i = sorted.size(); i-- > 0;) test_one(i, false);
        std::vector<FormatEntry> working;
        for (std::size_t i = 0; i < sorted.size(); ++i) {
            if (*tested[i]) working.push_back(std::move(sorted[i]));
        }
        sorted = std::move(working);
        if (sorted.empty()) throw Error(MMRL_ERR_NO_FORMAT, "requested format is not available");
    }

    SelectOptions select;
    select.check = options.check_formats == MMRL_CHECK_FORMATS_SELECTED ? SelectOptions::Check::Selected
                   : options.check_formats == MMRL_CHECK_FORMATS_DEFAULT ? SelectOptions::Check::Default
                                                                          : SelectOptions::Check::None;
    select.test = [&test_one](std::size_t i) { return test_one(i, true); };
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
        log_to(options, MMRL_LOG_DEBUG, "Default format spec: " + spec);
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
    }
    if (options.flags & MMRL_SELECT_GET_COMMENTS) {
        /* post_extract: yt-dlp fetches comments after the match filter and before the after_filter stage. */
        CommentsAnswer answer = get_comments(instance, result, info);
        if (answer.supported) {
            if (answer.comments) {
                const std::size_t n = answer.comments->items().size();
                log_to(options, MMRL_LOG_INFO, "[" + answer.adapter + "] Extracted " + std::to_string(n) + " comments");
                info.set("comments", std::move(*answer.comments));
                info.set("comment_count", Value::integer(static_cast<std::int64_t>(n)));
            } else {
                info.set("comments", Value());
                info.set("comment_count", Value());
            }
        }
    }
    if (!actions->empty()) run_metadata_actions(*actions, "after_filter", info, metadata_log(options.log, options.log_user_data));
    if (!sponsor_query.empty()) run_sponsorblock(instance, info, sponsor_query, sponsor_api, options);
    out->metadata_actions = actions;
    out->sponsorblock_query = !sponsor_query.empty();
    out->sponsorblock_remove = sponsor_remove;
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
        /* yt-dlp's "Remove copied info": what the video's fields already say (a missing field counts as None). */
        Value own = Value::object();
        for (const auto &member : pick.format.members()) {
            const Value *v = info.find(member.first);
            if (v ? json_text(*v) == json_text(member.second) : member.second.is_null()) continue;
            own.set(member.first, member.second);
        }
        downloads.push(std::move(own));
    }
    for (const auto &member : picks.back().format.members()) info.set(member.first, member.second);
    info.set("requested_downloads", std::move(downloads));
    info.set("_type", Value::string("video"));
    write_json(info, out->json);
    return out;
}

/* Python's repr of a string, as yt-dlp's messages quote URLs with !r. */
std::string python_repr(const std::string &s) {
    const char quote = s.find('\'') != std::string::npos && s.find('"') == std::string::npos ? '"' : '\'';
    std::string out(1, quote);
    for (char c : s) {
        if (c == quote || c == '\\') out += '\\';
        out += c;
    }
    return out + quote;
}

std::unique_ptr<mmrl_result> check_all_formats(mmrl_instance &instance, const mmrl_result &result, const mmrl_select_options &options) {
    if (result.kind != MMRL_RESULT_VIDEO) throw Error(MMRL_ERR_INVALID_ARGUMENT, "formats can only be checked in a video result");
    auto out = std::make_unique<mmrl_result>();
    out->kind = result.kind;
    out->adapter = result.adapter;
    out->adapter_key = result.adapter_key;
    out->names_adapter = result.names_adapter;
    out->title_generated = result.title_generated;
    out->transparent = result.transparent;
    out->url = result.url;
    out->info = result.info;
    out->candidates = result.candidates;
    const std::string dir = options.check_formats_dir ? options.check_formats_dir : "";

    /* Thumbnails: yt-dlp's check_thumbnails over a lazy list, best first. */
    std::vector<std::optional<bool>> thumb_ok;
    std::size_t thumb_count = 0;
    if (const Value *thumbs = out->info.find("thumbnails"); thumbs && thumbs->type() == Value::Type::Array) {
        thumb_count = thumbs->items().size();
    }
    thumb_ok.resize(thumb_count);
    auto test_thumb = [&](std::size_t i) {
        const Value &t = out->info.find("thumbnails")->items()[i];
        const Value *id = t.find("id");
        const std::string name = id && id->is_string() ? id->as_string() : id && id->is_number() ? json_text(*id) : "None";
        const std::string url = string_field(t, "url");
        log_to(options, MMRL_LOG_INFO, "[info] Testing thumbnail " + name);
        if (std::optional<std::string> error = head_request_error(instance, url)) {
            log_to(options, MMRL_LOG_INFO, "[info] Unable to connect to thumbnail " + name + " URL " + python_repr(url) + " - " + *error +
                                               ". Skipping...");
            thumb_ok[i] = false;
        } else {
            thumb_ok[i] = true;
        }
    };
    /* A thumbnail taken from the best one is chosen again from those that work, which tests them until one does. */
    const Value *thumbnail = out->info.find("thumbnail");
    const bool derived = thumb_count && thumbnail && thumbnail->is_string() &&
                         thumbnail->as_string() == string_field(out->info.find("thumbnails")->items().back(), "url");
    if (derived) {
        for (std::size_t i = thumb_count; i-- > 0;) {
            test_thumb(i);
            if (*thumb_ok[i]) break;
        }
    }

    /* Formats: every one, best first. */
    SortOptions sort;
    if (options.format_sort && *options.format_sort) sort.fields = split_sort_string(options.format_sort);
    sort.prefer_free = (options.flags & MMRL_SELECT_PREFER_FREE) != 0;
    sort.force = (options.flags & MMRL_SELECT_SORT_FORCE) != 0;
    std::vector<FormatEntry> sorted = sorted_format_entries(*out, sort);
    for (std::size_t i = sorted.size(); i-- > 0;) {
        MediaCandidate &media = out->candidates[sorted[i].candidate];
        if (media.working) continue;
        const std::string id = string_field(sorted[i].format, "format_id");
        log_to(options, MMRL_LOG_INFO, "[info] Testing format " + id);
        media.working = test_format(instance, media, dir, [&options](mmrl_log_level level, const std::string &msg) { log_to(options, level, msg); });
        if (!*media.working) log_to(options, MMRL_LOG_INFO, "[info] Unable to download format " + id + ". Skipping...");
    }
    std::vector<MediaCandidate> kept;
    for (MediaCandidate &c : out->candidates) {
        if (c.working.value_or(true)) kept.push_back(std::move(c));
    }
    out->candidates = std::move(kept);
    for (const MediaCandidate &c : out->candidates) out->media.push_back(make_media(c));

    /* The thumbnails not tested yet, then only those that work are kept. */
    for (std::size_t i = thumb_count; i-- > 0;) {
        if (!thumb_ok[i]) test_thumb(i);
    }
    if (thumb_count) {
        Value working = Value::array();
        for (std::size_t i = 0; i < thumb_count; ++i) {
            if (*thumb_ok[i]) working.push(out->info.find("thumbnails")->items()[i]);
        }
        const bool any = !working.items().empty();
        const std::string best = any ? string_field(working.items().back(), "url") : std::string();
        out->info.set("thumbnails", std::move(working));
        if (derived) {
            if (any) out->info.set("thumbnail", Value::string(best));
            else out->info.erase("thumbnail");
        }
    }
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

mmrl_status mmrl_check_all_formats(mmrl_instance *instance, const mmrl_result *result, const mmrl_select_options *options,
                                   mmrl_result **out_checked) {
    if (out_checked) *out_checked = nullptr;
    if (!instance) return MMRL_ERR_INVALID_ARGUMENT;
    std::string &error = instance->last_error;
    error.clear();
    try {
        if (!result || !out_checked) throw mmrl::Error(MMRL_ERR_INVALID_ARGUMENT, "result and out_checked are required");
        mmrl_select_options o;
        mmrl_select_options_init(&o);
        if (options) {
            if (options->struct_size < offsetof(mmrl_select_options, sub_langs)) {
                throw mmrl::Error(MMRL_ERR_INVALID_ARGUMENT, "options were not set up with mmrl_select_options_init");
            }
            std::memcpy(&o, options, std::min(options->struct_size, sizeof o));
            o.struct_size = sizeof o;
        }
        *out_checked = mmrl::check_all_formats(*instance, *result, o).release();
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
    }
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
        *out_selection = mmrl::select(*instance, *result, o).release();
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

mmrl_status mmrl_sorted_formats_json(mmrl_instance *instance, const mmrl_result *result, const mmrl_select_options *options,
                                     char **out_json) {
    if (out_json) *out_json = nullptr;
    if (!instance) return MMRL_ERR_INVALID_ARGUMENT;
    std::string &error = instance->last_error;
    error.clear();
    try {
        if (!result || !out_json) throw mmrl::Error(MMRL_ERR_INVALID_ARGUMENT, "result and out_json are required");
        if (result->kind != MMRL_RESULT_VIDEO) {
            throw mmrl::Error(MMRL_ERR_INVALID_ARGUMENT, "formats can only be listed for a video result");
        }
        mmrl::SortOptions sort;
        if (options) {
            if (options->struct_size < offsetof(mmrl_select_options, sub_langs)) {
                throw mmrl::Error(MMRL_ERR_INVALID_ARGUMENT, "options were not set up with mmrl_select_options_init");
            }
            if (options->format_sort && *options->format_sort) sort.fields = mmrl::split_sort_string(options->format_sort);
            sort.prefer_free = (options->flags & MMRL_SELECT_PREFER_FREE) != 0;
            sort.force = (options->flags & MMRL_SELECT_SORT_FORCE) != 0;
        }
        std::vector<mmrl::FormatEntry> sorted = mmrl::sorted_format_entries(*result, sort);
        mmrl::add_request_fields(*instance, *result, sorted);
        mmrl::Value formats = mmrl::Value::array();
        for (const mmrl::FormatEntry &e : sorted) formats.push(e.format);
        std::string json;
        mmrl::write_json(formats, json);
        char *copy = static_cast<char *>(std::malloc(json.size() + 1));
        if (!copy) throw std::bad_alloc();
        std::memcpy(copy, json.c_str(), json.size() + 1);
        *out_json = copy;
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
