/* yt-dlp's ffmpeg postprocessors, one function each. */
#include "ffmpeg.hpp"

#include "fileutil.hpp"
#include "internal.hpp"
#include "outtmpl.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <regex>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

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

}  // namespace

Files embed_metadata(Context &c, Value &info, bool add_metadata, bool add_chapters) {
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
    for (const auto &d : files_to_delete) {
        std::error_code ec;
        if (!fs::remove(path_from_utf8(d), ec) || ec) f.warn("Unable to delete file " + d);
    }
    replace_file(temp, filename);
    return {};
}

}  // namespace pp
}  // namespace mmrl
