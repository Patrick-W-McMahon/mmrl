/*
 * The files written beside a video, and the subtitle choice, as yt-dlp's
 * YoutubeDL.process_subtitles, _write_subtitles, _write_thumbnails,
 * _write_description and _write_info_json do them.
 */
#include "extras.hpp"

#include "ffmpeg.hpp"
#include "fileutil.hpp"
#include "internal.hpp"
#include "outtmpl.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <thread>
#include <cctype>
#include <cstdint>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <optional>
#include <regex>
#include <string>
#include <vector>

namespace mmrl {
namespace {

std::string trim(const std::string &s) {
    std::size_t b = 0, e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

bool starts_with(const std::string &s, const std::string &prefix) { return s.compare(0, prefix.size(), prefix) == 0; }

void add_unique(std::vector<std::string> &list, const std::string &item) {
    if (std::find(list.begin(), list.end(), item) == list.end()) list.push_back(item);
}

/* yt-dlp's orderedSet_from_options with {"all": all} and use_regex. */
std::vector<std::string> ordered_from_options(const std::vector<std::string> &options, const std::vector<std::string> &all,
                                              std::vector<std::string> requested, bool use_regex) {
    for (std::string val : options) {
        bool discard = !val.empty() && val[0] == '-';
        if (discard) val = val.substr(1);
        if (val == "all") {
            std::vector<std::string> expanded;
            for (const std::string &item : all) {
                if (!discard) expanded.push_back(item);
                else expanded.push_back(!item.empty() && item[0] == '-' ? item.substr(1) : "-" + item);
            }
            requested = ordered_from_options(expanded, all, std::move(requested), false);
            continue;
        }
        std::vector<std::string> current;
        if (use_regex) {
            std::regex re;
            try {
                re = std::regex(val, std::regex::ECMAScript | std::regex::icase);
            } catch (const std::regex_error &) {
                throw Error(MMRL_ERR_INVALID_ARGUMENT, "Wrong regex for subtitlelangs: " + val);
            }
            for (const std::string &item : all) {
                if (std::regex_match(item, re)) current.push_back(item);
            }
        } else if (std::find(all.begin(), all.end(), val) != all.end()) {
            current.push_back(val);
        } else {
            throw Error(MMRL_ERR_INVALID_ARGUMENT, val);
        }
        if (discard) {
            for (const std::string &item : current) requested.erase(std::remove(requested.begin(), requested.end(), item), requested.end());
        } else {
            requested.insert(requested.end(), current.begin(), current.end());
        }
    }
    std::vector<std::string> out;
    for (const std::string &item : requested) add_unique(out, item);
    return out;
}

std::string ext_of(const Value &track) {
    const Value *e = track.find("ext");
    return e && e->is_string() ? e->as_string() : std::string();
}

}  // namespace

std::vector<std::string> split_sub_langs(const std::string &value) {
    std::vector<std::string> out;
    std::size_t pos = 0;
    for (;;) {
        std::size_t comma = value.find(',', pos);
        std::string part = trim(value.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos));
        if (!part.empty()) out.push_back(part);
        if (comma == std::string::npos) break;
        pos = comma + 1;
    }
    return out;
}

Value select_subtitles(const std::string &video_id, const Value *subtitles, const Value *automatic_captions,
                       const SubtitleOptions &options, const ExtrasLogger &log) {
    /* available: lang -> tracks, keeping first-seen order. */
    Value available = Value::object();
    std::vector<std::string> normal_langs;
    auto non_empty = [](const Value *v) { return v && v->type() == Value::Type::Object && !v->members().empty(); };
    if (non_empty(subtitles) && options.write_subs) {
        for (const auto &m : subtitles->members()) {
            available.set(m.first, m.second);
            normal_langs.push_back(m.first);
        }
    }
    if (non_empty(automatic_captions) && options.write_auto_subs) {
        for (const auto &m : automatic_captions->members()) {
            if (!available.find(m.first)) available.set(m.first, m.second);
        }
    }
    if (available.members().empty() || (!options.write_subs && !options.write_auto_subs)) return Value();

    std::vector<std::string> all_langs;
    for (const auto &m : available.members()) all_langs.push_back(m.first);

    std::vector<std::string> requested;
    if (options.all_subs) {
        requested = all_langs;
    } else if (!options.langs.empty()) {
        requested = ordered_from_options(options.langs, all_langs, {}, true);
    } else {
        /* The first of: en among the normal subtitles, a normal en-*, en anywhere, any en-*, any normal, any. */
        std::vector<std::string> chain;
        auto has = [](const std::vector<std::string> &v, const std::string &s) { return std::find(v.begin(), v.end(), s) != v.end(); };
        if (has(normal_langs, "en")) chain.push_back("en");
        for (const auto &l : normal_langs) if (starts_with(l, "en")) chain.push_back(l);
        if (has(all_langs, "en")) chain.push_back("en");
        for (const auto &l : all_langs) if (starts_with(l, "en")) chain.push_back(l);
        chain.insert(chain.end(), normal_langs.begin(), normal_langs.end());
        chain.insert(chain.end(), all_langs.begin(), all_langs.end());
        if (!chain.empty()) requested.push_back(chain.front());
    }
    if (!requested.empty()) {
        std::string joined;
        for (const auto &l : requested) joined += (joined.empty() ? "" : ", ") + l;
        log(ExtrasLevel::Info, "[info] " + video_id + ": Downloading subtitles: " + joined);
    }

    std::vector<std::string> preference;
    if (!options.format.empty()) {
        std::size_t pos = 0;
        for (;;) {
            std::size_t slash = options.format.find('/', pos);
            preference.push_back(options.format.substr(pos, slash == std::string::npos ? std::string::npos : slash - pos));
            if (slash == std::string::npos) break;
            pos = slash + 1;
        }
    }
    Value subs = Value::object();
    for (const std::string &lang : requested) {
        const Value *formats = available.find(lang);
        if (!formats) {
            log(ExtrasLevel::Warning, lang + " subtitles not available for " + video_id);
            continue;
        }
        const std::vector<Value> &items = formats->items();
        if (items.empty()) continue; /* yt-dlp would fail on an empty list; an adapter can't return one. */
        const Value *chosen = nullptr;
        for (const std::string &ext : preference) {
            if (ext == "best") {
                chosen = &items.back();
                break;
            }
            for (const Value &f : items) {
                if (ext_of(f) == ext) chosen = &f;
            }
            if (chosen) break;
        }
        if (!chosen) {
            chosen = &items.back();
            log(ExtrasLevel::Warning, "No subtitle format found matching \"" + options.format + "\" for language " + lang +
                                          ", using " + ext_of(*chosen) + ". Use --list-subs for a list of available subtitles");
        }
        subs.set(lang, *chosen);
    }
    return subs;
}


/* ---- Files written beside a video ---- */

namespace {

namespace fs = std::filesystem;

bool ascii_alpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
char ascii_lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }
char ascii_upper(char c) { return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c; }

/* str.capitalize and str.title for the ASCII letters in yt-dlp's messages. */
std::string py_capitalize(const std::string &s) {
    std::string out = s;
    for (std::size_t i = 0; i < out.size(); ++i) out[i] = i == 0 ? ascii_upper(out[i]) : ascii_lower(out[i]);
    return out;
}

std::string py_title(const std::string &s) {
    std::string out = s;
    bool prev_cased = false;
    for (char &c : out) {
        bool cased = ascii_alpha(c);
        if (cased) c = prev_cased ? ascii_lower(c) : ascii_upper(c);
        prev_cased = cased;
    }
    return out;
}

const char *reason_phrase(int status) {
    switch (status) {
        case 400: return "Bad Request";
        case 401: return "Unauthorized";
        case 402: return "Payment Required";
        case 403: return "Forbidden";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        case 406: return "Not Acceptable";
        case 408: return "Request Timeout";
        case 409: return "Conflict";
        case 410: return "Gone";
        case 416: return "Requested Range Not Satisfiable";
        case 429: return "Too Many Requests";
        case 451: return "Unavailable For Legal Reasons";
        case 500: return "Internal Server Error";
        case 501: return "Not Implemented";
        case 502: return "Bad Gateway";
        case 503: return "Service Unavailable";
        case 504: return "Gateway Timeout";
        default: return "None";
    }
}

/* The text of the exception yt-dlp would report for a failed request. */
std::string response_error(const ExtraResponse &r) {
    if (r.status == 0) return r.error.empty() ? "the request failed" : r.error;
    return "HTTP Error " + std::to_string(r.status) + ": " + reason_phrase(r.status);
}

bool ok_status(int status) { return status >= 200 && status <= 299; }

void log_line(const ExtrasLogger &log, ExtrasLevel level, const std::string &msg) {
    if (log) log(level, msg);
}

std::string string_of(const Value *v) {
    if (!v || v->type() == Value::Type::Null) return "";
    return v->is_string() ? v->as_string() : python_str(*v);
}

std::string info_ext(const Value &info) {
    const Value *ext = info.find("ext");
    return ext && ext->is_string() ? ext->as_string() : "";
}

void ensure_dir_exists(const std::string &path) {
    fs::path parent = path_from_utf8(path).parent_path();
    if (parent.empty()) return;
    std::error_code ec;
    fs::create_directories(parent, ec);
    if (ec) throw Error(MMRL_ERR_IO, "unable to create directory " + ec.message());
}

bool exists(const std::string &path) { return file_exists(path); }

void write_file(const std::string &path, const std::string &data, bool text, const std::string &error) {
    std::ofstream f(path_from_utf8(path), text ? std::ios::out | std::ios::trunc : std::ios::out | std::ios::binary | std::ios::trunc);
    if (f) f.write(data.data(), static_cast<std::streamsize>(data.size()));
    if (f) f.close();
    if (!f) throw Error(MMRL_ERR_IO, error);
}

std::string with_crlf(const std::string &s) {
    std::string out;
    for (char c : s) {
        if (c == '\n') out += '\r';
        out += c;
    }
    return out;
}

/* yt-dlp's existing_file: the first file already there when files are kept, else deletes them. */
std::optional<std::string> existing_file(std::vector<std::string> paths, Overwrites overwrites, const ExtrasLogger &log) {
    std::vector<std::string> found;
    for (const std::string &p : paths) {
        if (std::find(found.begin(), found.end(), p) == found.end() && exists(p)) found.push_back(p);
    }
    if (!found.empty() && overwrites == Overwrites::Never) return found.front();
    for (const std::string &p : found) {
        log_line(log, ExtrasLevel::Info, "Deleting existing file " + p);
        std::error_code ec;
        fs::remove(path_from_utf8(p), ec);
        if (ec) throw Error(MMRL_ERR_IO, "cannot delete " + p + ": " + ec.message());
    }
    return std::nullopt;
}

void set_move(std::vector<std::pair<std::string, std::string>> &moves, const std::string &from, const std::string &to) {
    for (auto &m : moves) {
        if (m.first == from) {
            m.second = to;
            return;
        }
    }
    moves.emplace_back(from, to);
}

std::string replace_ext(const std::string &filename, const std::string &ext, const std::string &expected) {
    try {
        return pp::replace_extension(filename, ext, expected);
    } catch (const pp::PostProcessingError &e) {
        throw Error(MMRL_ERR_INVALID_ARGUMENT, e.message);
    }
}

/* replace_extension with _allowed_exts set to the link types, which are always allowed. */
std::string replace_link_ext(const std::string &filename, const std::string &ext, const std::string &expected) {
    std::size_t sep = filename.find_last_of("/\\");
    std::size_t base = sep == std::string::npos ? 0 : sep + 1;
    std::size_t dot = filename.rfind('.');
    std::string name = filename, real_ext;
    if (dot != std::string::npos && dot > base) {
        bool leading = true;
        for (std::size_t i = base; i < dot; ++i) leading = leading && filename[i] == '.';
        if (!leading) {
            name = filename.substr(0, dot);
            real_ext = filename.substr(dot);
        }
    }
    if (expected.empty() || (!real_ext.empty() && real_ext.substr(1) == expected)) return name + "." + ext;
    return filename + "." + ext;
}

std::string desktop_localestring(const std::string &s) {
    std::string out;
    for (char c : s) {
        switch (c) {
            case ' ': out += "\\s"; break;
            case '\n': out += "\\n"; break;
            case '\t': out += "\\t"; break;
            case '\r': out += "\\r"; break;
            case '\\': out += "\\\\"; break;
            default: out += c;
        }
    }
    return out;
}

const Value *http_headers_of(const Value &obj) {
    const Value *h = obj.find("http_headers");
    return h && h->type() == Value::Type::Object ? h : nullptr;
}

/* label is "video" or "playlist"; type names the output template. */
bool write_description(const Value &info, const ExtraFilesOptions &o, const ExtrasLogger &log,
                       const std::string &label = "video", const std::string &type = "description") {
    if (!o.write_description) return false;
    std::string descfn = o.output_path(type);
    if (descfn.empty()) {
        log_line(log, ExtrasLevel::Debug, "Skipping writing " + label + " description");
        return false;
    }
    ensure_dir_exists(descfn);
    const Value *desc = info.find("description");
    if (o.overwrites == Overwrites::Never && exists(descfn)) {
        log_line(log, ExtrasLevel::Info, "[info] " + py_title(label) + " description is already present");
    } else if (!desc || desc->type() == Value::Type::Null) {
        log_line(log, ExtrasLevel::Info, "[info] There's no " + label + " description to write");
        return false;
    } else {
        log_line(log, ExtrasLevel::Info, "[info] Writing " + label + " description to: " + descfn);
        /* Text mode, as yt-dlp opens it: CRLF on Windows. */
        write_file(descfn, string_of(desc), true, "Cannot write " + label + " description file " + descfn);
    }
    return true;
}

void write_subtitles(Value &info, const std::string &filename, const ExtraFilesOptions &o, const ExtraFetcher &fetch,
                     const ExtrasLogger &log, ExtraFiles &out) {
    if (!o.write_subs) return;
    Value *subs = info.find("requested_subtitles");
    if (!subs || subs->type() != Value::Type::Object || subs->members().empty()) {
        log_line(log, ExtrasLevel::Info, "[info] There are no subtitles for the requested languages");
        return;
    }
    std::string base = o.output_path("subtitle");
    if (base.empty()) {
        log_line(log, ExtrasLevel::Info, "[info] Skipping writing video subtitles");
        return;
    }
    const std::string ext = info_ext(info);
    for (auto &member : subs->members()) {
        const std::string &lang = member.first;
        Value &sub = member.second;
        if (sub.type() != Value::Type::Object) continue;
        std::string fmt = string_of(sub.find("ext"));
        std::string sub_filename = replace_ext(filename, lang + "." + fmt, ext);
        std::string sub_final = replace_ext(base, lang + "." + fmt, ext);
        if (std::optional<std::string> existing = existing_file({sub_final, sub_filename}, o.overwrites, log)) {
            log_line(log, ExtrasLevel::Info, "[info] Video subtitle " + lang + "." + fmt + " is already present");
            sub.set("filepath", Value::string(*existing));
            set_move(out.files_to_move, *existing, sub_final);
            continue;
        }
        log_line(log, ExtrasLevel::Info, "[info] Writing video subtitles to: " + sub_filename);
        const Value *data = sub.find("data");
        if (data && data->type() != Value::Type::Null) {
            write_file(sub_filename, string_of(data), false, "Cannot write video subtitles file " + sub_filename);
        } else {
            if (o.sleep_subtitles > 0) {
                /* yt-dlp's FileDownloader.download(subtitle=True) waits here. */
                char buf[64];
                std::snprintf(buf, sizeof buf, "%.2f", o.sleep_subtitles);
                log_line(log, ExtrasLevel::Info, std::string("[download] Sleeping ") + buf + " seconds ...");
                std::this_thread::sleep_for(std::chrono::duration<double>(o.sleep_subtitles));
            }
            std::string url = string_of(sub.find("url"));
            const Value *headers = http_headers_of(sub);
            if (!headers) headers = http_headers_of(info);
            ExtraResponse r = o.download_subtitle ? o.download_subtitle(url, headers, sub_filename) : fetch(url, headers);
            if (!ok_status(r.status)) {
                throw Error(MMRL_ERR_FETCH, "Unable to download video subtitles for " + python_repr(Value::string(lang)) +
                                                ": " + response_error(r));
            }
            if (!r.written) write_file(sub_filename, r.body, false, "Cannot write video subtitles file " + sub_filename);
        }
        sub.set("filepath", Value::string(sub_filename));
        set_move(out.files_to_move, sub_filename, sub_final);
    }
}

void write_thumbnails(Value &info, const std::string &filename, const ExtraFilesOptions &o, const ExtraFetcher &fetch,
                      const ExtrasLogger &log, ExtraFiles &out, const std::string &label = "video",
                      const std::string &type = "thumbnail") {
    const bool write_all = o.write_all_thumbnails;
    if (!write_all && !o.write_thumbnail) return;
    Value *thumbs = info.find("thumbnails");
    if (!thumbs || thumbs->type() != Value::Type::Array || thumbs->items().empty()) {
        log_line(log, ExtrasLevel::Info, "[info] There are no " + label + " thumbnails to download");
        return;
    }
    const bool multiple = write_all && thumbs->items().size() > 1;
    std::string base = o.output_path(type);
    if (base.empty()) {
        log_line(log, ExtrasLevel::Debug, "Skipping writing " + label + " thumbnail");
        return;
    }
    ensure_dir_exists(filename);
    const std::string ext = info_ext(info);
    bool wrote = false;
    for (std::size_t idx = thumbs->items().size(); idx-- > 0;) {
        Value &t = thumbs->items()[idx];
        std::string url = string_of(t.find("url"));
        std::string thumb_ext = string_of(t.find("ext"));
        if (thumb_ext.empty()) thumb_ext = url_determine_ext(url, "jpg");
        std::string id = string_of(t.find("id"));
        if (const Value *idv = t.find("id"); idv && idv->type() == Value::Type::Null) id = "None";
        if (multiple) thumb_ext = id + "." + thumb_ext;
        std::string display = label + " thumbnail " + id;
        std::string thumb_filename = replace_ext(filename, thumb_ext, ext);
        std::string thumb_final = replace_ext(base, thumb_ext, ext);
        if (std::optional<std::string> existing = existing_file({thumb_final, thumb_filename}, o.overwrites, log)) {
            log_line(log, ExtrasLevel::Info,
                     "[info] " + py_capitalize(multiple ? display : label + " thumbnail") + " is already present");
            t.set("filepath", Value::string(*existing));
            set_move(out.files_to_move, *existing, thumb_final);
            wrote = true;
        } else {
            log_line(log, ExtrasLevel::Info, "[info] Downloading " + display + " ...");
            ExtraResponse r = fetch(url, http_headers_of(t));
            if (ok_status(r.status)) {
                log_line(log, ExtrasLevel::Info, "[info] Writing " + display + " to: " + thumb_filename);
                write_file(thumb_filename, r.body, false, "Cannot write " + display + " to " + thumb_filename);
                set_move(out.files_to_move, thumb_filename, thumb_final);
                t.set("filepath", Value::string(thumb_filename));
                wrote = true;
            } else {
                if (r.status == 404) {
                    log_line(log, ExtrasLevel::Info, "[info] " + py_title(display) + " does not exist");
                } else {
                    log_line(log, ExtrasLevel::Warning, "Unable to download " + display + ": " + response_error(r));
                }
                thumbs->items().erase(thumbs->items().begin() + static_cast<std::ptrdiff_t>(idx));
            }
        }
        if (wrote && !write_all) break;
    }
}

}  // namespace

