/*
 * Lua site adapters.
 *
 * Each adapter runs in its own Lua state with only the base, coroutine,
 * math, string, table and utf8 libraries, plus an "mmrl" table of host
 * functions. Memory and VM instructions are budgeted per call. Every Lua API
 * call that can fail runs inside lua_pcall, so a Lua error never reaches
 * Lua's panic handler.
 */
#include "internal.hpp"
#include "cookies.hpp"
#include "outtmpl.hpp"
#include "manifest.hpp"
#include "regex.hpp"
#include "login.hpp"
#include "cache.hpp"

#include "lauxlib.h"
#include "lua.h"
#include "lualib.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <new>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <chrono>

namespace mmrl {

namespace {

constexpr int kHookInterval = 1000;
constexpr std::size_t kMaxNameLength = 64;
/* PeerTube lists about 1,300 instances, as yt-dlp does. */
constexpr std::size_t kMaxHosts = 4096;
constexpr std::size_t kMaxUrls = 256;
constexpr std::size_t kMaxVariants = 32;
constexpr std::size_t kMaxUrlPattern = 4096;
/* yt-dlp's bug_reports_message(), pointing at mmrl's own tracker. */
constexpr const char *kReportNote =
    "; please report this issue on  https://github.com/Patrick-W-McMahon/mmrl/issues , filling out the appropriate "
    "issue template. Confirm you are on the latest version of mmrl";
constexpr std::uint64_t kUrlMatchSteps = 200'000; /* A URL is short; a pattern that needs more is broken. */
constexpr std::size_t kMaxSearchPrefix = 32;
constexpr int kMaxJsonDepth = 512;
char kNullSentinel = 0;

std::optional<std::string> opt_string_field(lua_State *L, int table, const char *field);

Adapter::Runtime *runtime_of(lua_State *L) {
    return *static_cast<Adapter::Runtime **>(lua_getextraspace(L));
}

void *limited_alloc(void *ud, void *ptr, std::size_t osize, std::size_t nsize) {
    auto *rt = static_cast<Adapter::Runtime *>(ud);
    std::size_t old_size = ptr ? osize : 0;
    if (nsize == 0) {
        std::free(ptr);
        rt->memory_used -= old_size;
        return nullptr;
    }
    if (nsize > old_size && nsize - old_size > rt->memory_limit - rt->memory_used) {
        rt->memory_exceeded = true;
        return nullptr;
    }
    void *block = std::realloc(ptr, nsize);
    if (!block) return nullptr;
    rt->memory_used = rt->memory_used - old_size + nsize;
    return block;
}

void count_hook(lua_State *L, lua_Debug *) {
    Adapter::Runtime *rt = runtime_of(L);
    rt->instructions_used += kHookInterval;
    if (rt->instructions_exceeded || rt->instructions_used > rt->instruction_budget) {
        rt->instructions_exceeded = true;
        /* Fire on every instruction from now on, so pcall cannot swallow the limit. */
        lua_sethook(L, count_hook, LUA_MASKCOUNT, 1);
        luaL_error(L, "instruction limit reached");
    }
}

/* Raises a Lua error after recording the MMRL status it should map to. */
int fail(lua_State *L, mmrl_status status, const char *message) {
    runtime_of(L)->failure = status;
    return luaL_error(L, "%s", message);
}

}  // namespace

const char *report_note() noexcept { return kReportNote; }

DiscoverContext *discover_context_of(lua_State *L) { return runtime_of(L)->context; }
int adapter_fail(lua_State *L, mmrl_status status, const char *message) { return fail(L, status, message); }
void push_lua_null(lua_State *L) { lua_pushlightuserdata(L, &kNullSentinel); }
bool is_lua_null(lua_State *L, int index) { return lua_touserdata(L, index) == &kNullSentinel; }

bool is_valid_utf8(std::string_view s) {
    std::size_t i = 0;
    while (i < s.size()) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        std::size_t len;
        char32_t cp;
        if (c < 0x80) {
            ++i;
            continue;
        } else if ((c & 0xE0) == 0xC0) {
            len = 2;
            cp = c & 0x1F;
        } else if ((c & 0xF0) == 0xE0) {
            len = 3;
            cp = c & 0x0F;
        } else if ((c & 0xF8) == 0xF0) {
            len = 4;
            cp = c & 0x07;
        } else {
            return false;
        }
        if (i + len > s.size()) return false;
        for (std::size_t k = 1; k < len; ++k) {
            unsigned char cc = static_cast<unsigned char>(s[i + k]);
            if ((cc & 0xC0) != 0x80) return false;
            cp = (cp << 6) | (cc & 0x3F);
        }
        if ((len == 2 && cp < 0x80) || (len == 3 && cp < 0x800) || (len == 4 && cp < 0x10000) ||
            cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
            return false;
        }
        i += len;
    }
    return true;
}

