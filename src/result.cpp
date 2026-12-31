/*
 * Results: turning a checked Extraction into the C result, the fields MMRL
 * works out itself, yt-dlp-compatible JSON, and the result accessors.
 */
#include "internal.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <new>
#include <map>
#include <set>
#include <string>
#include <tuple>

namespace mmrl {

/* yt-dlp's extractor_key: the adapter name with its first letter capitalized. */
std::string extractor_key(const std::string &adapter) {
    std::string key = adapter;
    if (!key.empty()) key[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(key[0])));
    return key;
}

namespace {

std::string lower(std::string s) {
    for (char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

/* The extension in a URL's last path segment, lowercased, or "". */
std::string url_ext(const std::string &url) {
    std::optional<Url> parsed = parse_media_url(url);
    if (!parsed) return std::string();
    std::string_view path = parsed->path;
    std::size_t slash = path.rfind('/');
    std::string_view last = slash == std::string_view::npos ? path : path.substr(slash + 1);
    std::size_t dot = last.rfind('.');
    if (dot == std::string_view::npos || dot + 1 == last.size() || last.size() - dot > 17) return std::string();
    std::string ext = lower(std::string(last.substr(dot + 1)));
    for (char c : ext) {
        if (!std::isalnum(static_cast<unsigned char>(c))) return std::string();
    }
    return ext;
}

/* Fills in protocol from the extension or media type when the adapter left it out. */
void finish_protocols(std::vector<MediaCandidate> &media) {
    for (auto &m : media) {
        if (!m.protocol.empty()) continue;
        std::string mime = m.mime_type ? lower(*m.mime_type) : std::string();
        std::string ext = m.ext ? *m.ext : url_ext(m.url);
        if (ext == "m3u8" || mime.find("mpegurl") != std::string::npos) {
            m.protocol = "hls";
        } else if (ext == "mpd" || mime == "application/dash+xml") {
            m.protocol = "dash";
        } else {
            m.protocol = "http";
        }
    }
}

/* yt-dlp's id fallback: the last path segment without its extension, else the host. */
std::string id_from_url(const std::string &url) {
    std::optional<Url> parsed = parse_media_url(url);
    if (!parsed) return url;
    std::string path = parsed->path;
    while (!path.empty() && path.back() == '/') path.pop_back();
    std::size_t slash = path.rfind('/');
    std::string last = slash == std::string::npos ? path : path.substr(slash + 1);
    std::size_t dot = last.rfind('.');
    if (dot != std::string::npos && dot > 0) last = last.substr(0, dot);
    return last.empty() ? parsed->host : last;
}

/* Days since 1970-01-01 to a civil date (Howard Hinnant's algorithm). */
std::string date_from_timestamp(std::int64_t timestamp) {
    std::int64_t days = timestamp / 86400;
    if (timestamp % 86400 < 0) --days;
    days += 719468;
    std::int64_t era = (days >= 0 ? days : days - 146096) / 146097;
    std::int64_t doe = days - era * 146097;
    std::int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    std::int64_t y = yoe + era * 400;
    std::int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    std::int64_t mp = (5 * doy + 2) / 153;
    std::int64_t d = doy - (153 * mp + 2) / 5 + 1;
    std::int64_t m = mp < 10 ? mp + 3 : mp - 9;
    if (m <= 2) ++y;
    char buf[16];
    std::snprintf(buf, sizeof buf, "%04d%02d%02d", static_cast<int>(y), static_cast<int>(m), static_cast<int>(d));
    return buf;
}

/* "1:02:03" or "2:03", as yt-dlp writes duration_string. */
std::string duration_string(double seconds) {
    long long total = static_cast<long long>(seconds);
    long long h = total / 3600, m = (total / 60) % 60, s = total % 60;
    char buf[48];
    /* yt-dlp's formatSeconds: "1:02:03", "2:03", or just "3" under a minute. */
    if (h > 0) std::snprintf(buf, sizeof buf, "%lld:%02lld:%02lld", h, m, s);
    else if (m > 0) std::snprintf(buf, sizeof buf, "%lld:%02lld", m, s);
    else std::snprintf(buf, sizeof buf, "%lld", s);
    return buf;
}

void set_if_absent(Value &info, const std::string &key, Value value) {
    if (!info.find(key)) info.set(key, std::move(value));
}

/* yt-dlp's _sanitize_thumbnails: sorted worst first, ids and resolutions filled in, then thumbnail from the best,
   which process_video_result adds for a video but not for a playlist. */
void sanitize_thumbnails(Value &info, bool set_thumbnail) {
    Value *thumbs = info.find("thumbnails");
    if (!thumbs) {
        const Value *thumbnail = info.find("thumbnail");
        if (thumbnail && thumbnail->is_string() && !thumbnail->as_string().empty()) {
            Value list = Value::array();
            Value t = Value::object();
            t.set("url", *thumbnail);
            list.push(std::move(t));
            info.set("thumbnails", std::move(list));
            thumbs = info.find("thumbnails");
        }
    }
    if (!thumbs || thumbs->items().empty()) return;
    auto num = [](const Value &t, const char *key) -> std::int64_t {
        const Value *v = t.find(key);
        return v && v->is_number() ? v->as_int() : -1;
    };
    auto str = [](const Value &t, const char *key) -> std::string {
        const Value *v = t.find(key);
        return v && v->is_string() ? v->as_string() : std::string();
    };
    std::stable_sort(thumbs->items().begin(), thumbs->items().end(), [&](const Value &a, const Value &b) {
        auto ka = std::make_tuple(num(a, "preference"), num(a, "width"), num(a, "height"), str(a, "id"), str(a, "url"));
        auto kb = std::make_tuple(num(b, "preference"), num(b, "width"), num(b, "height"), str(b, "id"), str(b, "url"));
        return ka < kb;
    });
    std::size_t i = 0;
    for (Value &t : thumbs->items()) {
        if (!t.find("id")) t.set("id", Value::string(std::to_string(i)));
        const Value *w = t.find("width"), *h = t.find("height");
        if (w && h && w->as_int() && h->as_int()) {
            t.set("resolution", Value::string(std::to_string(w->as_int()) + "x" + std::to_string(h->as_int())));
        }
        ++i;
    }
    if (set_thumbnail) set_if_absent(info, "thumbnail", *thumbs->items().back().find("url"));
}

}  // namespace

/* yt-dlp's _fill_common_fields(info, final=False): dates from timestamps, duration_string,
   release_year, live_status and the fields that go with it, and the multivalue fields. */
void fill_common_fields(Value &info) {
    static const char *const pairs[][2] = {
        {"timestamp", "upload_date"}, {"release_timestamp", "release_date"}, {"modified_timestamp", "modified_date"}};
    for (const auto &pair : pairs) {
        const Value *ts = info.find(pair[0]);
        if (ts && !info.find(pair[1])) info.set(pair[1], Value::string(date_from_timestamp(static_cast<std::int64_t>(std::floor(ts->as_double())))));
    }
    if (const Value *duration = info.find("duration")) {
        set_if_absent(info, "duration_string", Value::string(duration_string(duration->as_double())));
    }
    {
        /* yt-dlp's live_status from is_live and was_live, and the two filled from it. */
        auto flag = [&info](const char *key) -> int {
            const Value *v = info.find(key);
            if (!v || v->type() != Value::Type::Bool) return -1;
            return v->as_bool() ? 1 : 0;
        };
        std::string status; /* A copy: setting a field can move the one it came from. */
        if (const Value *live = info.find("live_status")) status = live->as_string();
        if (status.empty()) {
            for (const char *key : {"is_live", "was_live"}) {
                const int f = flag(key);
                if (f == 0) continue;
                if (f == 1) status = key;
                break;
            }
            if (flag("is_live") == 0 && flag("was_live") == 0) status = "not_live";
        }
        if (!status.empty()) {
            info.set("live_status", Value::string(status));
            set_if_absent(info, "is_live", Value::boolean(status == "is_live"));
            set_if_absent(info, "was_live", Value::boolean(status == "was_live"));
        }
        if (status == "post_live") info.set("was_live", Value::boolean(true));
    }
    /* yt-dlp's _deprecated_multivalue_fields: "artist" and "artists" are filled from each other. */
    static const char *const multi[][2] = {{"album_artist", "album_artists"}, {"artist", "artists"},
                                           {"composer", "composers"},       {"creator", "creators"},
                                           {"genre", "genres"}};
    for (const auto &pair : multi) {
        const Value *one = info.find(pair[0]);
        const Value *many = info.find(pair[1]);
        if (one && many) continue;
        if (one && one->is_string() && !one->as_string().empty()) {
            Value list = Value::array();
            const std::string &s = one->as_string();
            std::size_t start = 0;
            for (;;) {
                std::size_t at = s.find(", ", start);
                list.push(Value::string(s.substr(start, at == std::string::npos ? std::string::npos : at - start)));
                if (at == std::string::npos) break;
                start = at + 2;
            }
            info.set(pair[1], std::move(list));
        } else if (many && many->is_array() && !many->items().empty()) {
            std::string joined;
            for (const Value &v : many->items()) {
                if (!joined.empty()) joined += ", ";
                std::string item = v.as_string();
                for (std::size_t at; (at = item.find(',')) != std::string::npos;) item.replace(at, 1, "\xEF\xBC\x8C");
                joined += item;
            }
            info.set(pair[0], Value::string(std::move(joined)));
        }
    }
}

namespace {

/* Fields yt-dlp derives from others for a video or playlist: the common fields, and the thumbnails. */
void derive_common(Value &info, bool playlist) {
    /* yt-dlp drops a duration of 0 (adapters cannot give a negative one). */
    if (const Value *duration = info.find("duration"); duration && duration->is_number() && duration->as_double() <= 0) {
        info.erase("duration");
    }
    fill_common_fields(info);
    sanitize_thumbnails(info, !playlist);
}

/* Puts id and title first, as most yt-dlp extractors do. */
Value ordered_info(const Value &info) {
    Value out = Value::object();
    for (const char *key : {"id", "title"}) {
        if (const Value *v = info.find(key)) out.set(key, *v);
    }
    for (const auto &member : info.members()) {
        if (member.first != "id" && member.first != "title") out.set(member.first, member.second);
    }
    return out;
}

/* yt-dlp's process_video_result, on format ids: a format the site left without one takes its
   place in the list sorted worst first by the default order, "0", "1" and so on. An id that two
   formats then share is told apart, "<id>-0", "<id>-1" in that order, and an id that reads as a
   common extension other than the format's own gets an "f" in front, so -f does not take it for
   an extension. A poster has no number. */
void number_formats(mmrl_result &result) {
    static const std::set<std::string> common_exts = {"3gp", "aiff", "alac", "avi", "flac", "flv", "m4a", "mhtml", "mka",
                                                      "mkv", "mov", "mp3", "mp4", "ogg", "opus", "wav", "webm"};
    auto &c = result.candidates;
    std::vector<FormatEntry> entries = sorted_format_entries(result, SortOptions{});
    std::map<std::string, std::vector<std::size_t>> by_id;
    std::vector<std::string> order;
    for (std::size_t i = 0; i < entries.size(); ++i) {
        MediaCandidate &m = c[entries[i].candidate];
        if (m.format_id.empty()) m.format_id = std::to_string(i);
        auto &group = by_id[m.format_id];
        if (group.empty()) order.push_back(m.format_id);
        group.push_back(entries[i].candidate);
    }
    for (const std::string &id : order) {
        const auto &group = by_id[id];
        for (std::size_t i = 0; i < group.size(); ++i) {
            MediaCandidate &m = c[group[i]];
            if (group.size() > 1) m.format_id = id + "-" + std::to_string(i);
            std::string ext = m.ext ? *m.ext : url_ext(m.url);
            if (m.format_id != ext && common_exts.count(m.format_id)) m.format_id = "f" + m.format_id;
        }
    }
    /* Posters (images beside playable media) keep a name of their own. */
    std::size_t n = 1;
    for (auto &m : c) {
        if (m.format_id.empty()) m.format_id = "image-" + std::to_string(n++);
    }
}

void fill_media(mmrl_result &result) {
    result.media.reserve(result.candidates.size());
    for (const MediaCandidate &c : result.candidates) result.media.push_back(make_media(c));
}

/* Adds image candidates of a video or audio item to thumbnails, as yt-dlp keeps posters there. */
/* A poster image, kept in thumbnails when there is media to play. A storyboard (mhtml) stays a format, as in yt-dlp. */
static bool poster_image(const MediaCandidate &m) { return m.kind == MMRL_MEDIA_IMAGE && m.protocol != "mhtml"; }

void images_to_thumbnails(const std::vector<MediaCandidate> &media, Value &info) {
    bool playable = std::any_of(media.begin(), media.end(), [](const MediaCandidate &m) { return m.kind != MMRL_MEDIA_IMAGE; });
    if (!playable) return;
    Value *thumbs = info.find("thumbnails");
    if (!thumbs) {
        bool any_image = std::any_of(media.begin(), media.end(), poster_image);
        if (!any_image) return;
        info.set("thumbnails", Value::array());
        thumbs = info.find("thumbnails");
    }
    for (const MediaCandidate &m : media) {
        if (!poster_image(m)) continue;
        Value t = Value::object();
        t.set("url", Value::string(m.url));
        t.set("id", Value::string(m.format_id));
        if (m.width) t.set("width", Value::integer(m.width));
        if (m.height) t.set("height", Value::integer(m.height));
        thumbs->push(std::move(t));
    }
}

/* Python's urlparse takes ";params" off the last segment of an http(s) path, so url_basename never sees them:
   "/berufetv/x/film;filmId=1" has the basename "film". */
static std::string without_path_params(std::string path) {
    std::size_t last = path.rfind('/');
    std::size_t semi = path.find(';', last == std::string::npos ? 0 : last);
    if (semi == std::string::npos) return path;
    return path.substr(0, path.find(';'));
}

/* yt-dlp's url_basename and get_domain for a page address that is not a URL, such as a search's
   "scsearch10:cats": urlparse reads "scsearch10" as the scheme and the rest as the path. */
static void add_target_page_fields(Value &info, const std::string &target) {
    std::string rest = target;
    std::size_t colon = rest.find(':');
    if (colon != std::string::npos && colon > 0 && std::isalpha(static_cast<unsigned char>(rest[0])) &&
        std::all_of(rest.begin(), rest.begin() + static_cast<std::ptrdiff_t>(colon), [](char c) {
            return std::isalnum(static_cast<unsigned char>(c)) || c == '+' || c == '-' || c == '.';
        })) {
        rest = rest.substr(colon + 1);
    }
    std::string path = rest.substr(0, rest.find_first_of("?#"));
    if (path.compare(0, 2, "//") == 0) {
        std::size_t slash = path.find('/', 2);
        path = slash == std::string::npos ? std::string() : path.substr(slash);
    }
    while (!path.empty() && path.front() == '/') path.erase(path.begin());
    while (!path.empty() && path.back() == '/') path.pop_back();
    std::size_t slash = path.rfind('/');
    set_if_absent(info, "webpage_url_basename", Value::string(slash == std::string::npos ? path : path.substr(slash + 1)));
    /* get_domain: (?:https?://)?(?:www\.)?(?P<domain>[^\n/]+\.[^\n/]+), matched at the start. */
    std::string head = target;
    if (head.compare(0, 7, "http://") == 0) head = head.substr(7);
    else if (head.compare(0, 8, "https://") == 0) head = head.substr(8);
    if (head.compare(0, 4, "www.") == 0) head = head.substr(4);
    head = head.substr(0, head.find_first_of("\n/"));
    std::size_t dot = head.find('.', 1);
    bool domain = dot != std::string::npos && dot + 1 < head.size();
    set_if_absent(info, "webpage_url_domain", domain ? Value::string(head) : Value());
}

void add_page_fields(Value &info, const std::string &webpage_url) {
    std::optional<Url> parsed = parse_media_url(webpage_url);
    if (!parsed) {
        add_target_page_fields(info, webpage_url);
        return;
    }
    std::string path = parsed->scheme == "http" || parsed->scheme == "https" ? without_path_params(parsed->path)
                                                                                : parsed->path;
    /* yt-dlp's url_basename: the last part of the path, with slashes at either end ignored. */
    while (!path.empty() && path.back() == '/') path.pop_back();
    std::size_t slash = path.rfind('/');
    set_if_absent(info, "webpage_url_basename", Value::string(slash == std::string::npos ? path : path.substr(slash + 1)));
    /* yt-dlp's get_domain: the network location, port included, without a leading "www.". */
    std::string host = parsed->host + (parsed->port.empty() ? std::string() : ":" + parsed->port);
    if (host.compare(0, 4, "www.") == 0) host = host.substr(4);
    /* A file: URL with no host has no domain. */
    set_if_absent(info, "webpage_url_domain", host.empty() ? Value() : Value::string(host));
}

std::string entry_adapter(const std::string &url, const mmrl_instance &instance) {
    std::optional<Url> parsed = parse_media_url(url);
    if (!parsed) return std::string();
    if (const Adapter *a = find_adapter(instance.adapters, url, parsed->host)) return a->name();
    if (instance.generic && instance.fetcher.fetch) return "generic";
    return std::string();
}

/* The start of yt-dlp's process_video_result for chapters: a chapter at 0 when the first starts later, each
   chapter's missing start and end taken from its neighbours (the last ends at the duration), and
   "<Untitled Chapter N>" for one with no title. */
bool py_truthy(const Value *v) {
    if (!v || v->is_null()) return false;
    if (v->is_bool()) return v->as_bool();
    if (v->is_number()) return v->as_double() != 0;
    if (v->is_string()) return !v->as_string().empty();
    if (v->is_array()) return !v->items().empty();
    return true;
}

void sanitize_chapters(Value &info) {
    Value *chapters = info.find("chapters");
    if (!chapters || !chapters->is_array() || chapters->items().empty()) return;
    auto &list = chapters->items();
    for (const Value &c : list)
        if (!c.is_object()) return;
    if (py_truthy(list.front().find("start_time"))) {
        Value first = Value::object();
        first.set("start_time", Value::integer(0));
        list.insert(list.begin(), std::move(first));
    }
    const Value *duration = info.find("duration");
    const Value end_value = duration ? *duration : Value();
    for (std::size_t i = 0; i < list.size(); ++i) {
        Value &current = list[i];
        const Value *start = current.find("start_time");
        if (!start || start->is_null()) {
            Value prev_end = i == 0 ? Value::integer(0) : Value();
            if (i > 0) {
                if (const Value *e = list[i - 1].find("end_time")) prev_end = *e;
            }
            current.set("start_time", prev_end);
        }
        if (!py_truthy(current.find("end_time"))) {
            Value next_start = end_value;
            if (i + 1 < list.size()) {
                const Value *s = list[i + 1].find("start_time");
                next_start = s ? *s : Value();
            }
            current.set("end_time", next_start);
        }
        if (!py_truthy(current.find("title")))
            current.set("title", Value::string("<Untitled Chapter " + std::to_string(i + 1) + ">"));
    }
}

/* The key of the adapter named name: its own 'key', or the name capitalized. */
/* The adapter an "ie" names: by its name, or by its key, as yt-dlp's url_result takes an ie_key. */
std::string named_adapter(const std::string &ie, const mmrl_instance &instance) {
    for (const auto &a : instance.adapters) {
        if (a->name() == ie) return ie;
    }
    for (const auto &a : instance.adapters) {
        if (a->key() == ie) return a->name();
    }
    return ie;
}

std::string adapter_key(const std::string &name, const mmrl_instance &instance) {
    for (const auto &a : instance.adapters) {
        if (a->name() == name) return a->key();
    }
    return extractor_key(name);
}

std::unique_ptr<mmrl_result> build(Extraction &&ext, const ResultOrigin &origin, const mmrl_instance &instance, bool top) {
    auto result = std::make_unique<mmrl_result>();
    if (ext.type == Extraction::Type::Empty) {
        result->kind = MMRL_RESULT_EMPTY;
        result->adapter = origin.adapter;
        return result;
    }
    result->info = std::move(ext.info);
    Value &info = result->info;

    if (ext.type == Extraction::Type::Url) {
        result->kind = MMRL_RESULT_URL;
        result->url = *ext.url;
        result->adapter = ext.ie ? named_adapter(*ext.ie, instance) : entry_adapter(*ext.url, instance);
        result->adapter_key = adapter_key(result->adapter, instance);
        result->names_adapter = ext.names_adapter;
        if (ext.names_adapter) {
            for (const auto &a : instance.adapters) {
                if (a->name() == result->adapter) {
                    result->temp_id = a->temp_id(*ext.url);
                    break;
                }
            }
        }
        result->transparent = ext.transparent;
        /* A "url" entry keeps the fields the adapter gave, as yt-dlp returns it: nothing is derived
           until the page is discovered (the CLI fills them in on a copy to print a flat entry). */
        return result;
    }

    result->kind = ext.type == Extraction::Type::Playlist ? MMRL_RESULT_PLAYLIST : MMRL_RESULT_VIDEO;
    /* An entry may name the adapter it comes from, as yt-dlp's extractors set 'extractor' on the videos
       of a list. */
    result->adapter = ext.ie ? named_adapter(*ext.ie, instance) : origin.adapter;
    result->adapter_key = adapter_key(result->adapter, instance);
    if (ext.extractor_key) result->adapter_key = *ext.extractor_key;

    std::optional<std::string> page;
    if (top) {
        result->url = origin.url;
        /* yt-dlp's add_default_extra_info: a page address the adapter gave stays. */
        if (const Value *own = info.find("webpage_url"); own && own->is_string()) {
            page = own->as_string();
        } else if (own && own->is_null()) {
            /* An extractor's None stays, with no page fields, as yt-dlp's setdefault leaves it. */
        } else {
            page = origin.webpage_url;
            if (page) info.set("webpage_url", Value::string(*page));
        }
        info.set("original_url", Value::string(origin.original_url));
    } else if (const Value *own = info.find("webpage_url"); own && own->is_string()) {
        result->url = own->as_string();
        page = own->as_string();
    }
    if (!info.find("id") && !ext.no_id) {
        if (!page) {
            if (top) info.set("id", Value::string(origin.url));
        } else {
            info.set("id", Value::string(id_from_url(*page)));
        }
    }
    /* add_default_extra_info adds the page fields only for a page address that is not empty. */
    if (page && !page->empty()) add_page_fields(info, *page);
    info.set("extractor", Value::string(result->adapter));
    info.set("extractor_key", Value::string(result->adapter_key));

    if (ext.type == Extraction::Type::Video) {
        finish_protocols(ext.media);
        images_to_thumbnails(ext.media, info);
        result->candidates = std::move(ext.media);
        number_formats(*result);
        fill_media(*result);
    } else {
        result->next_page = std::move(ext.next_page);
        for (Extraction &entry : ext.entries) result->entries.push_back(build(std::move(entry), origin, instance, false));
        if (!result->next_page) set_if_absent(info, "playlist_count", Value::integer(static_cast<std::int64_t>(result->entries.size())));
    }
    derive_common(info, ext.type == Extraction::Type::Playlist);
    /* yt-dlp's _fill_common_fields and the start of process_video_result. */
    if (!info.find("release_year") || !info.find("release_year")->is_int()) {
        const Value *date = info.find("release_date");
        if (date && date->is_string() && date->as_string().size() >= 4)
            info.set("release_year", Value::integer(std::stoll(date->as_string().substr(0, 4))));
        else
            info.set("release_year", Value());
    }
    if (result->kind == MMRL_RESULT_VIDEO) {
        /* yt-dlp's process_video_result: "Season 4" for a season_number with no season, and the same for
           chapter and episode, so the names stay clean. */
        for (const char *field : {"chapter", "season", "episode"}) {
            const Value *number = info.find(std::string(field) + "_number");
            if (!number || !number->is_number() || py_truthy(info.find(field))) continue;
            std::string name(field);
            name[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(name[0])));
            info.set(field, Value::string(name + " " + std::to_string(number->as_int())));
        }
        sanitize_chapters(info);
        const Value *found = info.find("title");
        const Value title = found ? *found : Value(); /* A copy: setting fulltitle can move the members. */
        info.set("fulltitle", title);
        /* The generic adapter's untitled pages keep no title, as before (yt-dlp's takes the URL's file name). */
        if ((!title.is_string() || title.as_string().empty()) && origin.adapter != "generic") {
            /* yt-dlp's generic title, "Bandcamp-weekly video #225". It warns only when the title is missing. */
            if (title.is_null())
                instance.log(MMRL_LOG_WARNING, "Extractor failed to obtain \"title\". Creating a generic title instead");
            std::string name = origin.adapter;
            for (char &c : name) if (c == ':') c = '-';
            const Value *id = info.find("id");
            info.set("title", Value::string(name + " video #" + (id && id->is_string() ? id->as_string() : std::string())));
            result->title_generated = true;
        }
        if (const Value *id = info.find("id"); id && !info.find("display_id")) info.set("display_id", *id);
        bool drm = std::any_of(result->candidates.begin(), result->candidates.end(), [](const MediaCandidate &c) { return c.has_drm; });
        info.set("_has_drm", drm ? Value::boolean(true) : Value());
    }
    return result;
}

/* yt-dlp's protocol names. */
std::string ytdlp_protocol(const MediaCandidate &m) {
    if (m.protocol == "hls") return m.protocol_name && *m.protocol_name == "m3u8" ? "m3u8" : "m3u8_native";
    if (m.protocol == "dash") return "http_dash_segments";
    if (m.protocol == "ism") return "ism";
    if (m.protocol == "mhtml") return "mhtml";
    if (m.protocol_name) return *m.protocol_name; /* The extractor's own name, as yt-dlp keeps it. */
    if (is_local_url(m.url)) return lower(m.url.substr(0, 4)); /* determine_protocol: the URL's scheme. */
    return m.url.compare(0, 6, "https:") == 0 ? "https" : "http";
}

std::string format_ext(const MediaCandidate &m) {
    if (m.ext && *m.ext != "m3u8" && *m.ext != "mpd") return *m.ext;
    if (m.protocol == "ism") return m.kind == MMRL_MEDIA_AUDIO ? "isma" : "ismv";
    if (m.protocol == "mhtml") return "mhtml";
    if (m.protocol == "hls" || m.protocol == "dash") return m.kind == MMRL_MEDIA_AUDIO ? "m4a" : "mp4";
    std::string ext = url_ext(m.url);
    if (!ext.empty()) return ext;
    std::string mime = m.mime_type ? lower(*m.mime_type) : std::string();
    static const char *const by_mime[][2] = {
        {"video/mp4", "mp4"},  {"video/webm", "webm"}, {"video/ogg", "ogv"},  {"video/quicktime", "mov"},
        {"audio/mpeg", "mp3"}, {"audio/mp4", "m4a"},   {"audio/ogg", "ogg"},  {"audio/webm", "webm"},
        {"audio/aac", "aac"},  {"audio/flac", "flac"}, {"audio/wav", "wav"},  {"image/jpeg", "jpg"},
        {"image/png", "png"},  {"image/webp", "webp"}, {"image/gif", "gif"},
    };
    for (const auto &pair : by_mime) {
        if (mime == pair[0]) return pair[1];
    }
    return m.kind == MMRL_MEDIA_AUDIO ? "unknown_audio" : "unknown_video";
}

Value format_json_impl(const MediaCandidate &m, std::optional<double> duration) {
    Value f = Value::object();
    std::string ext = format_ext(m);
    std::string vcodec = m.vcodec ? *m.vcodec : (m.kind != MMRL_MEDIA_VIDEO ? "none" : "");
    std::string acodec = m.acodec ? *m.acodec : (m.kind == MMRL_MEDIA_IMAGE ? "none" : "");
    if (!m.format_id.empty()) f.set("format_id", Value::string(m.format_id));
    if (m.format_index) f.set("format_index", Value::integer(*m.format_index));
    if (m.format_note) f.set("format_note", Value::string(*m.format_note));
    f.set("url", Value::string(m.url));
    f.set("ext", Value::string(ext));
    f.set("protocol", Value::string(ytdlp_protocol(m)));
    if (m.width) f.set("width", Value::integer(m.width));
    if (m.height || m.height_given) f.set("height", Value::integer(m.height));
    if (m.fps > 0) {
        /* A whole frame rate is an int, as extractors give it ("60fps", not "60.0fps"), unless the adapter gave a
           float, as yt-dlp's m3u8 parser does. */
        f.set("fps", !m.fps_float && m.fps == std::floor(m.fps) && m.fps < 1e9 ? Value::integer(static_cast<std::int64_t>(m.fps)) : Value::number(m.fps));
    }
    if (!vcodec.empty()) f.set("vcodec", Value::string(vcodec));
    if (!acodec.empty()) f.set("acodec", Value::string(acodec));
    /* A whole bit rate is an int too, as extractors give it. */
    auto rate = [](double v) {
        return v == std::floor(v) && v < 1e15 ? Value::integer(static_cast<std::int64_t>(v)) : Value::number(v);
    };
    if (m.bitrate_kbps > 0) f.set("tbr", rate(m.bitrate_kbps));
    if (m.vbr_kbps > 0) f.set("vbr", rate(m.vbr_kbps));
    if (m.abr_kbps > 0) f.set("abr", rate(m.abr_kbps));
    if (m.asr) f.set("asr", Value::integer(m.asr));
    if (m.audio_channels) f.set("audio_channels", Value::integer(m.audio_channels));
    if (m.filesize) f.set("filesize", Value::integer(static_cast<std::int64_t>(m.filesize)));
    if (m.filesize_approx) f.set("filesize_approx", Value::integer(static_cast<std::int64_t>(m.filesize_approx)));
    if (m.language) f.set("language", Value::string(*m.language));
    if (m.mime_type) f.set("mime_type", Value::string(*m.mime_type));
    /* Whole numbers as integers, as an adapter's (and yt-dlp's) are. */
    auto whole = [](double v) {
        return v == std::floor(v) && std::fabs(v) < 1e15 ? Value::integer(static_cast<std::int64_t>(v)) : Value::number(v);
    };
    if (m.preference) f.set("preference", whole(*m.preference));
    if (m.quality) f.set("quality", whole(*m.quality));
    if (m.language_preference) f.set("language_preference", whole(*m.language_preference));
    if (m.source_preference) f.set("source_preference", whole(*m.source_preference));
    if (m.dynamic_range) f.set("dynamic_range", Value::string(*m.dynamic_range));
    else if (vcodec != "none" && m.kind == MMRL_MEDIA_VIDEO) f.set("dynamic_range", Value::string("SDR"));
    if (m.has_drm || m.drm_known) f.set("has_drm", Value::boolean(m.has_drm));
    if (m.needs_testing && !m.working.value_or(false)) f.set("__needs_testing", Value::boolean(true));
    if (m.manifest_url) f.set("manifest_url", Value::string(*m.manifest_url));
    if (m.fragment_base_url) f.set("fragment_base_url", Value::string(*m.fragment_base_url));
    if (m.container) f.set("container", Value::string(*m.container));
    if (m.manifest_stream_number) f.set("manifest_stream_number", Value::integer(*m.manifest_stream_number));
    if (m.is_dash_periods) f.set("is_dash_periods", Value::boolean(true));
    if (m.is_from_start) f.set("is_from_start", Value::boolean(true));
    if (m.duration) {
        f.set("duration", m.duration_integer ? Value::integer(static_cast<std::int64_t>(*m.duration)) : Value::number(*m.duration));
    } else if (m.duration_none) {
        f.set("duration", Value());
    }
    if (m.rows) f.set("rows", Value::integer(m.rows));
    if (m.columns) f.set("columns", Value::integer(m.columns));
    if (!m.ffmpeg_args.empty() || !m.ffmpeg_args_out.empty()) {
        Value options = Value::object();
        auto list = [](const std::vector<std::string> &args) {
            Value v = Value::array();
            for (const std::string &a : args) v.push(Value::string(a));
            return v;
        };
        if (!m.ffmpeg_args.empty()) options.set("ffmpeg_args", list(m.ffmpeg_args));
        if (!m.ffmpeg_args_out.empty()) options.set("ffmpeg_args_out", list(m.ffmpeg_args_out));
        f.set("downloader_options", std::move(options));
    }

    /* yt-dlp estimates from tbr after its sorter fills tbr in from vbr and abr (a stream that is not there counts 0). */
    double tbr = m.bitrate_kbps;
    if (tbr <= 0) {
        std::optional<double> vbr = vcodec == "none" ? std::optional<double>(0) : m.vbr_kbps > 0 ? std::optional<double>(m.vbr_kbps) : std::nullopt;
        std::optional<double> abr = acodec == "none" ? std::optional<double>(0) : m.abr_kbps > 0 ? std::optional<double>(m.abr_kbps) : std::nullopt;
        if (vbr && abr) tbr = *vbr + *abr;
    }
    /* process_video_result: a format with no size and no manifest gets filesize_from_tbr, None when it can't tell. */
    if (!m.filesize && !m.filesize_approx && !m.manifest_url) {
        f.set("filesize_approx", duration && *duration > 0 && tbr > 0
                                     ? Value::integer(static_cast<std::int64_t>(*duration * tbr * (1000.0 / 8)))
                                     : Value());
    }

    std::string resolution;
    if (m.width && m.height) resolution = std::to_string(m.width) + "x" + std::to_string(m.height);
    else if (m.height) resolution = std::to_string(m.height) + "p";
    else if (m.kind == MMRL_MEDIA_AUDIO || vcodec == "none") resolution = "audio only";
    else if (m.width) resolution = std::to_string(m.width) + "x?";
    if (m.kind == MMRL_MEDIA_IMAGE) resolution = m.width && m.height ? resolution : "image";
    if (!resolution.empty()) f.set("resolution", Value::string(resolution));
    if (m.aspect_ratio) f.set("aspect_ratio", Value::number(*m.aspect_ratio));
    else if (m.width && m.height) {
        /* Python's round(width / height, 2), which rounds the double itself: 852/480 is a little under 1.775, so
           1.77. fma gives the product's exact error, which settles a product that lands on a half. */
        const double x = static_cast<double>(m.width) / m.height;
        const double y = x * 100.0;
        const double err = std::fma(x, 100.0, -y);
        double r = std::nearbyint(y);
        if (y - std::floor(y) == 0.5) r = err < 0 ? std::floor(y) : err > 0 ? std::ceil(y) : r;
        f.set("aspect_ratio", Value::number(r / 100.0));
    }
    /* As yt-dlp's sorter sets them: a format with video has no separate audio extension. */
    f.set("video_ext", Value::string(vcodec == "none" ? "none" : ext));
    f.set("audio_ext", Value::string(vcodec != "none" || acodec == "none" ? "none" : ext));
    std::string format = m.format_id + " - " + (resolution.empty() ? "unknown" : resolution);
    if (m.format_note) format += " (" + *m.format_note + ")";
    f.set("format", Value::string(m.format_text ? *m.format_text : format));
    if (m.working) f.set("__working", Value::boolean(*m.working));
    return f;
}

std::optional<double> duration_of(const mmrl_result &r) {
    const Value *d = r.info.find("duration");
    if (d && d->is_number()) return d->as_double();
    return std::nullopt;
}

Value to_json_value(const mmrl_result &r) {
    if (r.kind == MMRL_RESULT_EMPTY) return Value();
    if (r.kind == MMRL_RESULT_URL) return result_info_json(r);
    Value out = ordered_info(r.info);
    out.erase("__single_format"); /* The host's own mark; the formats list stays for library users. */
    if (r.kind == MMRL_RESULT_VIDEO) {
        /* Worst first, as yt-dlp lists them, with its default sort order. */
        std::vector<FormatEntry> entries = sorted_format_entries(r, SortOptions{});
        Value formats = Value::array();
        for (FormatEntry &e : entries) {
            const MediaCandidate &c = r.candidates[e.candidate];
            if (c.fragments) e.format.set("fragments", fragments_json(*c.fragments));
            formats.push(std::move(e.format));
        }
        out.set("formats", std::move(formats));
        out.set("_type", Value::string("video"));
    } else {
        Value entries = Value::array();
        for (const auto &entry : r.entries) entries.push(to_json_value(*entry));
        out.set("entries", std::move(entries));
        out.set("_type", Value::string("playlist"));
    }
    return out;
}

}  // namespace

std::string default_id(const std::string &url) { return id_from_url(url); }

std::unique_ptr<mmrl_result> build_result(Extraction &&extraction, const ResultOrigin &origin, const mmrl_instance &instance) {
    return build(std::move(extraction), origin, instance, true);
}

/* yt-dlp's "fragments" list. Kept out of format_json, which the sorter calls often. */
Value fragments_json(const FragmentList &fragments) {
    Value list = Value::array();
    for (const Fragment &frag : fragments) {
        Value item = Value::object();
        item.set(frag.is_path ? "path" : "url", Value::string(frag.location));
        if (frag.duration) item.set("duration", Value::number(*frag.duration));
        list.push(std::move(item));
    }
    return list;
}

Value format_json(const MediaCandidate &m, std::optional<double> duration) { return format_json_impl(m, duration); }

std::vector<std::size_t> format_candidates(const mmrl_result &result) {
    const auto &c = result.candidates;
    bool playable = std::any_of(c.begin(), c.end(), [](const MediaCandidate &m) { return m.kind != MMRL_MEDIA_IMAGE; });
    std::vector<std::size_t> out;
    for (std::size_t i = 0; i < c.size(); ++i) {
        if (playable && poster_image(c[i])) continue; /* In thumbnails instead. */
        out.push_back(i);
    }
    return out;
}

std::vector<FormatEntry> sorted_format_entries(const mmrl_result &result, const SortOptions &options) {
    std::optional<double> duration = duration_of(result);
    std::vector<FormatEntry> entries;
    for (std::size_t i : format_candidates(result)) entries.push_back(FormatEntry{format_json(result.candidates[i], duration), i});
    /* yt-dlp's sort_formats takes the extractor's _format_sort_fields after the user's -S. */
    SortOptions with_extractor = options;
    if (const Value *fields = result.info.find("_format_sort_fields"); fields && fields->is_array()) {
        for (const Value &f : fields->items()) {
            if (f.is_string()) with_extractor.extractor_fields.push_back(f.as_string());
        }
    }
    sort_formats(entries, with_extractor);
    return entries;
}

Value result_info_json(const mmrl_result &result) {
    if (result.kind == MMRL_RESULT_EMPTY) return Value();
    if (result.kind != MMRL_RESULT_URL) return ordered_info(result.info);
    /* A playlist entry still to be extracted, as yt-dlp's url_result makes it. */
    Value out = Value::object();
    out.set("_type", Value::string(result.transparent ? "url_transparent" : "url"));
    out.set("url", Value::string(*result.url));
    if (!result.adapter.empty() && result.names_adapter) out.set("ie_key", Value::string(result.adapter_key.empty() ? extractor_key(result.adapter) : result.adapter_key));
    Value info = ordered_info(result.info);
    for (const auto &member : info.members()) out.set(member.first, member.second);
    return out;
}

mmrl_media make_media(const MediaCandidate &c) {
    mmrl_media m{};
    m.kind = c.kind;
    m.url = c.url.c_str();
    m.format_id = c.format_id.c_str();
    m.ext = c.ext ? c.ext->c_str() : nullptr;
    m.mime_type = c.mime_type ? c.mime_type->c_str() : nullptr;
    m.width = c.width;
    m.height = c.height;
    m.bitrate_kbps = c.bitrate_kbps;
    m.protocol = c.protocol.c_str();
    m.vcodec = c.vcodec ? c.vcodec->c_str() : nullptr;
    m.acodec = c.acodec ? c.acodec->c_str() : nullptr;
    m.fps = c.fps;
    m.abr_kbps = c.abr_kbps;
    m.vbr_kbps = c.vbr_kbps;
    m.asr = c.asr;
    m.audio_channels = c.audio_channels;
    m.filesize = c.filesize;
    m.filesize_approx = c.filesize_approx;
    m.format_note = c.format_note ? c.format_note->c_str() : nullptr;
    m.language = c.language ? c.language->c_str() : nullptr;
    m.dynamic_range = c.dynamic_range ? c.dynamic_range->c_str() : nullptr;
    m.has_drm = c.has_drm ? 1 : 0;
    return m;
}

std::string result_json(const mmrl_result &result) {
    std::string out;
    write_json(to_json_value(result), out);
    return out;
}

}  // namespace mmrl