void write_info_json_file(Value &info, const std::string &path, bool clean, long long epoch, const std::string &version,
                          const std::string &error_message) {
    /* sanitize_info's setdefaults change the info itself. */
    Value stamped = sanitize_info(info, false, epoch, version);
    for (const char *key : {"epoch", "_type", "_version"}) {
        if (!info.find(key)) info.set(key, *stamped.find(key));
    }
    /* autonumber and video_autonumber are template counters: yt-dlp adds them only to the copy
       that a template is filled from, so they are never in a written info JSON. */
    Value written = clean ? sanitize_info(info, true, epoch, version) : info;
    if (written.is_object()) {
        written.erase("autonumber");
        written.erase("video_autonumber");
    }
    std::string json;
    write_json(written, json);
    /* Written to a temporary file first, then renamed, as yt-dlp does. */
    std::string tmp = path + ".tmp";
    write_file(tmp, json, false, error_message);
    std::error_code ec;
    fs::rename(path_from_utf8(tmp), path_from_utf8(path), ec);
    if (ec) {
        fs::remove(path_from_utf8(path), ec);
        fs::rename(path_from_utf8(tmp), path_from_utf8(path), ec);
    }
    if (ec) {
        fs::remove(path_from_utf8(tmp), ec);
        throw Error(MMRL_ERR_IO, error_message);
    }
}