namespace {

void append_utf8(std::string &out, char32_t cp) {
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

std::string_view check_sv(lua_State *L, int index) {
    std::size_t len = 0;
    const char *s = luaL_checklstring(L, index, &len);
    return std::string_view(s, len);
}

/* ---- mmrl.json_decode ---- */

const char kKeyOrders[] = "mmrl.key_orders";

/* The registry table that maps a decoded JSON object to the list of its keys in order. Its keys are weak. */
void push_key_orders(lua_State *L) {
    if (lua_getfield(L, LUA_REGISTRYINDEX, kKeyOrders) == LUA_TTABLE) return;
    lua_pop(L, 1);
    lua_newtable(L);
    lua_createtable(L, 0, 1);
    lua_pushliteral(L, "k");
    lua_setfield(L, -2, "__mode");
    lua_setmetatable(L, -2);
    lua_pushvalue(L, -1);
    lua_setfield(L, LUA_REGISTRYINDEX, kKeyOrders);
}


class JsonDecoder {
public:
    JsonDecoder(lua_State *L, std::string_view text) : L_(L), begin_(text.data()), p_(text.data()), end_(text.data() + text.size()) {}

    /* ignore_extra: json.JSONDecoder.raw_decode, the first value only. strict = false: control characters in strings. */
    void decode(bool ignore_extra = false, bool strict = true) {
        strict_ = strict;
        skip_ws();
        value(0);
        if (ignore_extra) return;
        skip_ws();
        if (p_ != end_) error("unexpected trailing data");
    }

private:
    void error(const char *what) {
        luaL_error(L_, "invalid JSON at byte %d: %s", static_cast<int>(p_ - begin_) + 1, what);
    }

    void skip_ws() {
        while (p_ != end_ && (*p_ == ' ' || *p_ == '\t' || *p_ == '\n' || *p_ == '\r')) ++p_;
    }

    bool consume(const char *word) {
        std::size_t n = std::strlen(word);
        if (static_cast<std::size_t>(end_ - p_) >= n && std::memcmp(p_, word, n) == 0) {
            p_ += n;
            return true;
        }
        return false;
    }

    void value(int depth) {
        if (depth > kMaxJsonDepth) error("nesting is too deep");
        luaL_checkstack(L_, 3, "JSON nesting is too deep");
        if (p_ == end_) error("unexpected end of input");
        switch (*p_) {
            case '{': object(depth); return;
            case '[': array(depth); return;
            case '"': {
                std::string s = string();
                lua_pushlstring(L_, s.data(), s.size());
                return;
            }
            case 't': if (consume("true")) { lua_pushboolean(L_, 1); return; } break;
            case 'f': if (consume("false")) { lua_pushboolean(L_, 0); return; } break;
            case 'n': if (consume("null")) { lua_pushlightuserdata(L_, &kNullSentinel); return; } break;
            /* Python's json reads these too. */
            case 'N': if (consume("NaN")) { lua_pushnumber(L_, std::numeric_limits<lua_Number>::quiet_NaN()); return; } break;
            case 'I': if (consume("Infinity")) { lua_pushnumber(L_, HUGE_VAL); return; } break;
            case '-':
                if (end_ - p_ >= 9 && std::memcmp(p_, "-Infinity", 9) == 0) {
                    p_ += 9;
                    lua_pushnumber(L_, -HUGE_VAL);
                    return;
                }
                number();
                return;
            default:
                if (*p_ == '-' || (*p_ >= '0' && *p_ <= '9')) { number(); return; }
        }
        error("unexpected character");
    }

    /* An object's keys go in the table too, in the order of the text, for mmrl.keys: Python's dict keeps
       a key where it first came. The list sits in a registry table with weak keys, beside the object. */
    void object(int depth) {
        ++p_;
        lua_newtable(L_);
        const int obj = lua_gettop(L_);
        skip_ws();
        if (p_ != end_ && *p_ == '}') {
            ++p_;
            mark(obj, true); /* So mmrl.json_encode writes it back as {}. */
            return;
        }
        luaL_checkstack(L_, 4, "JSON nesting is too deep");
        lua_newtable(L_);
        const int keys = obj + 1;
        lua_Integer count = 0;
        for (;;) {
            skip_ws();
            if (p_ == end_ || *p_ != '"') error("expected a string key");
            std::string key = string();
            lua_pushlstring(L_, key.data(), key.size());
            lua_pushvalue(L_, -1);
            if (lua_rawget(L_, obj) == LUA_TNIL) {
                lua_pushvalue(L_, -2);
                lua_rawseti(L_, keys, ++count);
            }
            lua_pop(L_, 1);
            skip_ws();
            if (p_ == end_ || *p_ != ':') error("expected ':'");
            ++p_;
            skip_ws();
            value(depth + 1);
            lua_rawset(L_, obj);
            skip_ws();
            if (p_ != end_ && *p_ == ',') { ++p_; continue; }
            if (p_ != end_ && *p_ == '}') { ++p_; break; }
            error("expected ',' or '}'");
        }
        push_key_orders(L_);
        lua_pushvalue(L_, obj);
        lua_pushvalue(L_, keys);
        lua_rawset(L_, -3);
        lua_settop(L_, obj);
    }

    /* An empty object's entry is an empty list, an empty array's is false. */
    void mark(int table, bool object) {
        push_key_orders(L_);
        lua_pushvalue(L_, table);
        if (object) lua_newtable(L_);
        else lua_pushboolean(L_, 0);
        lua_rawset(L_, -3);
        lua_pop(L_, 1);
    }

    void array(int depth) {
        ++p_;
        lua_newtable(L_);
        skip_ws();
        if (p_ != end_ && *p_ == ']') {
            ++p_;
            mark(lua_gettop(L_), false);
            return;
        }
        lua_Integer index = 1;
        for (;;) {
            skip_ws();
            value(depth + 1);
            lua_rawseti(L_, -2, index++);
            skip_ws();
            if (p_ != end_ && *p_ == ',') { ++p_; continue; }
            if (p_ != end_ && *p_ == ']') { ++p_; return; }
            error("expected ',' or ']'");
        }
    }

    int hex4() {
        if (end_ - p_ < 4) error("truncated \\u escape");
        int v = 0;
        for (int i = 0; i < 4; ++i) {
            char c = *p_++;
            v <<= 4;
            if (c >= '0' && c <= '9') v |= c - '0';
            else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10;
            else error("bad \\u escape");
        }
        return v;
    }

    std::string string() {
        ++p_;
        std::string out;
        while (p_ != end_ && *p_ != '"') {
            unsigned char c = static_cast<unsigned char>(*p_);
            if (c < 0x20 && strict_) error("control character in string");
            if (c != '\\') { out += static_cast<char>(c); ++p_; continue; }
            if (++p_ == end_) break;
            char e = *p_++;
            switch (e) {
                case '"': out += '"'; break;
                case '\\': out += '\\'; break;
                case '/': out += '/'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                case 'u': {
                    char32_t cp = static_cast<char32_t>(hex4());
                    if (cp >= 0xD800 && cp <= 0xDBFF) {
                        if (end_ - p_ >= 6 && p_[0] == '\\' && p_[1] == 'u') {
                            const char *save = p_;
                            p_ += 2;
                            char32_t lo = static_cast<char32_t>(hex4());
                            if (lo >= 0xDC00 && lo <= 0xDFFF) {
                                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                            } else {
                                p_ = save;
                                cp = 0xFFFD;
                            }
                        } else {
                            cp = 0xFFFD;
                        }
                    } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                        cp = 0xFFFD;
                    }
                    append_utf8(out, cp);
                    break;
                }
                default: error("bad escape");
            }
        }
        if (p_ == end_) error("unterminated string");
        ++p_;
        return out;
    }

    void number() {
        const char *start = p_;
        bool integral = true;
        if (*p_ == '-') ++p_;
        if (p_ == end_) error("bad number");
        if (*p_ == '0') {
            ++p_;
        } else if (*p_ >= '1' && *p_ <= '9') {
            while (p_ != end_ && *p_ >= '0' && *p_ <= '9') ++p_;
        } else {
            error("bad number");
        }
        if (p_ != end_ && *p_ == '.') {
            integral = false;
            ++p_;
            if (p_ == end_ || !(*p_ >= '0' && *p_ <= '9')) error("bad number");
            while (p_ != end_ && *p_ >= '0' && *p_ <= '9') ++p_;
        }
        if (p_ != end_ && (*p_ == 'e' || *p_ == 'E')) {
            integral = false;
            ++p_;
            if (p_ != end_ && (*p_ == '+' || *p_ == '-')) ++p_;
            if (p_ == end_ || !(*p_ >= '0' && *p_ <= '9')) error("bad number");
            while (p_ != end_ && *p_ >= '0' && *p_ <= '9') ++p_;
        }
        if (integral) {
            long long v = 0;
            auto r = std::from_chars(start, p_, v);
            if (r.ec == std::errc() && r.ptr == p_) {
                lua_pushinteger(L_, static_cast<lua_Integer>(v));
                return;
            }
        }
        double d = 0;
        auto r = std::from_chars(start, p_, d);
        if (r.ptr != p_ || (r.ec != std::errc() && r.ec != std::errc::result_out_of_range)) error("bad number");
        lua_pushnumber(L_, static_cast<lua_Number>(d));
    }

    lua_State *L_;
    const char *begin_;
    const char *p_;
    const char *end_;
    bool strict_ = true;
};

/* ---- Host functions ---- */

/* mmrl.json_decode(text [, {ignore_extra = true, strict = false}]). */
int host_json_decode(lua_State *L) {
    std::string_view text = check_sv(L, 1);
    bool ignore_extra = false, strict = true;
    if (lua_istable(L, 2)) {
        lua_getfield(L, 2, "ignore_extra");
        ignore_extra = lua_toboolean(L, -1) != 0;
        lua_getfield(L, 2, "strict");
        strict = lua_isnil(L, -1) || lua_toboolean(L, -1) != 0;
        lua_pop(L, 2);
    } else if (!lua_isnoneornil(L, 2)) {
        return luaL_argerror(L, 2, "a table of options");
    }
    if (ignore_extra) {
        /* raw_decode(s.lstrip()): whitespace of any script first. */
        regex::Text t = regex::Text::from_utf8(text);
        std::size_t i = 0;
        while (i < t.size() && regex::is_unicode_space(t.chars[i])) ++i;
        text.remove_prefix(t.offsets[i]);
    }
    try {
        JsonDecoder(L, text).decode(ignore_extra, strict);
    } catch (const std::bad_alloc &) {
        return luaL_error(L, "out of memory");
    }
    return 1;
}

/*
 * mmrl.keys(t): the keys of t as a list, in the order a Python dict would give them. For a JSON object from
 * mmrl.json_decode, that is the order of the text; keys added later, and every key of any other table,
 * follow: numbers from smallest, then strings in byte order, then the rest.
 */
int keys_of(lua_State *L) {
    luaL_checktype(L, 1, LUA_TTABLE);
    lua_settop(L, 1);
    lua_newtable(L); /* 2: the answer */
    lua_newtable(L); /* 3: keys already given */
    lua_Integer n = 0;
    push_key_orders(L); /* 4 */
    lua_pushvalue(L, 1);
    if (lua_rawget(L, 4) == LUA_TTABLE) { /* 5 */
        const lua_Integer len = static_cast<lua_Integer>(lua_rawlen(L, 5));
        for (lua_Integer i = 1; i <= len; ++i) {
            lua_rawgeti(L, 5, i);
            lua_pushvalue(L, -1);
            if (lua_rawget(L, 1) != LUA_TNIL) {
                lua_pop(L, 1);
                lua_pushvalue(L, -1);
                lua_rawseti(L, 2, ++n);
                lua_pushboolean(L, 1);
                lua_rawset(L, 3);
            } else {
                lua_pop(L, 2);
            }
        }
    }
    lua_settop(L, 3);
    /* The rest: numbers, then strings, then other keys as lua_next gives them. */
    std::vector<lua_Number> numbers;
    std::vector<std::string> strings;
    int others = 0;
    lua_newtable(L); /* 4: other keys */
    lua_pushnil(L);
    while (lua_next(L, 1) != 0) {
        lua_pop(L, 1);
        lua_pushvalue(L, -1);
        if (lua_rawget(L, 3) != LUA_TNIL) {
            lua_pop(L, 1);
            continue;
        }
        lua_pop(L, 1);
        if (lua_type(L, -1) == LUA_TNUMBER) {
            numbers.push_back(lua_tonumber(L, -1));
        } else if (lua_type(L, -1) == LUA_TSTRING) {
            std::size_t len = 0;
            const char *k = lua_tolstring(L, -1, &len);
            strings.emplace_back(k, len);
        } else {
            lua_pushvalue(L, -1);
            lua_rawseti(L, 4, ++others);
        }
    }
    std::sort(numbers.begin(), numbers.end());
    std::sort(strings.begin(), strings.end());
    for (lua_Number x : numbers) {
        lua_Integer i = 0;
        if (lua_numbertointeger(x, &i) && static_cast<lua_Number>(i) == x) lua_pushinteger(L, i);
        else lua_pushnumber(L, x);
        lua_rawseti(L, 2, ++n);
    }
    for (const std::string &k : strings) {
        lua_pushlstring(L, k.data(), k.size());
        lua_rawseti(L, 2, ++n);
    }
    for (int i = 1; i <= others; ++i) {
        lua_rawgeti(L, 4, i);
        lua_rawseti(L, 2, ++n);
    }
    lua_settop(L, 2);
    return 1;
}

DiscoverContext &running_context(lua_State *L, const char *what);
bool opt_bool_field(lua_State *L, int table, const char *field);
std::string lower_ascii(std::string_view s);

/* A Lua value as a Value, for mmrl.json_encode. Objects keep the order mmrl.keys gives. */
Value lua_to_json_value(lua_State *L, int index, int depth) {
    index = lua_absindex(L, index);
    if (depth > 100) luaL_error(L, "mmrl.json_encode: nested too deep");
    switch (lua_type(L, index)) {
        case LUA_TNIL: return Value();
        case LUA_TBOOLEAN: return Value::boolean(lua_toboolean(L, index) != 0);
        case LUA_TNUMBER:
            if (lua_isinteger(L, index)) return Value::integer(static_cast<std::int64_t>(lua_tointeger(L, index)));
            return Value::number(static_cast<double>(lua_tonumber(L, index)));
        case LUA_TSTRING: {
            std::size_t len = 0;
            const char *s = lua_tolstring(L, index, &len);
            if (!is_valid_utf8(std::string_view(s, len))) luaL_error(L, "mmrl.json_encode: text is not UTF-8");
            return Value::string(std::string(s, len));
        }
        case LUA_TLIGHTUSERDATA:
        case LUA_TUSERDATA:
            if (lua_touserdata(L, index) == &kNullSentinel) return Value();
            break;
        case LUA_TTABLE: {
            luaL_checkstack(L, 8, "mmrl.json_encode: nested too deep");
            push_key_orders(L);
            lua_pushvalue(L, index);
            const int entry = lua_rawget(L, -2);
            lua_pop(L, 2);
            const lua_Integer n = static_cast<lua_Integer>(lua_rawlen(L, index));
            bool array = entry == LUA_TBOOLEAN;
            if (entry == LUA_TNIL && n > 0) {
                lua_Integer count = 0;
                lua_pushnil(L);
                while (lua_next(L, index) != 0) {
                    lua_pop(L, 1);
                    ++count;
                }
                array = count == n;
            }
            if (array) {
                Value out = Value::array();
                for (lua_Integer i = 1; i <= n; ++i) {
                    lua_rawgeti(L, index, i);
                    out.push(lua_to_json_value(L, -1, depth + 1));
                    lua_pop(L, 1);
                }
                return out;
            }
            Value out = Value::object();
            lua_pushcfunction(L, keys_of);
            lua_pushvalue(L, index);
            lua_call(L, 1, 1);
            const int keys = lua_gettop(L);
            const lua_Integer count = static_cast<lua_Integer>(lua_rawlen(L, keys));
            for (lua_Integer i = 1; i <= count; ++i) {
                lua_rawgeti(L, keys, i);
                std::string key;
                if (lua_type(L, -1) == LUA_TSTRING) {
                    key = lua_tostring(L, -1);
                } else if (lua_isinteger(L, -1)) {
                    key = std::to_string(lua_tointeger(L, -1));
                } else {
                    luaL_error(L, "mmrl.json_encode: object keys must be text or whole numbers");
                }
                lua_rawget(L, index);
                out.set(key, lua_to_json_value(L, -1, depth + 1));
                lua_pop(L, 1);
            }
            lua_pop(L, 1);
            return out;
        }
        default: break;
    }
    luaL_error(L, "mmrl.json_encode: cannot write a %s", luaL_typename(L, index));
    return Value();
}

/* mmrl.json_encode(value): Python's json.dumps(value) with its defaults (", " and ": ", ASCII only). */
int host_json_encode(lua_State *L) {
    luaL_checkany(L, 1);
    try {
        std::string text = python_json(lua_to_json_value(L, 1, 0));
        lua_pushlstring(L, text.data(), text.size());
    } catch (const std::bad_alloc &) {
        return luaL_error(L, "out of memory");
    }
    return 1;
}

/* mmrl.get_cookies(url): name to value for the cookies a request to url would send, as yt-dlp's _get_cookies. */
int host_get_cookies(lua_State *L) {
    DiscoverContext &context = running_context(L, "get_cookies");
    std::string_view url = check_sv(L, 1);
    try {
        lua_newtable(L);
        if (!context.fetcher || !context.fetcher->cookies) return 1;
        load_pending_cookies(*context.fetcher);
        for (const Cookie &c : context.fetcher->cookies->cookies_for_url(std::string(url))) {
            lua_pushlstring(L, c.name.data(), c.name.size());
            if (c.value) lua_pushlstring(L, c.value->data(), c.value->size());
            else lua_pushliteral(L, "");
            lua_rawset(L, -3);
        }
    } catch (const Error &e) {
        return fail(L, e.status(), e.what());
    } catch (const std::bad_alloc &) {
        return fail(L, MMRL_ERR_OUT_OF_MEMORY, "out of memory");
    }
    return 1;
}

/* mmrl.set_cookie(domain, name, value [, {path, secure, expire_time}]): yt-dlp's _set_cookie. */
int host_set_cookie(lua_State *L) {
    DiscoverContext &context = running_context(L, "set_cookie");
    std::string_view domain = check_sv(L, 1), name = check_sv(L, 2), value = check_sv(L, 3);
    try {
        Cookie c;
        c.name = std::string(name);
        c.value = std::string(value);
        c.domain = lower_ascii(domain);
        c.domain_specified = true;
        c.domain_initial_dot = !domain.empty() && domain.front() == '.';
        c.path = "/";
        c.path_specified = true;
        if (!lua_isnoneornil(L, 4)) {
            luaL_checktype(L, 4, LUA_TTABLE);
            if (std::optional<std::string> path = opt_string_field(L, 4, "path")) c.path = *path;
            c.secure = opt_bool_field(L, 4, "secure");
            lua_getfield(L, 4, "expire_time");
            if (lua_isinteger(L, -1)) c.expires = static_cast<long long>(lua_tointeger(L, -1));
            else if (!lua_isnil(L, -1)) return luaL_error(L, "mmrl.set_cookie option 'expire_time' must be a whole number");
            lua_pop(L, 1);
        }
        if (context.fetcher && context.fetcher->cookies) {
            load_pending_cookies(*context.fetcher);
            context.fetcher->cookies->set_cookie(c);
        }
    } catch (const Error &e) {
        return fail(L, e.status(), e.what());
    } catch (const std::bad_alloc &) {
        return fail(L, MMRL_ERR_OUT_OF_MEMORY, "out of memory");
    }
    return 0;
}

/* mmrl.clear_cookie(domain, name [, path]): removes that cookie, as cookiejar.clear(domain=, path=, name=);
   path defaults to "/". Nothing happens when there is no such cookie. */
int host_clear_cookie(lua_State *L) {
    DiscoverContext &context = running_context(L, "clear_cookie");
    std::string_view domain = check_sv(L, 1), name = check_sv(L, 2);
    std::string path = lua_isnoneornil(L, 3) ? std::string("/") : std::string(check_sv(L, 3));
    try {
        if (context.fetcher && context.fetcher->cookies) {
            load_pending_cookies(*context.fetcher);
            context.fetcher->cookies->clear(std::string(domain), path, std::string(name));
        }
    } catch (const Error &e) {
        return fail(L, e.status(), e.what());
    } catch (const std::bad_alloc &) {
        return fail(L, MMRL_ERR_OUT_OF_MEMORY, "out of memory");
    }
    return 0;
}

/* mmrl.raise_no_formats(text [, video_id]): yt-dlp's raise_no_formats(expected=True). When the host ignores the
   error (--ignore-no-formats-error), it warns and returns, so the adapter can return the video; otherwise it fails
   as mmrl.fail. */
int host_raise_no_formats(lua_State *L) {
    DiscoverContext &context = running_context(L, "raise_no_formats");
    std::string_view text = check_sv(L, 1);
    std::optional<std::string> id;
    if (!lua_isnoneornil(L, 2)) id = std::string(check_sv(L, 2));
    /* { temp_id = ... }: the id the error names when no video id is given, as yt-dlp's extract()
       gives an error the id it reads from the URL; the warning names none. */
    std::optional<std::string> temp_id;
    if (!lua_isnoneornil(L, 3)) {
        luaL_checktype(L, 3, LUA_TTABLE);
        lua_getfield(L, 3, "temp_id");
        if (!lua_isnil(L, -1)) {
            if (lua_type(L, -1) != LUA_TSTRING) return luaL_argerror(L, 3, "'temp_id' must be a string");
            temp_id = std::string(lua_tostring(L, -1));
        }
        lua_pop(L, 1);
    }
    std::string prefix = "[" + runtime_of(L)->adapter->name() + "] ";
    if (context.ignore_no_formats_error) {
        context.log(MMRL_LOG_WARNING, prefix + (id ? *id + ": " : std::string()) + std::string(text));
        return 0;
    }
    if (!id) id = temp_id;
    std::string message = prefix + (id ? *id + ": " : std::string()) + std::string(text);
    lua_pushlstring(L, message.data(), message.size());
    Adapter::Runtime *runtime = runtime_of(L);
    runtime->expected_error = std::move(message);
    runtime->failure = MMRL_ERR_NO_MEDIA;
    return lua_error(L);
}

/*
 * mmrl.ordered(): an empty table that keeps its keys in the order they are
 * first set, as a Python dict does, for mmrl.keys, mmrl.json_encode and the
 * result fields that keep order, such as subtitle languages.
 */
int ordered_newindex(lua_State *L) {
    lua_settop(L, 3);
    if (!lua_isnil(L, 3)) {
        push_key_orders(L); /* 4 */
        lua_pushvalue(L, 1);
        if (lua_rawget(L, 4) == LUA_TTABLE) { /* 5 */
            lua_pushvalue(L, 2);
            lua_rawseti(L, 5, static_cast<lua_Integer>(lua_rawlen(L, 5)) + 1);
        }
        lua_settop(L, 3);
    }
    lua_rawset(L, 1);
    return 0;
}

int host_ordered(lua_State *L) {
    lua_newtable(L);
    push_key_orders(L);
    lua_pushvalue(L, -2);
    lua_newtable(L);
    lua_rawset(L, -3);
    lua_pop(L, 1);
    lua_createtable(L, 0, 1);
    lua_pushcfunction(L, ordered_newindex);
    lua_setfield(L, -2, "__newindex");
    lua_setmetatable(L, -2);
    return 1;
}

int host_keys(lua_State *L) {
    try {
        return keys_of(L);
    } catch (const std::bad_alloc &) {
        return luaL_error(L, "out of memory");
    }
}

/* mmrl.parse_codecs(text): yt-dlp's parse_codecs as a table (vcodec, acodec, dynamic_range, scodec), empty when unknown. */
int host_parse_codecs(lua_State *L) {
    std::string_view text = lua_isnoneornil(L, 1) ? std::string_view() : check_sv(L, 1);
    try {
        Value codecs = parse_codecs(text);
        lua_createtable(L, 0, 4);
        for (const auto &[key, value] : codecs.members()) {
            if (!value.is_string()) continue;
            lua_pushlstring(L, value.as_string().data(), value.as_string().size());
            lua_setfield(L, -2, key.c_str());
        }
    } catch (const std::bad_alloc &) {
        return luaL_error(L, "out of memory");
    }
    return 1;
}

int host_html_unescape(lua_State *L) {
    std::string_view s = check_sv(L, 1);
    try {
        std::string out = unescape_html(s);
        lua_pushlstring(L, out.data(), out.size());
    } catch (const std::bad_alloc &) {
        return luaL_error(L, "out of memory");
    }
    return 1;
}

int host_resolve_url(lua_State *L) {
    std::string_view base = check_sv(L, 1);
    std::string_view ref = check_sv(L, 2);
    try {
        std::optional<std::string> out = resolve_url(base, ref);
        if (out) {
            lua_pushlstring(L, out->data(), out->size());
        } else {
            lua_pushnil(L);
        }
    } catch (const std::bad_alloc &) {
        return luaL_error(L, "out of memory");
    }
    return 1;
}

/*
 * mmrl.m3u8_formats(text, url [, options]), mmrl.mpd_formats(...) and
 * mmrl.ism_formats(...) -> media, subtitles  (or nil, message)
 *
 * text is the manifest, url where it was fetched from (after redirects); for DASH, "" for a manifest the page
 * carried itself.
 * options: id (yt-dlp's m3u8_id, mpd_id or ism_id), ext (HLS only),
 * preference, quality and live (HLS only).
 */
using ManifestParser = ManifestResult (*)(std::string_view, const std::string &, const ManifestOptions &);

int host_manifest(lua_State *L, ManifestParser parser, const char *name) {
    std::string_view text = check_sv(L, 1);
    std::string_view url = check_sv(L, 2);
    ManifestOptions options;
    if (!lua_isnoneornil(L, 3)) {
        luaL_checktype(L, 3, LUA_TTABLE);
        lua_getfield(L, 3, "id");
        if (lua_isstring(L, -1)) options.id = std::string(lua_tostring(L, -1));
        else if (!lua_isnil(L, -1)) return luaL_error(L, "%s option 'id' must be a string", name);
        lua_pop(L, 1);
        lua_getfield(L, 3, "ext");
        if (lua_isstring(L, -1)) options.ext = std::string(lua_tostring(L, -1));
        else if (!lua_isnil(L, -1)) return luaL_error(L, "%s option 'ext' must be a string", name);
        lua_pop(L, 1);
        for (const char *key : {"preference", "quality"}) {
            lua_getfield(L, 3, key);
            if (lua_type(L, -1) == LUA_TNUMBER) {
                double v = static_cast<double>(lua_tonumber(L, -1));
                (std::string(key) == "preference" ? options.preference : options.quality) = v;
            } else if (!lua_isnil(L, -1)) {
                return luaL_error(L, "%s option '%s' must be a number", name, key);
            }
            lua_pop(L, 1);
        }
        lua_getfield(L, 3, "live");
        if (lua_isboolean(L, -1)) options.live = lua_toboolean(L, -1) != 0;
        else if (!lua_isnil(L, -1)) return luaL_error(L, "%s option 'live' must be a boolean", name);
        lua_pop(L, 1);
    }
    /* An empty URL is a DASH manifest that came with the page, as yt-dlp's _parse_mpd_formats without an mpd_url:
       its formats then have no manifest_url and only the manifest's own BaseURLs. */
    const bool no_url = url.empty() && parser == parse_mpd;
    if (!no_url && !parse_media_url(url)) {
        return luaL_error(L, "%s: the manifest URL must be an absolute http(s), file: or data: URL", name);
    }
    if (!runtime_of(L)->context) return fail(L, MMRL_ERR_ADAPTER, "the manifest helpers can only be called during extract");
    DiscoverContext *ctx = runtime_of(L)->context;
    if (ctx->ignore_dynamic_mpd) options.dynamic_mpd = false;
    if (ctx->hls_split_discontinuity) {
        options.split_discontinuity = true;
        /* The media playlists a master playlist names, which yt-dlp reads to count their parts. */
        options.fetch_playlist = [ctx](const std::string &playlist_url) {
            const std::string prefix = "Failed to download m3u8 playlist information: ";
            if (!ctx->fetcher->fetch) throw std::runtime_error(prefix + "no fetch callback was given and this build has no built-in transport");
            if (ctx->fetch_count >= ctx->limits->max_fetches) throw std::runtime_error(prefix + "fetch limit reached for this discovery");
            std::optional<Url> parsed = parse_media_url(playlist_url);
            if (!parsed) throw std::runtime_error(prefix + "not an http(s) URL: " + playlist_url);
            parsed->has_fragment = false;
            parsed->fragment.clear();
            std::string target = wire_url(parsed->str());
            mmrl_fetch_sink sink;
            sink.max_bytes = ctx->limits->max_response_bytes;
            ++ctx->fetch_count;
            mmrl_status status = perform_fetch(*ctx->fetcher, ctx->fetcher->user_data, target, sink);
            if (sink.overflow) throw std::runtime_error(prefix + "response from " + target + " is larger than the size limit");
            if (status != MMRL_OK) {
                throw std::runtime_error(prefix + "fetching " + target + " failed: " +
                                         (sink.error.empty() ? std::string(mmrl_status_string(status)) : sink.error));
            }
            if (sink.status < 200 || sink.status > 299) {
                throw std::runtime_error(prefix + "HTTP " + std::to_string(sink.status) + " from " +
                                         (sink.final_url.empty() ? target : sink.final_url));
            }
            return std::move(sink.body);
        };
    }
    ManifestResult result;
    std::string message;
    try {
        result = parser(text, std::string(url), options);
    } catch (const std::bad_alloc &) {
        return luaL_error(L, "out of memory");
    } catch (const std::exception &e) {
        message = e.what();
    }
    if (!message.empty()) {
        lua_pushnil(L);
        lua_pushlstring(L, message.data(), message.size());
        return 2;
    }
    push_manifest_media(L, result, runtime_of(L)->context);
    return 2;
}

int host_m3u8_formats(lua_State *L) { return host_manifest(L, parse_m3u8, "mmrl.m3u8_formats"); }
int host_mpd_formats(lua_State *L) { return host_manifest(L, parse_mpd, "mmrl.mpd_formats"); }
int host_ism_formats(lua_State *L) { return host_manifest(L, parse_ism, "mmrl.ism_formats"); }

bool opt_bool_field(lua_State *L, int table, const char *field) {
    lua_getfield(L, table, field);
    bool value = false;
    if (lua_isboolean(L, -1)) {
        value = lua_toboolean(L, -1) != 0;
    } else if (!lua_isnil(L, -1)) {
        luaL_error(L, "mmrl.fetch option '%s' must be a boolean", field);
    }
    lua_pop(L, 1);
    return value;
}

std::string lower_ascii(std::string_view s) {
    std::string out(s);
    for (char &c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

/*
 * yt-dlp's ExtractorError for a refused status, as _download_webpage raises it:
 * "[name] id: note: HTTP Error 404: Not Found (caused by <HTTPError 404: Not Found>)".
 */
std::string http_error_message(lua_State *L, long status, const std::string &note, const std::optional<std::string> &video_id) {
    const std::string error = http_error_text(static_cast<int>(status));
    const std::string cause = "<HTTPError " + error.substr(std::string("HTTP Error ").size()) + ">";
    return "[" + runtime_of(L)->adapter->name() + "] " + (video_id ? *video_id + ": " : std::string()) + note + ": " + error +
           " (caused by " + cause + ")";
}

/* Ends discovery with that error, which yt-dlp counts as expected because its cause is a network error. */
int raise_http_error(lua_State *L, std::string message) {
    lua_pushlstring(L, message.data(), message.size());
    Adapter::Runtime *runtime = runtime_of(L);
    runtime->expected_error = std::move(message);
    runtime->failure = MMRL_ERR_FETCH;
    return lua_error(L);
}

/*
 * mmrl.fetch(url [, options]) -> { status, url, body, headers, content_type, truncated }
 *
 * options: method ("GET", "POST", "HEAD"), headers (name -> value), body,
 * max_bytes, truncate (keep the first max_bytes instead of failing),
 * require_ok (fail unless the status is 2xx), and note and video_id: with a
 * note, a status that require_ok refuses ends discovery as yt-dlp's
 * _download_json does, "[name] id: note: HTTP Error 404: Not Found (caused by
 * <HTTPError 404: Not Found>)". With fatal = false, a failed request warns
 * and gives nil; with warn = false too, it gives nil and the error text, such
 * as "HTTP Error 404: Not Found", with no warning.
 */
int host_fetch(lua_State *L) {
    Adapter::Runtime *rt = runtime_of(L);
    std::string_view url = check_sv(L, 1);
    DiscoverContext *ctx = rt->context;
    if (!ctx) return fail(L, MMRL_ERR_ADAPTER, "mmrl.fetch can only be called during extract");
    try {
        mmrl_fetch_sink sink;
        sink.max_bytes = ctx->limits->max_response_bytes;
        bool truncate = false;
        bool require_ok = false;
        std::optional<std::string> note;
        std::optional<std::string> video_id;
        bool nonfatal = false; /* fatal = false: warn and return nil, as yt-dlp's fatal=False downloads. */
        bool quiet = false;    /* With fatal = false and warn = false: no warning; nil and the error text. */
        std::vector<long long> expected_status; /* Statuses that count as success, as yt-dlp's expected_status. */
        bool impersonate = false;

        if (!lua_isnoneornil(L, 2)) {
            luaL_checktype(L, 2, LUA_TTABLE);
            std::optional<std::string> method = opt_string_field(L, 2, "method");
            std::optional<std::string> body = opt_string_field(L, 2, "body");
            if (method) {
                if (*method != "GET" && *method != "POST" && *method != "HEAD") {
                    return luaL_error(L, "mmrl.fetch method must be \"GET\", \"POST\" or \"HEAD\"");
                }
                sink.method = *method;
            } else if (body) {
                sink.method = "POST";
            }
            if (body) {
                if (sink.method != "POST") return luaL_error(L, "mmrl.fetch can only send a body with POST");
                if (body->size() > ctx->limits->max_response_bytes) return luaL_error(L, "mmrl.fetch body is too large");
                sink.request_body = std::move(*body);
                sink.has_request_body = true;
            }

            lua_getfield(L, 2, "headers");
            if (lua_istable(L, -1)) {
                int headers = lua_gettop(L);
                lua_pushnil(L);
                while (lua_next(L, headers) != 0) {
                    if (lua_type(L, -2) != LUA_TSTRING || lua_type(L, -1) != LUA_TSTRING) {
                        return luaL_error(L, "mmrl.fetch headers must map strings to strings");
                    }
                    std::size_t nlen = 0, vlen = 0;
                    const char *n = lua_tolstring(L, -2, &nlen);
                    const char *v = lua_tolstring(L, -1, &vlen);
                    std::string_view name(n, nlen), value(v, vlen);
                    if (!valid_header_name(name) || !valid_header_value(value)) {
                        return luaL_error(L, "mmrl.fetch header '%s' is not a valid header", n);
                    }
                    if (is_forbidden_request_header(name)) {
                        return luaL_error(L, "mmrl.fetch cannot set the '%s' header", n);
                    }
                    if (sink.request_headers.size() >= kMaxHeaders) return luaL_error(L, "mmrl.fetch has too many headers");
                    sink.request_headers.emplace_back(std::string(name), std::string(value));
                    lua_pop(L, 1);
                }
                /* Same order on every run. */
                std::sort(sink.request_headers.begin(), sink.request_headers.end());
            } else if (!lua_isnil(L, -1)) {
                return luaL_error(L, "mmrl.fetch option 'headers' must be a table");
            }
            lua_pop(L, 1);

            lua_getfield(L, 2, "max_bytes");
            if (!lua_isnil(L, -1)) {
                lua_Integer max_bytes = 0;
                if (!lua_isinteger(L, -1) || (max_bytes = lua_tointeger(L, -1)) < 1) {
                    return luaL_error(L, "mmrl.fetch option 'max_bytes' must be a positive integer");
                }
                if (static_cast<unsigned long long>(max_bytes) < sink.max_bytes) {
                    sink.max_bytes = static_cast<std::size_t>(max_bytes);
                }
            }
            lua_pop(L, 1);
            truncate = opt_bool_field(L, 2, "truncate");
            require_ok = opt_bool_field(L, 2, "require_ok");
            note = opt_string_field(L, 2, "note");
            video_id = opt_string_field(L, 2, "video_id");
            lua_getfield(L, 2, "fatal");
            if (!lua_isnil(L, -1)) {
                if (!lua_isboolean(L, -1)) return luaL_error(L, "mmrl.fetch option 'fatal' must be a boolean");
                nonfatal = lua_toboolean(L, -1) == 0;
            }
            lua_pop(L, 1);
            lua_getfield(L, 2, "warn");
            if (!lua_isnil(L, -1)) {
                if (!lua_isboolean(L, -1)) return luaL_error(L, "mmrl.fetch option 'warn' must be a boolean");
                quiet = lua_toboolean(L, -1) == 0;
                if (quiet && !nonfatal) return luaL_error(L, "mmrl.fetch option 'warn' needs fatal = false");
            }
            lua_pop(L, 1);
            lua_getfield(L, 2, "expected_status");
            if (lua_isinteger(L, -1)) {
                expected_status.push_back(lua_tointeger(L, -1));
            } else if (lua_istable(L, -1)) {
                const lua_Integer n = static_cast<lua_Integer>(lua_rawlen(L, -1));
                for (lua_Integer i = 1; i <= n; ++i) {
                    lua_rawgeti(L, -1, i);
                    if (!lua_isinteger(L, -1)) return luaL_error(L, "mmrl.fetch option 'expected_status' must be statuses");
                    expected_status.push_back(lua_tointeger(L, -1));
                    lua_pop(L, 1);
                }
            } else if (!lua_isnil(L, -1)) {
                return luaL_error(L, "mmrl.fetch option 'expected_status' must be a status or a list of them");
            }
            lua_pop(L, 1);
            impersonate = opt_bool_field(L, 2, "impersonate");
        }
        if (impersonate) {
            /* mmrl has no browser impersonation: yt-dlp's warning for a request that would like it, once. */
            std::string message = "[" + runtime_of(L)->adapter->name() +
                                  "] The extractor is attempting impersonation, but no impersonate target is available. "
                                  "If you encounter errors, then see  https://github.com/yt-dlp/yt-dlp#impersonation  "
                                  "for information on installing the required dependencies";
            if (runtime_of(L)->printed_once.insert(message).second) ctx->log(MMRL_LOG_WARNING, message);
        }
        /* yt-dlp's warning for a download that may fail: "[name] id: note: error". */
        auto warn_and_skip = [&](const std::string &error) {
            if (quiet) {
                /* The caller reports the error itself, as an extractor that catches the ExtractorError. */
                lua_pushnil(L);
                lua_pushlstring(L, error.data(), error.size());
                return 2;
            }
            std::string message = "[" + runtime_of(L)->adapter->name() + "] " + (video_id ? *video_id + ": " : std::string()) +
                                  (note ? *note : std::string("Unable to download webpage")) + ": " + error;
            ctx->log(MMRL_LOG_WARNING, message);
            lua_pushnil(L);
            return 1;
        };

        if (!ctx->fetcher->fetch) {
            return fail(L, MMRL_ERR_FETCH, "no fetch callback was given and this build has no built-in transport");
        }
        if (ctx->fetch_count >= ctx->limits->max_fetches) {
            return fail(L, MMRL_ERR_LIMIT, "fetch limit reached for this discovery");
        }
        std::optional<Url> parsed = parse_media_url(url);
        if (!parsed) return fail(L, MMRL_ERR_ADAPTER, "mmrl.fetch needs an absolute http(s), file: or data: URL");
        parsed->has_fragment = false; /* Fragments are never sent to servers. */
        parsed->fragment.clear();
        std::string target = wire_url(parsed->str());

        ++ctx->fetch_count;
        mmrl_status status = perform_fetch(*ctx->fetcher, ctx->fetcher->user_data, target, sink);
        bool truncated = false;
        if (sink.overflow) {
            if (!truncate) {
                return fail(L, MMRL_ERR_LIMIT, ("response from " + target + " is larger than the size limit").c_str());
            }
            truncated = true;
        } else if (status == MMRL_ERR_COOKIES) {
            return fail(L, MMRL_ERR_COOKIES, sink.error.c_str()); /* yt-dlp's CookieLoadError ends the run. */
        } else if (status != MMRL_OK && nonfatal) {
            return warn_and_skip(sink.error.empty() ? std::string(mmrl_status_string(status)) : sink.error);
        } else if (status != MMRL_OK) {
            std::string message = "fetching " + target + " failed";
            message += sink.error.empty() ? std::string(": ") + mmrl_status_string(status) : ": " + sink.error;
            return fail(L, MMRL_ERR_FETCH, message.c_str());
        }
        const std::string &final_url = sink.final_url.empty() ? target : sink.final_url;
        const bool ok = (sink.status >= 200 && sink.status <= 299) ||
                        std::find(expected_status.begin(), expected_status.end(), sink.status) != expected_status.end();
        if (nonfatal && !ok) return warn_and_skip(http_error_text(sink.status));
        if (require_ok && !ok) {
            if (note) return raise_http_error(L, http_error_message(L, sink.status, *note, video_id));
            std::string message = "HTTP " + std::to_string(sink.status) + " from " + final_url;
            return fail(L, MMRL_ERR_FETCH, message.c_str());
        }

        lua_createtable(L, 0, 6);
        lua_pushinteger(L, sink.status);
        lua_setfield(L, -2, "status");
        lua_pushlstring(L, sink.body.data(), sink.body.size());
        lua_setfield(L, -2, "body");
        lua_pushlstring(L, final_url.data(), final_url.size());
        lua_setfield(L, -2, "url");
        lua_pushboolean(L, truncated);
        lua_setfield(L, -2, "truncated");

        lua_createtable(L, 0, static_cast<int>(sink.headers.size()));
        std::string content_type;
        for (const auto &header : sink.headers) {
            std::string name = lower_ascii(header.first);
            lua_getfield(L, -1, name.c_str());
            if (lua_isstring(L, -1)) {
                std::string joined = lua_tostring(L, -1);
                joined += ", ";
                joined += header.second;
                lua_pop(L, 1);
                lua_pushlstring(L, joined.data(), joined.size());
            } else {
                lua_pop(L, 1);
                lua_pushlstring(L, header.second.data(), header.second.size());
            }
            lua_setfield(L, -2, name.c_str());
            if (name == "content-type" && content_type.empty()) {
                std::string_view v = header.second;
                v = v.substr(0, v.find(';'));
                while (!v.empty() && (v.front() == ' ' || v.front() == '\t')) v.remove_prefix(1);
                while (!v.empty() && (v.back() == ' ' || v.back() == '\t')) v.remove_suffix(1);
                content_type = lower_ascii(v);
            }
        }
        lua_setfield(L, -2, "headers");
        if (!content_type.empty()) {
            lua_pushlstring(L, content_type.data(), content_type.size());
            lua_setfield(L, -2, "content_type");
        }
    } catch (const std::bad_alloc &) {
        return fail(L, MMRL_ERR_OUT_OF_MEMORY, "out of memory");
    }
    return 1;
}

/*
 * mmrl.http_error(response [, options]): the error fetch's require_ok gives for
 * a response it refuses, for an adapter that reads the body of a refused
 * response first, as an extractor that catches the HTTPError does. options:
 * note (default "Unable to download webpage"), video_id, and fatal: false
 * shows the same text as a warning and returns nil, as yt-dlp's
 * report_warning(e.msg) for a caught ExtractorError.
 */
int host_http_error(lua_State *L) {
    Adapter::Runtime *rt = runtime_of(L);
    if (!rt->context) return fail(L, MMRL_ERR_ADAPTER, "mmrl.http_error can only be called during extract");
    luaL_checktype(L, 1, LUA_TTABLE);
    lua_getfield(L, 1, "status");
    if (!lua_isinteger(L, -1)) return luaL_error(L, "mmrl.http_error needs a response from mmrl.fetch");
    const lua_Integer status = lua_tointeger(L, -1);
    lua_pop(L, 1);
    if (status < 100 || status > 999) return luaL_error(L, "mmrl.http_error needs a response from mmrl.fetch");
    std::string note = "Unable to download webpage";
    std::optional<std::string> video_id;
    bool fatal = true;
    if (!lua_isnoneornil(L, 2)) {
        luaL_checktype(L, 2, LUA_TTABLE);
        if (std::optional<std::string> n = opt_string_field(L, 2, "note")) note = *n;
        video_id = opt_string_field(L, 2, "video_id");
        lua_getfield(L, 2, "fatal");
        if (!lua_isnil(L, -1)) {
            if (!lua_isboolean(L, -1)) return luaL_error(L, "mmrl.http_error option 'fatal' must be a boolean");
            fatal = lua_toboolean(L, -1) != 0;
        }
        lua_pop(L, 1);
    }
    try {
        std::string message = http_error_message(L, static_cast<long>(status), note, video_id);
        if (!fatal) {
            rt->context->log(MMRL_LOG_WARNING, message);
            lua_pushnil(L);
            return 1;
        }
        return raise_http_error(L, std::move(message));
    } catch (const std::bad_alloc &) {
        return fail(L, MMRL_ERR_OUT_OF_MEMORY, "out of memory");
    }
}

/*
 * mmrl.adapter_for(url) -> name or nil
 *
 * The name of the adapter that would handle url, not counting generic
 * discovery. Lets generic discovery follow embeds only into sites an
 * adapter knows.
 */
int host_adapter_for(lua_State *L) {
    Adapter::Runtime *rt = runtime_of(L);
    std::string_view url = check_sv(L, 1);
    DiscoverContext *ctx = rt->context;
    if (!ctx) return fail(L, MMRL_ERR_ADAPTER, "mmrl.adapter_for can only be called while the adapter runs");
    try {
        std::optional<Url> parsed = parse_http_url(url);
        const Adapter *adapter = parsed && ctx->adapters ? find_adapter(*ctx->adapters, url, parsed->host) : nullptr;
        if (!adapter) {
            lua_pushnil(L);
        } else {
            lua_pushlstring(L, adapter->name().data(), adapter->name().size());
        }
    } catch (const std::bad_alloc &) {
        return fail(L, MMRL_ERR_OUT_OF_MEMORY, "out of memory");
    }
    return 1;
}

/* ---- Messages and sign-ins ---- */

/* The context of the running call, or a Lua error when the adapter's file is still loading. */
DiscoverContext &running_context(lua_State *L, const char *what) {
    DiscoverContext *context = runtime_of(L)->context;
    if (!context) luaL_error(L, "mmrl.%s can only be called from an adapter function", what);
    return *context;
}

const std::string &adapter_name_of(lua_State *L) { return runtime_of(L)->adapter->name(); }

std::optional<std::string> opt_arg(lua_State *L, int index) {
    if (lua_isnoneornil(L, index)) return std::nullopt;
    std::string_view v = check_sv(L, index);
    return std::string(v);
}

/* mmrl.report(text): yt-dlp's to_screen, "[name] text". */
int host_report(lua_State *L) {
    DiscoverContext &context = running_context(L, "report");
    std::string_view text = check_sv(L, 1);
    try {
        context.log(MMRL_LOG_INFO, "[" + adapter_name_of(L) + "] " + std::string(text));
    } catch (const std::bad_alloc &) {
        return fail(L, MMRL_ERR_OUT_OF_MEMORY, "out of memory");
    }
    return 0;
}

/* mmrl.warn(text [, video_id]): yt-dlp's report_warning, "[name] id: text". */
int host_warn(lua_State *L) {
    DiscoverContext &context = running_context(L, "warn");
    std::string_view text = check_sv(L, 1);
    std::optional<std::string> id = opt_arg(L, 2);
    /* { report = true }: yt-dlp's warning with bug_reports_message(), for something the adapter expected to find. */
    bool report = false, once = false;
    if (!lua_isnoneornil(L, 3)) {
        luaL_checktype(L, 3, LUA_TTABLE);
        report = opt_bool_field(L, 3, "report");
        once = opt_bool_field(L, 3, "once"); /* yt-dlp's only_once: once per extraction. */
    }
    try {
        std::string message = "[" + adapter_name_of(L) + "] " + (id ? *id + ": " : std::string()) + std::string(text) +
                              (report ? kReportNote : "");
        if (once && !runtime_of(L)->printed_once.insert(message).second) return 0;
        context.log(MMRL_LOG_WARNING, message);
    } catch (const std::bad_alloc &) {
        return fail(L, MMRL_ERR_OUT_OF_MEMORY, "out of memory");
    }
    return 0;
}

/*
 * mmrl.fail(text [, video_id]): yt-dlp's ExtractorError(expected=True), the
 * site's own reason the URL can't be discovered, such as a sign-in that is
 * needed or failed. Discovery stops with "[name] id: text" as its error.
 */
int host_fail(lua_State *L) {
    running_context(L, "fail");
    std::string_view text = check_sv(L, 1);
    std::optional<std::string> id = opt_arg(L, 2);
    /* { expected = false }: a failure of the adapter itself, as yt-dlp's ExtractorError without expected=True,
       which asks the user to report it. */
    bool expected = true;
    /* { bare = true }: the text alone, as an error that is not an ExtractorError reaches yt-dlp's report
       (an HTTPError that a RetryManager gives up on, say). */
    bool bare = false;
    if (!lua_isnoneornil(L, 3)) {
        luaL_checktype(L, 3, LUA_TTABLE);
        lua_getfield(L, 3, "expected");
        if (!lua_isnil(L, -1)) {
            if (!lua_isboolean(L, -1)) return luaL_argerror(L, 3, "'expected' must be a boolean");
            expected = lua_toboolean(L, -1) != 0;
        }
        lua_pop(L, 1);
        bare = opt_bool_field(L, 3, "bare");
    }
    Adapter::Runtime *rt = runtime_of(L);
    try {
        std::string message = bare ? std::string(text)
                                   : "[" + adapter_name_of(L) + "] " + (id ? *id + ": " : std::string()) + std::string(text);
        if (!expected) message += kReportNote;
        lua_pushlstring(L, message.data(), message.size());
        rt->expected_error = std::move(message);
        rt->expected_bare = bare;
    } catch (const std::bad_alloc &) {
        return fail(L, MMRL_ERR_OUT_OF_MEMORY, "out of memory");
    }
    rt->failure = MMRL_ERR_ADAPTER;
    return lua_error(L);
}

/*
 * mmrl.unsupported(url): yt-dlp's UnsupportedError, for a page the adapter
 * matched but finds nothing on that it can read. Discovery stops with
 * MMRL_ERR_UNSUPPORTED and "Unsupported URL: url", which, as in yt-dlp,
 * names neither the adapter nor an id.
 */
int host_unsupported(lua_State *L) {
    running_context(L, "unsupported");
    std::string_view url = check_sv(L, 1);
    Adapter::Runtime *rt = runtime_of(L);
    try {
        std::string message = "Unsupported URL: " + std::string(url);
        lua_pushlstring(L, message.data(), message.size());
        rt->expected_error = std::move(message);
    } catch (const std::bad_alloc &) {
        return fail(L, MMRL_ERR_OUT_OF_MEMORY, "out of memory");
    }
    rt->failure = MMRL_ERR_UNSUPPORTED;
    return lua_error(L);
}

/*
 * mmrl.returned_nothing(): yt-dlp's extractor that returns None, such as an
 * album that holds no video with the asked id. Discovery stops with
 * MMRL_ERR_NOTHING and "Extractor name returned nothing; please report this
 * issue ...", which yt-dlp prints as a warning, not an error.
 */
int host_returned_nothing(lua_State *L) {
    running_context(L, "returned_nothing");
    Adapter::Runtime *rt = runtime_of(L);
    try {
        std::string message = "Extractor " + adapter_name_of(L) + " returned nothing" + kReportNote;
        lua_pushlstring(L, message.data(), message.size());
        rt->expected_error = std::move(message);
        rt->expected_bare = true;
    } catch (const std::bad_alloc &) {
        return fail(L, MMRL_ERR_OUT_OF_MEMORY, "out of memory");
    }
    rt->failure = MMRL_ERR_NOTHING;
    return lua_error(L);
}

/* mmrl.debug(text): yt-dlp's write_debug, shown with --verbose. */
int host_debug(lua_State *L) {
    DiscoverContext &context = running_context(L, "debug");
    std::string_view text = check_sv(L, 1);
    try {
        context.log(MMRL_LOG_DEBUG, "[" + adapter_name_of(L) + "] " + std::string(text));
    } catch (const std::bad_alloc &) {
        return fail(L, MMRL_ERR_OUT_OF_MEMORY, "out of memory");
    }
    return 0;
}

/* mmrl.login_info([netrc_machine]) -> username, password (each nil when not known). */
int host_login_info(lua_State *L) {
    DiscoverContext &context = running_context(L, "login_info");
    std::optional<std::string> machine = opt_arg(L, 1);
    LoginInfo info;
    std::string error;
    mmrl_status code = MMRL_OK;
    try {
        static const LoginSettings none;
        info = login_info(context.login ? *context.login : none, machine ? machine : runtime_of(L)->adapter->netrc_machine(),
                          adapter_name_of(L), context.log);
    } catch (const Error &e) {
        code = e.status();
        error = e.what();
    } catch (const std::bad_alloc &) {
        code = MMRL_ERR_OUT_OF_MEMORY;
        error = "out of memory";
    }
    if (code != MMRL_OK) return fail(L, code, error.c_str());
    if (info.username) lua_pushlstring(L, info.username->data(), info.username->size());
    else lua_pushnil(L);
    if (info.password) lua_pushlstring(L, info.password->data(), info.password->size());
    else lua_pushnil(L);
    return 2;
}

/* mmrl.twofactor([note]) -> the two-factor code: the twofactor option, or else the person is asked. */
int host_twofactor(lua_State *L) {
    DiscoverContext &context = running_context(L, "twofactor");
    std::optional<std::string> note = opt_arg(L, 1);
    std::string code_text, error;
    mmrl_status code = MMRL_OK;
    try {
        static const LoginSettings none;
        code_text = twofactor_code(context.login ? *context.login : none, note.value_or("two-factor verification code"));
    } catch (const Error &e) {
        code = e.status();
        error = e.what();
    } catch (const std::bad_alloc &) {
        code = MMRL_ERR_OUT_OF_MEMORY;
        error = "out of memory";
    }
    if (code != MMRL_OK) return fail(L, code, error.c_str());
    lua_pushlstring(L, code_text.data(), code_text.size());
    return 1;
}

/* mmrl.twofactor_given() -> the host's two-factor code (--twofactor), or nil: yt-dlp's get_param('twofactor'),
   which asks no one. */
int host_twofactor_given(lua_State *L) {
    DiscoverContext &context = running_context(L, "twofactor_given");
    if (context.login && context.login->twofactor)
        lua_pushlstring(L, context.login->twofactor->data(), context.login->twofactor->size());
    else
        lua_pushnil(L);
    return 1;
}

/* mmrl.cache_load(section, key [, default [, {min_ver = "..."}]]): yt-dlp's self.cache.load. */
int host_cache_load(lua_State *L) {
    DiscoverContext &context = running_context(L, "cache_load");
    const std::string section(check_sv(L, 1));
    const std::string key(check_sv(L, 2));
    std::optional<std::string> min_ver;
    if (lua_istable(L, 4)) {
        lua_getfield(L, 4, "min_ver");
        if (lua_isstring(L, -1)) min_ver = lua_tostring(L, -1);
        else if (!lua_isnil(L, -1)) return luaL_argerror(L, 4, "min_ver must be a string");
        lua_pop(L, 1);
    } else if (!lua_isnoneornil(L, 4)) {
        return luaL_argerror(L, 4, "a table of options");
    }
    if (!valid_cache_section(section)) return luaL_error(L, "mmrl.cache_load: invalid section '%s'", section.c_str());
    auto give_default = [&] {
        if (lua_gettop(L) >= 3) lua_pushvalue(L, 3);
        else lua_pushnil(L);
        return 1;
    };
    if (!context.cache_dir || !*context.cache_dir) return give_default();
    CacheLoad loaded;
    try {
        loaded = cache_load(**context.cache_dir, section, key, min_ver, context.log);
    } catch (const std::bad_alloc &) {
        return fail(L, MMRL_ERR_OUT_OF_MEMORY, "out of memory");
    }
    if (loaded.kind == CacheLoad::Kind::Missing) return give_default();
    if (loaded.kind == CacheLoad::Kind::Discarded) {
        lua_pushnil(L);
        return 1;
    }
    try {
        JsonDecoder(L, loaded.json).decode();
    } catch (const std::bad_alloc &) {
        return luaL_error(L, "out of memory");
    }
    if (is_lua_null(L, -1)) {
        lua_pop(L, 1);
        lua_pushnil(L);
    }
    return 1;
}

/* mmrl.cache_store(section, key, data): yt-dlp's self.cache.store; data is written as mmrl.json_encode would. */
int host_cache_store(lua_State *L) {
    DiscoverContext &context = running_context(L, "cache_store");
    const std::string section(check_sv(L, 1));
    const std::string key(check_sv(L, 2));
    if (!valid_cache_section(section)) return luaL_error(L, "mmrl.cache_store: invalid section '%s'", section.c_str());
    lua_settop(L, 3);
    Value data = lua_to_json_value(L, 3, 0);
    if (!context.cache_dir || !*context.cache_dir) return 0;
    try {
        cache_store(**context.cache_dir, section, key, data, context.log);
    } catch (const std::bad_alloc &) {
        return fail(L, MMRL_ERR_OUT_OF_MEMORY, "out of memory");
    }
    return 0;
}

/* mmrl.video_password() -> the --video-password option, or nil. */
int host_video_password(lua_State *L) {
    DiscoverContext &context = running_context(L, "video_password");
    if (context.login && context.login->video_password) {
        lua_pushlstring(L, context.login->video_password->data(), context.login->video_password->size());
    } else {
        lua_pushnil(L);
    }
    return 1;
}

/* mmrl.no_playlist() -> whether the host asked for just the video of a URL that also names a playlist (yt-dlp's
   noplaylist). mmrl.yes_playlist builds on it. */
int host_no_playlist(lua_State *L) {
    DiscoverContext &context = running_context(L, "no_playlist");
    lua_pushboolean(L, context.no_playlist ? 1 : 0);
    return 1;
}

/* mmrl.check_formats() -> false when the host asks that media URLs go untested (yt-dlp's check_formats
   is False), as extractors that test a URL before they offer it ask. */
int host_check_formats(lua_State *L) {
    DiscoverContext &context = running_context(L, "check_formats");
    lua_pushboolean(L, context.no_check_formats ? 0 : 1);
    return 1;
}

/* mmrl.ignore_no_formats_error() -> whether the host keeps a video without media and only warns (yt-dlp's
   ignore_no_formats_error), for an adapter that warns in place of failing then, as raise_geo_restricted
   does with metadata_available. */
int host_ignore_no_formats_error(lua_State *L) {
    DiscoverContext &context = running_context(L, "ignore_no_formats_error");
    lua_pushboolean(L, context.ignore_no_formats_error ? 1 : 0);
    return 1;
}

/* mmrl.configuration_arg(key [, default [, { ie_key = ..., casesense = ... }]]) -> yt-dlp's
   _configuration_arg: the values the host gave for key in its extractor arguments for ie_key (the adapter's
   key by default), lowercased unless casesense; default, or an empty list, when it gave none. */
int host_configuration_arg(lua_State *L) {
    DiscoverContext &context = running_context(L, "configuration_arg");
    std::string key(check_sv(L, 1));
    lua_settop(L, 3);
    std::string ie_key = runtime_of(L)->adapter->key();
    bool casesense = false;
    if (!lua_isnil(L, 3)) {
        luaL_checktype(L, 3, LUA_TTABLE);
        lua_getfield(L, 3, "ie_key");
        if (!lua_isnil(L, -1)) {
            if (lua_type(L, -1) != LUA_TSTRING) return luaL_argerror(L, 3, "'ie_key' must be a string");
            ie_key = lua_tostring(L, -1);
        }
        lua_pop(L, 1);
        casesense = opt_bool_field(L, 3, "casesense");
    }
    try {
        ie_key = python_lower(ie_key);
        const Value *ie = context.extractor_args ? context.extractor_args->find(ie_key) : nullptr;
        const Value *values = ie && ie->is_object() ? ie->find(key) : nullptr;
        if (!values || !values->is_array()) {
            if (lua_isnil(L, 2)) {
                lua_newtable(L);
            } else {
                lua_pushvalue(L, 2);
            }
            return 1;
        }
        lua_createtable(L, static_cast<int>(values->items().size()), 0);
        lua_Integer i = 0;
        for (const Value &v : values->items()) {
            std::string text = v.is_string() ? v.as_string() : std::string();
            if (!casesense) text = python_lower(text);
            lua_pushlstring(L, text.data(), text.size());
            lua_rawseti(L, -2, ++i);
        }
    } catch (const std::bad_alloc &) {
        return fail(L, MMRL_ERR_OUT_OF_MEMORY, "out of memory");
    }
    return 1;
}

/* mmrl.extractor_retries() -> how many times to retry a request the site refused for now (yt-dlp's
   extractor_retries), math.huge for no limit. */
int host_extractor_retries(lua_State *L) {
    DiscoverContext &context = running_context(L, "extractor_retries");
    if (context.extractor_retries < 0) {
        lua_pushnumber(L, HUGE_VAL);
    } else {
        lua_pushinteger(L, context.extractor_retries);
    }
    return 1;
}

/* mmrl.report_retry(text, count, retries): yt-dlp's RetryManager.report_retry for an extractor, before retry
   count of retries: warns "[name] text. Retrying (count/retries)..." and waits as the host's --retry-sleep
   extractor:EXPR says, saying "[name] Sleeping N.NN seconds ...". */
int host_report_retry(lua_State *L) {
    DiscoverContext &context = running_context(L, "report_retry");
    std::string_view text = check_sv(L, 1);
    lua_Integer count = luaL_checkinteger(L, 2);
    lua_Number retries = luaL_checknumber(L, 3);
    if (count < 1) return luaL_argerror(L, 2, "the count starts at 1");
    try {
        std::string of;
        if (std::isinf(retries) || retries < 0) {
            of = "inf";
        } else {
            of = std::to_string(static_cast<long long>(retries));
        }
        const std::string prefix = "[" + adapter_name_of(L) + "] ";
        context.log(MMRL_LOG_WARNING, prefix + std::string(text) + ". Retrying (" + std::to_string(count) + "/" + of + ")...");
        const mmrl_retry_sleep &s = context.retry_sleep_extractor;
        const double n = static_cast<double>(count - 1);
        double delay = 0;
        if (s.kind == MMRL_RETRY_SLEEP_LINEAR) delay = s.start + s.step * n;
        else if (s.kind == MMRL_RETRY_SLEEP_EXP) delay = s.start * std::pow(s.step, n);
        if (s.kind != MMRL_RETRY_SLEEP_NONE && s.limit >= 0) delay = std::min(delay, s.limit);
        if (delay != 0) {
            char buf[64];
            std::snprintf(buf, sizeof buf, "%.2f", delay);
            context.log(MMRL_LOG_INFO, prefix + "Sleeping " + buf + " seconds ...");
            if (delay > 0) std::this_thread::sleep_for(std::chrono::duration<double>(delay));
        }
    } catch (const std::bad_alloc &) {
        return fail(L, MMRL_ERR_OUT_OF_MEMORY, "out of memory");
    }
    return 0;
}

/* mmrl.live_from_start() -> true when the host asks for live streams from their start (yt-dlp's
   live_from_start). */
int host_live_from_start(lua_State *L) {
    DiscoverContext &context = running_context(L, "live_from_start");
    lua_pushboolean(L, context.live_from_start ? 1 : 0);
    return 1;
}

int host_want_subtitles(lua_State *L) {
    DiscoverContext &context = running_context(L, "want_subtitles");
    lua_pushboolean(L, context.want_subtitles ? 1 : 0);
    return 1;
}

/* mmrl.age_limit() -> the viewer's age the host set (yt-dlp's age_limit), or nil for none. */
int host_age_limit(lua_State *L) {
    DiscoverContext &context = running_context(L, "age_limit");
    if (context.age_limit) {
        lua_pushinteger(L, *context.age_limit);
    } else {
        lua_pushnil(L);
    }
    return 1;
}

/* mmrl.time() -> seconds since 1970-01-01 UTC, as Python's time.time(). */
int host_time(lua_State *L) {
    using namespace std::chrono;
    if (const DiscoverContext *ctx = runtime_of(L)->context; ctx && ctx->clock) {
        lua_pushnumber(L, ctx->clock(ctx->clock_user_data));
        return 1;
    }
    lua_pushnumber(L, duration<double>(system_clock::now().time_since_epoch()).count());
    return 1;
}

/* mmrl.login_hint([method]) -> yt-dlp's hint on how to sign in, for error messages. */
int host_login_hint(lua_State *L) {
    std::optional<std::string> method = opt_arg(L, 1);
    static const char *const methods[] = {"any", "password", "cookies", "session_cookies", "none"};
    if (method && std::find(std::begin(methods), std::end(methods), *method) == std::end(methods)) {
        return luaL_error(L, "mmrl.login_hint: method must be any, password, cookies, session_cookies or none");
    }
    std::string hint;
    try {
        hint = login_hint(method.value_or(""), runtime_of(L)->adapter->netrc_machine());
    } catch (const std::bad_alloc &) {
        return fail(L, MMRL_ERR_OUT_OF_MEMORY, "out of memory");
    }
    lua_pushlstring(L, hint.data(), hint.size());
    return 1;
}

/* ---- Result checks ---- */

std::optional<std::string> opt_string_field(lua_State *L, int table, const char *field) {
    lua_getfield(L, table, field);
    std::optional<std::string> out;
    if (lua_type(L, -1) == LUA_TSTRING) {
        std::size_t len = 0;
        const char *s = lua_tolstring(L, -1, &len);
        out = std::string(s, len);
    } else if (!lua_isnil(L, -1)) {
        lua_pop(L, 1);
        luaL_error(L, "field '%s' must be a string", field);
    }
    lua_pop(L, 1);
    return out;
}

/* ---- Protected entry points ---- */

struct LoadArgs {
    const SourceFile *file;
    bool builtin_generic = false;
    const std::string *variant = nullptr;
    std::vector<std::string> variants;
    std::string name;
    std::string key;
    std::vector<std::string> hosts;
    std::vector<std::string> schemes;
    std::vector<regex::Pattern> urls;
    std::string search_prefix;
    int extract_ref = LUA_NOREF;
    int search_ref = LUA_NOREF;
    int page_ref = LUA_NOREF;
    int comments_ref = LUA_NOREF;
    std::optional<std::string> netrc_machine;
    int login_ref = LUA_NOREF;
    int initialize_ref = LUA_NOREF;
};

void open_sandbox(lua_State *L) {
    static const luaL_Reg libs[] = {
        {LUA_GNAME, luaopen_base},          {LUA_COLIBNAME, luaopen_coroutine},
        {LUA_MATHLIBNAME, luaopen_math},    {LUA_STRLIBNAME, luaopen_string},
        {LUA_TABLIBNAME, luaopen_table},    {LUA_UTF8LIBNAME, luaopen_utf8},
    };
    for (const luaL_Reg &lib : libs) {
        luaL_requiref(L, lib.name, lib.func, 1);
        lua_pop(L, 1);
    }

    /* Nothing that loads code from files or strings, and no bytecode. */
    static const char *const removed[] = {"dofile", "loadfile", "load", "collectgarbage", "print"};
    for (const char *name : removed) {
        lua_pushnil(L);
        lua_setglobal(L, name);
    }
    lua_getglobal(L, LUA_STRLIBNAME);
    lua_pushnil(L);
    lua_setfield(L, -2, "dump");
    lua_pop(L, 1);

    static const luaL_Reg host[] = {
        {"fetch", host_fetch},
        {"http_error", host_http_error},
        {"resolve_url", host_resolve_url},
        {"json_decode", host_json_decode},
        {"keys", host_keys},
        {"ordered", host_ordered},
        {"json_encode", host_json_encode},
        {"raise_no_formats", host_raise_no_formats},
        {"get_cookies", host_get_cookies},
        {"set_cookie", host_set_cookie},
        {"html_unescape", host_html_unescape},
        {"parse_codecs", host_parse_codecs},
        {"adapter_for", host_adapter_for},
        {"m3u8_formats", host_m3u8_formats},
        {"mpd_formats", host_mpd_formats},
        {"ism_formats", host_ism_formats},
        {"report", host_report},
        {"warn", host_warn},
        {"debug", host_debug},
        {"fail", host_fail},
        {"unsupported", host_unsupported},
        {"returned_nothing", host_returned_nothing},
        {"login_info", host_login_info},
        {"twofactor", host_twofactor},
        {"twofactor_given", host_twofactor_given},
        {"video_password", host_video_password},
        {"cache_load", host_cache_load},
        {"cache_store", host_cache_store},
        {"no_playlist", host_no_playlist},
        {"want_subtitles", host_want_subtitles},
        {"live_from_start", host_live_from_start},
        {"check_formats", host_check_formats},
        {"ignore_no_formats_error", host_ignore_no_formats_error},
        {"configuration_arg", host_configuration_arg},
        {"extractor_retries", host_extractor_retries},
        {"report_retry", host_report_retry},
        {"age_limit", host_age_limit},
        {"login_hint", host_login_hint},
        {"clear_cookie", host_clear_cookie},
        {"time", host_time},
        {nullptr, nullptr},
    };
    luaL_newlib(L, host);
    register_regex(L);
    register_page_helpers(L);
    lua_pushlightuserdata(L, &kNullSentinel);
    lua_setfield(L, -2, "null");
    lua_pushstring(L, kReportNote + 2); /* without the leading "; " */
    lua_setfield(L, -2, "report_text");
    lua_setglobal(L, "mmrl");
    run_helpers_prelude(L);
}

bool valid_adapter_name(std::string_view name) {
    if (name.empty() || name.size() > kMaxNameLength) return false;
    for (char c : name) {
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
              c == '.' || c == ':')) {
            return false;
        }
    }
    return true;
}

bool valid_host_pattern(std::string_view pattern) {
    std::string_view host = pattern;
    if (host.size() > 2 && host[0] == '*' && host[1] == '.') host.remove_prefix(2);
    std::optional<Url> url = parse_http_url("https://" + std::string(host) + "/");
    return url && url->host == host && url->port.empty();
}

bool valid_search_prefix(std::string_view prefix) {
    if (prefix.size() < 2 || prefix.size() > kMaxSearchPrefix) return false;
    if (prefix == "http" || prefix == "https") return false;
    for (char c : prefix) {
        if (!((c >= 'a' && c <= 'z') || c == '_')) return false;
    }
    return true;
}

int append_chunk(lua_State *, const void *p, std::size_t size, void *ud) {
    static_cast<std::string *>(ud)->append(static_cast<const char *>(p), size);
    return 0;
}

/* Adapter files compiled to bytecode, by chunk name and source text, for the whole process. Each instance
   gives every adapter (and each variant) a Lua state of its own, so the same file was compiled again and again.
   Only bytecode made here from the text is ever loaded, never bytecode from a file. */
struct ChunkCache {
    std::mutex lock;
    std::unordered_map<std::string, std::string> code;
    std::size_t bytes = 0;
};

ChunkCache &chunk_cache() {
    static ChunkCache cache;
    return cache;
}

/* Pushes the compiled chunk, as luaL_loadbufferx does. */
int load_adapter_chunk(lua_State *L, const SourceFile &file, const std::string &chunk_name) {
    std::string key = chunk_name;
    key.push_back('\0');
    key += file.contents;
    ChunkCache &cache = chunk_cache();
    std::string code;
    {
        std::lock_guard<std::mutex> guard(cache.lock);
        auto it = cache.code.find(key);
        if (it != cache.code.end()) code = it->second;
    }
    if (!code.empty()) return luaL_loadbufferx(L, code.data(), code.size(), chunk_name.c_str(), "b");
    const int status = luaL_loadbufferx(L, file.contents.data(), file.contents.size(), chunk_name.c_str(), "t");
    if (status != LUA_OK) return status;
    if (lua_dump(L, append_chunk, &code, 0) == 0 && !code.empty()) {
        std::lock_guard<std::mutex> guard(cache.lock);
        /* A host that keeps reloading edited adapters starts the cache over rather than grow it without end. */
        constexpr std::size_t kMaxBytes = 64u << 20;
        if (cache.bytes + key.size() + code.size() > kMaxBytes) {
            cache.code.clear();
            cache.bytes = 0;
        }
        cache.bytes += key.size() + code.size();
        cache.code.emplace(std::move(key), std::move(code));
    }
    return LUA_OK;
}

int protected_load(lua_State *L) {
    auto *args = static_cast<LoadArgs *>(lua_touserdata(L, 1));
    try {
        open_sandbox(L);

        const SourceFile &file = *args->file;
        std::string chunk_name = "@" + file.name;
        if (load_adapter_chunk(L, file, chunk_name) != LUA_OK) return lua_error(L);
        int nargs = 0;
        if (args->variant) {
            lua_pushlstring(L, args->variant->data(), args->variant->size());
            nargs = 1;
        }
        lua_call(L, nargs, 1);
        int t = lua_gettop(L);
        if (!lua_istable(L, t)) return luaL_error(L, "the file must return an adapter table");

        std::optional<std::string> name = opt_string_field(L, t, "name");
        if (!name || !valid_adapter_name(*name)) {
            return luaL_error(L, "'name' must be 1 to 64 characters of a-z, A-Z, 0-9, '-', '_', '.' or ':'");
        }
        if (args->variant && *name != *args->variant) {
            return luaL_error(L, "the file returned the adapter '%s' for its variant '%s'", name->c_str(), args->variant->c_str());
        }
        args->name = *name;

        /* variants: more adapters the same file makes, as yt-dlp's extractors that subclass another. */
        lua_getfield(L, t, "variants");
        if (!lua_isnil(L, -1)) {
            if (args->variant || args->builtin_generic) return luaL_error(L, "only a file's first adapter can list 'variants'");
            if (!lua_istable(L, -1)) return luaL_error(L, "'variants' must be a list of adapter names");
            int list = lua_gettop(L);
            for (lua_Integer i = 1;; ++i) {
                if (lua_rawgeti(L, list, i) == LUA_TNIL) {
                    lua_pop(L, 1);
                    break;
                }
                if (lua_type(L, -1) != LUA_TSTRING || !valid_adapter_name(lua_tostring(L, -1))) {
                    return luaL_error(L, "variants[%d] must be an adapter name", static_cast<int>(i));
                }
                std::string v = lua_tostring(L, -1);
                if (v == *name || std::find(args->variants.begin(), args->variants.end(), v) != args->variants.end()) {
                    return luaL_error(L, "variants[%d] repeats the name '%s'", static_cast<int>(i), v.c_str());
                }
                args->variants.push_back(std::move(v));
                if (args->variants.size() > kMaxVariants) return luaL_error(L, "more than %d variants", static_cast<int>(kMaxVariants));
                lua_pop(L, 1);
            }
        }
        lua_pop(L, 1);
        /* yt-dlp's ie_key, as "VimeoAlbum" for the extractor named "vimeo:album". */
        std::optional<std::string> key = opt_string_field(L, t, "key");
        if (key) {
            bool ok = !key->empty() && key->size() <= kMaxNameLength;
            for (char c : *key) ok = ok && ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_');
            if (!ok) return luaL_error(L, "'key' must be 1 to 64 letters, digits or '_'");
            args->key = *key;
        } else {
            args->key = extractor_key(*name);
        }

        lua_getfield(L, t, "hosts");
        if (lua_isnil(L, -1)) {
            lua_getfield(L, t, "schemes");
            const bool app_only = !lua_isnil(L, -1);
            lua_pop(L, 1);
            if (args->builtin_generic || app_only) {
                lua_pop(L, 1); /* The generic adapter lists no hosts, nor does one that takes only app links. */
                lua_createtable(L, 0, 0);
            }
        }
        if (!lua_istable(L, -1)) return luaL_error(L, "'hosts' must be a list of host names");
        int hosts = lua_gettop(L);
        for (lua_Integer i = 1;; ++i) {
            if (lua_rawgeti(L, hosts, i) == LUA_TNIL) {
                lua_pop(L, 1);
                break;
            }
            if (lua_type(L, -1) != LUA_TSTRING) return luaL_error(L, "hosts[%d] must be a string", static_cast<int>(i));
            std::string host = lua_tostring(L, -1);
            if (!valid_host_pattern(host)) {
                return luaL_error(L, "hosts[%d] is not a lowercase host name or *.host pattern", static_cast<int>(i));
            }
            args->hosts.push_back(host);
            if (args->hosts.size() > kMaxHosts) return luaL_error(L, "more than %d hosts", static_cast<int>(kMaxHosts));
            lua_pop(L, 1);
        }
        lua_pop(L, 1);

        /* schemes: app link schemes the adapter takes, such as "instagram" for instagram://media?id=1. */
        lua_getfield(L, t, "schemes");
        if (!lua_isnil(L, -1)) {
            if (!lua_istable(L, -1)) return luaL_error(L, "'schemes' must be a list of URL schemes");
            int schemes = lua_gettop(L);
            for (lua_Integer i = 1;; ++i) {
                if (lua_rawgeti(L, schemes, i) == LUA_TNIL) {
                    lua_pop(L, 1);
                    break;
                }
                if (lua_type(L, -1) != LUA_TSTRING) return luaL_error(L, "schemes[%d] must be a string", static_cast<int>(i));
                std::string scheme = lua_tostring(L, -1);
                std::optional<Url> probe = parse_app_url(scheme + ":");
                if (!probe || probe->scheme != scheme || scheme.size() > 32) {
                    return luaL_error(L, "schemes[%d] is not a lowercase URL scheme other than http, https, file or data",
                                      static_cast<int>(i));
                }
                args->schemes.push_back(scheme);
                if (args->schemes.size() > 64) return luaL_error(L, "more than 64 schemes");
                lua_pop(L, 1);
            }
        }
        lua_pop(L, 1);

        /* urls: yt-dlp's _VALID_URL, Python patterns the URL must match from its start. */
        lua_getfield(L, t, "urls");
        if (!lua_isnil(L, -1)) {
            if (!lua_istable(L, -1)) return luaL_error(L, "'urls' must be a list of patterns");
            int urls = lua_gettop(L);
            for (lua_Integer i = 1;; ++i) {
                if (lua_rawgeti(L, urls, i) == LUA_TNIL) {
                    lua_pop(L, 1);
                    break;
                }
                if (lua_type(L, -1) != LUA_TSTRING) return luaL_error(L, "urls[%d] must be a string", static_cast<int>(i));
                std::size_t len = 0;
                const char *text = lua_tolstring(L, -1, &len);
                if (len > kMaxUrlPattern) return luaL_error(L, "urls[%d] is longer than %d bytes", static_cast<int>(i), static_cast<int>(kMaxUrlPattern));
                std::string error;
                try {
                    regex::Pattern pattern = regex::Pattern::compile(std::string_view(text, len));
                    pattern.set_step_budget(kUrlMatchSteps);
                    args->urls.push_back(std::move(pattern));
                } catch (const regex::PatternError &e) {
                    error = e.what();
                }
                if (!error.empty()) return luaL_error(L, "urls[%d]: %s", static_cast<int>(i), error.c_str());
                if (args->urls.size() > kMaxUrls) return luaL_error(L, "more than %d urls", static_cast<int>(kMaxUrls));
                lua_pop(L, 1);
            }
        }
        lua_pop(L, 1);

        lua_getfield(L, t, "extract");
        if (!lua_isfunction(L, -1)) return luaL_error(L, "'extract' must be a function");
        args->extract_ref = luaL_ref(L, LUA_REGISTRYINDEX);

        std::optional<std::string> prefix = opt_string_field(L, t, "search_prefix");
        lua_getfield(L, t, "search");
        bool has_search = !lua_isnil(L, -1);
        if (has_search && !lua_isfunction(L, -1)) return luaL_error(L, "'search' must be a function");
        if (has_search != prefix.has_value()) return luaL_error(L, "'search_prefix' and 'search' go together");
        /* An adapter that only searches, as yt-dlp's SearchInfoExtractors, takes no web pages. */
        if (args->hosts.empty() && args->schemes.empty() && !args->builtin_generic && !prefix) {
            return luaL_error(L, "'hosts' must list at least one host");
        }
        if (prefix) {
            if (!valid_search_prefix(*prefix)) {
                return luaL_error(L, "'search_prefix' must be 2 to %d lowercase letters or '_'", static_cast<int>(kMaxSearchPrefix));
            }
            args->search_prefix = *prefix;
            args->search_ref = luaL_ref(L, LUA_REGISTRYINDEX);
        } else {
            lua_pop(L, 1);
        }

        lua_getfield(L, t, "page");
        if (!lua_isnil(L, -1)) {
            if (!lua_isfunction(L, -1)) return luaL_error(L, "'page' must be a function");
            args->page_ref = luaL_ref(L, LUA_REGISTRYINDEX);
        } else {
            lua_pop(L, 1);
        }

        lua_getfield(L, t, "comments");
        if (!lua_isnil(L, -1)) {
            if (!lua_isfunction(L, -1)) return luaL_error(L, "'comments' must be a function");
            args->comments_ref = luaL_ref(L, LUA_REGISTRYINDEX);
        } else {
            lua_pop(L, 1);
        }

        lua_getfield(L, t, "initialize");
        if (!lua_isnil(L, -1)) {
            if (!lua_isfunction(L, -1)) return luaL_error(L, "'initialize' must be a function");
            args->initialize_ref = luaL_ref(L, LUA_REGISTRYINDEX);
        } else {
            lua_pop(L, 1);
        }

        args->netrc_machine = opt_string_field(L, t, "netrc_machine");
        if (args->netrc_machine && !valid_netrc_machine(*args->netrc_machine)) {
            return luaL_error(L, "'netrc_machine' must be letters, digits, '.', '-' and '_', not starting with '-' or '_'");
        }
        lua_getfield(L, t, "login");
        if (!lua_isnil(L, -1)) {
            if (!lua_isfunction(L, -1)) return luaL_error(L, "'login' must be a function");
            if (!args->netrc_machine) return luaL_error(L, "'login' needs a 'netrc_machine'");
            args->login_ref = luaL_ref(L, LUA_REGISTRYINDEX);
        } else {
            lua_pop(L, 1);
        }
    } catch (const std::bad_alloc &) {
        return fail(L, MMRL_ERR_OUT_OF_MEMORY, "out of memory");
    }
    return 0;
}

/* Calls a registered function with string arguments (or nil for an empty optional) and reads its result. */
struct RunArgs {
    int function_ref;
    std::vector<std::optional<std::string>> strings;
    std::optional<lua_Integer> integer; /* Pushed after the strings when set. */
    Extraction extraction;
    bool found = false;
};

int protected_run(lua_State *L) {
    auto *args = static_cast<RunArgs *>(lua_touserdata(L, 1));
    try {
        lua_rawgeti(L, LUA_REGISTRYINDEX, args->function_ref);
        int nargs = 0;
        for (const auto &s : args->strings) {
            if (s) lua_pushlstring(L, s->data(), s->size());
            else lua_pushnil(L);
            ++nargs;
        }
        if (args->integer) {
            lua_pushinteger(L, *args->integer);
            ++nargs;
        }
        lua_call(L, nargs, 1);
        if (lua_isnil(L, -1)) return 0;
        runtime_of(L)->failure = MMRL_ERR_INVALID_RESULT;
        read_extraction(L, args->extraction);
        runtime_of(L)->failure = MMRL_OK;
        args->found = true;
    } catch (const std::bad_alloc &) {
        return fail(L, MMRL_ERR_OUT_OF_MEMORY, "out of memory");
    }
    return 0;
}

/* Calls the adapter's comments function with the video's URL and id. */
struct CommentsArgs {
    int function_ref;
    std::string url;
    std::string id;
    std::optional<Value> comments;
};

int protected_comments(lua_State *L) {
    auto *args = static_cast<CommentsArgs *>(lua_touserdata(L, 1));
    try {
        lua_rawgeti(L, LUA_REGISTRYINDEX, args->function_ref);
        lua_pushlstring(L, args->url.data(), args->url.size());
        lua_pushlstring(L, args->id.data(), args->id.size());
        lua_call(L, 2, 1);
        if (lua_isnil(L, -1)) return 0;
        runtime_of(L)->failure = MMRL_ERR_INVALID_RESULT;
        args->comments = read_comment_list(L);
        runtime_of(L)->failure = MMRL_OK;
    } catch (const std::bad_alloc &) {
        return fail(L, MMRL_ERR_OUT_OF_MEMORY, "out of memory");
    }
    return 0;
}

/* Calls the adapter's login function with the username and password (nil when not known). */
struct LoginArgs {
    int function_ref;
    std::optional<std::string> username, password, url;
};

/* Calls the adapter's initialize function with the URL about to be discovered (in username). */
int protected_initialize(lua_State *L) {
    auto *args = static_cast<LoginArgs *>(lua_touserdata(L, 1));
    lua_rawgeti(L, LUA_REGISTRYINDEX, args->function_ref);
    lua_pushlstring(L, args->username->data(), args->username->size());
    lua_call(L, 1, 0);
    return 0;
}

int protected_login(lua_State *L) {
    auto *args = static_cast<LoginArgs *>(lua_touserdata(L, 1));
    lua_rawgeti(L, LUA_REGISTRYINDEX, args->function_ref);
    for (const auto *s : {&args->username, &args->password, &args->url}) {
        if (*s) lua_pushlstring(L, (*s)->data(), (*s)->size());
        else lua_pushnil(L);
    }
    lua_call(L, 3, 0);
    return 0;
}

}  // namespace

