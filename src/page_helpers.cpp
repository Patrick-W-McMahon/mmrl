/*
 * The page helpers adapters get from yt-dlp's utils and InfoExtractor:
 * unescape_html, the number readers, the date readers, and the Lua prelude
 * (src/helpers.lua) built on mmrl.re_search and these.
 */
#include "cookies.hpp"
#include "dates.hpp"
#include "internal.hpp"
#include "outtmpl.hpp"
#include "pyconv.hpp"
#include "regex.hpp"

#include "lauxlib.h"
#include "lua.h"

#include <algorithm>
#include <iterator>
#include <utility>
#include <cmath>
#include <cstring>
#include <ctime>
#include <limits>
#include <new>
#include <string>

namespace mmrl {

extern const unsigned char kHelpersLua[];
extern const std::size_t kHelpersLuaSize;

namespace {

struct Entity {
    const char *name;
    const char *text;
};

const Entity kEntities[] = {
#include "html_entities.inc"
};

/* yt-dlp's _htmlentity_transform, for "&" + entity + ";". */
void transform_entity(std::string &out, std::string_view entity) {
    const Entity *end = kEntities + sizeof kEntities / sizeof kEntities[0];
    const Entity *it = std::lower_bound(kEntities, end, entity,
                                        [](const Entity &e, std::string_view n) { return std::string_view(e.name) < n; });
    if (it != end && std::string_view(it->name) == entity) {
        out += it->text;
        return;
    }
    /* re.match(r'#(x[0-9a-fA-F]+|[0-9]+)', entity): only the digits that start it count. */
    if (entity.size() >= 2 && entity[0] == '#') {
        bool hex = entity[1] == 'x';
        std::size_t i = hex ? 2 : 1, start = i;
        auto is_digit = [&](char c) {
            return (c >= '0' && c <= '9') || (hex && ((c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')));
        };
        while (i < entity.size() && is_digit(entity[i])) ++i;
        if (i == start && hex) {
            /* "x" with no hex digit after it: the decimal branch can't match either. */
        } else if (i > start) {
            unsigned long long v = 0;
            bool big = false;
            for (std::size_t k = start; k < i; ++k) {
                char c = entity[k];
                unsigned d = c <= '9' ? static_cast<unsigned>(c - '0') : static_cast<unsigned>((c | 0x20) - 'a' + 10);
                if (v > 0x10FFFF) {
                    big = true;
                    break;
                }
                v = v * (hex ? 16 : 10) + d;
            }
            if (!big && v <= 0x10FFFF) {
                /* A lone surrogate has no UTF-8 form: U+FFFD stands for it. */
                regex::append_utf8(out, v >= 0xD800 && v <= 0xDFFF ? 0xFFFD : static_cast<char32_t>(v));
                return;
            }
        }
    }
    out += '&';
    out.append(entity.data(), entity.size());
    out += ';';
}

}  // namespace

/* yt-dlp's unescapeHTML: re.sub(r'&([^&;]+;)', ...) with Python's entity tables. */
std::string unescape_html(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    std::size_t i = 0;
    while (i < s.size()) {
        if (s[i] != '&') {
            out += s[i++];
            continue;
        }
        std::size_t j = s.find_first_of("&;", i + 1);
        if (j == std::string_view::npos || s[j] != ';' || j == i + 1) {
            out += s[i++];
            continue;
        }
        transform_entity(out, s.substr(i + 1, j - i - 1));
        i = j + 1;
    }
    return out;
}

namespace {

/* int(v [, base]) as yt-dlp's int_or_none calls it; nil where Python raises. */
int l_py_int(lua_State *L) {
    try {
        bool has_base = !lua_isnoneornil(L, 2);
        int base = has_base ? static_cast<int>(luaL_checkinteger(L, 2)) : 10;
        switch (lua_type(L, 1)) {
            case LUA_TSTRING: {
                std::size_t len = 0;
                const char *s = lua_tolstring(L, 1, &len);
                std::optional<long long> v = py::to_int(std::string_view(s, len), base);
                if (v) lua_pushinteger(L, static_cast<lua_Integer>(*v));
                else lua_pushnil(L);
                return 1;
            }
            case LUA_TNUMBER: {
                if (has_base) break; /* int(5, base=10) is a TypeError */
                if (lua_isinteger(L, 1)) {
                    lua_pushvalue(L, 1);
                    return 1;
                }
                double d = lua_tonumber(L, 1);
                if (!std::isfinite(d)) break;
                double t = std::trunc(d);
                /* Python's int is unbounded; past 64 bits the whole number stays a float, as json_decode keeps one. */
                if (t < -9223372036854775808.0 || t >= 9223372036854775808.0) {
                    lua_pushnumber(L, t);
                    return 1;
                }
                lua_pushinteger(L, static_cast<lua_Integer>(t));
                return 1;
            }
            case LUA_TBOOLEAN:
                if (has_base) break;
                lua_pushinteger(L, lua_toboolean(L, 1) ? 1 : 0);
                return 1;
            default: break;
        }
    } catch (const std::bad_alloc &) {
        return adapter_fail(L, MMRL_ERR_OUT_OF_MEMORY, "out of memory");
    }
    lua_pushnil(L);
    return 1;
}

/* float(v); nil where Python raises. */
int l_py_float(lua_State *L) {
    try {
        switch (lua_type(L, 1)) {
            case LUA_TSTRING: {
                std::size_t len = 0;
                const char *s = lua_tolstring(L, 1, &len);
                std::optional<double> v = py::to_float(std::string_view(s, len));
                if (v) lua_pushnumber(L, static_cast<lua_Number>(*v));
                else lua_pushnil(L);
                return 1;
            }
            case LUA_TNUMBER: lua_pushnumber(L, lua_tonumber(L, 1)); return 1;
            case LUA_TBOOLEAN: lua_pushnumber(L, lua_toboolean(L, 1) ? 1.0 : 0.0); return 1;
            default: break;
        }
    } catch (const std::bad_alloc &) {
        return adapter_fail(L, MMRL_ERR_OUT_OF_MEMORY, "out of memory");
    }
    lua_pushnil(L);
    return 1;
}

/* str.strip(), for the Lua helpers. */
int l_py_strip(lua_State *L) {
    std::size_t len = 0;
    const char *s = luaL_checklstring(L, 1, &len);
    try {
        regex::Text t = regex::Text::from_utf8(std::string_view(s, len));
        std::u32string_view all(t.chars);
        std::u32string_view v = py::strip(all);
        std::size_t from = static_cast<std::size_t>(v.data() - all.data());
        lua_pushlstring(L, s + t.offsets[from], t.offsets[from + v.size()] - t.offsets[from]);
    } catch (const std::bad_alloc &) {
        return adapter_fail(L, MMRL_ERR_OUT_OF_MEMORY, "out of memory");
    }
    return 1;
}

bool opt_bool(lua_State *L, int index, bool fallback) {
    if (lua_isnoneornil(L, index)) return fallback;
    return lua_toboolean(L, index) != 0;
}

template <typename F>
int guarded(lua_State *L, F &&f) {
    try {
        return f();
    } catch (const std::bad_alloc &) {
        return adapter_fail(L, MMRL_ERR_OUT_OF_MEMORY, "out of memory");
    } catch (const regex::TooSlow &) {
        return adapter_fail(L, MMRL_ERR_LIMIT, "a date took too long to read");
    }
}

/* mmrl.unified_strdate(text [, day_first]) -> "YYYYMMDD" or nil. */
int l_unified_strdate(lua_State *L) {
    if (lua_type(L, 1) != LUA_TSTRING) {
        lua_pushnil(L);
        return 1;
    }
    return guarded(L, [&] {
        std::size_t len = 0;
        const char *s = lua_tolstring(L, 1, &len);
        std::optional<std::string> d = dates::unified_strdate(std::string(s, len), opt_bool(L, 2, true));
        if (d) lua_pushlstring(L, d->data(), d->size());
        else lua_pushnil(L);
        return 1;
    });
}

/* mmrl.unified_timestamp(text [, day_first [, tz_offset_hours]]) -> seconds or nil. */
int l_unified_timestamp(lua_State *L) {
    if (lua_type(L, 1) != LUA_TSTRING) {
        lua_pushnil(L);
        return 1;
    }
    double tz = lua_isnoneornil(L, 3) ? 0.0 : static_cast<double>(luaL_checknumber(L, 3));
    return guarded(L, [&] {
        std::size_t len = 0;
        const char *s = lua_tolstring(L, 1, &len);
        std::optional<long long> t = dates::unified_timestamp(std::string(s, len), opt_bool(L, 2, true), tz);
        if (t) lua_pushinteger(L, static_cast<lua_Integer>(*t));
        else lua_pushnil(L);
        return 1;
    });
}

/* mmrl.parse_iso8601(text [, delimiter [, timezone_seconds]]) -> seconds or nil. */
int l_parse_iso8601(lua_State *L) {
    if (lua_type(L, 1) != LUA_TSTRING) {
        lua_pushnil(L);
        return 1;
    }
    std::string delimiter = "T";
    if (!lua_isnoneornil(L, 2)) {
        std::size_t dl = 0;
        const char *d = luaL_checklstring(L, 2, &dl);
        delimiter.assign(d, dl);
    }
    std::optional<double> tz;
    if (!lua_isnoneornil(L, 3)) tz = static_cast<double>(luaL_checknumber(L, 3));
    return guarded(L, [&] {
        std::size_t len = 0;
        const char *s = lua_tolstring(L, 1, &len);
        std::optional<long long> t = dates::parse_iso8601(std::string(s, len), delimiter, tz);
        if (t) lua_pushinteger(L, static_cast<lua_Integer>(*t));
        else lua_pushnil(L);
        return 1;
    });
}

/* ---- What Python's html.parser does to names and attribute values. ---- */

struct Lowered {
    char32_t cp;
    const char *text;
};

const Lowered kLower[] = {
#include "py_lower.inc"
};

#include "html_attr_refs.inc"

/* The next code point of valid UTF-8 at s[i], moving i past it; a stray byte is taken as itself. */
char32_t next_code_point(std::string_view s, std::size_t &i) {
    unsigned char c = static_cast<unsigned char>(s[i]);
    int extra = c < 0x80 ? 0 : (c >> 5) == 6 ? 1 : (c >> 4) == 14 ? 2 : (c >> 3) == 30 ? 3 : -1;
    bool whole = extra > 0 && i + static_cast<std::size_t>(extra) < s.size();
    for (int k = 1; whole && k <= extra; ++k) whole = (static_cast<unsigned char>(s[i + k]) & 0xC0) == 0x80;
    if (!whole) {
        ++i;
        return c;
    }
    char32_t cp = c & (0x3F >> extra);
    for (int k = 1; k <= extra; ++k) cp = (cp << 6) | (static_cast<unsigned char>(s[i + k]) & 0x3F);
    i += static_cast<std::size_t>(extra) + 1;
    return cp;
}

/* str.lower(). */
std::string py_lower(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    const Lowered *end = kLower + sizeof kLower / sizeof kLower[0];
    for (std::size_t i = 0; i < s.size();) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        if (c < 0x80) {
            out += static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c);
            ++i;
            continue;
        }
        std::size_t start = i;
        char32_t cp = next_code_point(s, i);
        const Lowered *it = std::lower_bound(kLower, end, cp, [](const Lowered &l, char32_t v) { return l.cp < v; });
        if (it != end && it->cp == cp) out += it->text;
        else out.append(s.data() + start, i - start);
    }
    return out;
}

bool is_ascii_alpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
bool is_ascii_digit(char c) { return c >= '0' && c <= '9'; }
bool is_hex_digit(char c) { return is_ascii_digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }

/* html.unescape of "&#" digits: what the number stands for. */
void append_numeric_ref(std::string &out, std::string_view digits, bool hex) {
    char32_t num = 0;
    bool big = false;
    for (char c : digits) {
        unsigned d = is_ascii_digit(c) ? static_cast<unsigned>(c - '0') : static_cast<unsigned>((c | 0x20) - 'a' + 10);
        num = num * (hex ? 16 : 10) + d;
        if (num > 0x10FFFF) {
            big = true;
            break;
        }
    }
    if (big) {
        regex::append_utf8(out, 0xFFFD);
        return;
    }
    const auto *ic = std::find_if(std::begin(kInvalidCharrefs), std::end(kInvalidCharrefs),
                                  [&](const auto &p) { return p.first == num; });
    if (ic != std::end(kInvalidCharrefs)) {
        regex::append_utf8(out, ic->second);
        return;
    }
    if (num >= 0xD800 && num <= 0xDFFF) {
        regex::append_utf8(out, 0xFFFD);
        return;
    }
    if (std::binary_search(std::begin(kInvalidCodepoints), std::end(kInvalidCodepoints), static_cast<unsigned>(num))) return;
    regex::append_utf8(out, num);
}

/* The html5 text for a name written with ";", or null when html5 has no such name. */
const char *html5_text(std::string_view name) {
    for (const Entity &e : kHtml5Differs) {
        if (name == e.name) return e.text;
    }
    const Entity *end = kEntities + sizeof kEntities / sizeof kEntities[0];
    const Entity *it = std::lower_bound(kEntities, end, name,
                                        [](const Entity &e, std::string_view n) { return std::string_view(e.name) < n; });
    return it != end && std::string_view(it->name) == name ? it->text : nullptr;
}

bool known_without_semicolon(std::string_view name) {
    return std::binary_search(std::begin(kRefsWithoutSemicolon), std::end(kRefsWithoutSemicolon), name,
                              [](auto a, auto b) { return std::string_view(a) < std::string_view(b); });
}

/* html.parser's reading of an attribute value: numeric references always, a named one only when
 * html5 knows it exactly as written and no "=" follows it. */
std::string unescape_attr(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    std::size_t i = 0;
    while (i < s.size()) {
        if (s[i] != '&') {
            out += s[i++];
            continue;
        }
        std::size_t j = i + 1;
        if (j < s.size() && s[j] == '#') {
            bool hex = j + 1 < s.size() && (s[j + 1] == 'x' || s[j + 1] == 'X');
            std::size_t d = j + (hex ? 2 : 1), e = d;
            while (e < s.size() && (hex ? is_hex_digit(s[e]) : is_ascii_digit(s[e]))) ++e;
            if (e == d) {
                out += s[i++];
                continue;
            }
            append_numeric_ref(out, s.substr(d, e - d), hex);
            /* A ";" is part of the reference; an "=" stays as text. */
            i = e < s.size() && s[e] == ';' ? e + 1 : e;
            continue;
        }
        if (j < s.size() && is_ascii_alpha(s[j])) {
            std::size_t e = j + 1;
            while (e < s.size() && (is_ascii_alpha(s[e]) || is_ascii_digit(s[e]))) ++e;
            std::string_view name = s.substr(j, e - j);
            char next = e < s.size() ? s[e] : '\0';
            std::size_t ref_end = (next == ';' || next == '=') ? e + 1 : e;
            const char *text = nullptr;
            if (next == ';') text = html5_text(name);
            else if (next != '=' && known_without_semicolon(name)) text = html5_text(name);
            if (text) out += text;
            else out.append(s.data() + i, ref_end - i);
            i = ref_end;
            continue;
        }
        out += s[i++];
    }
    return out;
}

/* mmrl._py_lower(text): str.lower(). */
int l_py_lower(lua_State *L) {
    std::size_t len = 0;
    const char *s = luaL_checklstring(L, 1, &len);
    return guarded(L, [&] {
        std::string out = py_lower(std::string_view(s, len));
        lua_pushlstring(L, out.data(), out.size());
        return 1;
    });
}

/* mmrl._unescape_attr(text): html.parser's reading of references in an attribute value. */
int l_unescape_attr(lua_State *L) {
    std::size_t len = 0;
    const char *s = luaL_checklstring(L, 1, &len);
    return guarded(L, [&] {
        std::string out = unescape_attr(std::string_view(s, len));
        lua_pushlstring(L, out.data(), out.size());
        return 1;
    });
}


/* Python's str() of a Lua value: numbers as Python writes them, booleans, None. */
std::string py_str(lua_State *L, int i) {
    switch (lua_type(L, i)) {
        case LUA_TNUMBER:
            if (lua_isinteger(L, i)) return std::to_string(static_cast<long long>(lua_tointeger(L, i)));
            return python_float(lua_tonumber(L, i));
        case LUA_TBOOLEAN: return lua_toboolean(L, i) ? "True" : "False";
        case LUA_TSTRING: {
            std::size_t len = 0;
            const char *s = lua_tolstring(L, i, &len);
            return std::string(s, len);
        }
        case LUA_TNIL: return "None";
        default: break;
    }
    if (lua_type(L, i) == LUA_TLIGHTUSERDATA) {
        push_lua_null(L);
        bool null = lua_rawequal(L, i, -1);
        lua_pop(L, 1);
        if (null) return "None";
    }
    luaL_error(L, "mmrl: %s has no string form", luaL_typename(L, i));
    return {};
}

/* mmrl._py_str(v): str(v). */
int l_py_str(lua_State *L) {
    luaL_checkany(L, 1);
    std::string out = py_str(L, 1);
    lua_pushlstring(L, out.data(), out.size());
    return 1;
}

/* mmrl._py_repr(text): repr() of a str. */
int l_py_repr(lua_State *L) {
    std::size_t len = 0;
    const char *s = luaL_checklstring(L, 1, &len);
    std::string out = python_str_repr(std::string_view(s, len));
    lua_pushlstring(L, out.data(), out.size());
    return 1;
}

/* The length of the well-formed UTF-8 sequence at s[i], or the length of its longest
 * valid start (0 for a byte that can't start one) with ok false. */
std::size_t utf8_sequence(std::string_view s, std::size_t i, bool &ok) {
    unsigned char c = static_cast<unsigned char>(s[i]);
    ok = true;
    if (c < 0x80) return 1;
    std::size_t need;
    unsigned char lo = 0x80, hi = 0xBF;
    if (c >= 0xC2 && c <= 0xDF) need = 1;
    else if (c >= 0xE0 && c <= 0xEF) {
        need = 2;
        if (c == 0xE0) lo = 0xA0;
        if (c == 0xED) hi = 0x9F;
    } else if (c >= 0xF0 && c <= 0xF4) {
        need = 3;
        if (c == 0xF0) lo = 0x90;
        if (c == 0xF4) hi = 0x8F;
    } else {
        ok = false;
        return 0;
    }
    std::size_t k = 1;
    for (; k <= need; ++k) {
        if (i + k >= s.size()) break;
        unsigned char d = static_cast<unsigned char>(s[i + k]);
        if (k == 1 ? (d < lo || d > hi) : (d < 0x80 || d > 0xBF)) break;
    }
    if (k > need) return need + 1;
    ok = false;
    return k;
}

/* mmrl._utf8_replace(bytes): bytes.decode('utf-8', 'replace'). */
int l_utf8_replace(lua_State *L) {
    std::size_t len = 0;
    const char *p = luaL_checklstring(L, 1, &len);
    std::string_view s(p, len);
    return guarded(L, [&] {
        std::string out;
        out.reserve(len);
        std::size_t i = 0;
        while (i < s.size()) {
            bool ok = false;
            std::size_t n = utf8_sequence(s, i, ok);
            if (ok) {
                out.append(s.data() + i, n);
                i += n;
            } else {
                out += "\xEF\xBF\xBD";
                i += n ? n : 1;
            }
        }
        lua_pushlstring(L, out.data(), out.size());
        return 1;
    });
}

/* mmrl.strftime_or_none(timestamp, format [, default]). */
int l_strftime_or_none(lua_State *L) {
    const char *format = luaL_optstring(L, 2, "%Y%m%d");
    Value v;
    switch (lua_type(L, 1)) {
        case LUA_TNUMBER:
            v = lua_isinteger(L, 1) ? Value::integer(lua_tointeger(L, 1)) : Value::number(lua_tonumber(L, 1));
            break;
        case LUA_TSTRING: v = Value::string(lua_tostring(L, 1)); break;
        case LUA_TBOOLEAN: v = Value::boolean(lua_toboolean(L, 1)); break;
        default: break;
    }
    std::optional<std::string> out;
    if (v.type() != Value::Type::Null) out = strftime_or_none(v, format);
    if (!out) {
        lua_settop(L, 3);
        return 1;
    }
    lua_pushlstring(L, out->data(), out->size());
    return 1;
}

/* mmrl.local_strftime(timestamp, format): the time in the local zone, as Python's
   datetime.fromtimestamp(timestamp, UTC).astimezone().strftime(format). Only the directives below are taken, as
   some C libraries stop the program on one they do not know. */
int l_local_strftime(lua_State *L) {
    const lua_Number ts = luaL_checknumber(L, 1);
    const char *format = luaL_checkstring(L, 2);
    for (const char *p = format; *p; ++p) {
        if (*p != '%') continue;
        ++p;
        if (!*p || !std::strchr("YmdHMSZzaAbBpjy%", *p)) return luaL_error(L, "local_strftime: unsupported directive in format");
    }
    if (!(ts >= -62135596800.0 && ts < 253402300800.0)) {
        lua_pushnil(L);
        return 1;
    }
    std::time_t t = static_cast<std::time_t>(std::floor(ts));
    std::tm tm{};
#ifdef _WIN32
    if (localtime_s(&tm, &t) != 0) {
#else
    if (!localtime_r(&t, &tm)) {
#endif
        lua_pushnil(L);
        return 1;
    }
    char buf[512];
    std::size_t n = std::strftime(buf, sizeof buf, format, &tm);
    if (n == 0 && *format) {
        lua_pushnil(L);
        return 1;
    }
    lua_pushlstring(L, buf, n);
    return 1;
}

/* mimetype2ext(mt [, default]): the extension for a MIME type, as yt-dlp's mimetype2ext. A value that
   is not a string gives the default (nil when none is given); a type its table does not know gives the
   default when one is given, and its subtype otherwise. */
int l_mimetype2ext(lua_State *L) {
    bool has_default = lua_gettop(L) >= 2 && !lua_isnil(L, 2);
    if (lua_type(L, 1) != LUA_TSTRING) {
        if (has_default) lua_pushvalue(L, 2);
        else lua_pushnil(L);
        return 1;
    }
    std::size_t n = 0;
    const char *s = lua_tolstring(L, 1, &n);
    std::string subtype;
    if (auto ext = mimetype2ext_known(std::string_view(s, n), &subtype)) {
        lua_pushlstring(L, ext->data(), ext->size());
        return 1;
    }
    if (has_default) {
        lua_pushvalue(L, 2);
        return 1;
    }
    std::replace(subtype.begin(), subtype.end(), '+', '.');
    lua_pushlstring(L, subtype.data(), subtype.size());
    return 1;
}

}  // namespace

void register_page_helpers(lua_State *L) {
    static const luaL_Reg fns[] = {
        {"_py_int", l_py_int},
        {"_py_float", l_py_float},
        {"_py_strip", l_py_strip},
        {"_py_lower", l_py_lower},
        {"_unescape_attr", l_unescape_attr},
        {"_py_str", l_py_str},
        {"_py_repr", l_py_repr},
        {"_utf8_replace", l_utf8_replace},
        {"strftime_or_none", l_strftime_or_none},
        {"local_strftime", l_local_strftime},
        {"unified_strdate", l_unified_strdate},
        {"unified_timestamp", l_unified_timestamp},
        {"parse_iso8601", l_parse_iso8601},
        {"mimetype2ext", l_mimetype2ext},
        {nullptr, nullptr},
    };
    luaL_setfuncs(L, fns, 0);
}

namespace {

int append_chunk(lua_State *, const void *p, std::size_t size, void *ud) {
    static_cast<std::string *>(ud)->append(static_cast<const char *>(p), size);
    return 0;
}

/* src/helpers.lua compiled once for the process: every adapter's Lua state runs it, and compiling 75 KB of
   Lua for each state was most of the time it took to create an instance. Its debug information is kept, so
   errors still name the helper's lines. Empty if it couldn't be compiled; the text is loaded then, which
   reports the error. */
const std::string &helpers_bytecode() {
    static const std::string code = [] {
        std::string out;
        lua_State *S = luaL_newstate();
        if (!S) return out;
        if (luaL_loadbufferx(S, reinterpret_cast<const char *>(kHelpersLua), kHelpersLuaSize, "=mmrl helpers", "t") == LUA_OK &&
            lua_dump(S, append_chunk, &out, 0) != 0)
            out.clear();
        lua_close(S);
        return out;
    }();
    return code;
}

}  // namespace

void run_helpers_prelude(lua_State *L) {
    const std::string &code = helpers_bytecode();
    const int status = code.empty() ? luaL_loadbufferx(L, reinterpret_cast<const char *>(kHelpersLua), kHelpersLuaSize, "=mmrl helpers", "t")
                                    : luaL_loadbufferx(L, code.data(), code.size(), "=mmrl helpers", "b");
    if (status != LUA_OK) lua_error(L);
    lua_call(L, 0, 0);
}

std::string python_lower(std::string_view s) { return py_lower(s); }

}  // namespace mmrl