namespace {

/* yt-dlp's _write_info_json: 0 skipped, 1 written, 2 already there. */
int write_info_json(Value &info, const ExtraFilesOptions &o, const ExtrasLogger &log, const std::string &label = "video",
                    const std::string &type = "infojson", bool overwrite = false) {
    if (!o.write_info_json) return 0;
    std::string infofn = o.output_path(type);
    if (infofn.empty()) {
        log_line(log, ExtrasLevel::Debug, "Skipping writing " + label + " infojson");
        return 0;
    }
    ensure_dir_exists(infofn);
    int written = 1;
    if (!overwrite && o.overwrites == Overwrites::Never && exists(infofn)) {
        log_line(log, ExtrasLevel::Info, "[info] " + py_title(label) + " metadata is already present");
        written = 2;
    } else {
        log_line(log, ExtrasLevel::Info, "[info] Writing " + label + " metadata as JSON to: " + infofn);
        write_info_json_file(info, infofn, o.clean_info_json, o.epoch, o.version,
                             "Cannot write " + label + " metadata to JSON file " + infofn);
    }
    if (label == "video") {
        info.set("infojson_filename", Value::string(infofn));
        info.set("__infojson_filename", Value::string(infofn));
    }
    return written;
}

const char kUrlLink[] = "[InternetShortcut]\nURL=%URL%\n";
const char kWeblocLink[] =
    "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
    "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
    "<plist version=\"1.0\">\n"
    "<dict>\n"
    "\t<key>URL</key>\n"
    "\t<string>%URL%</string>\n"
    "</dict>\n"
    "</plist>\n";
const char kDesktopLink[] = "[Desktop Entry]\nEncoding=UTF-8\nName=%NAME%\nType=Link\nURL=%URL%\nIcon=text-html\n";

std::string fill_template(std::string tmpl, const std::string &key, const std::string &value) {
    std::size_t at = tmpl.find(key);
    if (at != std::string::npos) tmpl.replace(at, key.size(), value);
    return tmpl;
}

void write_link(const Value &info, const std::string &type, const ExtraFilesOptions &o, const ExtrasLogger &log) {
    std::string webpage_url = string_of(info.find("webpage_url"));
    std::optional<std::string> url = info.find("webpage_url") ? iri_to_uri(webpage_url) : std::nullopt;
    if (!url) {
        log_line(log, ExtrasLevel::Warning, "Cannot write internet shortcut file because the actual URL of \"" +
                                                (info.find("webpage_url") ? webpage_url : std::string("None")) +
                                                "\" is unknown or disallowed");
        return;
    }
    std::string linkfn = replace_link_ext(o.output_path("link"), type, info_ext(info));
    ensure_dir_exists(linkfn);
    /* yt-dlp keeps a shortcut that is there unless --no-overwrites is given (sic). */
    if (o.overwrites != Overwrites::Never && exists(linkfn)) {
        log_line(log, ExtrasLevel::Info, "[info] Internet shortcut (." + type + ") is already present");
        return;
    }
    log_line(log, ExtrasLevel::Info, "[info] Writing internet shortcut (." + type + ") to: " + linkfn);
    std::string body;
    if (type == "url") {
        body = with_crlf(fill_template(kUrlLink, "%URL%", *url));
    } else if (type == "webloc") {
        body = fill_template(kWeblocLink, "%URL%", *url);
    } else {
        body = fill_template(fill_template(kDesktopLink, "%NAME%", desktop_localestring(linkfn.substr(0, linkfn.size() - type.size() - 1))),
                    "%URL%", *url);
    }
    write_file(linkfn, body, false, "Cannot write internet shortcut " + linkfn);
}

std::string absolute(const std::string &path) {
    std::error_code ec;
    fs::path p = fs::absolute(path_from_utf8(path), ec);
    if (ec) p = path_from_utf8(path);
    return path_to_utf8(p.lexically_normal());
}

}  // namespace

