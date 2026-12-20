/*
 * Format sorting, following yt-dlp's FormatSorter: the same fields, the same
 * defaults and the same handling of limits ("res:720"), closeness
 * ("filesize~50M") and reversal ("+size").
 */
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <map>
#include <optional>
#include <regex>
#include <string>
#include <vector>

#include "format_select.hpp"
#include "internal.hpp"

namespace mmrl {
namespace {

/* A format field's value as the sorter sees it: Python's None, a number or a string. */
struct Val {
    enum Kind { None, Num, Str } kind = None;
    double num = 0;
    std::string str;
    static Val none() { return Val{}; }
    static Val number(double n) {
        Val v;
        v.kind = Num;
        v.num = n;
        return v;
    }
    static Val string(std::string s) {
        Val v;
        v.kind = Str;
        v.str = std::move(s);
        return v;
    }
};

Val get(const Value &format, const std::string &key) {
    const Value *v = format.find(key);
    if (!v) return Val::none();
    switch (v->type()) {
        case Value::Type::Int:
        case Value::Type::Double: return Val::number(v->as_double());
        case Value::Type::Bool: return Val::number(v->as_bool() ? 1 : 0);
        case Value::Type::String: return Val::string(v->as_string());
        default: return Val::none();
    }
}

bool truthy(const Val &v) {
    return (v.kind == Val::Num && v.num != 0) || (v.kind == Val::Str && !v.str.empty());
}

std::string lower(std::string s) {
    for (char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

/* Python's float() on a string: a decimal number with optional sign and exponent. */
std::optional<double> parse_float(const std::string &text) {
    std::size_t b = text.find_first_not_of(" \t\r\n");
    std::size_t e = text.find_last_not_of(" \t\r\n");
    if (b == std::string::npos) return std::nullopt;
    std::string s = text.substr(b, e - b + 1);
    bool digit = false;
    for (char c : s) {
        if (std::isdigit(static_cast<unsigned char>(c))) digit = true;
        else if (c != '.' && c != '+' && c != '-' && c != 'e' && c != 'E') return std::nullopt;
    }
    if (!digit) return std::nullopt;
    char *end = nullptr;
    double d = std::strtod(s.c_str(), &end);
    if (end != s.c_str() + s.size() || !std::isfinite(d)) return std::nullopt;
    return d;
}

std::optional<double> float_or_none(const Val &v, std::optional<double> fallback) {
    if (v.kind == Val::Num) return v.num;
    if (v.kind == Val::Str) {
        if (auto d = parse_float(v.str)) return d;
    }
    return fallback;
}

bool is_numeric(const std::string &s) {
    return !s.empty() && std::all_of(s.begin(), s.end(), [](char c) { return std::isdigit(static_cast<unsigned char>(c)) != 0; });
}

/* yt-dlp's parse_bytes: "50", "1.5M", "2g" (powers of 1024). */
std::optional<double> parse_bytes(const std::string &s) {
    static const std::regex re("^(\\d+(?:\\.\\d+)?)([kMGTPEZYkmgtpezy]?)$");
    std::smatch m;
    if (!std::regex_match(s, m, re)) return std::nullopt;
    double number = std::strtod(m[1].str().c_str(), nullptr);
    static const std::string units = "bkmgtpezy";
    std::string unit = lower(m[2].str());
    std::size_t power = unit.empty() ? 0 : units.find(unit[0]);
    return std::round(number * std::pow(1024.0, static_cast<double>(power)));
}

enum class Type { Field, Extractor, Boolean, Ordered, Multiple, Combined, Alias };
enum class Convert { FloatString, FloatNone, Bytes, Order, String };
enum class Combine { None, AudOrVid, FirstTruthy, MinTruthy };

struct OrderItem {
    bool is_none = false; /* Python's None in the order list. */
    std::string text;
    std::optional<std::regex> re;
};

struct Setting {
    Type type = Type::Field;
    std::vector<std::string> fields; /* Format keys; for Combined, sort fields; for Alias, the target. */
    Convert convert = Convert::FloatString;
    std::optional<double> fallback;
    bool regex = false;
    std::vector<OrderItem> order, order_free;
    std::optional<double> max;
    bool forced = false, priority = false;
    Combine combine = Combine::None;
    /* Set by a sort item. */
    bool reverse = false, closest = false;
    Val limit;
    std::optional<std::string> limit_text;
};

std::vector<OrderItem> make_order(std::initializer_list<const char *> items, bool regex) {
    std::vector<OrderItem> out;
    for (const char *item : items) {
        OrderItem o;
        if (!item) {
            o.is_none = true;
        } else {
            o.text = item;
            if (regex && *item) o.re.emplace(item, std::regex::ECMAScript | std::regex::optimize);
        }
        out.push_back(std::move(o));
    }
    return out;
}

Setting field(std::string key, Convert convert = Convert::FloatString, std::optional<double> fallback = std::nullopt) {
    Setting s;
    s.fields = {std::move(key)};
    s.convert = convert;
    s.fallback = fallback;
    return s;
}

Setting ordered(std::string key, bool regex, std::initializer_list<const char *> order,
                std::initializer_list<const char *> order_free = {}) {
    Setting s;
    s.type = Type::Ordered;
    s.fields = {std::move(key)};
    s.convert = Convert::Order;
    s.regex = regex;
    s.order = make_order(order, regex);
    s.order_free = make_order(order_free, regex);
    return s;
}

Setting multiple(std::vector<std::string> keys, Combine combine, Convert convert = Convert::FloatString) {
    Setting s;
    s.type = Type::Multiple;
    s.fields = std::move(keys);
    s.combine = combine;
    s.convert = convert;
    return s;
}

Setting alias(std::string target) {
    Setting s;
    s.type = Type::Alias;
    s.fields = {std::move(target)};
    return s;
}

const std::map<std::string, Setting> &base_settings() {
    static const std::map<std::string, Setting> settings = [] {
        std::map<std::string, Setting> m;
        m["vcodec"] = ordered("vcodec", true,
                              {"av0?1", "vp0?9.0?2", "vp0?9", "[hx]265|he?vc?", "[hx]264|avc", "vp0?8", "mp4v|h263", "theora",
                               "", nullptr, "none"});
        m["acodec"] = ordered("acodec", true,
                              {"[af]lac", "wav|aiff", "opus", "vorbis|ogg", "aac", "mp?4a?", "mp3", "ac-?4", "e-?a?c-?3", "ac-?3",
                               "dts", "", nullptr, "none"});
        m["hdr"] = ordered("dynamic_range", true, {"dv", "(hdr)?12", "(hdr)?10\\+", "(hdr)?10", "hlg", "", "sdr", nullptr});
        m["proto"] = ordered("protocol", true,
                             {"(ht|f)tps", "(ht|f)tp$", "m3u8.*", ".*dash", "websocket_frag", "rtmpe?", "", "mms|rtsp", "ws|websocket", "f4"});
        m["vext"] = ordered("video_ext", false, {"mp4", "mov", "webm", "flv", "", "none"}, {"webm", "mp4", "mov", "flv", "", "none"});
        m["aext"] = ordered("audio_ext", true, {"m4a", "aac", "mp3", "ogg", "opus", "web[am]", "", "none"},
                            {"ogg", "opus", "web[am]", "mp3", "m4a", "aac", "", "none"});

        Setting hidden;
        hidden.type = Type::Extractor;
        hidden.fields = {"preference"};
        hidden.max = -1000;
        hidden.forced = true;
        m["hidden"] = hidden;
        Setting aud_or_vid = multiple({"vcodec", "acodec"}, Combine::AudOrVid);
        aud_or_vid.forced = true;
        m["aud_or_vid"] = aud_or_vid;
        Setting ie_pref;
        ie_pref.type = Type::Extractor;
        ie_pref.fields = {"preference"};
        ie_pref.priority = true;
        m["ie_pref"] = ie_pref;
        Setting hasvid;
        hasvid.type = Type::Boolean;
        hasvid.fields = {"vcodec"};
        hasvid.priority = true;
        m["hasvid"] = hasvid;
        Setting hasaud;
        hasaud.type = Type::Boolean;
        hasaud.fields = {"acodec"};
        m["hasaud"] = hasaud;

        m["lang"] = field("language_preference", Convert::FloatString, -1);
        m["quality"] = field("quality", Convert::FloatString, -1);
        m["filesize"] = field("filesize", Convert::Bytes);
        m["fs_approx"] = field("filesize_approx", Convert::Bytes);
        m["id"] = field("format_id", Convert::String);
        m["height"] = field("height", Convert::FloatNone);
        m["width"] = field("width", Convert::FloatNone);
        m["fps"] = field("fps", Convert::FloatNone);
        m["channels"] = field("audio_channels", Convert::FloatNone);
        m["tbr"] = field("tbr", Convert::FloatNone);
        m["vbr"] = field("vbr", Convert::FloatNone);
        m["abr"] = field("abr", Convert::FloatNone);
        m["asr"] = field("asr", Convert::FloatNone);
        m["source"] = field("source_preference", Convert::FloatString, -1);

        Setting codec;
        codec.type = Type::Combined;
        codec.fields = {"vcodec", "acodec"};
        m["codec"] = codec;
        Setting ext;
        ext.type = Type::Combined;
        ext.fields = {"vext", "aext"};
        m["ext"] = ext;
        m["br"] = multiple({"tbr", "vbr", "abr"}, Combine::FirstTruthy, Convert::FloatNone);
        m["size"] = multiple({"filesize", "filesize_approx"}, Combine::FirstTruthy, Convert::Bytes);
        m["res"] = multiple({"height", "width"}, Combine::MinTruthy);

        /* yt-dlp's field names and older spellings. */
        const char *const aliases[][2] = {
            {"format_id", "id"},          {"preference", "ie_pref"},     {"language_preference", "lang"},
            {"source_preference", "source"}, {"protocol", "proto"},       {"filesize_approx", "fs_approx"},
            {"audio_channels", "channels"}, {"dimension", "res"},         {"resolution", "res"},
            {"extension", "ext"},          {"bitrate", "br"},            {"total_bitrate", "tbr"},
            {"video_bitrate", "vbr"},      {"audio_bitrate", "abr"},     {"framerate", "fps"},
            {"filesize_estimate", "size"}, {"samplerate", "asr"},        {"video_ext", "vext"},
            {"audio_ext", "aext"},         {"video_codec", "vcodec"},    {"audio_codec", "acodec"},
            {"video", "hasvid"},           {"has_video", "hasvid"},      {"audio", "hasaud"},
            {"has_audio", "hasaud"},       {"extractor", "ie_pref"},     {"extractor_preference", "ie_pref"},
        };
        for (const auto &a : aliases) m[a[0]] = alias(a[1]);
        return m;
    }();
    return settings;
}

const char *const kDefaultOrder[] = {"hidden", "aud_or_vid", "hasvid", "ie_pref", "lang", "quality", "res", "fps", "hdr:12",
                                     "vcodec", "channels", "acodec", "size", "br", "asr", "proto", "ext", "hasaud", "source", "id"};

/* One element of a sort key, compared like the Python tuples yt-dlp builds. */
struct KeyPart {
    int tag = 0;
    bool is_str = false;
    double a = 0;
    std::string s;
    double b = 0;
};

int compare(const KeyPart &x, const KeyPart &y) {
    if (x.tag != y.tag) return x.tag < y.tag ? -1 : 1;
    if (x.is_str || y.is_str) {
        int c = x.s.compare(y.s);
        if (c != 0) return c < 0 ? -1 : 1;
    } else if (x.a != y.a) {
        return x.a < y.a ? -1 : 1;
    }
    if (x.b != y.b) return x.b < y.b ? -1 : 1;
    return 0;
}

class Sorter {
public:
    explicit Sorter(const SortOptions &options) : settings_(base_settings()), prefer_free_(options.prefer_free) {
        std::vector<std::string> items;
        for (const char *name : kDefaultOrder) {
            auto it = settings_.find(name);
            if (it != settings_.end() && it->second.forced) items.push_back(name);
        }
        if (!options.force) {
            for (const char *name : kDefaultOrder) {
                auto it = settings_.find(name);
                if (it != settings_.end() && it->second.priority) items.push_back(name);
            }
        }
        for (const std::string &item : options.fields) items.push_back(item);
        for (const std::string &item : options.extractor_fields) items.push_back(item);
        for (const char *name : kDefaultOrder) items.push_back(name);
        for (const std::string &item : items) add(item);
    }

    /* yt-dlp's print_verbose_info, for the "Formats sorted by: ..." line. */
    std::string describe() const {
        std::string out;
        for (const std::string &name : order_) {
            if (name == "hidden" || name == "aud_or_vid") continue; /* yt-dlp's visible=False fields. */
            const Setting &s = settings_.at(name);
            if (!out.empty()) out += ", ";
            if (s.reverse) out += '+';
            out += name;
            if (s.limit_text) {
                out += s.closest ? '~' : ':';
                out += *s.limit_text + "(" + limit_repr(s) + ")";
            }
        }
        return out;
    }

    std::vector<KeyPart> key(const Value &format) {
        std::vector<KeyPart> out;
        out.reserve(order_.size());
        for (const std::string &name : order_) out.push_back(field_preference(format, settings_.at(name)));
        return out;
    }

private:
    /* The limit as Python's str() shows it: order positions and byte counts are ints, other numbers floats. */
    static std::string limit_repr(const Setting &s) {
        switch (s.limit.kind) {
            case Val::None: return "None";
            case Val::Str: return s.limit.str;
            case Val::Num:
                if (s.convert == Convert::Order || s.convert == Convert::Bytes) {
                    return std::to_string(static_cast<long long>(std::llround(s.limit.num)));
                }
                return python_float(s.limit.num);
        }
        return "None";
    }

    Setting &setting(const std::string &name) {
        auto it = settings_.find(name);
        if (it == settings_.end()) it = settings_.emplace(name, field(name)).first;
        return it->second;
    }

    void add(const std::string &raw) {
        std::size_t b = raw.find_first_not_of(' ');
        if (b == std::string::npos) return;
        std::size_t e = raw.find_last_not_of(' ');
        std::string item = raw.substr(b, e - b + 1);
        std::size_t i = 0;
        bool reverse = item[0] == '+';
        if (reverse) ++i;
        std::size_t start = i;
        while (i < item.size() && (std::isalnum(static_cast<unsigned char>(item[i])) || item[i] == '_')) ++i;
        if (i == start || (i < item.size() && item[i] != '~' && item[i] != ':')) {
            throw Error(MMRL_ERR_INVALID_ARGUMENT, "invalid format sort item \"" + raw + "\"");
        }
        if (item.size() > 256) throw Error(MMRL_ERR_INVALID_ARGUMENT, "format sort item is too long");
        std::string name = lower(item.substr(start, i - start));
        bool has_limit = i < item.size();
        bool closest = has_limit && item[i] == '~';
        std::string limit_text = has_limit ? item.substr(i + 1) : std::string();

        auto known = settings_.find(name);
        if (known != settings_.end() && known->second.type == Type::Alias) name = known->second.fields[0];
        known = settings_.find(name);
        bool combined = known != settings_.end() && known->second.type == Type::Combined;
        std::vector<std::string> fields = combined ? known->second.fields : std::vector<std::string>{name};
        std::vector<std::string> limits;
        if (has_limit && combined) {
            std::size_t pos = 0;
            for (;;) {
                std::size_t colon = limit_text.find(':', pos);
                limits.push_back(limit_text.substr(pos, colon == std::string::npos ? std::string::npos : colon - pos));
                if (colon == std::string::npos) break;
                pos = colon + 1;
            }
        } else if (has_limit) {
            limits.push_back(limit_text);
        }
        for (std::size_t f = 0; f < fields.size(); ++f) {
            std::optional<std::string> limit;
            if (f < limits.size()) limit = limits[f];
            else if (has_limit && !combined) limit = limits[0];
            add_item(fields[f], reverse, closest, limit);
        }
    }

    void add_item(const std::string &raw_name, bool reverse, bool closest, const std::optional<std::string> &limit_text) {
        std::string name = lower(raw_name);
        if (std::find(order_.begin(), order_.end(), name) != order_.end()) return;
        order_.push_back(name);
        Setting &s = setting(name);
        Val limit = limit_text ? resolve(s, Val::string(*limit_text), false) : Val::none();
        s.reverse = reverse;
        s.closest = limit.kind != Val::None && closest;
        s.limit = limit;
        s.limit_text = limit_text;
    }

    double order_position(const Setting &s, const Val &value) const {
        const std::vector<OrderItem> &list = prefer_free_ && !s.order_free.empty() ? s.order_free : s.order;
        double n = static_cast<double>(list.size());
        double empty_pos = n + 1;
        for (std::size_t i = 0; i < list.size(); ++i) {
            if (!list[i].is_none && list[i].text.empty()) {
                empty_pos = static_cast<double>(i);
                break;
            }
        }
        if (s.regex && value.kind != Val::None) {
            for (std::size_t i = 0; i < list.size(); ++i) {
                if (list[i].re && std::regex_search(value.str, *list[i].re, std::regex_constants::match_continuous)) {
                    return n - static_cast<double>(i);
                }
            }
            return n - empty_pos;
        }
        for (std::size_t i = 0; i < list.size(); ++i) {
            bool match = value.kind == Val::None ? list[i].is_none : (!list[i].is_none && list[i].text == value.str);
            if (match) return n - static_cast<double>(i);
        }
        return n - empty_pos;
    }

    /* yt-dlp's _resolve_field_value. */
    Val resolve(Setting &s, Val value, bool convert_none) {
        if (value.kind == Val::None) {
            if (!convert_none) return value;
        } else if (value.kind == Val::Str) {
            value.str = lower(value.str);
        }
        switch (s.convert) {
            case Convert::String: return value;
            case Convert::FloatNone: {
                auto d = float_or_none(value, std::nullopt);
                return d ? Val::number(*d) : Val::none();
            }
            case Convert::Bytes: {
                if (value.kind == Val::Num) return value;
                auto d = value.kind == Val::Str ? parse_bytes(value.str) : std::nullopt;
                return d ? Val::number(*d) : Val::none();
            }
            case Convert::Order:
                if (value.kind == Val::Num) value = Val::string(std::to_string(static_cast<long long>(value.num)));
                return Val::number(order_position(s, value));
            case Convert::FloatString:
                if (value.kind == Val::Num) return value;
                if (value.kind == Val::Str && is_numeric(value.str)) return Val::number(std::strtod(value.str.c_str(), nullptr));
                s.convert = Convert::String; /* As yt-dlp does: the field is compared as text from now on. */
                return value;
        }
        return value;
    }

    KeyPart field_preference(const Value &format, Setting &s) {
        Type type = s.type;
        Val value;
        if (type == Type::Multiple) {
            type = Type::Field;
            std::vector<Val> parts;
            for (const std::string &key : s.fields) parts.push_back(get(format, key));
            switch (s.combine) {
                case Combine::AudOrVid: {
                    bool any = std::any_of(parts.begin(), parts.end(), [](const Val &v) { return !(v.kind == Val::Str && v.str == "none"); });
                    value = Val::number(any ? 1 : 0);
                    break;
                }
                case Combine::FirstTruthy:
                    for (const Val &v : parts) {
                        if (truthy(v)) {
                            value = v;
                            break;
                        }
                    }
                    break;
                case Combine::MinTruthy: {
                    std::optional<double> lowest;
                    for (const Val &v : parts) {
                        if (truthy(v) && v.kind == Val::Num && (!lowest || v.num < *lowest)) lowest = v.num;
                    }
                    value = Val::number(lowest ? *lowest : 0);
                    break;
                }
                case Combine::None: break;
            }
        } else {
            value = get(format, s.fields[0]);
        }
        return from_value(s, type, value);
    }

    /* yt-dlp's _calculate_field_preference_from_value. */
    KeyPart from_value(Setting &s, Type type, Val value) {
        if (type == Type::Extractor) {
            if (value.kind != Val::Num || (s.max && value.num >= *s.max)) value = Val::number(-1);
        } else if (type == Type::Boolean) {
            value = Val::number(value.kind == Val::Str && value.str == "none" ? -1 : 0);
        } else if (type == Type::Ordered) {
            value = resolve(s, value, true);
        }
        std::optional<double> num = float_or_none(value, s.fallback);
        bool is_num = s.convert != Convert::String && num.has_value();
        if (is_num) value = Val::number(*num);

        KeyPart k;
        if (value.kind == Val::None) {
            k.tag = -10;
            return k;
        }
        if (!is_num) {
            k.tag = 1;
            k.is_str = true;
            k.s = value.kind == Val::Str ? value.str : std::to_string(value.num);
            return k;
        }
        double v = value.num;
        bool has_limit = s.limit.kind == Val::Num;
        double limit = has_limit ? s.limit.num : 0;
        if (s.closest && has_limit) {
            k.a = -std::fabs(v - limit);
            k.b = s.reverse ? v - limit : limit - v;
        } else if (!s.reverse && (!has_limit || v <= limit)) {
            k.a = v;
        } else if (!has_limit || (s.reverse && v == limit) || v > limit) {
            k.a = -v;
        } else {
            k.tag = -1;
            k.a = v;
        }
        return k;
    }

    std::map<std::string, Setting> settings_;
    std::vector<std::string> order_;
    bool prefer_free_;
};

}  // namespace

std::vector<std::string> split_sort_string(const std::string &sort) {
    std::vector<std::string> out;
    std::size_t pos = 0;
    for (;;) {
        std::size_t comma = sort.find(',', pos);
        out.push_back(sort.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos));
        if (comma == std::string::npos) break;
        pos = comma + 1;
    }
    return out;
}

void prepare_format(Value &format) {
    auto str = [&](const char *key) -> std::optional<std::string> {
        const Value *v = format.find(key);
        if (v && v->is_string()) return v->as_string();
        return std::nullopt;
    };
    auto num = [&](const char *key) -> std::optional<double> {
        const Value *v = format.find(key);
        if (v && v->is_number()) return v->as_double();
        return std::nullopt;
    };
    std::string ext = str("ext").value_or("");
    /* process_video_result names the codec after an audio-only container when the site gave none. */
    if (const Value *ac = format.find("acodec"); (!ac || ac->is_null()) &&
        (ext == "aac" || ext == "opus" || ext == "mp3" || ext == "flac" || ext == "vorbis")) {
        format.set("acodec", Value::string(ext));
    }
    std::optional<std::string> vcodec = str("vcodec"), acodec = str("acodec");
    bool no_video = vcodec && *vcodec == "none";
    bool no_audio = acodec && *acodec == "none";
    if (no_video) {
        format.set("audio_ext", Value::string(no_audio ? "none" : ext));
        format.set("video_ext", Value::string("none"));
    } else {
        format.set("video_ext", Value::string(ext));
        format.set("audio_ext", Value::string("none"));
    }
    if (!format.find("preference") && ext == "flv") {
        static const std::regex hevc("[hx]265|he?vc?");
        if (std::regex_search(vcodec.value_or(""), hevc, std::regex_constants::match_continuous)) {
            format.set("preference", Value::integer(-100));
        }
    }
    /* process_video_result fills aspect_ratio after the sorter's fields, None when it can't tell. */
    if (const Value *ar = format.find("aspect_ratio"); !ar || ar->is_null()) {
        auto w = num("width"), h = num("height");
        format.set("aspect_ratio", w && h && *h != 0 ? Value::number(std::round(100.0 * *w / *h) / 100.0) : Value());
    }
    if (no_video) format.set("vbr", Value::integer(0));
    if (no_audio) format.set("abr", Value::integer(0));
    auto set_or_erase = [&](const char *key, std::optional<double> value) {
        /* yt-dlp writes None when it can't tell. */
        format.set(key, value && *value != 0 ? Value::number(*value) : Value());
    };
    if (!num("vbr").value_or(0) && !no_video) {
        auto tbr = num("tbr"), abr = num("abr");
        set_or_erase("vbr", tbr && abr ? std::optional<double>(*tbr - *abr) : std::nullopt);
    }
    if (!num("abr").value_or(0) && !no_audio) {
        auto tbr = num("tbr"), vbr = num("vbr");
        set_or_erase("abr", tbr && vbr ? std::optional<double>(*tbr - *vbr) : std::nullopt);
    }
    if (!num("tbr").value_or(0)) {
        auto vbr = num("vbr"), abr = num("abr");
        set_or_erase("tbr", vbr && abr ? std::optional<double>(*vbr + *abr) : std::nullopt);
    }
}

std::vector<std::string> sort_debug_lines(const SortOptions &options) {
    std::vector<std::string> out;
    auto joined = [](const std::vector<std::string> &items) {
        std::string text;
        for (const std::string &item : items) text += (text.empty() ? "" : ", ") + item;
        return text;
    };
    if (!options.fields.empty()) out.push_back("Sort order given by user: " + joined(options.fields));
    if (!options.extractor_fields.empty()) out.push_back("Sort order given by extractor: " + joined(options.extractor_fields));
    out.push_back("Formats sorted by: " + Sorter(options).describe());
    return out;
}

void sort_formats(std::vector<FormatEntry> &formats, const SortOptions &options) {
    Sorter sorter(options);
    std::vector<std::pair<std::vector<KeyPart>, FormatEntry>> keyed;
    keyed.reserve(formats.size());
    for (FormatEntry &f : formats) {
        prepare_format(f.format);
        keyed.emplace_back(sorter.key(f.format), std::move(f));
    }
    std::stable_sort(keyed.begin(), keyed.end(), [](const auto &x, const auto &y) {
        for (std::size_t i = 0; i < x.first.size() && i < y.first.size(); ++i) {
            int c = compare(x.first[i], y.first[i]);
            if (c != 0) return c < 0;
        }
        return false;
    });
    for (std::size_t i = 0; i < formats.size(); ++i) formats[i] = std::move(keyed[i].second);
}

}  // namespace mmrl
