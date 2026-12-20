/*
 * mmrl.re_search and the other regular expression functions adapters get:
 * Python's re, as yt-dlp's site code uses it, on top of src/regex.cpp.
 *
 * Positions an adapter sees are Lua's: 1-based byte offsets, the end
 * inclusive, as string.find gives them. Group text is cut from the bytes the
 * adapter passed, so it comes back exactly as it went in.
 */
#include "internal.hpp"
#include "regex.hpp"

#include "lauxlib.h"
#include "lua.h"

#include <cstring>
#include <list>
#include <string>
#include <utility>

namespace mmrl {
namespace {

namespace rx = regex;

constexpr std::size_t kPatternCache = 64;
constexpr std::size_t kMaxResults = 1000000;

/* Recently compiled patterns, newest first. Each thread runs one adapter call at a time. */
struct CachedPattern {
    std::string source;
    unsigned flags;
    rx::Pattern pattern;
};
thread_local std::list<CachedPattern> pattern_cache;

/* The last text read, so many searches over one page convert it once. */
struct CachedText {
    std::string bytes;
    rx::Text text;
};
thread_local CachedText text_cache;

unsigned flags_arg(lua_State *L, int index, const char *fn) {
    if (lua_isnoneornil(L, index)) return 0;
    std::size_t len = 0;
    const char *s = luaL_checklstring(L, index, &len);
    unsigned f = 0;
    for (std::size_t i = 0; i < len; ++i) {
        switch (s[i]) {
            case 'a': f |= rx::kAscii; break;
            case 'i': f |= rx::kIgnoreCase; break;
            case 'm': f |= rx::kMultiline; break;
            case 's': f |= rx::kDotAll; break;
            case 'x': f |= rx::kVerbose; break;
            case 'u': f |= rx::kUnicode; break;
            default:
                return adapter_fail(L, MMRL_ERR_ADAPTER,
                                    (std::string(fn) + ": unknown flag '" + std::string(1, s[i]) + "' (use a, i, m, s, u or x)").c_str());
        }
    }
    if ((f & rx::kAscii) && (f & rx::kUnicode)) {
        return adapter_fail(L, MMRL_ERR_ADAPTER, (std::string(fn) + ": ASCII and UNICODE flags are incompatible").c_str());
    }
    return f;
}

/* The compiled pattern at index; refuses one Python would refuse, with Python's reason. */
const rx::Pattern &pattern_arg(lua_State *L, int index, unsigned flags, const char *fn) {
    std::size_t len = 0;
    const char *s = luaL_checklstring(L, index, &len);
    for (auto it = pattern_cache.begin(); it != pattern_cache.end(); ++it) {
        if (it->flags == flags && it->source.size() == len && std::memcmp(it->source.data(), s, len) == 0) {
            pattern_cache.splice(pattern_cache.begin(), pattern_cache, it);
            return pattern_cache.front().pattern;
        }
    }
    std::string error;
    try {
        rx::Pattern compiled = rx::Pattern::compile(std::string_view(s, len), flags);
        pattern_cache.push_front({std::string(s, len), flags, std::move(compiled)});
        if (pattern_cache.size() > kPatternCache) pattern_cache.pop_back();
        return pattern_cache.front().pattern;
    } catch (const rx::PatternError &e) {
        error = std::string(fn) + ": " + e.what();
    } catch (const std::bad_alloc &) {
        error = "out of memory";
    }
    adapter_fail(L, error == "out of memory" ? MMRL_ERR_OUT_OF_MEMORY : MMRL_ERR_ADAPTER, error.c_str());
    return pattern_cache.front().pattern; /* not reached: adapter_fail raises */
}

const rx::Text &text_arg(lua_State *L, int index) {
    std::size_t len = 0;
    const char *s = luaL_checklstring(L, index, &len);
    if (text_cache.bytes.size() != len || std::memcmp(text_cache.bytes.data(), s, len) != 0) {
        text_cache.text = rx::Text::from_utf8(std::string_view(s, len));
        text_cache.bytes.assign(s, len);
    }
    return text_cache.text;
}

/* A 1-based byte position (negative counts from the end, as in Lua) as a code point index. */
std::size_t init_arg(lua_State *L, int index, const rx::Text &text, std::size_t bytes) {
    lua_Integer init = luaL_optinteger(L, index, 1);
    if (init < 0) init = static_cast<lua_Integer>(bytes) + init + 1;
    if (init < 1) init = 1;
    std::size_t byte = static_cast<std::size_t>(init - 1);
    if (byte > bytes) return text.size() + 1; /* past the end: nothing matches */
    std::size_t lo = 0, hi = text.size();
    while (lo < hi) {
        std::size_t mid = (lo + hi) / 2;
        if (text.offsets[mid] < byte) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

void push_group(lua_State *L, const char *bytes, const rx::Text &text, const rx::Pattern::Match &m, std::size_t g) {
    std::size_t b = text.offsets[static_cast<std::size_t>(m.start(g))];
    std::size_t e = text.offsets[static_cast<std::size_t>(m.end(g))];
    lua_pushlstring(L, bytes + b, e - b);
}

/* { [0] = whole match, [1] = group 1, ..., name = named group }; groups that took no part are left out. */
void push_match(lua_State *L, const char *bytes, const rx::Text &text, const rx::Pattern &p, const rx::Pattern::Match &m) {
    lua_createtable(L, static_cast<int>(p.groups()), static_cast<int>(p.names().size()) + 1);
    for (std::size_t g = 0; g <= p.groups(); ++g) {
        if (!m.matched(g)) continue;
        push_group(L, bytes, text, m, g);
        lua_rawseti(L, -2, static_cast<lua_Integer>(g));
    }
    for (const auto &name : p.names()) {
        if (!m.matched(name.second)) continue;
        push_group(L, bytes, text, m, name.second);
        lua_setfield(L, -2, name.first.c_str());
    }
}

int too_slow(lua_State *L, const char *fn) {
    return adapter_fail(L, MMRL_ERR_LIMIT, (std::string(fn) + ": the regular expression took too long on this text").c_str());
}

/* Runs fn, turning the engine's exceptions into adapter errors. */
template <typename F>
std::optional<rx::Pattern::Match> run(lua_State *L, const char *fn, F &&f) {
    bool slow = false, memory = false;
    try {
        return f();
    } catch (const rx::TooSlow &) {
        slow = true;
    } catch (const std::bad_alloc &) {
        memory = true;
    }
    if (memory) adapter_fail(L, MMRL_ERR_OUT_OF_MEMORY, "out of memory");
    if (slow) too_slow(L, fn);
    return std::nullopt;
}

int exec_common(lua_State *L, rx::Pattern::Mode mode, const char *fn) {
    unsigned flags = flags_arg(L, 3, fn);
    const rx::Pattern &p = pattern_arg(L, 1, flags, fn);
    std::size_t len = 0;
    const char *bytes = luaL_checklstring(L, 2, &len);
    const rx::Text &text = text_arg(L, 2);
    std::size_t pos = init_arg(L, 4, text, len);
    if (pos > text.size()) {
        lua_pushnil(L);
        return 1;
    }
    auto m = run(L, fn, [&] { return p.exec(text, pos, mode); });
    if (!m) {
        lua_pushnil(L);
        return 1;
    }
    push_match(L, bytes, text, p, *m);
    lua_pushinteger(L, static_cast<lua_Integer>(text.offsets[static_cast<std::size_t>(m->start())]) + 1);
    lua_pushinteger(L, static_cast<lua_Integer>(text.offsets[static_cast<std::size_t>(m->end())]));
    return 3;
}

/* mmrl.re_search(pattern, text [, flags [, init]]): match table, start, end; or nil. */
int l_search(lua_State *L) { return exec_common(L, rx::Pattern::Mode::kSearch, "mmrl.re_search"); }
int l_match(lua_State *L) { return exec_common(L, rx::Pattern::Mode::kMatch, "mmrl.re_match"); }
int l_fullmatch(lua_State *L) { return exec_common(L, rx::Pattern::Mode::kFullMatch, "mmrl.re_fullmatch"); }

/* mmrl.re_findall(pattern, text [, flags]): as re.findall. */
int l_findall(lua_State *L) {
    const char *fn = "mmrl.re_findall";
    unsigned flags = flags_arg(L, 3, fn);
    const rx::Pattern &p = pattern_arg(L, 1, flags, fn);
    std::size_t len = 0;
    const char *bytes = luaL_checklstring(L, 2, &len);
    const rx::Text &text = text_arg(L, 2);
    std::vector<rx::Pattern::Match> found;
    run(L, fn, [&] {
        found = rx::find_all(p, text);
        return std::optional<rx::Pattern::Match>();
    });
    if (found.size() > kMaxResults) return adapter_fail(L, MMRL_ERR_LIMIT, "mmrl.re_findall: too many matches");
    lua_createtable(L, static_cast<int>(found.size()), 0);
    lua_Integer n = 0;
    for (const auto &m : found) {
        if (p.groups() == 0) {
            push_group(L, bytes, text, m, 0);
        } else if (p.groups() == 1) {
            if (m.matched(1)) push_group(L, bytes, text, m, 1);
            else lua_pushliteral(L, "");
        } else {
            lua_createtable(L, static_cast<int>(p.groups()), 0);
            for (std::size_t g = 1; g <= p.groups(); ++g) {
                if (m.matched(g)) push_group(L, bytes, text, m, g);
                else lua_pushliteral(L, "");
                lua_rawseti(L, -2, static_cast<lua_Integer>(g));
            }
        }
        lua_rawseti(L, -2, ++n);
    }
    return 1;
}

/* mmrl.re_gmatch(pattern, text [, flags]): an iterator over match tables, as re.finditer. */
int gmatch_next(lua_State *L) {
    const char *fn = "mmrl.re_gmatch";
    unsigned flags = static_cast<unsigned>(lua_tointeger(L, lua_upvalueindex(3)));
    lua_pushvalue(L, lua_upvalueindex(1));
    lua_pushvalue(L, lua_upvalueindex(2));
    lua_replace(L, 2);
    lua_replace(L, 1);
    const rx::Pattern &p = pattern_arg(L, 1, flags, fn);
    std::size_t len = 0;
    const char *bytes = lua_tolstring(L, 2, &len);
    const rx::Text &text = text_arg(L, 2);
    std::size_t pos = static_cast<std::size_t>(lua_tointeger(L, lua_upvalueindex(4)));
    bool must_advance = lua_toboolean(L, lua_upvalueindex(5));
    if (pos > text.size()) return 0;
    auto m = run(L, fn, [&] { return p.exec(text, pos, rx::Pattern::Mode::kSearch, must_advance); });
    if (!m) {
        lua_pushinteger(L, static_cast<lua_Integer>(text.size()) + 1);
        lua_replace(L, lua_upvalueindex(4));
        return 0;
    }
    lua_pushinteger(L, m->end());
    lua_replace(L, lua_upvalueindex(4));
    lua_pushboolean(L, m->end() == m->start());
    lua_replace(L, lua_upvalueindex(5));
    push_match(L, bytes, text, p, *m);
    lua_pushinteger(L, static_cast<lua_Integer>(text.offsets[static_cast<std::size_t>(m->start())]) + 1);
    lua_pushinteger(L, static_cast<lua_Integer>(text.offsets[static_cast<std::size_t>(m->end())]));
    return 3;
}

int l_gmatch(lua_State *L) {
    const char *fn = "mmrl.re_gmatch";
    unsigned flags = flags_arg(L, 3, fn);
    pattern_arg(L, 1, flags, fn); /* refuse a bad pattern now, not on the first step */
    luaL_checkstring(L, 2);
    lua_settop(L, 2);
    lua_pushinteger(L, static_cast<lua_Integer>(flags));
    lua_pushinteger(L, 0);
    lua_pushboolean(L, 0);
    lua_pushcclosure(L, gmatch_next, 5);
    return 1;
}

/* mmrl.re_sub(pattern, repl, text [, count [, flags]]): new text and the number of replacements. */
int l_sub(lua_State *L) {
    const char *fn = "mmrl.re_sub";
    unsigned flags = flags_arg(L, 5, fn);
    const rx::Pattern &p = pattern_arg(L, 1, flags, fn);
    rx::Pattern pattern = p; /* the cache may change while repl runs */
    const bool call = lua_isfunction(L, 2);
    if (!call) luaL_checkstring(L, 2);
    std::size_t len = 0;
    const char *bytes = luaL_checklstring(L, 3, &len);
    lua_Integer count = luaL_optinteger(L, 4, 0);
    if (count < 0) count = 0;
    rx::Text text = text_arg(L, 3); /* a copy: repl may search other text */
    std::optional<rx::Template> tpl;
    if (!call) {
        std::string error;
        try {
            tpl = rx::Template::parse(lua_tostring(L, 2), pattern);
        } catch (const rx::PatternError &e) {
            error = std::string(fn) + ": " + e.what();
        }
        if (!error.empty()) return adapter_fail(L, MMRL_ERR_ADAPTER, error.c_str());
    }
    std::size_t made = 0;
    std::string out;
    bool slow = false;
    try {
        out = rx::substitute(
            pattern, text,
            [&](const rx::Pattern::Match &m) -> std::string {
                if (tpl) return tpl->expand(text, m);
                lua_pushvalue(L, 2);
                push_match(L, bytes, text, pattern, m);
                lua_call(L, 1, 1);
                std::size_t n = 0;
                const char *s = lua_type(L, -1) == LUA_TSTRING ? lua_tolstring(L, -1, &n) : nullptr;
                if (!s) {
                    adapter_fail(L, MMRL_ERR_ADAPTER, "mmrl.re_sub: the replacement function must return a string");
                }
                std::string r(s, n);
                lua_pop(L, 1);
                return r;
            },
            static_cast<std::size_t>(count), &made);
    } catch (const rx::TooSlow &) {
        slow = true;
    }
    if (slow) return too_slow(L, fn);
    lua_pushlstring(L, out.data(), out.size());
    lua_pushinteger(L, static_cast<lua_Integer>(made));
    return 2;
}

/* mmrl.re_split(pattern, text [, maxsplit [, flags]]): as re.split; groups that took no part are mmrl.null. */
int l_split(lua_State *L) {
    const char *fn = "mmrl.re_split";
    unsigned flags = flags_arg(L, 4, fn);
    const rx::Pattern &p = pattern_arg(L, 1, flags, fn);
    std::size_t len = 0;
    const char *bytes = luaL_checklstring(L, 2, &len);
    const rx::Text &text = text_arg(L, 2);
    lua_Integer maxsplit = luaL_optinteger(L, 3, 0);
    std::vector<rx::Pattern::Match> found;
    run(L, fn, [&] {
        found = rx::find_all(p, text);
        return std::optional<rx::Pattern::Match>();
    });
    if (maxsplit > 0 && found.size() > static_cast<std::size_t>(maxsplit)) found.resize(static_cast<std::size_t>(maxsplit));
    if (maxsplit < 0) found.clear();
    if (found.size() > kMaxResults) return adapter_fail(L, MMRL_ERR_LIMIT, "mmrl.re_split: too many pieces");
    lua_createtable(L, static_cast<int>(found.size() * (p.groups() + 1) + 1), 0);
    lua_Integer n = 0;
    std::size_t last = 0;
    for (const auto &m : found) {
        std::size_t b = text.offsets[static_cast<std::size_t>(m.start())];
        lua_pushlstring(L, bytes + last, b - last);
        lua_rawseti(L, -2, ++n);
        for (std::size_t g = 1; g <= p.groups(); ++g) {
            if (m.matched(g)) push_group(L, bytes, text, m, g);
            else push_lua_null(L);
            lua_rawseti(L, -2, ++n);
        }
        last = text.offsets[static_cast<std::size_t>(m.end())];
    }
    lua_pushlstring(L, bytes + last, len - last);
    lua_rawseti(L, -2, ++n);
    return 1;
}

/* mmrl.re_escape(text): as re.escape. */
int l_escape(lua_State *L) {
    std::size_t len = 0;
    const char *s = luaL_checklstring(L, 1, &len);
    std::string out = rx::escape(std::string_view(s, len));
    lua_pushlstring(L, out.data(), out.size());
    return 1;
}

}  // namespace

void register_regex(lua_State *L) {
    static const luaL_Reg fns[] = {
        {"re_search", l_search}, {"re_match", l_match}, {"re_fullmatch", l_fullmatch}, {"re_findall", l_findall},
        {"re_gmatch", l_gmatch}, {"re_sub", l_sub},     {"re_split", l_split},         {"re_escape", l_escape},
        {nullptr, nullptr},
    };
    luaL_setfuncs(L, fns, 0);
}

}  // namespace mmrl