namespace {

/* Python's urllib.parse.quote; plus writes spaces as "+" (quote_plus). */
std::string quote_impl(const std::string &s, const std::string &safe, bool plus) {
    static const char hex[] = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : s) {
        bool keep = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '.' ||
                    c == '-' || c == '~' || (c < 0x80 && safe.find(static_cast<char>(c)) != std::string::npos);
        if (c == ' ' && plus) {
            out += '+';
        } else if (keep) {
            out += static_cast<char>(c);
        } else {
            out += '%';
            out += hex[c >> 4];
            out += hex[c & 15];
        }
    }
    return out;
}

}  // namespace

std::string quote_plus(const std::string &s, const std::string &safe) { return quote_impl(s, safe, true); }

std::optional<std::string> punycode_encode(const std::string &utf8) {
    /* Decode UTF-8 to code points. */
    std::vector<std::uint32_t> cps;
    for (std::size_t i = 0; i < utf8.size();) {
        unsigned char c = static_cast<unsigned char>(utf8[i]);
        int len = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
        if (!len || i + len > utf8.size()) return std::nullopt;
        std::uint32_t cp = len == 1 ? c : len == 2 ? (c & 0x1f) : len == 3 ? (c & 0x0f) : (c & 0x07);
        for (int k = 1; k < len; ++k) {
            unsigned char cc = static_cast<unsigned char>(utf8[i + k]);
            if ((cc >> 6) != 2) return std::nullopt;
            cp = (cp << 6) | (cc & 0x3f);
        }
        cps.push_back(cp);
        i += static_cast<std::size_t>(len);
    }
    const std::uint32_t base = 36, tmin = 1, tmax = 26, skew = 38, damp = 700;
    std::string out;
    for (std::uint32_t cp : cps) {
        if (cp < 0x80) out += static_cast<char>(cp);
    }
    std::size_t b = out.size(), h = b;
    if (b > 0) out += '-';
    auto digit = [](std::uint32_t d) { return static_cast<char>(d < 26 ? 'a' + d : '0' + (d - 26)); };
    auto adapt = [&](std::uint64_t delta, std::uint64_t numpoints, bool first) {
        delta = first ? delta / damp : delta / 2;
        delta += delta / numpoints;
        std::uint64_t k = 0;
        while (delta > ((base - tmin) * tmax) / 2) {
            delta /= base - tmin;
            k += base;
        }
        return k + (base - tmin + 1) * delta / (delta + skew);
    };
    std::uint64_t n = 128, delta = 0, bias = 72;
    while (h < cps.size()) {
        std::uint64_t m = UINT32_MAX;
        for (std::uint32_t cp : cps) {
            if (cp >= n && cp < m) m = cp;
        }
        delta += (m - n) * (h + 1);
        n = m;
        for (std::uint32_t cp : cps) {
            if (cp < n) ++delta;
            if (cp == n) {
                std::uint64_t q = delta;
                for (std::uint64_t k = base;; k += base) {
                    std::uint64_t t = k <= bias ? tmin : k >= bias + tmax ? tmax : k - bias;
                    if (q < t) break;
                    out += digit(static_cast<std::uint32_t>(t + (q - t) % (base - t)));
                    q = (q - t) / (base - t);
                }
                out += digit(static_cast<std::uint32_t>(q));
                bias = adapt(delta, h + 1, h == b);
                delta = 0;
                ++h;
            }
        }
        ++delta;
        ++n;
    }
    return out;
}

