/*
 * Reads and checks what an adapter's extract, search or page function
 * returned. Runs inside a protected Lua call: problems raise Lua errors,
 * which the adapter turns into MMRL_ERR_INVALID_RESULT.
 *
 * The fields follow yt-dlp's info dictionaries, so results serialize to
 * JSON that tools written for yt-dlp can read.
 */
#include "internal.hpp"

#include "lauxlib.h"
#include "lua.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <set>

namespace mmrl {
namespace {

constexpr std::size_t kMaxMedia = 10000;
constexpr std::size_t kMaxEntries = 10000;
constexpr std::size_t kMaxListItems = 1024;
constexpr std::size_t kMaxThumbnails = 256;
constexpr std::size_t kMaxChapters = 4096;
constexpr std::size_t kMaxComments = 100000;
constexpr std::size_t kMaxLanguages = 512;
constexpr std::size_t kMaxTracks = 32;
constexpr std::size_t kMaxSubtitleData = std::size_t(4) << 20;
constexpr std::size_t kMaxListFragments = 100000;
constexpr double kMaxCount = 9007199254740991.0; /* 2^53 - 1. */
constexpr double kMinTimestamp = -62135596800.0; /* 0001-01-01. */
constexpr double kMaxTimestamp = 253402300799.0; /* 9999-12-31. */

enum class Kind {
    Text,      /* One line, at most 1024 bytes. */
    Title,     /* One line, at most 4096 bytes. */
    LongText,  /* Newlines allowed, at most 64 KiB. */
    Id,        /* One line, at most 256 bytes. */
    Url,       /* Absolute http(s) URL. */
    LinkUrl,   /* The same, or "", which yt-dlp's format_field gives for a missing uploader or channel. */
    ThumbUrl,  /* The same, after yt-dlp's sanitize_url, as yt-dlp treats a thumbnail. */
    SortFields, /* yt-dlp's _format_sort_fields: -S items the formats are sorted by after the user's. */
    Date,      /* YYYYMMDD. */
    Language,  /* Language tag such as "en" or "pt-BR". */
    LiveStatus,
    Flag,      /* true or false. */
    Availability,
    Timestamp, /* Seconds since the Unix epoch; kept whole when the adapter gave a whole number. */
    Count,     /* Integer, 0 to 2^53-1. */
    SmallInt,  /* Integer, 0 to 10000. */
    AgeLimit,  /* Integer, 0 to 120. */
    Seconds,   /* Number, 0 to 1e9. */
    Rating,    /* Number, 0 to 100. */
    TextList,
    Thumbnails,
    Chapters,
    Subtitles,
    Comments,
};

struct FieldSpec {
    const char *name;
    Kind kind;
};

/* Metadata an adapter may set on a video, a playlist or a playlist entry. */
const FieldSpec kMetadata[] = {
    {"id", Kind::Id},
    {"display_id", Kind::Id},
    {"title", Kind::Title},
    {"alt_title", Kind::Title},
    {"description", Kind::LongText},
    {"uploader", Kind::Text},
    {"uploader_id", Kind::Text},
    {"uploader_url", Kind::LinkUrl},
    {"channel", Kind::Text},
    {"channel_id", Kind::Text},
    {"channel_url", Kind::LinkUrl},
    {"channel_follower_count", Kind::Count},
    {"channel_is_verified", Kind::Flag},
    {"creator", Kind::Text},
    {"location", Kind::Text},
    {"license", Kind::Text},
    {"language", Kind::Language},
    {"webpage_url", Kind::Url},
    {"thumbnail", Kind::ThumbUrl},
    {"thumbnails", Kind::Thumbnails},
    {"timestamp", Kind::Timestamp},
    {"release_timestamp", Kind::Timestamp},
    {"modified_timestamp", Kind::Timestamp},
    {"upload_date", Kind::Date},
    {"release_date", Kind::Date},
    {"modified_date", Kind::Date},
    {"release_year", Kind::SmallInt},
    {"duration", Kind::Seconds},
    {"section_start", Kind::Seconds},
    {"section_end", Kind::Seconds},
    {"start_time", Kind::Seconds},
    {"end_time", Kind::Seconds},
    {"view_count", Kind::Count},
    {"concurrent_view_count", Kind::Count},
    {"like_count", Kind::Count},
    {"dislike_count", Kind::Count},
    {"repost_count", Kind::Count},
    {"comment_count", Kind::Count},
    {"average_rating", Kind::Rating},
    {"age_limit", Kind::AgeLimit},
    {"live_status", Kind::LiveStatus},
    {"is_live", Kind::Flag},
    {"was_live", Kind::Flag},
    {"availability", Kind::Availability},
    {"tags", Kind::TextList},
    {"artists", Kind::TextList},
    {"album_artists", Kind::TextList},
    {"composers", Kind::TextList},
    {"creators", Kind::TextList},
    {"genres", Kind::TextList},
    {"categories", Kind::TextList},
    {"cast", Kind::TextList},
    {"chapters", Kind::Chapters},
    {"comments", Kind::Comments},
    {"_format_sort_fields", Kind::SortFields},
    {"_old_archive_ids", Kind::TextList},
    {"subtitles", Kind::Subtitles},
    {"automatic_captions", Kind::Subtitles},
    {"series", Kind::Text},
    {"series_id", Kind::Text},
    {"season", Kind::Text},
    {"season_number", Kind::SmallInt},
    {"episode", Kind::Text},
    {"episode_number", Kind::Count},
    {"episode_id", Kind::Text},
    {"season_id", Kind::Text},
    {"track", Kind::Text},
    {"track_id", Kind::Text},
    {"track_number", Kind::SmallInt},
    {"disc_number", Kind::SmallInt},
    {"artist", Kind::Text},
    {"album", Kind::Text},
    {"album_artist", Kind::Text},
    {"album_type", Kind::Text},
    {"composer", Kind::Text},
    {"genre", Kind::Text},
};

const FieldSpec *metadata_spec(const std::string &name) {
    for (const FieldSpec &f : kMetadata) {
        if (name == f.name) return &f;
    }
    return nullptr;
}

/* "media[3].url" style paths for error messages. */
std::string join(const std::string &path, const std::string &field) { return path.empty() ? field : path + "." + field; }
std::string index_path(const std::string &path, std::size_t i) { return path + "[" + std::to_string(i) + "]"; }

[[noreturn]] void bad(lua_State *L, const std::string &path, const char *what) {
    luaL_error(L, "%s %s", path.c_str(), what);
    throw Error(MMRL_ERR_INVALID_RESULT, path); /* Not reached: luaL_error does not return. */
}

std::string read_lua_string(lua_State *L, int index) {
    std::size_t len = 0;
    const char *s = lua_tolstring(L, index, &len);
    return std::string(s, len);
}

}  // namespace

/* Checks text: UTF-8, no NUL, no control characters except (when multiline) tab and newlines. */
bool valid_text(const std::string &s, std::size_t max, bool multiline) {
    if (s.size() > max || !is_valid_utf8(s)) return false;
    for (unsigned char c : s) {
        if (c >= 0x20 && c != 0x7f) continue;
        if (multiline && (c == '\n' || c == '\r' || c == '\t')) continue;
        return false;
    }
    return true;
}


bool valid_language(const std::string &s) {
    if (s.empty() || s.size() > 35) return false;
    for (char c : s) {
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_')) return false;
    }
    return true;
}


bool id_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
           c == '.' || c == '+' || c == '@';
}