Adapter::Adapter(const SourceFile &file, const Limits &limits, bool builtin_generic)
    : file_name_(file.name), limits_(limits) {
    load(file, builtin_generic, nullptr);
}

Adapter::Adapter(const SourceFile &file, const Limits &limits, const std::string &variant)
    : file_name_(file.name), limits_(limits) {
    load(file, false, &variant);
}

void Adapter::load(const SourceFile &file, bool builtin_generic, const std::string *variant) {
    runtime_.memory_limit = limits_.memory_bytes;
    runtime_.adapter = this;
    L_ = lua_newstate(limited_alloc, &runtime_);
    if (!L_) throw Error(MMRL_ERR_OUT_OF_MEMORY, "cannot create a Lua state for " + file.name);
    *static_cast<Runtime **>(lua_getextraspace(L_)) = &runtime_;

    LoadArgs args;
    args.file = &file;
    args.builtin_generic = builtin_generic;
    args.variant = variant;
    try {
        call(protected_load, &args);
    } catch (...) {
        lua_close(L_);
        L_ = nullptr;
        throw;
    }
    name_ = std::move(args.name);
    key_ = std::move(args.key);
    hosts_ = std::move(args.hosts);
    schemes_ = std::move(args.schemes);
    urls_ = std::move(args.urls);
    search_prefix_ = std::move(args.search_prefix);
    extract_ref_ = args.extract_ref;
    search_ref_ = args.search_ref;
    page_ref_ = args.page_ref;
    has_page_ = page_ref_ != LUA_NOREF;
    comments_ref_ = args.comments_ref;
    netrc_machine_ = std::move(args.netrc_machine);
    login_ref_ = args.login_ref;
    initialize_ref_ = args.initialize_ref;
    variants_ = std::move(args.variants);
}