namespace {

/* Python's "idna" codec for a host name (IDNA 2003); case folding is ASCII only. */
std::optional<std::string> idna_encode(const std::string &host) {
    bool ascii = std::all_of(host.begin(), host.end(), [](char c) { return static_cast<unsigned char>(c) < 0x80; });
    std::vector<std::string> labels;
    std::string cur;
    for (std::size_t i = 0; i < host.size();) {
        std::size_t dot_len = 0;
        if (host[i] == '.') dot_len = 1;
        else if (host.compare(i, 3, "\xE3\x80\x82") == 0 || host.compare(i, 3, "\xEF\xBC\x8E") == 0 ||
                 host.compare(i, 3, "\xEF\xBD\xA1") == 0)
            dot_len = 3;
        if (dot_len) {
            labels.push_back(cur);
            cur.clear();
            i += dot_len;
        } else {
            cur += host[i++];
        }
    }
    labels.push_back(cur);
    if (ascii) {
        for (std::size_t i = 0; i + 1 < labels.size(); ++i) {
            if (labels[i].empty() || labels[i].size() >= 64) return std::nullopt;
        }
        if (labels.back().size() >= 64) return std::nullopt;
        return host;
    }
    std::string trailing;
    if (!labels.empty() && labels.back().empty()) {
        trailing = ".";
        labels.pop_back();
    }
    std::string out;
    for (std::string label : labels) {
        for (char &c : label) c = ascii_lower(c);
        bool label_ascii = std::all_of(label.begin(), label.end(), [](char c) { return static_cast<unsigned char>(c) < 0x80; });
        if (!label_ascii) {
            if (label.rfind("xn--", 0) == 0) return std::nullopt;
            std::optional<std::string> encoded = punycode_encode(label);
            if (!encoded) return std::nullopt;
            label = "xn--" + *encoded;
        }
        if (label.empty() || label.size() >= 64) return std::nullopt;
        if (!out.empty()) out += '.';
        out += label;
    }
    return out + trailing;
}

}  // namespace