bool valid_format_id(const std::string &s) {
    return !s.empty() && s.size() <= 128 && std::all_of(s.begin(), s.end(), id_char);
}

bool codec_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.';
}

namespace {

bool valid_date(const std::string &s) {
    if (s.size() != 8 || !std::all_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; })) return false;
    int month = (s[4] - '0') * 10 + (s[5] - '0');
    int day = (s[6] - '0') * 10 + (s[7] - '0');
    return month >= 1 && month <= 12 && day >= 1 && day <= 31;
}

bool one_of(const std::string &s, std::initializer_list<const char *> values) {
    for (const char *v : values) {
        if (s == v) return true;
    }
    return false;
}

/* Reads the string at the top of the stack. */
std::string expect_string(lua_State *L, const std::string &path) {
    if (lua_type(L, -1) != LUA_TSTRING) bad(L, path, "must be a string");
    return read_lua_string(L, -1);
}

double expect_number(lua_State *L, const std::string &path, double min, double max) {
    if (lua_type(L, -1) != LUA_TNUMBER) bad(L, path, "must be a number");
    double v = static_cast<double>(lua_tonumber(L, -1));
    if (!std::isfinite(v) || v < min || v > max) bad(L, path, "is out of range");
    return v;
}

std::int64_t expect_integer(lua_State *L, const std::string &path, double min, double max) {
    double v = expect_number(L, path, min, max);
    if (std::floor(v) != v) bad(L, path, "must be a whole number");
    return static_cast<std::int64_t>(v);
}

std::string expect_url(lua_State *L, const std::string &path) {
    std::string s = expect_string(L, path);
    std::optional<Url> url = parse_media_url(s);
    if (!url) bad(L, path, "must be an absolute http(s), file: or data: URL");
    return url->str();
}

/* A thumbnail's or a format's URL, through yt-dlp's sanitize_url first: "//host/..." takes http, and the
   typo "httpss://" is read as "https://". */
std::string expect_sanitized_url(lua_State *L, const std::string &path) {
    if (lua_type(L, -1) == LUA_TSTRING) {
        std::size_t len = 0;
        const char *p = lua_tolstring(L, -1, &len);
        std::string_view s(p, len);
        std::string fixed;
        if (s.substr(0, 2) == "//") fixed = "http:" + std::string(s);
        else if (s.substr(0, 9) == "httpss://") fixed = "https://" + std::string(s.substr(9));
        if (!fixed.empty()) {
            lua_pushlstring(L, fixed.data(), fixed.size());
            lua_replace(L, -2);
        }
    }
    return expect_url(L, path);
}

/* Visits a list's items 1..n, with each item at the top of the stack. */
template <typename Fn>
void for_each_item(lua_State *L, int list, const std::string &path, std::size_t max, Fn &&fn) {
    if (!lua_istable(L, list)) bad(L, path, "must be a list");
    for (lua_Integer i = 1;; ++i) {
        if (lua_rawgeti(L, list, i) == LUA_TNIL) {
            lua_pop(L, 1);
            break;
        }
        if (static_cast<std::size_t>(i) > max) bad(L, path, ("has more than " + std::to_string(max) + " items").c_str());
        fn(static_cast<std::size_t>(i));
        lua_settop(L, list);
    }
}

/* Visits a table's string keys in sorted order, with the value at the top of the stack. */
template <typename Fn>
void for_each_field(lua_State *L, int table, const std::string &path, Fn &&fn) {
    if (!lua_istable(L, table)) bad(L, path, "must be a table");
    std::vector<std::string> keys;
    lua_pushnil(L);
    while (lua_next(L, table) != 0) {
        lua_pop(L, 1);
        if (lua_type(L, -1) != LUA_TSTRING) bad(L, path, "has a key that is not a string");
        keys.push_back(read_lua_string(L, -1));
        if (keys.size() > 4096) bad(L, path, "has too many fields");
    }
    std::sort(keys.begin(), keys.end());
    int top = lua_gettop(L);
    for (const std::string &key : keys) {
        lua_pushlstring(L, key.data(), key.size());
        lua_rawget(L, table);
        fn(key);
        lua_settop(L, top);
    }
}

/* As for_each_field, in the order mmrl.keys gives: a decoded JSON object's or an mmrl.ordered table's own
   order, then the rest sorted, as a Python dict keeps the keys it was given. */
template <typename Fn>
void for_each_field_in_order(lua_State *L, int table, const std::string &path, Fn &&fn) {
    if (!lua_istable(L, table)) bad(L, path, "must be a table");
    lua_pushcfunction(L, lua_keys_in_order);
    lua_pushvalue(L, table);
    lua_call(L, 1, 1);
    const int list = lua_gettop(L);
    std::vector<std::string> keys;
    const lua_Integer n = static_cast<lua_Integer>(lua_rawlen(L, list));
    for (lua_Integer i = 1; i <= n; ++i) {
        lua_rawgeti(L, list, i);
        if (lua_type(L, -1) != LUA_TSTRING) bad(L, path, "has a key that is not a string");
        keys.push_back(read_lua_string(L, -1));
        lua_pop(L, 1);
        if (keys.size() > 4096) bad(L, path, "has too many fields");
    }
    lua_settop(L, list - 1);
    int top = lua_gettop(L);
    for (const std::string &key : keys) {
        lua_pushlstring(L, key.data(), key.size());
        lua_rawget(L, table);
        fn(key);
        lua_settop(L, top);
    }
}

