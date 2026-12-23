/* yt-dlp's ffmpeg postprocessors, one function each. */
#include "ffmpeg.hpp"

#include "fileutil.hpp"
#include "internal.hpp"
#include "outtmpl.hpp"
#include "chapters.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <regex>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#if defined(__linux__) || defined(__APPLE__)
#include <cerrno>
#include <cstring>
#include <sys/xattr.h>
#endif

namespace fs = std::filesystem;

namespace mmrl {
namespace pp {

const std::vector<std::string> kCommonVideo = {"avi", "flv", "mkv", "mov", "mp4", "webm"};
const std::vector<std::string> kCommonAudio = {"aiff", "alac", "flac", "m4a", "mka", "mp3", "ogg", "opus", "wav"};

namespace {

struct AudioCodec {
    const char *name;
    const char *ext;
    const char *encoder; /* nullptr: let ffmpeg choose. */
    std::vector<std::string> opts;
};

const std::vector<AudioCodec> kAcodecs = {
    {"mp3", "mp3", "libmp3lame", {}},
    {"aac", "m4a", "aac", {"-f", "adts"}},
    {"m4a", "m4a", "aac", {"-bsf:a", "aac_adtstoasc"}},
    {"opus", "opus", "libopus", {}},
    {"vorbis", "ogg", "libvorbis", {}},
    {"flac", "flac", "flac", {}},
    {"alac", "m4a", nullptr, {"-acodec", "alac"}},
    {"wav", "wav", nullptr, {"-f", "wav"}},
};

const AudioCodec *acodec_of(const std::string &name) {
    for (const auto &a : kAcodecs) {
        if (name == a.name) return &a;
    }
    return nullptr;
}

bool contains(const std::vector<std::string> &list, const std::string &s) {
    return std::find(list.begin(), list.end(), s) != list.end();
}

std::string lower(std::string s) {
    for (char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

/* info.get(key) as a string, or nothing when absent or null. */
std::optional<std::string> str(const Value &info, const std::string &key) {
    const Value *v = info.find(key);
    if (!v || v->is_null()) return std::nullopt;
    if (v->is_string()) return v->as_string();
    return python_str(*v);
}

std::string required_str(const Value &info, const std::string &key) {
    auto s = str(info, key);
    if (!s) throw PostProcessingError{"the info dictionary has no " + key};
    return *s;
}

/* Python's `info.get(key) != 'none'`. */
bool not_none_codec(const Value &info, const char *key) {
    auto s = str(info, key);
    return !s || *s != "none";
}

/* PostProcessor._restrict_to: true when the postprocessor runs on this kind of file. */
bool restrict_to(const FFmpeg &f, const Value &info, bool video, bool audio, bool images) {
    const char *type = not_none_codec(info, "vcodec") ? "video" : not_none_codec(info, "acodec") ? "audio" : "images";
    bool allowed = type[0] == 'v' ? video : type[0] == 'a' ? audio : images;
    if (!allowed) f.to_screen(std::string("Skipping ") + type);
    return allowed;
}

/* os.replace. */
void replace_file(const std::string &from, const std::string &to) {
    std::error_code ec;
    fs::rename(path_from_utf8(from), path_from_utf8(to), ec);
    if (ec) {
        std::error_code ec2;
        fs::remove(path_from_utf8(to), ec2);
        fs::rename(path_from_utf8(from), path_from_utf8(to), ec);
    }
    if (ec) throw PostProcessingError{"Unable to rename " + from + " to " + to + ": " + ec.message()};
}

void fixup(FFmpeg &f, const std::string &msg, const std::string &filename, const std::vector<std::string> &options) {
    std::string temp = prepend_extension(filename, "temp");
    f.to_screen(msg + " of \"" + filename + "\"");
    f.run_ffmpeg(filename, temp, options);
    replace_file(temp, filename);
}

std::vector<std::string> cat(std::vector<std::string> a, const std::vector<std::string> &b) {
    a.insert(a.end(), b.begin(), b.end());
    return a;
}

std::string fmt_f(double d) {
    char buf[64];
    std::snprintf(buf, sizeof buf, "%f", d);
    return buf;
}

/* Python's '%d' % float: truncated toward zero. */
std::string fmt_d(double d) {
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.0f", std::trunc(d));
    std::string s = buf;
    return s == "-0" ? "0" : s;
}

}  // namespace

bool valid_audio_format(const std::string &mapping) {
    std::vector<std::string> names = {"best"};
    for (const auto &a : kAcodecs) names.push_back(a.name);
    std::string alt;
    for (const auto &n : names) alt += (alt.empty() ? "" : "|") + n;
    const std::string item = R"((?:\s*\w+\s*>)?\s*(?:)" + alt + R"()\s*)";
    return std::regex_match(mapping, std::regex(item + "(?:/" + item + ")*"));
}

namespace {
bool valid_mapping(const std::string &mapping, const std::vector<std::string> &exts) {
    std::string alt;
    for (const auto &n : exts) alt += (alt.empty() ? "" : "|") + n;
    const std::string item = R"((?:\s*\w+\s*>)?\s*(?:)" + alt + R"()\s*)";
    return std::regex_match(mapping, std::regex(item + "(?:/" + item + ")*"));
}

std::vector<std::string> convertor_exts() {
    std::vector<std::string> v = kCommonVideo;
    v.push_back("gif");
    std::sort(v.begin(), v.end());
    std::vector<std::string> a = kCommonAudio;
    a.push_back("aac");
    a.push_back("vorbis");
    std::sort(a.begin(), a.end());
    v.insert(v.end(), a.begin(), a.end());
    return v;
}
}  // namespace

bool valid_recode_format(const std::string &mapping) { return valid_mapping(mapping, convertor_exts()); }
bool valid_remux_format(const std::string &mapping) { return valid_mapping(mapping, convertor_exts()); }

/* ---- FFmpegMergerPP ---- */

Files merger(Context &c, Value &info) {
    FFmpeg f(c, "Merger");
    if (!restrict_to(f, info, true, true, false)) return {};
    const std::string filename = required_str(info, "filepath");
    const std::string temp = prepend_extension(filename, "temp");
    std::vector<std::string> args = {"-c", "copy"};
    int audio_streams = 0;
    const Value *requested = info.find("requested_formats");
    if (!requested || requested->type() != Value::Type::Array) throw PostProcessingError{"there are no formats to merge"};
    const auto &formats = requested->items();
    for (std::size_t i = 0; i < formats.size(); ++i) {
        const Value &fmt = formats[i];
        if (not_none_codec(fmt, "acodec")) {
            args.push_back("-map");
            args.push_back(std::to_string(i) + ":a:0");
            std::string protocol = str(fmt, "protocol").value_or("");
            if (protocol.rfind("m3u8", 0) == 0 && f.get_audio_codec(required_str(fmt, "filepath")) == std::optional<std::string>("aac")) {
                args.push_back("-bsf:a:" + std::to_string(audio_streams));
                args.push_back("aac_adtstoasc");
            }
            ++audio_streams;
        }
        if (not_none_codec(fmt, "vcodec")) {
            args.push_back("-map");
            args.push_back(std::to_string(i) + ":v:0");
        }
    }
    Files to_merge;
    if (const Value *m = info.find("__files_to_merge"); m && m->type() == Value::Type::Array) {
        for (const auto &v : m->items()) to_merge.push_back(v.as_string());
    }
    f.to_screen("Merging formats into \"" + filename + "\"");
    f.run_ffmpeg_multiple_files(to_merge, temp, args);
    replace_file(temp, filename);
    return to_merge;
}

/* ---- Fixups ---- */

Files fixup_stretched(Context &c, Value &info) {
    FFmpeg f(c, "FixupStretched");
    if (!restrict_to(f, info, true, false, false)) return {};
    const Value *ratio = info.find("stretched_ratio");
    if (ratio && ratio->is_number() && ratio->as_double() != 1.0) {
        fixup(f, "Fixing aspect ratio", required_str(info, "filepath"), cat(stream_copy_opts(), {"-aspect", fmt_f(ratio->as_double())}));
    }
    return {};
}

Files fixup_m4a(Context &c, Value &info) {
    FFmpeg f(c, "FixupM4a");
    if (!restrict_to(f, info, false, true, false)) return {};
    if (str(info, "container") == std::optional<std::string>("m4a_dash")) {
        fixup(f, "Correcting container", required_str(info, "filepath"), cat(stream_copy_opts(), {"-f", "mp4"}));
    }
    return {};
}

Files fixup_m3u8(Context &c, Value &info) {
    FFmpeg f(c, "FixupM3u8");
    if (!restrict_to(f, info, true, true, false)) return {};
    auto needs_fixup = [&]() {
        std::string ext = str(info, "ext").value_or("");
        if (ext != "mp4" && ext != "m4a") return false;
        if (str(info, "protocol").value_or("").rfind("m3u8", 0) != 0) return false;
        try {
            Value meta = f.get_metadata_object(required_str(info, "filepath"));
            const Value *format = nullptr;
            for (const auto &m : meta.members()) {
                if (lower(m.first) == "format") format = &m.second;
            }
            const Value *name = nullptr;
            if (format && format->is_object()) {
                for (const auto &m : format->members()) {
                    if (lower(m.first) == "format_name") name = &m.second;
                }
            }
            return name && name->is_string() && name->as_string() == "mpegts";
        } catch (const PostProcessingError &e) {
            f.warn("Unable to extract metadata: " + e.message);
            return true;
        }
    };
    if (needs_fixup()) {
        const std::string fp = required_str(info, "filepath");
        std::vector<std::string> args = {"-f", "mp4"};
        if (f.get_audio_codec(fp) == std::optional<std::string>("aac")) {
            args.push_back("-bsf:a");
            args.push_back("aac_adtstoasc");
        }
        fixup(f, "Fixing MPEG-TS in MP4 container", fp, cat(stream_copy_opts(), args));
    }
    return {};
}

Files fixup_timestamp(Context &c, Value &info, double trim) {
    FFmpeg f(c, "FixupTimestamp");
    if (!restrict_to(f, info, true, true, false)) return {};
    f.check_version();
    std::vector<std::string> opts;
    if (!c.tools.setts) {
        f.warn("A re-encode is needed to fix timestamps in older versions of ffmpeg. "
               "Please install ffmpeg 4.4 or later to fixup without re-encoding");
        opts = {"-vf", "setpts=PTS-STARTPTS"};
    } else {
        opts = {"-c", "copy", "-bsf", "setts=ts=TS-STARTPTS"};
    }
    opts = cat(opts, stream_copy_opts(false));
    opts.push_back("-ss");
    opts.push_back(python_float(trim));
    fixup(f, "Fixing frame timestamp", required_str(info, "filepath"), opts);
    return {};
}

Files fixup_duration(Context &c, Value &info) {
    FFmpeg f(c, "FixupDuration");
    if (!restrict_to(f, info, true, true, false)) return {};
    fixup(f, "Fixing video duration", required_str(info, "filepath"), stream_copy_opts());
    return {};
}

Files fixup_duplicate_moov(Context &c, Value &info) {
    FFmpeg f(c, "FixupDuplicateMoov");
    if (!restrict_to(f, info, true, true, false)) return {};
    fixup(f, "Fixing duplicate MOOV atoms", required_str(info, "filepath"), stream_copy_opts());
    return {};
}

/* ---- FFmpegExtractAudioPP ---- */

namespace {

std::vector<std::string> quality_args(const std::optional<double> &quality, const std::string &codec) {
    if (!quality) return {};
    if (*quality > 10) return {"-b:a", python_float(*quality) + "k"};
    double hi, lo;
    if (codec == "libmp3lame") std::tie(hi, lo) = std::make_pair(10.0, 0.0);
    else if (codec == "libvorbis") std::tie(hi, lo) = std::make_pair(0.0, 10.0);
    else if (codec == "aac") std::tie(hi, lo) = std::make_pair(0.1, 4.0);
    else if (codec == "libfdk_aac") std::tie(hi, lo) = std::make_pair(1.0, 5.0);
    else return {};
    /* limits = (worst, best): q = best + (worst - best) * quality / 10. */
    double q = lo + (hi - lo) * (*quality / 10);
    if (codec == "libfdk_aac") return {"-vbr", std::to_string(static_cast<long long>(q))};
    return {"-q:a", python_float(q)};
}

}  // namespace

Files extract_audio(Context &c, Value &info, const std::string &codec_mapping, const std::optional<double> &quality) {
    FFmpeg f(c, "ExtractAudio");
    if (!restrict_to(f, info, true, true, false)) return {};
    const std::string mapping = codec_mapping.empty() ? "best" : codec_mapping;
    std::string path = required_str(info, "filepath");
    std::string orig_path = path;
    const std::string ext = required_str(info, "ext");
    auto [target, skip] = resolve_mapping(ext, mapping);
    std::vector<std::string> common_audio = kCommonAudio;
    common_audio.push_back("wma");
    if (target == std::optional<std::string>("best") && contains(common_audio, ext)) {
        target.reset();
        skip = "the file is already in a common audio format";
    }
    if (!target || target->empty()) {
        f.to_screen("Not converting audio " + orig_path + "; " + skip);
        return {};
    }
    f.check_version();
    auto filecodec = f.get_audio_codec(path);
    if (!filecodec) throw PostProcessingError{"WARNING: unable to obtain file audio codec with ffprobe"};

    std::string extension, acodec;
    std::vector<std::string> more_opts;
    bool have_codec = true;
    if (*filecodec == "aac" && (*target == "m4a" || *target == "best")) {
        const AudioCodec *a = acodec_of("m4a");
        extension = a->ext;
        more_opts = a->opts;
        acodec = "copy";
    } else if (*target == "best" || *target == *filecodec) {
        if (const AudioCodec *a = acodec_of(*filecodec)) {
            extension = a->ext;
            more_opts = a->opts;
            acodec = "copy";
        } else {
            const AudioCodec *mp3 = acodec_of("mp3");
            extension = mp3->ext;
            acodec = mp3->encoder;
            more_opts = mp3->opts;
        }
    } else {
        const AudioCodec *a = acodec_of(*target);
        if (!a) throw PostProcessingError{"unsupported audio format " + *target};
        extension = a->ext;
        have_codec = a->encoder != nullptr;
        acodec = a->encoder ? a->encoder : "";
        more_opts = a->opts;
        if (acodec == "aac" && c.tools.fdk) {
            acodec = "libfdk_aac";
            more_opts.clear();
        }
    }
    if (!have_codec || acodec != "copy") more_opts = quality_args(quality, have_codec ? acodec : "");

    std::string temp_path = replace_extension(path, extension, ext);
    const std::string new_path = temp_path;
    if (new_path == path) {
        if (have_codec && acodec == "copy") {
            f.to_screen("Not converting audio " + orig_path + "; file is already in target format " + *target);
            return {};
        }
        orig_path = prepend_extension(path, "orig");
        temp_path = prepend_extension(path, "temp");
    }
    if (c.no_post_overwrites && file_exists(new_path) && file_exists(orig_path)) {
        f.to_screen("Post-process file " + new_path + " exists, skipping");
        return {};
    }
    f.to_screen("Destination: " + new_path);
    std::vector<std::string> opts = {"-vn"};
    if (have_codec) {
        opts.push_back("-acodec");
        opts.push_back(acodec);
    }
    opts = cat(opts, more_opts);
    try {
        f.run_ffmpeg(path, temp_path, opts);
    } catch (const PostProcessingError &e) {
        throw PostProcessingError{"audio conversion failed: " + e.message};
    }
    replace_file(path, orig_path);
    replace_file(temp_path, new_path);
    info.set("filepath", Value::string(new_path));
    info.set("ext", Value::string(extension));
    if (const Value *ft = info.find("filetime"); ft && ft->is_number()) {
        std::error_code ec;
        auto when = fs::file_time_type::clock::now() +
                    std::chrono::duration_cast<fs::file_time_type::duration>(
                        std::chrono::system_clock::from_time_t(static_cast<std::time_t>(ft->as_double())) - std::chrono::system_clock::now());
        fs::last_write_time(path_from_utf8(new_path), when, ec);
        if (ec) f.warn("Cannot update utime of audio file");
    }
    return {orig_path};
}

/* ---- FFmpegVideoConvertorPP and FFmpegVideoRemuxerPP ---- */

namespace {

Files convert(Context &c, Value &info, const std::string &mapping, bool remux) {
    FFmpeg f(c, remux ? "VideoRemuxer" : "VideoConvertor");
    if (!restrict_to(f, info, true, true, false)) return {};
    const std::string action = remux ? "remuxing" : "converting";
    const std::string filename = required_str(info, "filepath");
    const std::string source_ext = lower(required_str(info, "ext"));
    auto [target, skip] = resolve_mapping(source_ext, mapping);
    if (!skip.empty()) {
        f.to_screen("Not " + action + " media file \"" + filename + "\"; " + skip);
        return {};
    }
    const std::string outpath = replace_extension(filename, *target, source_ext);
    std::string title = action;
    title[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(title[0])));
    f.to_screen(title + " video from " + source_ext + " to " + *target + "; Destination: " + outpath);
    std::vector<std::string> opts;
    if (remux) {
        opts = stream_copy_opts();
    } else {
        opts = stream_copy_opts(false);
        if (*target == "avi") opts = cat(opts, {"-c:v", "libxvid", "-vtag", "XVID"});
    }
    f.run_ffmpeg(filename, outpath, opts);
    info.set("filepath", Value::string(outpath));
    info.set("format", Value::string(*target));
    info.set("ext", Value::string(*target));
    return {filename};
}

}  // namespace

Files video_convertor(Context &c, Value &info, const std::string &mapping) { return convert(c, info, mapping, false); }
Files video_remuxer(Context &c, Value &info, const std::string &mapping) { return convert(c, info, mapping, true); }

/* ---- FFmpegMetadataPP ---- */

namespace {

std::string ffmpeg_escape(const std::string &text) {
    std::string out;
    for (char ch : text) {
        if (ch == '\\' || ch == '=' || ch == ';' || ch == '#' || ch == '\n') out += '\\';
        out += ch;
    }
    return out;
}

std::string strip_nul(std::string s) {
    s.erase(std::remove(s.begin(), s.end(), '\0'), s.end());
    return s;
}

/* An insertion-ordered map of metadata names to values. */
using Meta = std::vector<std::pair<std::string, std::string>>;

void meta_set(Meta &m, const std::string &k, const std::string &v) {
    for (auto &p : m) {
        if (p.first == k) {
            p.second = v;
            return;
        }
    }
    m.emplace_back(k, v);
}

Meta &meta_group(std::vector<std::pair<std::string, Meta>> &groups, const std::string &name) {
    for (auto &g : groups) {
        if (g.first == name) return g.second;
    }
    groups.emplace_back(name, Meta{});
    return groups.back().second;
}

std::vector<std::string> metadata_opts(const Context &c, const Value &info) {
    std::vector<std::pair<std::string, Meta>> groups;
    auto add = [&](std::vector<std::string> meta_list, std::vector<std::string> info_list) {
        if (info_list.empty()) info_list = meta_list;
        std::vector<std::string> keys = {"meta_"};
        keys.insert(keys.end(), info_list.begin(), info_list.end());
        const Value *value = nullptr;
        for (const auto &k : keys) {
            const Value *v = info.find(k);
            if (v && !v->is_null()) {
                value = v;
                break;
            }
        }
        if (!value || (value->is_string() && value->as_string().empty())) return;
        std::string text;
        if (value->type() == Value::Type::Array) {
            for (std::size_t i = 0; i < value->items().size(); ++i) {
                if (i) text += ", ";
                text += python_str(value->items()[i]);
            }
        } else {
            text = python_str(*value);
        }
        text = strip_nul(text);
        for (const auto &m : meta_list) meta_set(meta_group(groups, "common"), m, text);
    };
    add({"title"}, {"track", "title"});
    add({"date"}, {"upload_date"});
    add({"description", "synopsis"}, {"description"});
    add({"purl", "comment"}, {"webpage_url"});
    add({"track"}, {"track_number"});
    add({"artist"}, {"artist", "artists", "creator", "creators", "uploader", "uploader_id"});
    add({"composer"}, {"composer", "composers"});
    add({"genre"}, {"genre", "genres", "categories", "tags"});
    add({"album"}, {"album", "series"});
    add({"album_artist"}, {"album_artist", "album_artists"});
    add({"disc"}, {"disc_number"});
    add({"show"}, {"series"});
    add({"season_number"}, {});
    add({"episode_id"}, {"episode", "episode_id"});
    add({"episode_sort"}, {"episode_number"});
    if (c.embed_metadata_compat) {
        add({"comment"}, {"description"});
        Meta &common = meta_group(groups, "common");
        common.erase(std::remove_if(common.begin(), common.end(), [](const auto &p) { return p.first == "synopsis"; }), common.end());
    }
    static const std::regex meta_re(R"(meta(\d+)?_(.+))");
    for (const auto &[key, value] : info.members()) {
        std::smatch m;
        if (value.is_null() || !std::regex_match(key, m, meta_re)) continue;
        if (!value.is_string()) continue; /* yt-dlp needs a string here. */
        meta_set(meta_group(groups, m[1].matched ? m[1].str() : "common"), m[2].str(), strip_nul(value.as_string()));
    }

    std::vector<std::string> out = {"-write_id3v1", "1"};
    for (const auto &[name, value] : meta_group(groups, "common")) {
        out.push_back("-metadata");
        out.push_back(name + "=" + value);
    }
    std::vector<const Value *> formats;
    const Value *requested = info.find("requested_formats");
    if (requested && requested->type() == Value::Type::Array && !requested->items().empty()) {
        for (const auto &v : requested->items()) formats.push_back(&v);
    } else {
        formats.push_back(&info);
    }
    int stream_idx = 0;
    for (const Value *fmt : formats) {
        int stream_count = (str(*fmt, "vcodec") != std::optional<std::string>("none") &&
                            str(*fmt, "acodec") != std::optional<std::string>("none"))
                               ? 2
                               : 1;
        std::string lang = str(*fmt, "language").value_or("");
        if (lang.size() == 3) {
            lang = lower(lang);
        } else {
            auto l = short2long(lower(lang));
            if (l) lang = *l;
        }
        for (int i = stream_idx; i < stream_idx + stream_count; ++i) {
            Meta &g = meta_group(groups, std::to_string(i));
            if (!lang.empty()) {
                bool has = false;
                for (const auto &p : g) has = has || p.first == "language";
                if (!has) g.emplace_back("language", lang);
            }
            for (const auto &[name, value] : g) {
                out.push_back("-metadata:s:" + std::to_string(i));
                out.push_back(name + "=" + value);
            }
        }
        stream_idx += stream_count;
    }
    return out;
}

std::vector<std::string> chapter_opts(const Value &chapters, const std::string &metadata_filename) {
    std::string content = ";FFMETADATA1\n";
    for (const auto &ch : chapters.items()) {
        auto num = [&](const char *k) {
            const Value *v = ch.find(k);
            if (!v || !v->is_number()) throw PostProcessingError{std::string("a chapter has no ") + k};
            return v->as_double();
        };
        content += "[CHAPTER]\nTIMEBASE=1/1000\n";
        content += "START=" + fmt_d(num("start_time") * 1000) + "\n";
        content += "END=" + fmt_d(num("end_time") * 1000) + "\n";
        auto title = str(ch, "title");
        if (title && !title->empty()) content += "title=" + ffmpeg_escape(*title) + "\n";
    }
    /* LF line ends on every system, as yt-dlp writes them on Linux and macOS (its Windows CRLF is not copied). */
    std::ofstream f(path_from_utf8(metadata_filename), std::ios::binary);
    f << content;
    if (!f) throw PostProcessingError{"Unable to write " + metadata_filename};
    return {"-map_metadata", "1"};
}

/* FFmpegMetadataPP._get_infojson_opts. */
std::vector<std::string> infojson_opts(FFmpeg &f, Value &info, std::string infofn, bool add_infojson_true) {
    Context &c = f.context();
    if (infofn.empty() || !file_exists(infofn)) {
        if (!add_infojson_true) return {};
        if (infofn.empty()) infofn = c.infojson_temp_name ? c.infojson_temp_name(info) : std::string();
        if (infofn.empty() || !c.write_infojson) return {};
        std::error_code ec;
        fs::path parent = path_from_utf8(infofn).parent_path();
        if (!parent.empty()) fs::create_directories(parent, ec);
        if (ec) {
            f.warn("Unable to create directory " + ec.message());
            return {};
        }
        f.debug("Writing info-json to: " + infofn);
        c.write_infojson(info, infofn);
        info.set("infojson_filename", Value::string(infofn));
    }
    auto [old_stream, new_stream] = f.get_stream_number(required_str(info, "filepath"), {"tags", "mimetype"},
                                                       Value::string("application/json"));
    std::vector<std::string> o;
    if (old_stream) {
        o = {"-map", "-0:" + std::to_string(*old_stream)};
        new_stream -= 1;
    }
    const std::string s = "-metadata:s:" + std::to_string(new_stream);
    return cat(o, {"-attach", ffmpeg_filename_argument(infofn), s, "mimetype=application/json", s, "filename=info.json"});
}

}  // namespace

Files embed_metadata(Context &c, Value &info, bool add_metadata, bool add_chapters, InfoJson add_infojson) {
    FFmpeg f(c, "Metadata");
    if (!restrict_to(f, info, true, true, false)) return {};
    f.fixup_chapters(info);
    const std::string filename = required_str(info, "filepath");
    std::string metadata_filename;
    Files files_to_delete;
    std::vector<std::string> options;
    const Value *chapters = info.find("chapters");
    if (add_chapters && chapters && chapters->type() == Value::Type::Array && !chapters->items().empty()) {
        metadata_filename = replace_extension(filename, "meta");
        options = cat(options, chapter_opts(*chapters, metadata_filename));
        files_to_delete.push_back(metadata_filename);
    }
    if (add_metadata) options = cat(options, metadata_opts(c, info));
    if (add_infojson != InfoJson::No) {
        const std::string ext = str(info, "ext").value_or("");
        if (ext == "mkv" || ext == "mka") {
            const std::string infojson_filename = str(info, "infojson_filename").value_or("");
            options = cat(options, infojson_opts(f, info, infojson_filename, add_infojson == InfoJson::Yes));
            if (infojson_filename.empty()) files_to_delete.push_back(str(info, "infojson_filename").value_or(""));
        } else if (add_infojson == InfoJson::Yes) {
            f.to_screen("The info-json can only be attached to mkv/mka files");
        }
    }
    if (options.empty()) {
        f.to_screen("There isn't any metadata to add");
        return {};
    }
    const std::string temp = prepend_extension(filename, "temp");
    f.to_screen("Adding metadata to \"" + filename + "\"");
    const std::string ext = required_str(info, "ext");
    std::vector<std::string> all = stream_copy_opts(ext != "m4a");
    if (ext == "m4a") all = cat(all, {"-vn", "-acodec", "copy"});
    all = cat(all, options);
    f.real_run_ffmpeg({{filename, {}}, {metadata_filename, {}}}, {{temp, all}});
    /* _delete_downloaded_files without info: __files_to_move is left alone. */
    Value no_info = Value::object();
    delete_downloaded_files(c, no_info, files_to_delete, false);
    replace_file(temp, filename);
    return {};
}

/* ---- Shared by the subtitle and thumbnail postprocessors ---- */

void delete_downloaded_files(Context &c, Value &info, const Files &files, bool message) {
    std::vector<std::string> unique;
    for (const auto &f : files) {
        if (!f.empty() && std::find(unique.begin(), unique.end(), f) == unique.end()) unique.push_back(f);
    }
    for (const auto &f : unique) {
        if (message && c.log) c.log(Level::Info, "Deleting original file " + f + " (pass -k to keep)");
        std::error_code ec;
        if (!fs::remove(path_from_utf8(f), ec) || ec) {
            if (c.log) c.log(Level::Warning, "Unable to delete file " + f);
        }
        if (Value *move = info.find("__files_to_move")) {
            if (move->is_object()) move->erase(f);
        }
    }
}

void finish_files(Context &c, Value &info, const Files &files) {
    if (!c.keep_video) {
        delete_downloaded_files(c, info, files, true);
        return;
    }
    Value *move = info.find("__files_to_move");
    if (!move || !move->is_object()) {
        info.set("__files_to_move", Value::object());
        move = info.find("__files_to_move");
    }
    for (const auto &f : files) {
        if (!f.empty() && !move->find(f)) move->set(f, Value::string(""));
    }
}

Value files_to_move_value(const std::vector<std::pair<std::string, std::string>> &files) {
    Value out = Value::object();
    for (const auto &[from, to] : files) out.set(from, Value::string(to));
    return out;
}

std::vector<std::pair<std::string, std::string>> files_to_move_list(const Value &info) {
    std::vector<std::pair<std::string, std::string>> out;
    const Value *move = info.find("__files_to_move");
    if (!move || !move->is_object()) return out;
    for (const auto &m : move->members()) out.emplace_back(m.first, m.second.is_string() ? m.second.as_string() : std::string());
    return out;
}

namespace {

Value &files_to_move(Value &info) {
    Value *move = info.find("__files_to_move");
    if (!move || !move->is_object()) {
        info.set("__files_to_move", Value::object());
        move = info.find("__files_to_move");
    }
    return *move;
}

/* info['__files_to_move'][to] = replace_extension(info['__files_to_move'][from], ext). yt-dlp
   raises KeyError when from isn't there; that can't happen with mmrl's downloads, so it is skipped. */
void move_alongside(Value &info, const std::string &from, const std::string &to, const std::string &ext, bool pop) {
    Value &move = files_to_move(info);
    const Value *target = move.find(from);
    if (!target || !target->is_string()) return;
    std::string new_target = replace_extension(target->as_string(), ext);
    if (pop) move.erase(from);
    move.set(to, Value::string(std::move(new_target)));
}

std::string read_bytes(const std::string &path) {
    std::ifstream in(path_from_utf8(path), std::ios::binary);
    if (!in) throw PostProcessingError{"Unable to open " + path};
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

/* open(path, encoding='utf-8').read(): universal newlines. */
std::string read_text(const std::string &path) {
    std::string raw = read_bytes(path);
    std::string out;
    out.reserve(raw.size());
    for (std::size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] == '\r') {
            out += '\n';
            if (i + 1 < raw.size() && raw[i + 1] == '\n') ++i;
        } else {
            out += raw[i];
        }
    }
    return out;
}

/* open(path, 'w', encoding='utf-8').write(text): CRLF on Windows, as Python's text mode. */
void write_text(const std::string &path, const std::string &text) {
    std::ofstream out(path_from_utf8(path), std::ios::out | std::ios::trunc);
    out << text;
    if (!out) throw PostProcessingError{"Unable to write " + path};
}

/* compat.imghdr.what(path) == 'webp'. */
bool is_webp(const std::string &path) {
    std::ifstream in(path_from_utf8(path), std::ios::binary);
    char h[12] = {};
    in.read(h, sizeof h);
    return in.gcount() >= 12 && std::string(h, 4) == "RIFF" && std::string(h + 8, 4) == "WEBP";
}

std::string lower_ascii(std::string s) {
    for (char &ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return s;
}

std::string join_list(const std::vector<std::string> &items) {
    std::string out;
    for (const auto &i : items) out += (out.empty() ? "" : ", ") + i;
    return out;
}

/* FFmpegThumbnailsConvertorPP.fixup_webp. */
void fixup_webp(FFmpeg &f, Value &info, std::size_t idx) {
    Value &thumb = info.find("thumbnails")->items()[idx];
    const std::string filename = str(thumb, "filepath").value_or("");
    const std::string ext = path_ext(filename);
    if (ext.empty() || lower_ascii(ext) == ".webp" || !is_webp(filename)) return;
    f.to_screen("Correcting thumbnail \"" + filename + "\" extension to webp");
    const std::string webp = replace_extension(filename, "webp");
    replace_file(filename, webp);
    thumb.set("filepath", Value::string(webp));
    move_alongside(info, filename, webp, "webp", true);
}

/* FFmpegThumbnailsConvertorPP.convert_thumbnail. */
std::string convert_thumbnail(FFmpeg &f, const std::string &filename, const std::string &target_ext) {
    const std::string converted = replace_extension(filename, target_ext);
    f.to_screen("Converting thumbnail \"" + filename + "\" to " + target_ext);
    std::vector<std::string> in_opts;
    if (path_ext(filename) != ".gif") in_opts = {"-f", "image2", "-pattern_type", "none"};
    std::vector<std::string> out_opts = {"-update", "1"};
    if (target_ext == "jpg") out_opts = cat(out_opts, {"-bsf:v", "mjpeg2jpeg"});
    f.real_run_ffmpeg({{filename, in_opts}}, {{converted, out_opts}});
    return converted;
}

bool thumbnails_list(Value &info) {
    const Value *t = info.find("thumbnails");
    return t && t->type() == Value::Type::Array && !t->items().empty();
}

}  // namespace

bool valid_subtitle_format(const std::string &format) {
    return format == "srt" || format == "vtt" || format == "ass" || format == "lrc";
}

bool valid_thumbnail_format(const std::string &mapping) {
    /* re.match: the mapping only has to start with a valid one. */
    static const std::string item = R"((?:\s*\w+\s*>)?\s*(?:jpg|png|webp)\s*)";
    return std::regex_search(mapping, std::regex("^" + item + "(?:/" + item + ")*"));
}

/* ---- FFmpegSubtitlesConvertorPP ---- */

/* run_pp makes info['__files_to_move'] before a postprocessor runs, so pointers into info stay put
   while it works. Called on its own, a postprocessor that moved nothing leaves info as it was. */
struct FilesToMoveScope {
    Value &info;
    bool had;
    explicit FilesToMoveScope(Value &i) : info(i), had(i.find("__files_to_move") != nullptr) { files_to_move(info); }
    ~FilesToMoveScope() {
        const Value *m = info.find("__files_to_move");
        if (!had && m && m->is_object() && m->members().empty()) info.erase("__files_to_move");
    }
    FilesToMoveScope(const FilesToMoveScope &) = delete;
    FilesToMoveScope &operator=(const FilesToMoveScope &) = delete;
};

Files subtitles_convertor(Context &c, Value &info, const std::string &format) {
    FFmpeg f(c, "SubtitlesConvertor");
    FilesToMoveScope scope(info);
    Value *subs = info.find("requested_subtitles");
    const std::string new_ext = format;
    const std::string new_format = format == "vtt" ? "webvtt" : format;
    if (!subs || subs->is_null()) {
        f.to_screen("There aren't any subtitles to convert");
        return {};
    }
    f.to_screen("Converting subtitles");
    Files sub_filenames;
    if (!subs->is_object()) return sub_filenames;
    for (std::size_t i = 0; i < subs->members().size(); ++i) {
        const std::string lang = subs->members()[i].first;
        const Value sub = subs->members()[i].second; /* The dict as it was; subs[lang] may be replaced below. */
        const std::string sub_path = str(sub, "filepath").value_or("");
        if (!file_exists(sub_path)) {
            f.warn("Skipping embedding " + lang + " subtitle because the file is missing");
            continue;
        }
        const std::string ext = str(sub, "ext").value_or("");
        if (ext == new_ext) {
            f.to_screen("Subtitle file for " + new_ext + " is already in the requested format");
            continue;
        } else if (ext == "json") {
            f.to_screen("You have requested to convert json subtitles into another format, which is currently not possible");
            continue;
        }
        std::string old_file = sub_path;
        sub_filenames.push_back(old_file);
        const std::string new_file = replace_extension(old_file, new_ext);
        if (ext == "dfxp" || ext == "ttml" || ext == "tt") {
            f.warn("You have requested to convert dfxp (TTML) subtitles into another format, which results in style information loss");
            const std::string srt_file = replace_extension(old_file, "srt");
            const std::string srt_data = dfxp2srt(read_bytes(old_file));
            write_text(srt_file, srt_data);
            old_file = srt_file;
            Value converted = Value::object();
            converted.set("ext", Value::string("srt"));
            converted.set("data", Value::string(srt_data));
            converted.set("filepath", Value::string(srt_file));
            subs->set(lang, std::move(converted));
            if (new_ext == "srt") continue;
            sub_filenames.push_back(srt_file);
        }
        f.run_ffmpeg(old_file, new_file, {"-f", new_format});
        Value converted = Value::object();
        converted.set("ext", Value::string(new_ext));
        converted.set("data", Value::string(read_text(new_file)));
        converted.set("filepath", Value::string(new_file));
        subs->set(lang, std::move(converted));
        move_alongside(info, sub_path, new_file, new_ext, false);
    }
    return sub_filenames;
}

/* ---- FFmpegEmbedSubtitlePP ---- */

Files embed_subtitle(Context &c, Value &info, bool already_have_subtitle) {
    static const std::vector<std::string> kExts = {"mp4", "mov", "m4a", "webm", "mkv", "mka"};
    FFmpeg f(c, "EmbedSubtitle");
    if (!restrict_to(f, info, true, true, false)) return {};
    const std::string ext = required_str(info, "ext");
    if (!contains(kExts, ext)) {
        f.to_screen("Subtitles can only be embedded in " + join_list(kExts) + " files");
        return {};
    }
    Value *subtitles = info.find("requested_subtitles");
    if (!subtitles || !subtitles->is_object() || subtitles->members().empty()) {
        f.to_screen("There aren't any subtitles to embed");
        return {};
    }
    const std::string filename = required_str(info, "filepath");
    std::vector<std::string> sub_langs, sub_names, sub_filenames;
    bool webm_vtt_warn = false, mp4_ass_warn = false;
    for (const auto &[lang, sub] : subtitles->members()) {
        const std::string path = str(sub, "filepath").value_or("");
        if (!file_exists(path)) {
            f.warn("Skipping embedding " + lang + " subtitle because the file is missing");
            continue;
        }
        const std::string sub_ext = str(sub, "ext").value_or("");
        if (sub_ext == "json") {
            f.warn("JSON subtitles cannot be embedded");
        } else if (ext != "webm" || sub_ext == "vtt") {
            sub_langs.push_back(lang);
            const Value *name = sub.find("name");
            sub_names.push_back(name && name->is_string() ? name->as_string() : "");
            sub_filenames.push_back(path);
        } else if (!webm_vtt_warn) {
            webm_vtt_warn = true;
            f.warn("Only WebVTT subtitles can be embedded in webm files");
        }
        if (!mp4_ass_warn && ext == "mp4" && sub_ext == "ass") {
            mp4_ass_warn = true;
            f.warn("ASS subtitles cannot be properly embedded in mp4 files; expect issues");
        }
    }
    if (sub_langs.empty()) return {};
    std::vector<std::string> inputs = {filename};
    inputs.insert(inputs.end(), sub_filenames.begin(), sub_filenames.end());
    std::vector<std::string> opts = cat(stream_copy_opts(true, ext), {"-map", "-0:s"});
    for (std::size_t i = 0; i < sub_langs.size(); ++i) {
        const std::string n = std::to_string(i);
        opts = cat(opts, {"-map", std::to_string(i + 1) + ":0"});
        opts = cat(opts, {"-metadata:s:s:" + n, "language=" + short2long(sub_langs[i]).value_or(sub_langs[i])});
        if (!sub_names[i].empty()) {
            opts = cat(opts, {"-metadata:s:s:" + n, "handler_name=" + sub_names[i], "-metadata:s:s:" + n, "title=" + sub_names[i]});
        }
    }
    const std::string temp = prepend_extension(filename, "temp");
    f.to_screen("Embedding subtitles in \"" + filename + "\"");
    f.run_ffmpeg_multiple_files(inputs, temp, opts);
    replace_file(temp, filename);
    return already_have_subtitle ? Files{} : sub_filenames;
}

/* ---- FFmpegThumbnailsConvertorPP ---- */

Files thumbnails_convertor(Context &c, Value &info, const std::string &mapping) {
    FFmpeg f(c, "ThumbnailsConvertor");
    FilesToMoveScope scope(info);
    Files files_to_delete;
    bool has_thumbnail = false;
    if (thumbnails_list(info)) {
        for (std::size_t idx = 0; idx < info.find("thumbnails")->items().size(); ++idx) {
            const std::string original = str(info.find("thumbnails")->items()[idx], "filepath").value_or("");
            if (original.empty()) continue;
            has_thumbnail = true;
            fixup_webp(f, info, idx);
            Value &thumb = info.find("thumbnails")->items()[idx];
            const std::string current = str(thumb, "filepath").value_or("");
            std::string thumbnail_ext = lower_ascii(path_ext(current));
            if (!thumbnail_ext.empty()) thumbnail_ext.erase(0, 1);
            if (thumbnail_ext == "jpeg") thumbnail_ext = "jpg";
            auto [target, skip] = resolve_mapping(thumbnail_ext, mapping);
            if (!skip.empty()) {
                f.to_screen("Not converting thumbnail \"" + current + "\"; " + skip);
                continue;
            }
            const std::string converted = convert_thumbnail(f, current, *target);
            info.find("thumbnails")->items()[idx].set("filepath", Value::string(converted));
            files_to_delete.push_back(current);
            move_alongside(info, current, converted, *target, false);
        }
    }
    if (!has_thumbnail) f.to_screen("There aren't any thumbnails to convert");
    return files_to_delete;
}

/* ---- EmbedThumbnailPP, as yt-dlp runs it without mutagen and AtomicParsley ---- */

Files embed_thumbnail(Context &c, Value &info, bool already_have_thumbnail) {
    FFmpeg f(c, "EmbedThumbnail");
    FilesToMoveScope scope(info);
    if (!restrict_to(f, info, true, true, false)) return {};
    const std::string filename = required_str(info, "filepath");
    std::string temp = prepend_extension(filename, "temp");
    if (!thumbnails_list(info)) {
        f.to_screen("There aren't any thumbnails to embed");
        return {};
    }
    std::optional<std::size_t> idx;
    const auto &thumbs = info.find("thumbnails")->items();
    for (std::size_t i = thumbs.size(); i-- > 0;) {
        if (!str(thumbs[i], "filepath").value_or("").empty()) {
            idx = i;
            break;
        }
    }
    if (!idx) {
        f.to_screen("There are no thumbnails on disk");
        return {};
    }
    std::string thumbnail_filename = str(thumbs[*idx], "filepath").value_or("");
    if (!file_exists(thumbnail_filename)) {
        f.warn("Skipping embedding the thumbnail because the file is missing.");
        return {};
    }
    FFmpeg convertor(c, "ThumbnailsConvertor");
    fixup_webp(convertor, info, *idx);
    const std::string original = thumbnail_filename = str(info.find("thumbnails")->items()[*idx], "filepath").value_or("");

    std::string thumbnail_ext = path_ext(thumbnail_filename);
    if (!thumbnail_ext.empty()) thumbnail_ext.erase(0, 1);
    const std::string ext = required_str(info, "ext");
    if (ext != "mkv" && ext != "mka" && thumbnail_ext != "jpg" && thumbnail_ext != "jpeg" && thumbnail_ext != "png") {
        thumbnail_filename = convert_thumbnail(convertor, thumbnail_filename, "png");
        thumbnail_ext = "png";
    }

    std::error_code mtime_ec;
    const auto mtime = fs::last_write_time(path_from_utf8(filename), mtime_ec);

    if (ext == "mp3") {
        std::vector<std::string> options = {"-c", "copy", "-map", "0:0", "-map", "1:0", "-write_id3v1", "1", "-id3v2_version", "3",
                                            "-metadata:s:v", "title=Album cover", "-metadata:s:v", "comment=Cover (front)"};
        f.to_screen("ffmpeg: Adding thumbnail to \"" + filename + "\"");
        f.run_ffmpeg_multiple_files({filename, thumbnail_filename}, temp, options);
    } else if (ext == "mkv" || ext == "mka") {
        std::vector<std::string> options = stream_copy_opts();
        std::string mime_ext = thumbnail_ext;
        for (std::size_t pos = 0; (pos = mime_ext.find("jpg", pos)) != std::string::npos; pos += 4) mime_ext.replace(pos, 3, "jpeg");
        const std::string mimetype = "image/" + mime_ext;
        auto [old_stream, new_stream] = f.get_stream_number(filename, {"tags", "mimetype"}, Value::string(mimetype));
        if (old_stream) {
            options = cat(options, {"-map", "-0:" + std::to_string(*old_stream)});
            new_stream -= 1;
        }
        const std::string s = "-metadata:s:" + std::to_string(new_stream);
        options = cat(options, {"-attach", ffmpeg_filename_argument(thumbnail_filename), s, "mimetype=" + mimetype, s,
                                "filename=cover." + thumbnail_ext});
        f.to_screen("ffmpeg: Adding thumbnail to \"" + filename + "\"");
        f.run_ffmpeg(filename, temp, options);
    } else if (ext == "m4a" || ext == "mp4" || ext == "m4v" || ext == "mov") {
        f.to_screen("Neither mutagen nor AtomicParsley was found. Falling back to ffmpeg");
        try {
            std::vector<std::string> options = cat(stream_copy_opts(), {"-map", "1"});
            auto [old_stream, new_stream] = f.get_stream_number(filename, {"disposition", "attached_pic"}, Value::number(1));
            if (old_stream) {
                options = cat(options, {"-map", "-0:" + std::to_string(*old_stream)});
                new_stream -= 1;
            }
            options = cat(options, {"-disposition:" + std::to_string(new_stream), "attached_pic"});
            f.to_screen("ffmpeg: Adding thumbnail to \"" + filename + "\"");
            f.run_ffmpeg_multiple_files({filename, thumbnail_filename}, temp, options);
        } catch (const PostProcessingError &err) {
            throw PostProcessingError{"Unable to embed using ffprobe & ffmpeg; " + err.message};
        }
    } else if (ext == "ogg" || ext == "opus" || ext == "flac") {
        /* yt-dlp needs mutagen here, which mmrl doesn't have. */
        throw PostProcessingError{"Embedding a thumbnail in ogg, opus and flac files is not supported yet"};
    } else {
        throw PostProcessingError{"Supported filetypes for thumbnail embedding are: mp3, mkv/mka, ogg/opus/flac, m4a/mp4/m4v/mov"};
    }

    if (temp != filename) replace_file(temp, filename);
    std::error_code utime_ec;
    if (!mtime_ec) fs::last_write_time(path_from_utf8(filename), mtime, utime_ec);
    if (mtime_ec || utime_ec) f.warn("Cannot update utime of file");
    const bool converted = original != thumbnail_filename;
    delete_downloaded_files(c, info, {converted || !already_have_thumbnail ? thumbnail_filename : std::string(),
                                      converted && !already_have_thumbnail ? original : std::string()},
                            false);
    return {};
}


namespace {

Value num_sub(const Value &a, const Value &b) {
    if (a.type() == Value::Type::Int && b.type() == Value::Type::Int) return Value::integer(a.as_int() - b.as_int());
    return Value::number((a.is_number() ? a.as_double() : 0.0) - (b.is_number() ? b.as_double() : 0.0));
}

Value time_of(const Value &chapter, const char *key) {
    const Value *v = chapter.find(key);
    return v && v->is_number() ? *v : Value::integer(0);
}

/* os.utime with the time a file had before. */
void restore_mtime(const FFmpeg &f, const std::string &path, const fs::file_time_type &mtime) {
    std::error_code ec;
    fs::last_write_time(path_from_utf8(path), mtime, ec);
    if (ec) f.warn("Cannot update utime of file");
}

}  // namespace

Files modify_chapters(Context &c, Value &info, const ChapterRemoval &removal, bool force_keyframes, bool real_download) {
    FFmpeg f(c, "ModifyChapters");
    if (!restrict_to(f, info, true, true, false)) return {};
    f.fixup_chapters(info);
    ChapterLogger log = [&c](ChapterLog level, const std::string &msg) {
        if (c.log) c.log(level == ChapterLog::Info ? Level::Info : level == ChapterLog::Warning ? Level::Warning : Level::Debug, msg);
    };
    const Value *chapters_in = info.find("chapters");
    const Value *sponsors_in = info.find("sponsorblock_chapters");
    MarkedChapters marked = mark_chapters_to_remove(removal, chapters_in ? *chapters_in : Value::array(),
                                                    sponsors_in ? *sponsors_in : Value::array(), log);
    if (marked.chapters.items().empty() && marked.sponsors.items().empty()) return {};

    const std::string filepath = required_str(info, "filepath");
    const double real_duration = f.real_video_duration(filepath);
    if (marked.chapters.items().empty()) {
        /* One chapter for the whole video, for the SponsorBlock chapters to cut into. */
        Value whole = Value::object();
        whole.set("start_time", Value::integer(0));
        const Value *dur = info.find("duration");
        whole.set("end_time", dur && dur->is_number() && dur->as_double() != 0.0 ? *dur : Value::number(real_duration));
        const Value *title = info.find("title");
        whole.set("title", title ? *title : Value());
        marked.chapters.push(std::move(whole));
    }
    ArrangedChapters arranged = arrange_chapters(removal, marked.chapters, marked.sponsors);
    info.set("chapters", arranged.chapters);
    if (arranged.cuts.empty()) return {};
    if (arranged.chapters.items().empty()) {
        f.warn("You have requested to remove the entire video, which is not possible");
        return {};
    }

    const Value *dur = info.find("duration");
    const std::optional<double> original =
        dur && dur->is_number() && dur->as_double() != 0.0 ? std::optional<double>(dur->as_double()) : std::nullopt;
    const Value new_duration = time_of(arranged.chapters.items().back(), "end_time");
    info.set("duration", new_duration);
    auto mismatch = [](double a, std::optional<double> b, double tolerance) {
        return a != 0.0 && b && *b != 0.0 && std::fabs(a - *b) > tolerance;
    };
    if (mismatch(real_duration, original, 1)) {
        if (!mismatch(real_duration, new_duration.as_double(), 2)) {
            f.to_screen("Skipping ModifyChapters since the video appears to be already cut");
            return {};
        }
        if (!real_download) {
            throw PostProcessingError{"Cannot cut video since the real and expected durations mismatch. "
                                      "Different chapters may have already been removed"};
        }
        f.debug("Expected and actual durations mismatch");
    }

    std::vector<Value> concat_opts = make_concat_opts(arranged.cuts, real_duration);
    std::string spec;
    for (const Value &o : concat_opts) {
        if (!spec.empty()) spec += ", ";
        const Value *in = o.find("inpoint");
        const Value *out = o.find("outpoint");
        spec += (in ? in->as_string() : std::string("0.0")) + "-" + (out ? out->as_string() : std::string("inf"));
    }
    f.debug("Concat spec = " + spec);

    auto cut = [&](const std::string &filename, bool keyframes) {
        std::string in_file = filename;
        const std::string out_file = prepend_extension(filename, "temp");
        if (keyframes) {
            std::vector<double> times;
            for (const auto &range : arranged.cuts) {
                times.push_back(range.first.as_double());
                times.push_back(range.second.as_double());
            }
            in_file = f.force_keyframes(in_file, times);
        }
        f.to_screen("Removing chapters from " + filename);
        f.concat_files(std::vector<std::string>(concat_opts.size(), in_file), out_file, concat_opts);
        if (in_file != filename) {
            Value none = Value::object();
            delete_downloaded_files(c, none, {in_file}, false);
        }
        return out_file;
    };

    std::vector<std::pair<std::string, std::string>> in_out;
    in_out.emplace_back(filepath, cut(filepath, force_keyframes));
    if (const Value *subs = info.find("requested_subtitles"); subs && subs->is_object()) {
        for (const auto &m : subs->members()) {
            if (!m.second.is_object()) continue;
            const Value *fp = m.second.find("filepath");
            std::error_code ec;
            /* The file may have gone with --embed-subs. */
            if (!fp || !fp->is_string() || fp->as_string().empty() || !fs::exists(path_from_utf8(fp->as_string()), ec)) continue;
            const std::string ext = str(m.second, "ext").value_or("");
            if (!valid_subtitle_format(ext)) {
                f.warn("Cannot remove chapters from external " + ext + " subtitles; \"" + fp->as_string() + "\" is now out of sync");
                continue;
            }
            in_out.emplace_back(fp->as_string(), cut(fp->as_string(), false));
        }
    }
    /* Rename only once every file is cut. */
    Files uncut_files;
    for (const auto &[in_file, out_file] : in_out) {
        std::error_code ec;
        const auto mtime = fs::last_write_time(path_from_utf8(in_file), ec);
        const std::string uncut = prepend_extension(in_file, "uncut");
        replace_file(in_file, uncut);
        replace_file(out_file, in_file);
        if (!ec) restore_mtime(f, in_file, mtime);
        uncut_files.push_back(uncut);
    }
    return uncut_files;
}

Files split_chapters(Context &c, Value &info, bool force_keyframes) {
    FFmpeg f(c, "SplitChapters");
    if (!restrict_to(f, info, true, true, false)) return {};
    f.fixup_chapters(info);
    Value *chapters = info.find("chapters");
    if (!chapters || chapters->type() != Value::Type::Array || chapters->items().empty()) {
        f.to_screen("Chapter information is unavailable");
        return {};
    }
    const std::string filepath = required_str(info, "filepath");
    std::string in_file = filepath;
    auto &list = chapters->items();
    if (force_keyframes && list.size() > 1) {
        std::vector<double> starts;
        for (const Value &ch : list) starts.push_back(time_of(ch, "start_time").as_double());
        in_file = f.force_keyframes(in_file, starts);
    }
    f.to_screen("Splitting video by chapters; " + std::to_string(list.size()) + " chapters found");
    for (std::size_t idx = 0; idx < list.size(); ++idx) {
        Value &chapter = list[idx];
        Value named = info;
        named.set("section_number", Value::integer(static_cast<std::int64_t>(idx + 1)));
        const Value *title = chapter.find("title");
        named.set("section_title", title ? *title : Value());
        const Value *start = chapter.find("start_time");
        named.set("section_start", start ? *start : Value());
        const Value *end = chapter.find("end_time");
        named.set("section_end", end ? *end : Value());
        if (!c.prepare_filename) throw PostProcessingError{"Splitting chapters needs the download's output template"};
        const std::string destination = c.prepare_filename(named, "chapter");
        std::error_code ec;
        fs::path parent = path_from_utf8(destination).parent_path();
        if (!parent.empty()) fs::create_directories(parent, ec);
        if (ec) throw PostProcessingError{"Unable to create directory " + path_to_utf8(parent) + ": " + ec.message()};
        chapter.set("filepath", Value::string(destination));
        char num[32];
        std::snprintf(num, sizeof num, "%03zu", idx + 1);
        f.to_screen(std::string("Chapter ") + num + "; Destination: " + destination);
        const Value s = time_of(chapter, "start_time");
        f.real_run_ffmpeg({{in_file, {"-ss", python_str(s), "-t", python_str(num_sub(time_of(chapter, "end_time"), s))}}},
                          {{destination, stream_copy_opts()}});
    }
    if (in_file != filepath) {
        Value none = Value::object();
        delete_downloaded_files(c, none, {in_file}, false);
    }
    return {};
}


namespace {

/* write_xattr's XAttrMetadataError reasons. */
enum class XattrResult { Ok, NoSpace, ValueTooLong, NotSupported, Unavailable };

XattrResult write_xattr(const std::string &path, const std::string &key, const std::string &value) {
#if defined(_WIN32)
    /* NTFS alternate data streams, as yt-dlp writes them on Windows. */
    fs::path stream = path_from_utf8(path);
    stream += path_from_utf8(":" + key);
    std::ofstream out(stream, std::ios::binary | std::ios::trunc);
    if (!out) return XattrResult::NotSupported;
    out.write(value.data(), static_cast<std::streamsize>(value.size()));
    out.close();
    return out ? XattrResult::Ok : XattrResult::NoSpace;
#elif defined(__linux__) || defined(__APPLE__)
#if defined(__APPLE__)
    const int rc = setxattr(path.c_str(), key.c_str(), value.data(), value.size(), 0, 0);
#else
    const int rc = setxattr(path.c_str(), key.c_str(), value.data(), value.size(), 0);
#endif
    if (rc == 0) return XattrResult::Ok;
    const int err = errno;
#ifdef EDQUOT
    if (err == EDQUOT) return XattrResult::NoSpace;
#endif
    if (err == ENOSPC) return XattrResult::NoSpace;
    if (err == E2BIG || err == ERANGE) return XattrResult::ValueTooLong;
    return XattrResult::NotSupported;
#else
    (void)path;
    (void)key;
    (void)value;
    return XattrResult::Unavailable;
#endif
}

/* hyphenate_date: "20240131" becomes "2024-01-31". */
std::string hyphenate_date(const std::string &date) {
    if (date.size() == 8 && std::all_of(date.begin(), date.end(), [](char ch) { return ch >= '0' && ch <= '9'; })) {
        return date.substr(0, 4) + "-" + date.substr(4, 2) + "-" + date.substr(6, 2);
    }
    return date;
}

}  // namespace

Files xattr_metadata(Context &c, Value &info) {
    FFmpeg f(c, "XAttrMetadata");
    const std::string filepath = required_str(info, "filepath");
    std::error_code ec;
    const auto mtime = fs::last_write_time(path_from_utf8(filepath), ec);
    if (ec) throw PostProcessingError{"Unable to read " + filepath + ": " + ec.message()};
    f.to_screen("Writing metadata to file's xattrs");
    static const char *const kMapping[][2] = {
        {"user.xdg.referrer.url", "webpage_url"},  {"user.dublincore.title", "title"},
        {"user.dublincore.date", "upload_date"},   {"user.dublincore.contributor", "uploader"},
        {"user.dublincore.format", "format"},      {"user.dublincore.description", "description"},
        {"com.apple.metadata:kMDItemWhereFroms", "webpage_url"},
    };
    for (const auto &entry : kMapping) {
        const std::string xattrname = entry[0];
        const Value *v = info.find(entry[1]);
        if (!v || v->is_null() || (v->is_string() && v->as_string().empty()) || (v->is_number() && v->as_double() == 0.0) ||
            (v->type() == Value::Type::Bool && !v->as_bool())) {
            continue;
        }
        std::string value = v->is_string() ? v->as_string() : python_str(*v);
        if (std::string(entry[1]) == "upload_date") {
            value = hyphenate_date(value);
        } else if (xattrname == "com.apple.metadata:kMDItemWhereFroms") {
#if !defined(__APPLE__)
            continue; /* A colon in the name fails on NTFS and Linux. */
#else
            value = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                    "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
                    "<plist version=\"1.0\">\n<array>\n\t<string>" + value + "</string>\n</array>\n</plist>";
#endif
        }
        switch (write_xattr(filepath, xattrname, value)) {
            case XattrResult::Ok: break;
            case XattrResult::NoSpace:
                f.warn("There's no disk space left, disk quota exceeded or filesystem xattr limit exceeded. Extended attribute \"" +
                       xattrname + "\" was not written.");
                break;
            case XattrResult::ValueTooLong:
                f.warn("Unable to write extended attribute \"" + xattrname + "\" due to too long values.");
                break;
            case XattrResult::NotSupported:
#if defined(_WIN32)
                throw PostProcessingError{"This filesystem doesn't support extended attributes. You need to use NTFS"};
#else
                throw PostProcessingError{
                    "This filesystem doesn't support extended attributes. You may have to enable them in your \"/etc/fstab\""};
#endif
            case XattrResult::Unavailable:
                throw PostProcessingError{"Couldn't find a way to set the xattrs on this system"};
        }
    }
    restore_mtime(f, filepath, mtime);
    return {};
}

Value playlist_infodict(const Value &playlist) {
    auto get = [&](const char *key) {
        const Value *v = playlist.find(key);
        return v ? *v : Value();
    };
    auto truthy = [](const Value &v) {
        return !(v.type() == Value::Type::Null || (v.is_string() && v.as_string().empty()));
    };
    Value out = Value::object();
    out.set("playlist_count", get("playlist_count"));
    out.set("playlist", truthy(get("title")) ? get("title") : get("id"));
    out.set("playlist_id", get("id"));
    out.set("playlist_title", get("title"));
    out.set("playlist_uploader", get("uploader"));
    out.set("playlist_uploader_id", get("uploader_id"));
    out.set("playlist_channel", get("channel"));
    out.set("playlist_channel_id", get("channel_id"));
    out.set("playlist_webpage_url", get("webpage_url"));
    const Value url = get("webpage_url");
    if (url.is_string() && !url.as_string().empty()) {
        out.set("webpage_url", url);
        /* url_basename and get_domain. */
        std::string rest = url.as_string();
        if (std::size_t scheme = rest.find("://"); scheme != std::string::npos) rest = rest.substr(scheme + 3);
        rest = rest.substr(0, rest.find_first_of("?#"));
        std::size_t slash = rest.find('/');
        std::string host = rest.substr(0, slash);
        std::string path = slash == std::string::npos ? std::string() : rest.substr(slash);
        const std::string &page = url.as_string();
        if (page.compare(0, 7, "http://") == 0 || page.compare(0, 8, "https://") == 0) {
            /* urlparse takes ";params" off the last segment of the path. */
            std::size_t last = path.rfind('/');
            if (path.find(';', last == std::string::npos ? 0 : last) != std::string::npos) path = path.substr(0, path.find(';'));
        }
        while (!path.empty() && path.back() == '/') path.pop_back();
        out.set("webpage_url_basename", Value::string(path.substr(path.rfind('/') + 1)));
        if (std::size_t at = host.rfind('@'); at != std::string::npos) host = host.substr(at + 1);
        if (host.compare(0, 4, "www.") == 0) host = host.substr(4);
        out.set("webpage_url_domain", Value::string(host));
    }
    out.set("playlist_index", Value::integer(0));
    std::int64_t last = 0;
    if (const Value *req = playlist.find("requested_entries"); req && req->type() == Value::Type::Array) {
        for (const Value &i : req->items()) {
            if (i.is_number()) last = std::max(last, static_cast<std::int64_t>(i.as_double()));
        }
    }
    out.set("__last_playlist_index", Value::integer(last));
    out.set("extractor", get("extractor"));
    out.set("extractor_key", get("extractor_key"));
    return out;
}

Files concat_playlist(Context &c, Value &info, bool only_multi_video) {
    FFmpeg f(c, "Concat");
    if (!restrict_to(f, info, true, true, false)) return {};
    static const Value no_entries = Value::array();
    const Value *entries_v = info.find("entries");
    const Value &entries = entries_v && entries_v->type() == Value::Type::Array ? *entries_v : no_entries;
    auto truthy = [](const Value &e) {
        switch (e.type()) {
            case Value::Type::Null: return false;
            case Value::Type::Object: return !e.members().empty();
            case Value::Type::Array: return !e.items().empty();
            case Value::Type::String: return !e.as_string().empty();
            case Value::Type::Bool: return e.as_bool();
            default: return e.as_double() != 0;
        }
    };
    bool any = false;
    for (const Value &e : entries.items()) any = any || truthy(e);
    const auto type = str(info, "_type");
    if (!any || (only_multi_video && (!type || *type != "multi_video"))) return {};
    auto first_download = [](const Value &e) -> const Value * {
        if (e.type() != Value::Type::Object) return nullptr;
        const Value *reqs = e.find("requested_downloads");
        if (!reqs || reqs->type() != Value::Type::Array || reqs->items().empty()) return nullptr;
        return &reqs->items()[0];
    };
    for (const Value &e : entries.items()) {
        if (e.type() != Value::Type::Object) continue;
        const Value *reqs = e.find("requested_downloads");
        if (reqs && reqs->type() == Value::Type::Array && reqs->items().size() > 1) {
            throw PostProcessingError{"Concatenation is not supported when downloading multiple separate formats"};
        }
    }
    std::vector<std::string> in_files;
    for (const Value &e : entries.items()) {
        const Value *d = first_download(e);
        if (!d || d->type() != Value::Type::Object) continue;
        if (const Value *fp = d->find("filepath"); fp && fp->type() != Value::Type::Null) in_files.push_back(python_str(*fp));
    }
    if (in_files.size() < entries.items().size()) throw PostProcessingError{"Aborting concatenation because some downloads failed"};

    /* traverse_obj's first path with any result: the downloads' ext, else the entries'. */
    std::vector<Value> exts;
    for (const Value &e : entries.items()) {
        const Value *d = first_download(e);
        if (!d || d->type() != Value::Type::Object) continue;
        if (const Value *x = d->find("ext"); x && x->type() != Value::Type::Null) exts.push_back(*x);
    }
    if (exts.empty()) {
        for (const Value &e : entries.items()) {
            if (e.type() != Value::Type::Object) continue;
            if (const Value *x = e.find("ext"); x && x->type() != Value::Type::Null) exts.push_back(*x);
        }
    }
    bool same_ext = !exts.empty();
    for (const Value &x : exts) same_ext = same_ext && python_str(x) == python_str(exts[0]);
    const Value ext = same_ext ? exts[0] : Value::string("mkv");

    /* ChainMap({'ext': ...}, info, _playlist_infodict(info)): info wins over the playlist fields. */
    Value fields = playlist_infodict(info);
    for (const auto &m : info.members()) fields.set(m.first, m.second);
    fields.set("ext", ext);
    if (!c.prepare_filename) throw PostProcessingError{"Concatenating a playlist needs the download's output template"};
    const std::string out_file = c.prepare_filename(fields, "pl_video");

    std::error_code ec;
    fs::path parent = path_from_utf8(out_file).parent_path();
    if (!parent.empty()) fs::create_directories(parent, ec);
    if (ec) throw PostProcessingError{"Unable to create directory " + path_to_utf8(parent) + ": " + ec.message()};

    Files files_to_delete;
    if (in_files.size() == 1) {
        if (fs::weakly_canonical(path_from_utf8(in_files[0]), ec) != fs::weakly_canonical(path_from_utf8(out_file), ec)) {
            f.to_screen("Moving \"" + in_files[0] + "\" to \"" + out_file + "\"");
        }
        replace_file(in_files[0], out_file);
    } else {
        /* Every file is probed before they are compared, as yt-dlp does. */
        std::vector<std::vector<std::string>> all_codecs;
        for (std::size_t i = 0; i < in_files.size(); ++i) {
            std::vector<std::string> codecs;
            const Value meta = f.get_metadata_object(in_files[i]);
            if (const Value *streams = meta.find("streams"); streams && streams->type() == Value::Type::Array) {
                for (const Value &st : streams->items()) {
                    if (st.type() != Value::Type::Object) continue;
                    if (const Value *n = st.find("codec_name"); n && n->type() != Value::Type::Null) codecs.push_back(python_str(*n));
                }
            }
            std::string joined;
            for (const auto &name : codecs) joined += (joined.empty() ? "" : ", ") + name;
            f.debug("Codecs = " + joined);
            all_codecs.push_back(std::move(codecs));
        }
        for (const auto &codecs : all_codecs) {
            if (codecs != all_codecs[0]) {
                throw PostProcessingError{"The files have different streams/codecs and cannot be concatenated. "
                                          "Either select different formats or --recode-video them to a common format"};
            }
        }
        f.to_screen("Concatenating " + std::to_string(in_files.size()) + " files; Destination: " + out_file);
        f.concat_files(in_files, out_file);
        files_to_delete = in_files;
    }
    Value download = Value::object();
    download.set("filepath", Value::string(out_file));
    download.set("ext", ext);
    Value downloads = Value::array();
    downloads.push(std::move(download));
    info.set("requested_downloads", std::move(downloads));
    return files_to_delete;
}

}  // namespace pp
}  // namespace mmrl