Adapter::~Adapter() {
    if (L_) lua_close(L_);
}

bool Adapter::handles(std::string_view host) const {
    for (const std::string &pattern : hosts_) {
        if (host_matches(pattern, host)) return true;
    }
    return false;
}

bool Adapter::claims_scheme(std::string_view scheme) const {
    for (const std::string &s : schemes_) {
        if (s == scheme) return true;
    }
    return false;
}

bool Adapter::handles(std::string_view url, std::string_view host) const {
    if (host.empty() && !schemes_.empty()) {
        std::optional<Url> app = parse_app_url(url);
        if (!app || !claims_scheme(app->scheme)) return false;
    } else if (!handles(host)) {
        return false;
    }
    if (urls_.empty()) return true;
    regex::Text text = regex::Text::from_utf8(url);
    for (const regex::Pattern &pattern : urls_) {
        try {
            if (pattern.exec(text, 0, regex::Pattern::Mode::kMatch)) return true;
        } catch (const regex::TooSlow &) {
            /* Counts as no match. */
        }
    }
    return false;
}

std::optional<std::string> Adapter::temp_id(std::string_view url) const {
    regex::Text text = regex::Text::from_utf8(url);
    for (const regex::Pattern &pattern : urls_) {
        std::optional<regex::Pattern::Match> m;
        try {
            m = pattern.exec(text, 0, regex::Pattern::Mode::kMatch);
        } catch (const regex::TooSlow &) {
            continue; /* Counts as no match. */
        }
        if (!m) continue;
        std::optional<std::size_t> g = pattern.group_index("id");
        if (!g || !m->matched(*g)) return std::nullopt;
        return regex::to_utf8(std::u32string_view(text.chars).substr(m->start(*g), m->end(*g) - m->start(*g)));
    }
    return std::nullopt;
}