std::optional<std::string> iri_to_uri(const std::string &iri) {
    /* urllib.parse.urlsplit, as Python 3.13 has it. */
    std::size_t start = 0;
    while (start < iri.size() && static_cast<unsigned char>(iri[start]) <= ' ') ++start;
    std::string url;
    for (std::size_t i = start; i < iri.size(); ++i) {
        if (iri[i] != '\t' && iri[i] != '\r' && iri[i] != '\n') url += iri[i];
    }
    std::string scheme, netloc, query, fragment, params;
    std::size_t colon = url.find(':');
    if (colon != std::string::npos && colon > 0 && ascii_alpha(url[0])) {
        bool ok = true;
        for (std::size_t i = 0; i < colon; ++i) {
            char c = url[i];
            ok = ok && (ascii_alpha(c) || (c >= '0' && c <= '9') || c == '+' || c == '-' || c == '.');
        }
        if (ok) {
            for (std::size_t i = 0; i < colon; ++i) scheme += ascii_lower(url[i]);
            url = url.substr(colon + 1);
        }
    }
    if (url.compare(0, 2, "//") == 0) {
        std::size_t end = url.find_first_of("/?#", 2);
        netloc = url.substr(2, end == std::string::npos ? std::string::npos : end - 2);
        url = end == std::string::npos ? "" : url.substr(end);
    }
    if (std::size_t hash = url.find('#'); hash != std::string::npos) {
        fragment = url.substr(hash + 1);
        url = url.substr(0, hash);
    }
    if (std::size_t q = url.find('?'); q != std::string::npos) {
        query = url.substr(q + 1);
        url = url.substr(0, q);
    }
    if (url.find(';') != std::string::npos) {
        /* _splitparams: the ";" in the last path segment. */
        std::size_t slash = url.rfind('/');
        std::size_t semi = slash == std::string::npos ? url.find(';') : url.find(';', slash);
        if (semi != std::string::npos) {
            params = url.substr(semi + 1);
            url = url.substr(0, semi);
        }
    }
    if (scheme != "http" && scheme != "https") return std::nullopt;
    if (netloc.find('[') != std::string::npos || netloc.find(']') != std::string::npos) return std::nullopt;

    std::string userinfo, hostinfo = netloc;
    bool has_userinfo = false;
    if (std::size_t at = netloc.rfind('@'); at != std::string::npos) {
        userinfo = netloc.substr(0, at);
        hostinfo = netloc.substr(at + 1);
        has_userinfo = true;
    }
    std::string net_location;
    if (has_userinfo) {
        std::size_t c = userinfo.find(':');
        std::string username = userinfo.substr(0, c);
        if (!username.empty()) {
            const std::string safe = "!$%&'()*+,~";
            net_location += quote_impl(username, safe, false);
            if (c != std::string::npos) net_location += ':' + quote_impl(userinfo.substr(c + 1), safe, false);
            net_location += '@';
        }
    }
    std::size_t pc = hostinfo.find(':');
    std::string hostname = hostinfo.substr(0, pc);
    if (hostname.empty()) return std::nullopt;
    std::string lowered;
    for (char c : hostname) lowered += ascii_lower(c);
    std::optional<std::string> host = idna_encode(lowered);
    if (!host) return std::nullopt;
    net_location += *host;
    if (pc != std::string::npos) {
        std::string port = hostinfo.substr(pc + 1);
        if (port.empty() || port.size() > 9 ||
            !std::all_of(port.begin(), port.end(), [](char c) { return c >= '0' && c <= '9'; })) {
            return std::nullopt;
        }
        long value = std::stol(port);
        if (value > 65535) return std::nullopt;
        if (value != 80) net_location += ':' + std::to_string(value);
    }
    std::string path = quote_plus(url, "!$%&'()*+,/:;=@|~");
    std::string p = quote_plus(params, "!$%&'()*+,/:;=@|~");
    std::string q = quote_plus(query, "!$%&'()*+,/:;=?@{|}~");
    std::string f = quote_plus(fragment, "!#$%&'()*+,/:;=?@{|}~");
    /* urlunparse */
    if (!p.empty()) path += ";" + p;
    std::string out = scheme + ":";
    if (!net_location.empty()) {
        if (!path.empty() && path[0] != '/') path = "/" + path;
        out += "//" + net_location + path;
    } else if (path.compare(0, 2, "//") == 0) {
        out += "//" + path;
    } else if (path.empty() || path[0] == '/') {
        out += "//" + path;
    } else {
        out += path;
    }
    if (!q.empty()) out += "?" + q;
    if (!f.empty()) out += "#" + f;
    return out;
}

bool is_output_type(const std::string &name) {
    static const char *const kTypes[] = {"default", "temp", "chapter", "subtitle", "thumbnail", "description",
                                         "annotation", "infojson", "link", "pl_video", "pl_thumbnail",
                                         "pl_description", "pl_infojson", "home"};
    for (const char *t : kTypes) {
        if (name == t) return true;
    }
    return false;
}

