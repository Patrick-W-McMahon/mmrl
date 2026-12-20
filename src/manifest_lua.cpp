/*
 * mmrl.m3u8_formats, mmrl.mpd_formats and mmrl.ism_formats: turn what the
 * manifest parsers found into media tables an adapter can return as is.
 *
 * Fragment lists are too big to copy into the adapter's Lua state, so each
 * one stays in the DiscoverContext and the media table carries a token,
 * "mmrl-fragments:<n>", that the result reader swaps back for the list.
 */
#include "internal.hpp"

#include "lauxlib.h"
#include "lua.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <string>
#include <vector>

namespace mmrl {
namespace {

constexpr std::size_t kMaxMediaOut = 10000;
constexpr std::size_t kMaxLanguagesOut = 512;
constexpr std::size_t kMaxTracksOut = 32;
const char kTokenPrefix[] = "mmrl-fragments:";

const Value *field(const Value &fields, const char *key) {
    const Value *v = fields.find(key);
    return v && !v->is_null() ? v : nullptr;
}

std::optional<std::string> string_field(const Value &fields, const char *key) {
    const Value *v = field(fields, key);
    if (!v || !v->is_string()) return std::nullopt;
    return v->as_string();
}

std::optional<double> number_field(const Value &fields, const char *key, double min, double max) {
    const Value *v = field(fields, key);
    if (!v || !v->is_number()) return std::nullopt;
    double d = v->as_double();
    if (!std::isfinite(d) || d < min || d > max) return std::nullopt;
    return d;
}

std::optional<long long> integer_field(const Value &fields, const char *key, double min, double max) {
    std::optional<double> d = number_field(fields, key, min, max);
    if (!d || std::floor(*d) != *d) return std::nullopt;
    return static_cast<long long>(*d);
}

std::optional<std::string> url_field(const Value &fields, const char *key) {
    std::optional<std::string> s = string_field(fields, key);
    if (!s) return std::nullopt;
    std::optional<Url> url = parse_media_url(*s);
    if (!url) return std::nullopt;
    return url->str();
}

void set_string(lua_State *L, const char *key, const std::string &value) {
    lua_pushlstring(L, value.data(), value.size());
    lua_setfield(L, -2, key);
}

void set_number(lua_State *L, const char *key, double value) {
    lua_pushnumber(L, static_cast<lua_Number>(value));
    lua_setfield(L, -2, key);
}

void set_integer(lua_State *L, const char *key, long long value) {
    lua_pushinteger(L, static_cast<lua_Integer>(value));
    lua_setfield(L, -2, key);
}

std::string clean_format_id(const std::string &id) {
    std::string out;
    for (char c : id) out += id_char(c) ? c : '_';
    if (out.size() > 128) out.resize(128);
    return out;
}

/* yt-dlp's protocol names to MMRL's, or empty for formats MMRL leaves out. */
std::string mmrl_protocol(const std::optional<std::string> &protocol) {
    if (!protocol || *protocol == "http" || *protocol == "https") return "http";
    if (*protocol == "m3u8_native" || *protocol == "m3u8") return "hls";
    if (*protocol == "http_dash_segments") return "dash";
    if (*protocol == "ism") return "ism";
    return std::string();
}

bool valid_ext(const std::string &ext) {
    if (ext.empty() || ext.size() > 16) return false;
    for (char c : ext) {
        if (!std::isalnum(static_cast<unsigned char>(c))) return false;
    }
    return true;
}

bool valid_codec(const std::string &codec) {
    if (codec.empty() || codec.size() > 64) return false;
    for (char c : codec) {
        if (!codec_char(c)) return false;
    }
    return true;
}

/* Pushes a token for the format's fragments, or nothing if it has none. Returns false if the store is full. */
bool push_fragments_token(lua_State *L, const ManifestFormat &f, DiscoverContext *context) {
    if (!f.fragments || !context) return true;
    if (context->fragment_sets.size() >= kMaxFragmentSets) return false;
    context->fragment_sets.push_back(DiscoverContext::FragmentSet{f.fragments, f.ism});
    std::string token = kTokenPrefix + std::to_string(context->fragment_sets.size() - 1);
    set_string(L, "fragments", token);
    return true;
}

/* Pushes one media table, or nothing (returning false) if MMRL cannot use the format. */
bool push_media(lua_State *L, const ManifestFormat &f, DiscoverContext *context) {
    const Value &fields = f.fields;
    std::string protocol = mmrl_protocol(string_field(fields, "protocol"));
    if (protocol.empty()) return false; /* Storyboards (mhtml) and anything else MMRL cannot fetch. */
    std::optional<std::string> url = url_field(fields, "url");
    if (!url) return false;
    if ((protocol == "ism") && !f.ism) return false;

    std::optional<std::string> vcodec = string_field(fields, "vcodec");
    std::optional<std::string> acodec = string_field(fields, "acodec");
    if (vcodec && !valid_codec(*vcodec)) vcodec.reset();
    if (acodec && !valid_codec(*acodec)) acodec.reset();
    bool audio = vcodec && *vcodec == "none" && !(acodec && *acodec == "none");

    lua_createtable(L, 0, 24);
    set_string(L, "kind", audio ? "audio" : "video");
    set_string(L, "url", *url);
    set_string(L, "protocol", protocol);
    if (std::optional<std::string> id = string_field(fields, "format_id")) {
        std::string clean = clean_format_id(*id);
        if (!clean.empty()) set_string(L, "format_id", clean);
    }
    if (std::optional<std::string> ext = string_field(fields, "ext")) {
        if (valid_ext(*ext)) set_string(L, "ext", *ext);
    }
    if (vcodec) set_string(L, "vcodec", *vcodec);
    if (acodec) set_string(L, "acodec", *acodec);
    if (auto v = integer_field(fields, "width", 0, 1000000)) set_integer(L, "width", *v);
    if (auto v = integer_field(fields, "height", 0, 1000000)) set_integer(L, "height", *v);
    if (auto v = number_field(fields, "fps", 0, 10000)) {
        /* Keep the manifest's own kind: m3u8 FRAME-RATE is a float in yt-dlp, a DASH frameRate an int. */
        const Value *raw = field(fields, "fps");
        if (raw->is_int()) set_integer(L, "fps", static_cast<long long>(*v));
        else set_number(L, "fps", *v);
    }
    if (auto v = number_field(fields, "tbr", 0, 1e9)) set_number(L, "bitrate_kbps", *v);
    if (auto v = number_field(fields, "abr", 0, 1e9)) set_number(L, "abr_kbps", *v);
    if (auto v = number_field(fields, "vbr", 0, 1e9)) set_number(L, "vbr_kbps", *v);
    if (auto v = integer_field(fields, "asr", 0, 10000000)) set_integer(L, "asr", *v);
    if (auto v = integer_field(fields, "audio_channels", 0, 256)) set_integer(L, "audio_channels", *v);
    if (auto v = integer_field(fields, "filesize", 0, 9007199254740991.0)) set_integer(L, "filesize", *v);
    if (auto note = string_field(fields, "format_note")) {
        if (valid_text(*note, 256, false)) set_string(L, "format_note", *note);
    }
    if (auto lang = string_field(fields, "language")) {
        if (valid_language(*lang)) set_string(L, "language", *lang);
    }
    for (const char *key : {"preference", "quality", "source_preference"}) {
        if (auto v = number_field(fields, key, -1e6, 1e6)) set_number(L, key, *v);
    }
    if (auto range = string_field(fields, "dynamic_range")) {
        for (const char *ok : {"SDR", "HDR10", "HDR10+", "HDR12", "HLG", "DV"}) {
            if (*range == ok) set_string(L, "dynamic_range", *range);
        }
    }
    if (const Value *drm = field(fields, "has_drm")) {
        if (drm->type() == Value::Type::Bool) {
            lua_pushboolean(L, drm->as_bool() ? 1 : 0);
            lua_setfield(L, -2, "has_drm");
        }
    }
    if (auto v = integer_field(fields, "format_index", 0, 1e15)) set_integer(L, "format_index", *v);
    if (auto v = integer_field(fields, "manifest_stream_number", 0, 1e15)) set_integer(L, "manifest_stream_number", *v);
    if (const Value *periods = field(fields, "is_dash_periods"); periods && periods->type() == Value::Type::Bool) {
        lua_pushboolean(L, periods->as_bool() ? 1 : 0);
        lua_setfield(L, -2, "is_dash_periods");
    }
    if (auto v = url_field(fields, "manifest_url")) set_string(L, "manifest_url", *v);
    if (auto v = url_field(fields, "fragment_base_url")) set_string(L, "fragment_base_url", *v);
    if (auto container = string_field(fields, "container")) {
        if (valid_codec(*container) && container->size() <= 32) set_string(L, "container", *container);
    }
    if (!push_fragments_token(L, f, context)) {
        lua_pop(L, 1);
        luaL_error(L, "too many fragmented formats in one discovery (at most %d)", static_cast<int>(kMaxFragmentSets));
    }
    return true;
}

/* Pushes one subtitle track, or nothing (returning false). Fragmented tracks are left out for now. */
bool push_track(lua_State *L, const ManifestFormat &f) {
    if (f.fragments) return false;
    std::string protocol = mmrl_protocol(string_field(f.fields, "protocol"));
    if (protocol != "http" && protocol != "hls") return false;
    std::optional<std::string> url = url_field(f.fields, "url");
    if (!url) return false;
    lua_createtable(L, 0, 3);
    set_string(L, "url", *url);
    if (auto ext = string_field(f.fields, "ext")) {
        if (valid_ext(*ext)) set_string(L, "ext", *ext);
    }
    if (protocol == "hls") set_string(L, "protocol", "hls");
    return true;
}

}  // namespace

const DiscoverContext::FragmentSet *find_fragment_set(const DiscoverContext *context, std::string_view token) {
    std::string_view prefix(kTokenPrefix);
    if (!context || token.substr(0, prefix.size()) != prefix) return nullptr;
    std::string_view digits = token.substr(prefix.size());
    if (digits.empty() || digits.size() > 9) return nullptr;
    std::size_t index = 0;
    for (char c : digits) {
        if (c < '0' || c > '9') return nullptr;
        index = index * 10 + static_cast<std::size_t>(c - '0');
    }
    if (index >= context->fragment_sets.size()) return nullptr;
    return &context->fragment_sets[index];
}

void push_manifest_media(lua_State *L, const ManifestResult &result, DiscoverContext *context) {
    lua_createtable(L, static_cast<int>(std::min<std::size_t>(result.formats.size(), kMaxMediaOut)), 0);
    lua_Integer n = 0;
    for (const ManifestFormat &f : result.formats) {
        if (static_cast<std::size_t>(n) >= kMaxMediaOut) break;
        if (push_media(L, f, context)) lua_rawseti(L, -2, ++n);
    }

    lua_newtable(L);
    std::size_t languages = 0;
    for (const auto &entry : result.subtitles) {
        const std::string &lang = entry.first;
        if (!valid_language(lang)) continue;
        lua_getfield(L, -1, lang.c_str());
        if (lua_isnil(L, -1)) {
            lua_pop(L, 1);
            if (languages >= kMaxLanguagesOut) continue;
            ++languages;
            lua_newtable(L);
            lua_pushvalue(L, -1);
            lua_setfield(L, -3, lang.c_str());
        }
        lua_Integer count = static_cast<lua_Integer>(lua_rawlen(L, -1));
        if (static_cast<std::size_t>(count) < kMaxTracksOut && push_track(L, entry.second)) lua_rawseti(L, -2, count + 1);
        lua_pop(L, 1);
    }
    /* Languages whose tracks were all left out. */
    lua_pushnil(L);
    std::vector<std::string> empty;
    while (lua_next(L, -2) != 0) {
        if (lua_rawlen(L, -1) == 0) empty.emplace_back(lua_tostring(L, -2));
        lua_pop(L, 1);
    }
    for (const std::string &lang : empty) {
        lua_pushnil(L);
        lua_setfield(L, -2, lang.c_str());
    }
}

}  // namespace mmrl