void Adapter::call(int (*fn)(lua_State *), void *args) {
    runtime_.memory_exceeded = false;
    runtime_.instructions_exceeded = false;
    runtime_.instructions_used = 0;
    runtime_.instruction_budget = limits_.instructions;
    runtime_.failure = MMRL_OK;
    runtime_.expected_error.reset();
    runtime_.expected_bare = false;
    lua_settop(L_, 0);
    lua_sethook(L_, count_hook, LUA_MASKCOUNT, kHookInterval);

    lua_pushcfunction(L_, fn);
    lua_pushlightuserdata(L_, args);
    int status = lua_pcall(L_, 1, 0, 0);

    lua_sethook(L_, nullptr, 0, 0);
    std::string message;
    if (status != LUA_OK) {
        const char *s = lua_tostring(L_, -1);
        message = s ? s : "error object is not a string";
    }
    lua_settop(L_, 0);

    const std::string &who = name_.empty() ? file_name_ : name_;
    if (runtime_.memory_exceeded || runtime_.instructions_exceeded) {
        bool memory = runtime_.memory_exceeded;
        lua_gc(L_, LUA_GCCOLLECT);
        runtime_.memory_exceeded = false;
        throw Error(MMRL_ERR_LIMIT, "adapter " + who + (memory ? " exceeded its memory limit" : " exceeded its instruction limit"));
    }
    if (status == LUA_OK) return;

    mmrl_status code = runtime_.failure;
    if (code == MMRL_OK) code = status == LUA_ERRMEM ? MMRL_ERR_OUT_OF_MEMORY : MMRL_ERR_ADAPTER;
    /* mmrl.fail: the site's own message, shown as is. */
    if (runtime_.expected_error && message == *runtime_.expected_error) throw Error(code, message, runtime_.expected_bare);
    throw Error(code, "adapter " + who + ": " + message);
}

