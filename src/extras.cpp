/*
 * The files written beside a video, and the subtitle choice, as yt-dlp's
 * YoutubeDL.process_subtitles, _write_subtitles, _write_thumbnails,
 * _write_description and _write_info_json do them.
 */
#include "extras.hpp"

#include "internal.hpp"

#include <algorithm>
#include <cctype>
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

}  // namespace mmrl