extern "C" {

void mmrl_result_free(mmrl_result *result) { delete result; }

mmrl_result_kind mmrl_result_get_kind(const mmrl_result *result) { return result ? result->kind : MMRL_RESULT_VIDEO; }

const char *mmrl_result_adapter(const mmrl_result *result) {
    return result && !result->adapter.empty() ? result->adapter.c_str() : nullptr;
}

const char *mmrl_result_url(const mmrl_result *result) { return result && result->url ? result->url->c_str() : nullptr; }

const char *mmrl_result_temp_id(const mmrl_result *result) {
    return result && result->temp_id ? result->temp_id->c_str() : nullptr;
}

const char *mmrl_result_title(const mmrl_result *result) {
    return result && result->title_generated ? nullptr : mmrl_result_string(result, "title");
}

size_t mmrl_result_media_count(const mmrl_result *result) { return result ? result->media.size() : 0; }

const mmrl_media *mmrl_result_media(const mmrl_result *result, size_t index) {
    if (!result || index >= result->media.size()) return nullptr;
    return &result->media[index];
}

const char *mmrl_result_string(const mmrl_result *result, const char *field) {
    if (!result || !field) return nullptr;
    try {
        const mmrl::Value *v = result->info.find(field);
        return v && v->is_string() ? v->as_string().c_str() : nullptr;
    } catch (const std::bad_alloc &) {
        return nullptr;
    }
}

int mmrl_result_number(const mmrl_result *result, const char *field, double *out_value) {
    if (!result || !field) return 0;
    try {
        const mmrl::Value *v = result->info.find(field);
        if (!v || !v->is_number()) return 0;
        if (out_value) *out_value = v->as_double();
        return 1;
    } catch (const std::bad_alloc &) {
        return 0;
    }
}

size_t mmrl_result_entry_count(const mmrl_result *result) { return result ? result->entries.size() : 0; }

const mmrl_result *mmrl_result_entry(const mmrl_result *result, size_t index) {
    if (!result || index >= result->entries.size()) return nullptr;
    return result->entries[index].get();
}

int mmrl_result_has_more(const mmrl_result *result) { return result && result->next_page ? 1 : 0; }

const char *mmrl_result_json(const mmrl_result *result) {
    if (!result) return nullptr;
    try {
        if (!result->json) result->json = mmrl::result_json(*result);
        return result->json->c_str();
    } catch (const std::bad_alloc &) {
        return nullptr;
    }
}

}  // extern "C"