std::optional<Extraction> Adapter::run(int function_ref, std::vector<std::optional<std::string>> strings,
                                        std::optional<long long> integer, DiscoverContext &context) {
    struct ContextGuard {
        Runtime &rt;
        ~ContextGuard() { rt.context = nullptr; }
    } guard{runtime_};
    runtime_.context = &context;

    RunArgs args;
    args.function_ref = function_ref;
    args.strings = std::move(strings);
    if (integer) args.integer = static_cast<lua_Integer>(*integer);
    call(protected_run, &args);
    if (!args.found) return std::nullopt;
    return std::move(args.extraction);
}

std::optional<Extraction> Adapter::extract(const std::string &url, DiscoverContext &context) {
    return run(extract_ref_, {url}, std::nullopt, context);
}

std::optional<Extraction> Adapter::search(const std::string &query, std::optional<long long> limit, DiscoverContext &context) {
    if (search_ref_ == LUA_NOREF) throw Error(MMRL_ERR_INTERNAL, "adapter " + name_ + " has no search function");
    return run(search_ref_, {query}, limit, context);
}

std::optional<Extraction> Adapter::page(const std::string &token, DiscoverContext &context) {
    if (page_ref_ == LUA_NOREF) throw Error(MMRL_ERR_INTERNAL, "adapter " + name_ + " has no page function");
    try {
        return run(page_ref_, {token}, std::nullopt, context);
    } catch (const Error &e) {
        /* yt-dlp reads further pages from the extractor's generator, outside its extract(), which is what puts
           "[name] " in front of an error: an error on a page reaches the user without it. */
        const std::string prefix = "[" + name_ + "] ";
        std::string message = e.what();
        if (message.compare(0, prefix.size(), prefix) != 0) throw;
        throw Error(e.status(), message.substr(prefix.size()), true);
    }
}