Value read_metadata_value(lua_State *L, const FieldSpec &spec, const std::string &path);

Value read_text_list(lua_State *L, const std::string &path) {
    Value list = Value::array();
    int t = lua_gettop(L);
    for_each_item(L, t, path, kMaxListItems, [&](std::size_t i) {
        std::string s = expect_string(L, index_path(path, i));
        if (!valid_text(s, 1024, false)) bad(L, index_path(path, i), "must be one line of UTF-8 text");
        list.push(Value::string(std::move(s)));
    });
    return list;
}

/* A file extension: 1 to 16 letters or digits, kept in lower case. */
std::string expect_ext(lua_State *L, const std::string &path) {
    std::string ext = expect_string(L, path);
    if (ext.empty() || ext.size() > 16 || !std::all_of(ext.begin(), ext.end(), [](char c) {
            return std::isalnum(static_cast<unsigned char>(c)) != 0;
        })) {
        bad(L, path, "must be 1 to 16 letters or digits");
    }
    for (char &c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return ext;
}

HeaderList read_headers(lua_State *L, const std::string &path);

Value read_thumbnails(lua_State *L, const std::string &path) {
    Value list = Value::array();
    int t = lua_gettop(L);
    for_each_item(L, t, path, kMaxThumbnails, [&](std::size_t i) {
        std::string item_path = index_path(path, i);
        int item = lua_gettop(L);
        Value thumb = Value::object();
        bool has_url = false;
        for_each_field_in_order(L, item, item_path, [&](const std::string &key) {
            std::string p = join(item_path, key);
            if (key == "url") {
                thumb.set("url", Value::string(expect_sanitized_url(L, p)));
                has_url = true;
            } else if (key == "id") {
                /* Any one line, as yt-dlp's thumbnail ids are (archive.org names them after files in folders). It
                   goes into a file name only with its slashes replaced (see write_thumbnails). */
                std::string id = expect_string(L, p);
                if (id.empty() || !valid_text(id, 256, false)) bad(L, p, "must be one line of UTF-8 text");
                thumb.set("id", Value::string(std::move(id)));
            } else if (key == "width" || key == "height") {
                thumb.set(key, Value::integer(expect_integer(L, p, 0, 1000000)));
            } else if (key == "preference") {
                thumb.set(key, Value::integer(expect_integer(L, p, -1000, 1000)));
            } else if (key == "filesize") {
                thumb.set(key, Value::integer(expect_integer(L, p, 0, 1LL << 53)));
            } else if (key == "ext") {
                thumb.set("ext", Value::string(expect_ext(L, p)));
            } else if (key == "http_headers") {
                /* Sent when the thumbnail is downloaded, as yt-dlp's thumbnail http_headers. */
                Value headers = Value::object();
                for (auto &[name, value] : read_headers(L, p)) headers.set(name, Value::string(value));
                thumb.set("http_headers", std::move(headers));
            } else {
                bad(L, p, "is not a thumbnail field");
            }
        });
        if (!has_url) bad(L, join(item_path, "url"), "is required");
        list.push(std::move(thumb));
    });
    return list;
}

Value read_chapters(lua_State *L, const std::string &path) {
    Value list = Value::array();
    int t = lua_gettop(L);
    double last_start = -1;
    for_each_item(L, t, path, kMaxChapters, [&](std::size_t i) {
        std::string item_path = index_path(path, i);
        int item = lua_gettop(L);
        Value chapter = Value::object();
        std::optional<double> start, end;
        const bool own_order = lua_istable(L, item) && lua_has_key_order(L, item);
        /* A whole number stays an integer, as Python keeps an int an int. */
        auto time_value = [&](const std::string &p) {
            if (lua_isinteger(L, -1)) {
                lua_Integer v = lua_tointeger(L, -1);
                if (v < 0 || v > 1000000000) bad(L, p, "must be between 0 and 1000000000");
                return std::make_pair(static_cast<double>(v), Value::integer(v));
            }
            double v = expect_number(L, p, 0, 1e9);
            return std::make_pair(v, Value::number(v));
        };
        for_each_field_in_order(L, item, item_path, [&](const std::string &key) {
            std::string p = join(item_path, key);
            if (key == "start_time" || key == "end_time") {
                auto [v, value] = time_value(p);
                (key == "start_time" ? start : end) = v;
                chapter.set(key, std::move(value));
            } else if (key == "title") {
                std::string title = expect_string(L, p);
                if (!valid_text(title, 4096, false)) bad(L, p, "must be one line of UTF-8 text");
                chapter.set("title", Value::string(std::move(title)));
            } else {
                bad(L, p, "is not a chapter field");
            }
        });
        if (!start) bad(L, join(item_path, "start_time"), "is required");
        if (*start < last_start) bad(L, item_path, "starts before the chapter ahead of it");
        if (end && *end < *start) bad(L, join(item_path, "end_time"), "is before start_time");
        last_start = *start;
        if (own_order) {
            list.push(std::move(chapter));
            return;
        }
        /* start_time first, as yt-dlp writes it. */
        Value ordered = Value::object();
        for (const char *key : {"start_time", "end_time", "title"}) {
            if (const Value *v = chapter.find(key)) ordered.set(key, *v);
        }
        list.push(std::move(ordered));
    });
    return list;
}

Value read_subtitles(lua_State *L, const std::string &path) {
    Value languages = Value::object();
    int t = lua_gettop(L);
    std::size_t count = 0;
    for_each_field_in_order(L, t, path, [&](const std::string &lang) {
        std::string lang_path = join(path, lang);
        if (!valid_language(lang)) bad(L, lang_path, "is not a language tag");
        if (++count > kMaxLanguages) bad(L, path, "has too many languages");
        Value tracks = Value::array();
        int list = lua_gettop(L);
        for_each_item(L, list, lang_path, kMaxTracks, [&](std::size_t i) {
            std::string item_path = index_path(lang_path, i);
            int item = lua_gettop(L);
            Value track = Value::object();
            bool has_url = false, has_data = false;
            for_each_field(L, item, item_path, [&](const std::string &key) {
                std::string p = join(item_path, key);
                if (key == "url") {
                    track.set("url", Value::string(expect_url(L, p)));
                    has_url = true;
                } else if (key == "ext") {
                    track.set("ext", Value::string(expect_ext(L, p)));
                } else if (key == "data") {
                    std::string data = expect_string(L, p);
                    if (data.size() > kMaxSubtitleData || !is_valid_utf8(data)) bad(L, p, "must be UTF-8 text of at most 4 MiB");
                    track.set("data", Value::string(std::move(data)));
                    has_data = true;
                } else if (key == "protocol") {
                    std::string protocol = expect_string(L, p);
                    if (protocol == "hls") track.set("protocol", Value::string("m3u8_native"));
                    else if (protocol != "http") bad(L, p, "must be \"http\" or \"hls\"");
                } else if (key == "name") {
                    std::string name = expect_string(L, p);
                    if (!valid_text(name, 256, false)) bad(L, p, "must be one line of UTF-8 text");
                    track.set("name", Value::string(std::move(name)));
                } else {
                    bad(L, p, "is not a subtitle field");
                }
            });
            if (!has_url && !has_data) bad(L, join(item_path, "url"), "is required unless data is given");
            if (!has_url && !track.find("ext")) bad(L, join(item_path, "ext"), "is required with data");
            if (!track.find("ext")) {
                /* yt-dlp's determine_ext(url).lower(). */
                std::string ext = url_determine_ext(track.find("url")->as_string());
                for (char &c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                track.set("ext", Value::string(std::move(ext)));
            }
            tracks.push(std::move(track));
        });
        languages.set(lang, std::move(tracks));
    });
    return languages;
}

/* comments: yt-dlp's comment fields. Each needs text or html. */
Value read_comments(lua_State *L, const std::string &path) {
    static const FieldSpec kFields[] = {
        {"id", Kind::Id},          {"parent", Kind::Id},          {"text", Kind::LongText},
        {"html", Kind::LongText},  {"author", Kind::Text},        {"author_id", Kind::Text},
        {"author_thumbnail", Kind::Url}, {"author_url", Kind::Url}, {"timestamp", Kind::Timestamp},
        {"like_count", Kind::Count}, {"dislike_count", Kind::Count}, {"start_time", Kind::Seconds},
        {"end_time", Kind::Seconds},
    };
    static const char *const kFlags[] = {"author_is_verified", "author_is_uploader", "is_favorited", "is_pinned"};
    Value list = Value::array();
    int t = lua_gettop(L);
    if (!lua_istable(L, t)) bad(L, path, "must be a list of comments");
    for_each_item(L, t, path, kMaxComments, [&](std::size_t i) {
        std::string item_path = index_path(path, i);
        int item = lua_gettop(L);
        if (!lua_istable(L, item)) bad(L, item_path, "must be a table");
        Value comment = Value::object();
        /* In the adapter's order when it uses mmrl.ordered(), as yt-dlp keeps an extractor's comment dicts. */
        for_each_field_in_order(L, item, item_path, [&](const std::string &key) {
            std::string p = join(item_path, key);
            for (const FieldSpec &f : kFields) {
                if (key == f.name) {
                    comment.set(key, read_metadata_value(L, f, p));
                    return;
                }
            }
            for (const char *flag : kFlags) {
                if (key == flag) {
                    if (!lua_isboolean(L, -1)) bad(L, p, "must be true or false");
                    comment.set(key, Value::boolean(lua_toboolean(L, -1) != 0));
                    return;
                }
            }
            bad(L, p, "is not a comment field");
        });
        if (!comment.find("text") && !comment.find("html")) bad(L, item_path, "needs text or html");
        list.push(std::move(comment));
    });
    return list;
}

Value read_metadata_value(lua_State *L, const FieldSpec &spec, const std::string &path) {
    switch (spec.kind) {
        case Kind::Text:
        case Kind::Title:
        case Kind::LongText:
        case Kind::Id: {
            std::string s = expect_string(L, path);
            std::size_t max = spec.kind == Kind::Text ? 1024 : spec.kind == Kind::Title ? 4096
                            : spec.kind == Kind::Id   ? 256  : 65536;
            if (s.empty() && spec.kind == Kind::Id) bad(L, path, "must not be empty");
            if (!valid_text(s, max, spec.kind == Kind::LongText)) {
                bad(L, path, ("must be UTF-8 text of at most " + std::to_string(max) + " bytes" +
                              (spec.kind == Kind::LongText ? "" : " on one line")).c_str());
            }
            return Value::string(std::move(s));
        }
        case Kind::Url:
        case Kind::LinkUrl: {
            /* Kept as written, as yt-dlp keeps "https://x.bandcamp.com" without adding a slash. */
            std::string s = expect_string(L, path);
            if (s.empty() && spec.kind == Kind::LinkUrl) return Value::string(std::move(s));
            if (!parse_media_url(s)) bad(L, path, "must be an absolute http(s), file: or data: URL");
            return Value::string(std::move(s));
        }
        case Kind::ThumbUrl:
            /* An empty thumbnail is kept as yt-dlp keeps it (a playlist's format_field with no path gives ""); it
               adds no entry to thumbnails. */
            if (lua_type(L, -1) == LUA_TSTRING && lua_rawlen(L, -1) == 0) return Value::string("");
            return Value::string(expect_sanitized_url(L, path));
        case Kind::Date: {
            std::string s = expect_string(L, path);
            if (!valid_date(s)) bad(L, path, "must be a date written YYYYMMDD");
            return Value::string(std::move(s));
        }
        case Kind::Language: {
            std::string s = expect_string(L, path);
            if (!valid_language(s)) bad(L, path, "is not a language tag");
            return Value::string(std::move(s));
        }
        case Kind::LiveStatus: {
            std::string s = expect_string(L, path);
            if (!one_of(s, {"not_live", "is_live", "is_upcoming", "was_live", "post_live"})) {
                bad(L, path, "must be not_live, is_live, is_upcoming, was_live or post_live");
            }
            return Value::string(std::move(s));
        }
        case Kind::Flag: {
            if (lua_type(L, -1) != LUA_TBOOLEAN) bad(L, path, "must be true or false");
            return Value::boolean(lua_toboolean(L, -1) != 0);
        }
        case Kind::Availability: {
            std::string s = expect_string(L, path);
            if (!one_of(s, {"private", "premium_only", "subscriber_only", "needs_auth", "unlisted", "public"})) {
                bad(L, path, "must be private, premium_only, subscriber_only, needs_auth, unlisted or public");
            }
            return Value::string(std::move(s));
        }
        case Kind::Timestamp: {
            /* yt-dlp keeps an extractor's float timestamp, such as 1454964157.35115. */
            double v = expect_number(L, path, kMinTimestamp, kMaxTimestamp);
            if (lua_isinteger(L, -1)) return Value::integer(static_cast<std::int64_t>(v));
            return Value::number(v);
        }
        case Kind::Count: return Value::integer(expect_integer(L, path, 0, kMaxCount));
        case Kind::SmallInt: return Value::integer(expect_integer(L, path, 0, 10000));
        case Kind::AgeLimit: return Value::integer(expect_integer(L, path, 0, 120));
        case Kind::Seconds: {
            /* Kept whole when the adapter gave a whole number, as yt-dlp keeps an extractor's int. */
            double v = expect_number(L, path, 0, 1e9);
            if (lua_isinteger(L, -1)) return Value::integer(static_cast<std::int64_t>(v));
            return Value::number(v);
        }
        case Kind::Rating: return Value::number(expect_number(L, path, 0, 100));
        case Kind::TextList: return read_text_list(L, path);
        case Kind::SortFields: {
            Value list = Value::array();
            int t = lua_gettop(L);
            for_each_item(L, t, path, 16, [&](std::size_t i) {
                std::string p = index_path(path, i);
                std::string s = expect_string(L, p);
                /* As a -S item: an optional "+", a field name, and an optional ":" or "~" limit. */
                std::size_t k = s.size() > 0 && s[0] == '+' ? 1 : 0, start = k;
                while (k < s.size() && (std::isalnum(static_cast<unsigned char>(s[k])) || s[k] == '_')) ++k;
                if (k == start || s.size() > 64 || (k < s.size() && s[k] != ':' && s[k] != '~') ||
                    !std::all_of(s.begin(), s.end(), [](char c) { return c > 0x20 && c < 0x7f && c != ','; })) {
                    bad(L, p, "must be a format sort item, such as \"res\" or \"+size\"");
                }
                list.push(Value::string(std::move(s)));
            });
            return list;
        }
        case Kind::Thumbnails: return read_thumbnails(L, path);
        case Kind::Chapters: return read_chapters(L, path);
        case Kind::Subtitles: return read_subtitles(L, path);
        case Kind::Comments: return read_comments(L, path);
    }
    bad(L, path, "has an unknown kind");
}

/* fragments: a token from the manifest helpers, or a list of { url = } or { path = [, duration = ] }. */
void read_fragments(lua_State *L, const std::string &path, MediaCandidate &m) {
    if (lua_type(L, -1) == LUA_TSTRING) {
        std::string token = read_lua_string(L, -1);
        const DiscoverContext::FragmentSet *set = find_fragment_set(discover_context_of(L), token);
        if (!set) bad(L, path, "is not a fragment list from this discovery");
        m.fragments = set->fragments;
        m.ism = set->ism;
        return;
    }
    if (!lua_istable(L, -1)) bad(L, path, "must be a list or a token from the manifest helpers");
    auto list = std::make_shared<FragmentList>();
    int t = lua_gettop(L);
    for_each_item(L, t, path, kMaxListFragments, [&](std::size_t i) {
        std::string item_path = index_path(path, i);
        int item = lua_gettop(L);
        if (!lua_istable(L, item)) bad(L, item_path, "must be a table");
        Fragment f;
        bool has_location = false;
        for_each_field(L, item, item_path, [&](const std::string &key) {
            std::string p = join(item_path, key);
            if (key == "url") {
                if (has_location) bad(L, p, "cannot be given with path");
                f.location = expect_url(L, p);
                has_location = true;
            } else if (key == "path") {
                if (has_location) bad(L, p, "cannot be given with url");
                std::string fragment_path = expect_string(L, p);
                if (fragment_path.empty() || !valid_text(fragment_path, 4096, false)) bad(L, p, "must be one line of text");
                f.location = std::move(fragment_path);
                f.is_path = true;
                has_location = true;
            } else if (key == "duration") {
                f.duration = expect_number(L, p, 0, 1e7);
            } else {
                bad(L, p, "is not a fragment field");
            }
        });
        if (!has_location) bad(L, join(item_path, "url"), "or path is required");
        list->push_back(std::move(f));
    });
    if (list->empty()) bad(L, path, "must list at least one fragment");
    m.fragments = std::move(list);
}

/* A format's ffmpeg arguments (yt-dlp's downloader_options): pairs of an option and its value, from a
   short list that cannot name a file or a second output, as an extractor gives them, such as
   { "-f", "mp4" } for an AV1 stream that mpegts cannot hold, or { "-live_start_index", "0" }. */
std::vector<std::string> read_ffmpeg_args(lua_State *L, const std::string &path, bool output) {
    std::vector<std::string> out;
    int t = lua_gettop(L);
    if (!lua_istable(L, t)) bad(L, path, "must be a list of strings");
    for_each_item(L, t, path, 8, [&](std::size_t i) {
        out.push_back(expect_string(L, index_path(path, i)));
    });
    auto word = [](const std::string &v) {
        return !v.empty() && v.size() <= 32 &&
               std::all_of(v.begin(), v.end(), [](char c) { return std::islower(static_cast<unsigned char>(c)) || std::isdigit(static_cast<unsigned char>(c)) || c == '_'; });
    };
    auto integer = [](const std::string &v) {
        std::size_t k = v.size() > 1 && v[0] == '-' ? 1 : 0;
        return v.size() > k && v.size() <= 12 && std::all_of(v.begin() + static_cast<std::ptrdiff_t>(k), v.end(), [](char c) { return std::isdigit(static_cast<unsigned char>(c)) != 0; });
    };
    if (out.size() % 2 != 0) bad(L, path, "must be pairs of an option and its value");
    for (std::size_t i = 0; i < out.size(); i += 2) {
        const std::string &opt = out[i], &val = out[i + 1];
        bool ok = output ? (opt == "-f" && word(val)) : (opt == "-live_start_index" && integer(val));
        if (!ok) {
            bad(L, index_path(path, i + 1), output ? "must be \"-f\" and a muxer name" : "must be \"-live_start_index\" and a whole number");
        }
    }
    return out;
}

/* http_headers: a table of header names to values, as an extractor's http_headers dict. */
HeaderList read_headers(lua_State *L, const std::string &path) {
    HeaderList out;
    int t = lua_gettop(L);
    for_each_field(L, t, path, [&](const std::string &name) {
        std::string p = join(path, name);
        std::string value = expect_string(L, p);
        if (out.size() >= kMaxRequestHeaders) bad(L, path, "has too many headers");
        if (std::optional<std::string> problem = header_problem(name, value, false)) bad(L, p, problem->c_str());
        if (!is_valid_utf8(value)) bad(L, p, "must be UTF-8 text");
        header_set(out, name, value);
    });
    return out;
}

MediaCandidate read_media(lua_State *L, int item, const std::string &path) {
    MediaCandidate m;
    bool has_kind = false, has_url = false;
    for_each_field(L, item, path, [&](const std::string &key) {
        std::string p = join(path, key);
        if (key == "kind") {
            std::string kind = expect_string(L, p);
            if (kind == "video") m.kind = MMRL_MEDIA_VIDEO;
            else if (kind == "audio") m.kind = MMRL_MEDIA_AUDIO;
            else if (kind == "image") m.kind = MMRL_MEDIA_IMAGE;
            else bad(L, p, "must be \"video\", \"audio\" or \"image\"");
            has_kind = true;
        } else if (key == "url") {
            m.url = expect_sanitized_url(L, p);
            has_url = true;
        } else if (key == "format_id") {
            std::string id = expect_string(L, p);
            if (!valid_format_id(id)) bad(L, p, "may use only letters, digits and - _ . + @");
            m.format_id = std::move(id);
        } else if (key == "ext") {
            std::string ext = expect_string(L, p);
            /* yt-dlp's own names for a file it cannot name, as determine_ext gives them. */
            if (ext == "unknown_video" || ext == "unknown_audio") {
                m.ext = std::move(ext);
                return;
            }
            /* mimetype2ext can give a type's own name with a hyphen, such as "x-unknown"; a hyphen is kept inside. */
            if (ext.empty() || ext.size() > 16 || ext.front() == '-' || ext.back() == '-' ||
                !std::all_of(ext.begin(), ext.end(), [](char c) {
                    return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '-';
                })) {
                bad(L, p, "must be 1 to 16 letters, digits or inner hyphens");
            }
            for (char &c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            m.ext = std::move(ext);
        } else if (key == "mime_type") {
            std::string mime = expect_string(L, p);
            if (mime.size() > 127 || mime.find('/') == std::string::npos ||
                !std::all_of(mime.begin(), mime.end(), [](char c) { return c > 0x20 && c < 0x7f; })) {
                bad(L, p, "is not a media type");
            }
            m.mime_type = std::move(mime);
        } else if (key == "width") {
            m.width = static_cast<int>(expect_integer(L, p, 0, 1000000));
        } else if (key == "height") {
            m.height = static_cast<int>(expect_integer(L, p, 0, 1000000));
            m.height_given = true;
        } else if (key == "bitrate_kbps") {
            m.bitrate_kbps = expect_number(L, p, 0, 1e9);
        } else if (key == "abr_kbps") {
            m.abr_kbps = expect_number(L, p, 0, 1e9);
        } else if (key == "vbr_kbps") {
            m.vbr_kbps = expect_number(L, p, 0, 1e9);
        } else if (key == "fps") {
            m.fps = expect_number(L, p, 0, 10000);
            m.fps_float = !lua_isinteger(L, -1);
        } else if (key == "asr") {
            m.asr = static_cast<int>(expect_integer(L, p, 0, 10000000));
        } else if (key == "audio_channels") {
            m.audio_channels = static_cast<int>(expect_integer(L, p, 0, 256));
        } else if (key == "filesize") {
            m.filesize = static_cast<unsigned long long>(expect_integer(L, p, 0, kMaxCount));
        } else if (key == "filesize_approx") {
            m.filesize_approx = static_cast<unsigned long long>(expect_integer(L, p, 0, kMaxCount));
        } else if (key == "vcodec" || key == "acodec") {
            std::string codec = expect_string(L, p);
            if (codec.empty() || codec.size() > 64 || !std::all_of(codec.begin(), codec.end(), codec_char)) {
                bad(L, p, "must be a codec name such as \"avc1.64001F\", or \"none\"");
            }
            (key == "vcodec" ? m.vcodec : m.acodec) = std::move(codec);
        } else if (key == "format_note") {
            std::string note = expect_string(L, p);
            if (!valid_text(note, 256, false)) bad(L, p, "must be one line of UTF-8 text");
            m.format_note = std::move(note);
        } else if (key == "format") {
            std::string text = expect_string(L, p);
            if (!valid_text(text, 256, false)) bad(L, p, "must be one line of UTF-8 text");
            m.format_text = std::move(text);
        } else if (key == "language") {
            std::string lang = expect_string(L, p);
            if (!valid_language(lang)) bad(L, p, "is not a language tag");
            m.language = std::move(lang);
        } else if (key == "preference" || key == "quality" || key == "language_preference" || key == "source_preference") {
            double v = expect_number(L, p, -1e6, 1e6);
            if (key == "preference") m.preference = v;
            else if (key == "quality") m.quality = v;
            else if (key == "language_preference") m.language_preference = v;
            else m.source_preference = v;
        } else if (key == "dynamic_range") {
            std::string range = expect_string(L, p);
            if (!one_of(range, {"SDR", "HDR10", "HDR10+", "HDR12", "HLG", "DV"})) {
                bad(L, p, "must be SDR, HDR10, HDR10+, HDR12, HLG or DV");
            }
            m.dynamic_range = std::move(range);
        } else if (key == "__needs_testing") {
            if (lua_type(L, -1) != LUA_TBOOLEAN) bad(L, p, "must be a boolean");
            m.needs_testing = lua_toboolean(L, -1) != 0;
        } else if (key == "has_drm") {
            if (lua_type(L, -1) != LUA_TBOOLEAN) bad(L, p, "must be a boolean");
            m.has_drm = lua_toboolean(L, -1) != 0;
            m.drm_known = true;
        } else if (key == "protocol") {
            std::string protocol = expect_string(L, p);
            if (protocol != "http" && protocol != "hls" && protocol != "dash" && protocol != "ism" && protocol != "mhtml") {
                bad(L, p, "must be \"http\", \"hls\", \"dash\", \"ism\" or \"mhtml\"");
            }
            m.protocol = std::move(protocol);
        } else if (key == "protocol_name") {
            std::string name = expect_string(L, p);
            if (name != "http" && name != "https" && name != "m3u8") bad(L, p, "must be \"http\", \"https\" or \"m3u8\"");
            m.protocol_name = std::move(name);
        } else if (key == "aspect_ratio") {
            m.aspect_ratio = expect_number(L, p, 0.01, 100);
        } else if (key == "ffmpeg_args" || key == "ffmpeg_args_out") {
            (key == "ffmpeg_args" ? m.ffmpeg_args : m.ffmpeg_args_out) = read_ffmpeg_args(L, p, key == "ffmpeg_args_out");
        } else if (key == "duration") {
            if (is_lua_null(L, -1)) {
                m.duration_none = true;
            } else {
                m.duration = expect_number(L, p, 0, 1e12);
                m.duration_integer = lua_isinteger(L, -1) != 0;
            }
        } else if (key == "rows" || key == "columns") {
            int n = static_cast<int>(expect_integer(L, p, 1, 1000));
            (key == "rows" ? m.rows : m.columns) = n;
        } else if (key == "format_index") {
            m.format_index = expect_integer(L, p, 0, kMaxCount);
        } else if (key == "manifest_stream_number") {
            m.manifest_stream_number = expect_integer(L, p, 0, kMaxCount);
        } else if (key == "is_dash_periods") {
            if (lua_type(L, -1) != LUA_TBOOLEAN) bad(L, p, "must be a boolean");
            m.is_dash_periods = lua_toboolean(L, -1) != 0;
        } else if (key == "is_from_start") {
            if (lua_type(L, -1) != LUA_TBOOLEAN) bad(L, p, "must be a boolean");
            m.is_from_start = lua_toboolean(L, -1) != 0;
        } else if (key == "manifest_url") {
            m.manifest_url = expect_url(L, p);
        } else if (key == "fragment_base_url") {
            m.fragment_base_url = expect_url(L, p);
        } else if (key == "container") {
            std::string container = expect_string(L, p);
            if (container.empty() || container.size() > 32 || !std::all_of(container.begin(), container.end(), codec_char)) {
                bad(L, p, "must be a container name such as \"mp4_dash\"");
            }
            m.container = std::move(container);
        } else if (key == "fragments") {
            read_fragments(L, p, m);
        } else if (key == "http_headers") {
            m.http_headers = read_headers(L, p);
        } else {
            bad(L, p, "is not a media field");
        }
    });
    if (!has_kind) bad(L, join(path, "kind"), "must be \"video\", \"audio\" or \"image\"");
    if (!has_url) bad(L, join(path, "url"), "must be an absolute http(s) URL");
    if (m.fragments) {
        for (const Fragment &f : *m.fragments) {
            if (f.is_path && !m.fragment_base_url) {
                bad(L, join(path, "fragment_base_url"), "is required when fragments use a path");
            }
        }
        if (m.protocol.empty() || m.protocol == "http") {
            bad(L, join(path, "protocol"), "must be \"dash\", \"hls\", \"ism\" or \"mhtml\" when fragments are given");
        }
    }
    /* A storyboard: images of thumbnails, one for each fragment, as yt-dlp's MhtmlFD downloads them. */
    if (m.protocol == "mhtml") {
        if (m.kind != MMRL_MEDIA_IMAGE) bad(L, join(path, "kind"), "must be \"image\" for protocol \"mhtml\"");
        if (!m.fragments) bad(L, join(path, "fragments"), "are required for protocol \"mhtml\"");
    }
    if (m.protocol_name && *m.protocol_name == "m3u8") {
        if (m.protocol != "hls") bad(L, join(path, "protocol_name"), "\"m3u8\" is only for protocol \"hls\"");
    } else if (m.protocol_name && !m.protocol.empty() && m.protocol != "http") {
        bad(L, join(path, "protocol_name"), "is only for protocol \"http\"");
    }
    if (m.protocol_name && m.protocol.empty()) m.protocol = "http";
    if (m.protocol == "ism" && !m.ism) {
        bad(L, join(path, "fragments"), "must come from mmrl.ism_formats for an \"ism\" format");
    }
    return m;
}

enum class Level { Top, Entry };

void read_table(lua_State *L, int t, const std::string &path, Level level, Extraction &out) {
    /* The type comes first: it decides which other fields are allowed. */
    lua_getfield(L, t, "type");
    if (!lua_isnil(L, -1)) {
        std::string type = expect_string(L, join(path, "type"));
        if (type == "video") out.type = Extraction::Type::Video;
        else if (type == "playlist") out.type = Extraction::Type::Playlist;
        else if (type == "url") out.type = Extraction::Type::Url;
        else bad(L, join(path, "type"), "must be \"video\", \"playlist\" or \"url\"");
    }
    lua_pop(L, 1);
    if (level == Level::Entry && out.type == Extraction::Type::Playlist) {
        bad(L, join(path, "type"), "cannot be \"playlist\" inside a playlist; use a \"url\" entry");
    }

    for_each_field(L, t, path, [&](const std::string &key) {
        std::string p = join(path, key);
        int value = lua_gettop(L);
        if (key == "type") return;
        if (key == "media") {
            if (out.type != Extraction::Type::Video) bad(L, p, "is only allowed on a video");
            for_each_item(L, value, p, kMaxMedia, [&](std::size_t i) {
                int item = lua_gettop(L);
                if (!lua_istable(L, item)) bad(L, index_path(p, i), "must be a table");
                out.media.push_back(read_media(L, item, index_path(p, i)));
            });
        } else if (key == "entries") {
            if (out.type != Extraction::Type::Playlist) bad(L, p, "is only allowed on a playlist");
            for_each_item(L, value, p, kMaxEntries, [&](std::size_t i) {
                int item = lua_gettop(L);
                Extraction entry;
                if (is_lua_null(L, item)) {
                    /* mmrl.null: an entry the site lists with nothing in it, as yt-dlp's None. */
                    entry.type = Extraction::Type::Empty;
                    out.entries.push_back(std::move(entry));
                    return;
                }
                if (!lua_istable(L, item)) bad(L, index_path(p, i), "must be a table or mmrl.null");
                read_table(L, item, index_path(p, i), Level::Entry, entry);
                out.entries.push_back(std::move(entry));
            });
        } else if (key == "url") {
            if (out.type != Extraction::Type::Url) bad(L, p, "is only allowed on a \"url\" result; set type = \"url\"");
            std::string text = expect_string(L, p);
            std::optional<Url> target = parse_result_url(L, text);
            if (!target) bad(L, p, "must be an absolute http(s), file: or data: URL, or an app link an adapter takes");
            out.url = target->str();
        } else if (key == "transparent") {
            /* yt-dlp's url_transparent: the page over there is discovered, and this result's fields go over its. */
            if (out.type != Extraction::Type::Url) bad(L, p, "is only allowed on a \"url\" result; set type = \"url\"");
            if (!lua_isboolean(L, value)) bad(L, p, "must be true or false");
            out.transparent = lua_toboolean(L, value) != 0;
        } else if (key == "ie") {
            /* yt-dlp's url_result(url, ie): the adapter named, or false for none, so no ie_key. A video
               entry of a playlist may name the adapter it comes from too. */
            if (out.type != Extraction::Type::Url && out.type != Extraction::Type::Video)
                bad(L, p, "is only allowed on a \"url\" result or a video; set type = \"url\"");
            if (out.type == Extraction::Type::Url && lua_isboolean(L, value) && !lua_toboolean(L, value)) {
                out.names_adapter = false;
            } else if (lua_type(L, value) == LUA_TSTRING) {
                std::string name = expect_string(L, p);
                if (name.empty() || !valid_text(name, 64, false)) bad(L, p, "must be an adapter name or false");
                out.ie = std::move(name);
            } else {
                bad(L, p, "must be an adapter name or false");
            }
        } else if (key == "extractor_key") {
            /* yt-dlp's entry that sets 'extractor_key' itself, keeping the list's 'extractor', as a show's episodes
               keep the show's extractor name and the episode extractor's key. */
            if (out.type != Extraction::Type::Video) bad(L, p, "is only allowed on a video");
            std::string k = expect_string(L, p);
            bool ok = !k.empty() && k.size() <= 64;
            for (char c : k) {
                if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_')) ok = false;
            }
            if (!ok) bad(L, p, "must be 1 to 64 letters, digits or _");
            out.extractor_key = std::move(k);
        } else if (key == "single_format") {
            /* yt-dlp's video that is its own one format, with url and the format's fields on the video itself:
               its JSON has no "formats" list. */
            if (out.type != Extraction::Type::Video) bad(L, p, "is only allowed on a video");
            if (!lua_isboolean(L, value)) bad(L, p, "must be true or false");
            if (lua_toboolean(L, value)) out.info.set("__single_format", Value::boolean(true));
        } else if (key == "next_page") {
            if (out.type != Extraction::Type::Playlist || level != Level::Top) bad(L, p, "is only allowed on a playlist");
            std::string token = expect_string(L, p);
            if (token.empty() || !valid_text(token, 4096, false)) bad(L, p, "must be one line of text, 1 to 4096 bytes");
            out.next_page = std::move(token);
        } else if (key == "playlist_count") {
            if (out.type != Extraction::Type::Playlist || level != Level::Top) bad(L, p, "is only allowed on a playlist");
            out.info.set("playlist_count", Value::integer(expect_integer(L, p, 0, kMaxCount)));
        } else if (key == "http_headers") {
            /* A playlist only carries them, as a yt-dlp playlist dict can: -J shows them, its entries do not
               take them. */
            if (out.type != Extraction::Type::Video && out.type != Extraction::Type::Playlist) {
                bad(L, p, "is only allowed on a video or a playlist");
            }
            Value headers = Value::object();
            for (auto &[name, value] : read_headers(L, p)) headers.set(name, Value::string(value));
            out.info.set("http_headers", std::move(headers));
        } else if (key == "id" && is_lua_null(L, value)) {
            /* yt-dlp's playlist_result with no id leaves the playlist without one: it takes none from the link. */
            if (out.type != Extraction::Type::Playlist) bad(L, p, "may be mmrl.null only on a playlist");
            out.no_id = true;
        } else if (key == "webpage_url" && is_lua_null(L, value)) {
            /* yt-dlp's 'webpage_url': None from an extractor: it stays None, and the page fields that come from
               it are left out, as a Simplecast episode with no page of its own. */
            if (out.type != Extraction::Type::Video) bad(L, p, "may be mmrl.null only on a video");
            out.info.set("webpage_url", Value());
        } else if (key == "webpage_url" && lua_type(L, value) == LUA_TSTRING && lua_rawlen(L, value) == 0) {
            /* yt-dlp keeps an extractor's '' too, and gives it no page fields, as a Rinse FM episode with an
               empty slug. */
            if (out.type != Extraction::Type::Video) bad(L, p, "may be empty only on a video");
            out.info.set("webpage_url", Value::string(""));
        } else if (const FieldSpec *spec = metadata_spec(key)) {
            out.info.set(key, read_metadata_value(L, *spec, p));
        } else {
            bad(L, p, "is not a result field");
        }
    });
    /* A format with no headers of its own takes the video's (ChainMap(format, info)). */
    if (const Value *headers = out.info.find("http_headers"); headers && headers->is_object()) {
        HeaderList video;
        for (const auto &[name, value] : headers->members()) video.emplace_back(name, value.as_string());
        for (MediaCandidate &m : out.media) {
            if (!m.http_headers) m.http_headers = video;
        }
    }

    if (out.type == Extraction::Type::Url && !out.url) bad(L, join(path, "url"), "is required on a \"url\" result");
    if (out.info.find("__single_format") && out.media.size() != 1) bad(L, join(path, "single_format"), "needs exactly one media");
    /* A video entry of a playlist may list no media, as a yt-dlp extractor's list can hold a video with
       no formats: the host finds that out when it takes the entry, as yt-dlp's raise_no_formats does. */
}

}  // namespace

Value read_comment_list(lua_State *L) { return read_comments(L, "comments"); }

void read_extraction(lua_State *L, Extraction &out) {
    int t = lua_gettop(L);
    if (!lua_istable(L, t)) luaL_error(L, "the adapter must return a table or nil");
    read_table(L, t, "", Level::Top, out);
}

}  // namespace mmrl