static std::string ascii_lower(std::string s) {
    for (char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

/* Python's int() on a plain decimal, which also takes a sign and surrounding spaces. */
static std::optional<long long> py_int(std::string s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
    std::size_t i = 0;
    while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
    s.erase(0, i);
    bool neg = false;
    if (!s.empty() && (s[0] == '+' || s[0] == '-')) {
        neg = s[0] == '-';
        s.erase(0, 1);
    }
    if (s.empty() || s.size() > 12) return std::nullopt;
    long long v = 0;
    for (char c : s) {
        if (c < '0' || c > '9') return std::nullopt;
        v = v * 10 + (c - '0');
    }
    return neg ? -v : v;
}

static long long days_from_civil(long long y, long long m, long long d) {
    y -= m <= 2;
    const long long era = (y >= 0 ? y : y - 399) / 400;
    const long long yoe = y - era * 400;
    const long long doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const long long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

/*
 * yt-dlp's timeconvert: email.utils.parsedate_tz, then mktime_tz. The
 * same lenient reading of an RFC 2822 date, such as a Last-Modified header.
 */
std::optional<long long> parse_rfc2822_time(const std::string &text) {
    static const char *const kDays[] = {"mon", "tue", "wed", "thu", "fri", "sat", "sun"};
    static const char *const kMonths[] = {"jan", "feb", "mar", "apr", "may", "jun", "jul", "aug", "sep", "oct", "nov", "dec",
                                          "january", "february", "march", "april", "may", "june", "july", "august",
                                          "september", "october", "november", "december"};
    std::vector<std::string> data;
    {
        std::string word;
        for (char c : text) {
            if (std::isspace(static_cast<unsigned char>(c))) {
                if (!word.empty()) data.push_back(word);
                word.clear();
            } else {
                word += c;
            }
        }
        if (!word.empty()) data.push_back(word);
    }
    if (data.empty()) return std::nullopt;
    auto is_day = [](const std::string &w) {
        for (const char *d : kDays) {
            if (ascii_lower(w) == d) return true;
        }
        return false;
    };
    if (data[0].back() == ',' || is_day(data[0])) {
        data.erase(data.begin());
    } else if (std::size_t i = data[0].rfind(','); i != std::string::npos) {
        data[0] = data[0].substr(i + 1);
    }
    if (data.size() == 3) {
        /* RFC 850: "15-Mar-23 10:00:00 GMT". */
        std::vector<std::string> stuff;
        std::size_t pos = 0;
        for (;;) {
            std::size_t dash = data[0].find('-', pos);
            stuff.push_back(data[0].substr(pos, dash == std::string::npos ? std::string::npos : dash - pos));
            if (dash == std::string::npos) break;
            pos = dash + 1;
        }
        if (stuff.size() == 3) {
            stuff.push_back(data[1]);
            stuff.push_back(data[2]);
            data = stuff;
        }
    }
    if (data.size() == 4) {
        const std::string s = data[3];
        std::size_t i = s.find('+');
        if (i == std::string::npos) i = s.find('-');
        if (i != std::string::npos && i > 0) {
            data[3] = s.substr(0, i);
            data.push_back(s.substr(i));
        } else {
            data.emplace_back();
        }
    }
    if (data.size() < 5) return std::nullopt;
    std::string dd = data[0], mm = ascii_lower(data[1]), yy = data[2], tm = data[3], tz = data[4];
    if (dd.empty() || mm.empty() || yy.empty()) return std::nullopt;
    auto month_of = [](const std::string &m) -> int {
        for (int i = 0; i < 24; ++i) {
            if (m == kMonths[i]) return i % 12 + 1;
        }
        return 0;
    };
    int month = month_of(mm);
    if (!month) {
        std::string swapped = ascii_lower(dd);
        dd = data[1];
        month = month_of(swapped);
        if (!month) return std::nullopt;
    }
    if (dd.back() == ',') dd.pop_back();
    if (std::size_t i = yy.find(':'); i != std::string::npos && i > 0) std::swap(yy, tm);
    if (!yy.empty() && yy.back() == ',') yy.pop_back();
    if (yy.empty() || !std::isdigit(static_cast<unsigned char>(yy[0]))) std::swap(yy, tz);
    if (tm.empty()) return std::nullopt;
    if (tm.back() == ',') tm.pop_back();
    auto split = [](const std::string &s, char sep) {
        std::vector<std::string> parts;
        std::size_t pos = 0;
        for (;;) {
            std::size_t at = s.find(sep, pos);
            parts.push_back(s.substr(pos, at == std::string::npos ? std::string::npos : at - pos));
            if (at == std::string::npos) return parts;
            pos = at + 1;
        }
    };
    std::vector<std::string> t = split(tm, ':');
    if (t.size() == 1 && tm.find('.') != std::string::npos) t = split(tm, '.');
    if (t.size() == 2) t.emplace_back("0");
    if (t.size() != 3) return std::nullopt;
    std::optional<long long> y = py_int(yy), d = py_int(dd), hh = py_int(t[0]), mi = py_int(t[1]), ss = py_int(t[2]);
    if (!y || !d || !hh || !mi || !ss) return std::nullopt;
    if (*y < 100) *y += *y > 68 ? 1900 : 2000;
    std::optional<long long> offset;
    static const std::pair<const char *, long long> kZones[] = {{"UT", 0},     {"UTC", 0},    {"GMT", 0},    {"Z", 0},
                                                                {"AST", -400}, {"ADT", -300}, {"EST", -500}, {"EDT", -400},
                                                                {"CST", -600}, {"CDT", -500}, {"MST", -700}, {"MDT", -600},
                                                                {"PST", -800}, {"PDT", -700}};
    std::string zone = tz;
    for (char &c : zone) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    bool known = false;
    for (const auto &[name, value] : kZones) {
        if (zone == name) {
            offset = value;
            known = true;
        }
    }
    if (!known) {
        offset = py_int(zone);
        if (offset && *offset == 0 && !zone.empty() && zone[0] == '-') offset.reset();
    }
    if (offset && *offset) {
        long long sign = *offset < 0 ? -1 : 1, v = *offset < 0 ? -*offset : *offset;
        offset = sign * ((v / 100) * 3600 + (v % 100) * 60);
    }
    if (*y < 1 || *y > 9999 || *d < -100000 || *d > 100000 || *hh < -1000000 || *hh > 1000000 || *mi < -1000000 ||
        *mi > 1000000 || *ss < -1000000 || *ss > 1000000) {
        return std::nullopt;
    }
    if (!offset) {
        /* No zone: local time, as time.mktime reads it. */
        std::tm local{};
        local.tm_year = static_cast<int>(*y - 1900);
        local.tm_mon = month - 1;
        local.tm_mday = static_cast<int>(*d);
        local.tm_hour = static_cast<int>(*hh);
        local.tm_min = static_cast<int>(*mi);
        local.tm_sec = static_cast<int>(*ss);
        local.tm_isdst = -1;
        std::time_t when = std::mktime(&local);
        if (when == static_cast<std::time_t>(-1)) return std::nullopt;
        return static_cast<long long>(when);
    }
    return days_from_civil(*y, month, 1) * 86400 + (*d - 1) * 86400 + *hh * 3600 + *mi * 60 + *ss - *offset;
}

std::string prepare_output_filename(const Value &info, const std::string &type, const OutputNaming &naming) {
    auto pick = [&](const std::string &key) -> const std::string * {
        auto it = naming.templates.find(key);
        return it == naming.templates.end() ? nullptr : &it->second;
    };
    const std::string *tmpl = type.empty() ? nullptr : pick(type);
    if (!tmpl) tmpl = pick("default");
    static const std::string kDefault = "%(title)s [%(id)s].%(ext)s";
    if (!tmpl) tmpl = &kDefault;
    std::string filename = evaluate_template(*tmpl, info, naming.template_options);
    if (filename.empty()) return "";
    const char *force = type == "description" || type == "pl_description" ? "description"
                        : type == "infojson" || type == "pl_infojson"     ? "info.json"
                        : type == "annotation"                            ? "annotations.xml"
                                                                          : nullptr;
    if (force) filename = replace_ext(filename, force, info_ext(info));
    if (naming.trim_file_name) {
        /* filename.rsplit('.', 2): the name is cut, the last two dotted parts are kept. */
        std::vector<std::string> parts;
        std::string rest = filename;
        for (int i = 0; i < 2; ++i) {
            std::size_t dot = rest.rfind('.');
            if (dot == std::string::npos) break;
            parts.insert(parts.begin(), rest.substr(dot + 1));
            rest.erase(dot);
        }
        std::size_t cut = 0;
        for (unsigned int n = 0; cut < rest.size() && n < naming.trim_file_name; ++n) {
            ++cut;
            while (cut < rest.size() && (static_cast<unsigned char>(rest[cut]) & 0xC0) == 0x80) ++cut;
        }
        filename = rest.substr(0, cut);
        for (const std::string &p : parts) {
            if (p.empty()) continue;
            filename += filename.empty() ? p : "." + p;
        }
    }
    if (filename == "-") return filename;
    /* get_output_path: os.path.join(home, paths[type], filename). */
    fs::path joined = path_from_utf8(naming.home);
    if (!type.empty()) {
        auto it = naming.paths.find(type);
        if (it != naming.paths.end()) joined /= path_from_utf8(it->second);
    }
    joined /= path_from_utf8(filename);
    std::string out = path_to_utf8(joined);
    if (naming.home.empty() && (type.empty() || naming.paths.find(type) == naming.paths.end())) out = filename;
    return sanitize_path(out, naming.windows);
}

Value sanitize_info(Value info, bool clean, long long epoch, const std::string &version) {
    if (info.type() != Value::Type::Object) return info;
    if (!info.find("epoch")) info.set("epoch", Value::integer(epoch));
    if (!info.find("_type")) info.set("_type", Value::string("video"));
    if (!info.find("_version")) {
        Value v = Value::object();
        v.set("version", Value::string(version));
        v.set("current_git_head", Value());
        v.set("release_git_head", Value());
        v.set("repository", Value::string("Patrick-W-McMahon/mmrl"));
        info.set("_version", std::move(v));
    }
    if (!clean) return info;
    static const char *const kPrivate[] = {
        "requested_downloads", "requested_formats", "requested_subtitles", "requested_entries", "entries", "filepath",
        "_filename", "filename", "infojson_filename", "original_url", "playlist_autonumber",
    };
    std::function<Value(const Value &)> filter = [&](const Value &v) -> Value {
        if (v.type() == Value::Type::Object) {
            Value out = Value::object();
            for (const auto &m : v.members()) {
                if (m.second.type() == Value::Type::Null || m.first.rfind("__", 0) == 0) continue;
                bool hidden = false;
                for (const char *k : kPrivate) hidden = hidden || m.first == k;
                if (!hidden) out.set(m.first, filter(m.second));
            }
            return out;
        }
        if (v.type() == Value::Type::Array) {
            Value out = Value::array();
            for (const Value &item : v.items()) out.push(filter(item));
            return out;
        }
        return v;
    };
    return filter(info);
}

ExtraFiles write_extra_files(Value &info, const std::string &full_filename, const std::string &temp_filename,
                             const ExtraFilesOptions &options, const ExtraFetcher &fetch, const ExtrasLogger &log) {
    ExtraFiles out;
    if (!info.find("format") && info.find("ext")) info.set("format", *info.find("ext"));
    info.set("_filename", Value::string(full_filename));
    info.set("filename", Value::string(full_filename));
    ensure_dir_exists(full_filename);
    ensure_dir_exists(temp_filename);
    write_description(info, options, log);
    write_subtitles(info, temp_filename, options, fetch, log, out);
    write_thumbnails(info, temp_filename, options, fetch, log, out);
    write_info_json(info, options, log);
    if (options.write_url_link) write_link(info, "url", options, log);
    if (options.write_webloc_link) write_link(info, "webloc", options, log);
    if (options.write_desktop_link) write_link(info, "desktop", options, log);
    return out;
}

bool write_playlist_files(Value &info, const ExtraFilesOptions &options, const ExtraFetcher &fetch,
                          const ExtrasLogger &log) {
    const bool written = write_info_json(info, options, log, "playlist", "pl_infojson") == 1;
    write_description(info, options, log, "playlist", "pl_description");
    ExtraFiles unused;
    write_thumbnails(info, options.output_path("pl_thumbnail"), options, fetch, log, unused, "playlist", "pl_thumbnail");
    return written;
}

void rewrite_playlist_info_json(Value &info, const ExtraFilesOptions &options, const ExtrasLogger &log) {
    write_info_json(info, options, log, "updated playlist", "pl_infojson", true);
}

std::string move_files_after_download(const std::string &filepath, const std::string &final_dir,
                                      std::vector<std::pair<std::string, std::string>> files_to_move, bool downloaded,
                                      Overwrites overwrites, const ExtrasLogger &log) {
    fs::path video = path_from_utf8(filepath);
    fs::path dir = final_dir.empty() ? video.parent_path() : path_from_utf8(final_dir);
    std::string finalpath = path_to_utf8(dir / video.filename());
    if (downloaded) set_move(files_to_move, filepath, finalpath);
    for (auto &[oldfile, target] : files_to_move) {
        std::string newfile = target.empty() ? path_to_utf8(dir / path_from_utf8(oldfile).filename()) : target;
        if (absolute(oldfile) == absolute(newfile)) continue;
        if (!exists(oldfile)) {
            log_line(log, ExtrasLevel::Warning, "File \"" + oldfile + "\" cannot be found");
            continue;
        }
        if (exists(newfile)) {
            if (overwrites != Overwrites::Never) {
                log_line(log, ExtrasLevel::Warning, "Replacing existing file \"" + newfile + "\"");
                std::error_code ec;
                fs::remove(path_from_utf8(newfile), ec);
            } else {
                log_line(log, ExtrasLevel::Warning, "Cannot move file \"" + oldfile +
                                                        "\" out of temporary directory since \"" + newfile +
                                                        "\" already exists. ");
                continue;
            }
        }
        std::error_code ec;
        fs::path parent = path_from_utf8(newfile).parent_path();
        if (!parent.empty()) fs::create_directories(parent, ec);
        if (ec) throw Error(MMRL_ERR_POSTPROCESS, "Unable to create directory: " + ec.message());
        log_line(log, ExtrasLevel::Info, "[MoveFiles] Moving file \"" + oldfile + "\" to \"" + newfile + "\"");
        fs::rename(path_from_utf8(oldfile), path_from_utf8(newfile), ec);
        if (ec) {
            /* Across volumes: copy, then remove, as shutil.move does. */
            ec.clear();
            fs::copy_file(path_from_utf8(oldfile), path_from_utf8(newfile), fs::copy_options::overwrite_existing, ec);
            if (ec) throw Error(MMRL_ERR_IO, "cannot move " + oldfile + " to " + newfile + ": " + ec.message());
            fs::remove(path_from_utf8(oldfile), ec);
        }
    }
    return finalpath;
}

}  // namespace mmrl