std::optional<Value> Adapter::comments(const std::string &url, const std::string &id, DiscoverContext &context) {
    if (comments_ref_ == LUA_NOREF) throw Error(MMRL_ERR_INTERNAL, "adapter " + name_ + " has no comments function");
    struct ContextGuard {
        Runtime &rt;
        ~ContextGuard() { rt.context = nullptr; }
    } guard{runtime_};
    runtime_.context = &context;
    CommentsArgs args;
    args.function_ref = comments_ref_;
    args.url = url;
    args.id = id;
    call(protected_comments, &args);
    return std::move(args.comments);
}

void Adapter::initialize(DiscoverContext &context, const std::string &url, bool new_extraction) {
    std::lock_guard<std::mutex> lock(init_mu_);
    /* yt-dlp's initialize starts each extraction with no messages printed. A further page belongs to the same
       extraction (yt-dlp reads it from the extractor's generator), so what was printed once stays printed. */
    if (new_extraction) runtime_.printed_once.clear();
    if (ready_) return;
    static const LoginSettings none;
    const LoginSettings &settings = context.login ? *context.login : none;
    if (netrc_machine_) {
        /* supports_login: sign in only if there is a login function to do it. */
        if (login_ref_ != LUA_NOREF) {
            LoginInfo info = login_info(settings, netrc_machine_, name_, context.log);
            if (info.username && !info.username->empty()) {
                struct ContextGuard {
                    Runtime &rt;
                    ~ContextGuard() { rt.context = nullptr; }
                } guard{runtime_};
                runtime_.context = &context;
                LoginArgs args{login_ref_, info.username, info.password, url};
                call(protected_login, &args);
            }
        }
    } else if (settings.username && !settings.username->empty()) {
        context.log(MMRL_LOG_WARNING, "[" + name_ + "] Login with password is not supported for this website. " +
                                          login_hint("cookies", netrc_machine_));
    }
    if (initialize_ref_ != LUA_NOREF) {
        /* The adapter's initialize(url), yt-dlp's _real_initialize: once per instance, after the login. If it
           fails, the next discovery runs it again. */
        struct ContextGuard {
            Runtime &rt;
            ~ContextGuard() { rt.context = nullptr; }
        } guard{runtime_};
        runtime_.context = &context;
        LoginArgs args{initialize_ref_, url, std::nullopt, std::nullopt};
        call(protected_initialize, &args);
    }
    ready_ = true;
}

const Adapter *find_adapter(const std::vector<std::unique_ptr<Adapter>> &adapters, std::string_view url, std::string_view host) {
    for (const auto &adapter : adapters) {
        if (adapter->handles(url, host)) return adapter.get();
    }
    return nullptr;
}


std::optional<Url> parse_target_url(const std::vector<std::unique_ptr<Adapter>> &adapters, std::string_view text) {
    if (std::optional<Url> url = parse_media_url(text)) return url;
    std::optional<Url> app = parse_app_url(text);
    if (!app) return std::nullopt;
    for (const auto &adapter : adapters) {
        if (adapter->claims_scheme(app->scheme)) return app;
    }
    return std::nullopt;
}

std::optional<Url> parse_result_url(lua_State *L, std::string_view text) {
    if (std::optional<Url> url = parse_media_url(text)) return url;
    DiscoverContext *ctx = runtime_of(L)->context;
    if (!ctx || !ctx->adapters) return std::nullopt;
    return parse_target_url(*ctx->adapters, text);
}

int lua_keys_in_order(lua_State *L) { return keys_of(L); }

bool lua_has_key_order(lua_State *L, int idx) {
    idx = lua_absindex(L, idx);
    push_key_orders(L);
    lua_pushvalue(L, idx);
    const bool has = lua_rawget(L, -2) == LUA_TTABLE;
    lua_pop(L, 2);
    return has;
}

}  // namespace mmrl
