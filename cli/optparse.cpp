#include "optparse.hpp"

#include "internal.hpp"
#include "outtmpl.hpp"
#include "pyregex.hpp"

#include <algorithm>
#include <cmath>
#include <set>
#include <stdexcept>

namespace mmrl::cli {

namespace {

/* Raised inside a parse; parse_known keeps unknown options, parse reports them. */
struct BadOption {
    std::string opt;
    std::vector<std::string> possibilities; /* Empty: no such option. */
    std::string text() const {
        if (possibilities.empty()) return "no such option: " + opt;
        std::string list;
        for (const std::string &p : possibilities) list += (list.empty() ? "" : ", ") + p;
        return "ambiguous option: " + opt + " (" + list + "?)";
    }
};
/* A bad value: reported with the usage line. */
struct ValueError {
    std::string msg;
};
/* Any other parse error, already formatted. */
struct Formatted {
    std::string message;
};

std::string repr(const std::string &s) { return python_repr(Value::string(s)); }

std::string strip(const std::string &s) {
    std::size_t b = 0, e = s.size();
    auto sp = [](char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v'; };
    while (b < e && sp(s[b])) ++b;
    while (e > b && sp(s[e - 1])) --e;
    return s.substr(b, e - b);
}

std::string lower(std::string s) {
    for (char &c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

/* Python's int(s, base), for bases 2, 8, 10 and 16. */
std::optional<long long> python_int_base(const std::string &input, int base) {
    std::string s = strip(input);
    std::size_t i = 0;
    bool neg = false;
    if (i < s.size() && (s[i] == '+' || s[i] == '-')) neg = s[i++] == '-';
    if (i + 1 < s.size() && s[i] == '0') {
        char p = static_cast<char>(s[i + 1] | 0x20);
        if ((base == 16 && p == 'x') || (base == 8 && p == 'o') || (base == 2 && p == 'b')) {
            i += 2;
            if (i < s.size() && s[i] == '_') ++i; /* "0x_1f" */
        }
    }
    if (i >= s.size()) return std::nullopt;
    long long v = 0;
    bool prev_digit = false;
    for (; i < s.size(); ++i) {
        char c = s[i];
        if (c == '_') {
            if (!prev_digit || i + 1 >= s.size()) return std::nullopt;
            prev_digit = false;
            continue;
        }
        int d;
        if (c >= '0' && c <= '9') d = c - '0';
        else if ((c | 0x20) >= 'a' && (c | 0x20) <= 'f') d = (c | 0x20) - 'a' + 10;
        else return std::nullopt;
        if (d >= base) return std::nullopt;
        if (v > (9223372036854775807LL - d) / base) return std::nullopt;
        v = v * base + d;
        prev_digit = true;
    }
    if (!prev_digit) return std::nullopt;
    return neg ? -v : v;
}

/* optparse's _parse_num. */
std::optional<long long> parse_option_int(std::string val) {
    int radix = 10;
    std::string head = lower(val.substr(0, 2));
    if (head == "0x") {
        radix = 16;
    } else if (head == "0b") {
        radix = 2;
        val = val.substr(2);
        if (val.empty()) val = "0";
    } else if (!val.empty() && val[0] == '0') {
        radix = 8;
    }
    return python_int_base(val, radix);
}

/* Length in bytes of the UTF-8 sequence starting with c. */
std::size_t utf8_len(unsigned char c) {
    if (c < 0x80) return 1;
    if ((c & 0xE0) == 0xC0) return 2;
    if ((c & 0xF0) == 0xE0) return 3;
    if ((c & 0xF8) == 0xF0) return 4;
    return 1;
}

bool starts_with(const std::string &s, const std::string &p) { return s.compare(0, p.size(), p) == 0; }

/* Python's str.format for --alias, where every argument is a string. */
struct FormatField {
    std::string literal; /* Text before the field. */
    bool has_field = false;
    std::string name, conversion, spec;
};

std::vector<FormatField> parse_format(const std::string &s) {
    std::vector<FormatField> out;
    FormatField cur;
    std::size_t i = 0;
    while (i < s.size()) {
        char c = s[i];
        if (c == '{') {
            if (i + 1 < s.size() && s[i + 1] == '{') {
                cur.literal += '{';
                i += 2;
                continue;
            }
            /* Find the matching '}', counting nested braces in the spec. */
            std::size_t j = i + 1;
            int depth = 1;
            while (j < s.size()) {
                if (s[j] == '{') ++depth;
                else if (s[j] == '}' && --depth == 0) break;
                ++j;
            }
            if (j >= s.size()) {
                throw ValueError{depth > 1 || s.find('}', i) == std::string::npos ? "expected '}' before end of string"
                                                                               : "expected '}' before end of string"};
            }
            std::string inner = s.substr(i + 1, j - i - 1);
            std::size_t colon = std::string::npos, bang = std::string::npos;
            for (std::size_t k = 0; k < inner.size(); ++k) {
                if (inner[k] == '[') {
                    while (k < inner.size() && inner[k] != ']') ++k;
                    continue;
                }
                if (inner[k] == '!' && bang == std::string::npos && colon == std::string::npos) bang = k;
                if (inner[k] == ':' && colon == std::string::npos) {
                    colon = k;
                    break;
                }
            }
            std::string head = inner.substr(0, colon == std::string::npos ? inner.size() : colon);
            cur.spec = colon == std::string::npos ? "" : inner.substr(colon + 1);
            if (bang != std::string::npos) {
                cur.name = head.substr(0, bang);
                cur.conversion = head.substr(bang + 1);
                if (cur.conversion.size() != 1) {
                    throw ValueError{cur.conversion.empty() ? "end of string while looking for conversion specifier"
                                                            : "expected ':' after conversion specifier"};
                }
            } else {
                cur.name = head;
            }
            cur.has_field = true;
            out.push_back(cur);
            cur = FormatField();
            i = j + 1;
        } else if (c == '}') {
            if (i + 1 < s.size() && s[i + 1] == '}') {
                cur.literal += '}';
                i += 2;
                continue;
            }
            throw ValueError{"Single '}' encountered in format string"};
        } else {
            cur.literal += c;
            ++i;
        }
    }
    if (!cur.literal.empty()) out.push_back(cur);
    return out;
}

/* The number of arguments an alias takes, as yt-dlp counts them. */
int count_format_args(const std::vector<FormatField> &fields) {
    std::set<std::string> distinct;
    for (std::size_t i = 0; i < fields.size(); ++i) {
        if (!fields[i].has_field) continue;
        distinct.insert(fields[i].name.empty() ? "#" + std::to_string(i) : fields[i].name);
    }
    return static_cast<int>(distinct.size());
}

std::string apply_spec(std::string value, const std::string &spec) {
    if (spec.empty()) return value;
    /* [[fill]align][width][.precision][s] */
    std::size_t i = 0;
    char fill = ' ', align = '<';
    auto is_align = [](char c) { return c == '<' || c == '>' || c == '^' || c == '='; };
    if (spec.size() >= 2 && is_align(spec[1])) {
        fill = spec[0];
        align = spec[1];
        i = 2;
    } else if (!spec.empty() && is_align(spec[0])) {
        align = spec[0];
        i = 1;
    }
    if (align == '=') throw ValueError{"'=' alignment not allowed in string format specifier"};
    std::size_t width = 0;
    while (i < spec.size() && spec[i] >= '0' && spec[i] <= '9') width = width * 10 + static_cast<std::size_t>(spec[i++] - '0');
    if (i < spec.size() && spec[i] == '.') {
        ++i;
        std::size_t prec = 0;
        bool any = false;
        while (i < spec.size() && spec[i] >= '0' && spec[i] <= '9') {
            prec = prec * 10 + static_cast<std::size_t>(spec[i++] - '0');
            any = true;
        }
        if (!any) throw ValueError{"Format specifier missing precision"};
        if (value.size() > prec) value = value.substr(0, prec);
    }
    if (i < spec.size() && spec[i] == 's') ++i;
    if (i != spec.size()) {
        throw ValueError{"Unknown format code '" + std::string(1, spec[spec.size() - 1]) + "' for object of type 'str'"};
    }
    if (value.size() < width) {
        std::size_t pad = width - value.size();
        if (align == '<') value += std::string(pad, fill);
        else if (align == '>') value = std::string(pad, fill) + value;
        else value = std::string(pad / 2, fill) + value + std::string(pad - pad / 2, fill);
    }
    return value;
}

std::string format_with(const std::vector<FormatField> &fields, const std::vector<std::string> &args) {
    std::string out;
    int auto_index = 0;
    bool manual = false, automatic = false;
    for (const FormatField &f : fields) {
        out += f.literal;
        if (!f.has_field) continue;
        std::size_t index;
        if (f.name.empty()) {
            if (manual) throw ValueError{"cannot switch from manual field specification to automatic field numbering"};
            automatic = true;
            index = static_cast<std::size_t>(auto_index++);
        } else {
            std::size_t k = 0;
            while (k < f.name.size() && f.name[k] >= '0' && f.name[k] <= '9') ++k;
            if (k == 0) throw ValueError{"'" + f.name.substr(0, f.name.find_first_of(".[")) + "'"};
            if (k != f.name.size()) throw ValueError{"Only '.' or '[' may follow ']' in format field specifier"};
            if (automatic) throw ValueError{"cannot switch from automatic field numbering to manual field specification"};
            manual = true;
            index = static_cast<std::size_t>(std::stoul(f.name));
        }
        if (index >= args.size()) {
            throw ValueError{"Replacement index " + std::to_string(index) + " out of range for positional args tuple"};
        }
        std::string v = args[index];
        if (f.conversion == "r" || f.conversion == "a") v = repr(v);
        else if (!f.conversion.empty() && f.conversion != "s") {
            throw ValueError{"Unknown conversion specifier " + f.conversion};
        }
        out += apply_spec(v, f.spec);
    }
    return out;
}

const std::vector<std::pair<std::string, std::vector<std::string>>> &preset_aliases() {
    static const std::vector<std::pair<std::string, std::vector<std::string>>> presets = {
        {"mp3", {"-f", "ba[acodec^=mp3]/ba/b", "-x", "--audio-format", "mp3"}},
        {"aac", {"-f", "ba[acodec^=aac]/ba[acodec^=mp4a.40.]/ba/b", "-x", "--audio-format", "aac"}},
        {"mp4", {"--merge-output-format", "mp4", "--remux-video", "mp4", "-S", "vcodec:h264,lang,quality,res,fps,hdr:12,acodec:aac"}},
        {"mkv", {"--merge-output-format", "mkv", "--remux-video", "mkv"}},
        {"sleep", {"--sleep-subtitles", "5", "--sleep-requests", "0.75", "--sleep-interval", "10", "--max-sleep-interval", "20"}},
    };
    return presets;
}

/* orderedSet_from_options: names, "-name" to take one out, and aliases. */
void ordered_set_update(std::vector<std::string> &requested, const std::vector<std::string> &values, const Option &option) {
    for (std::string val : values) {
        bool discard = !val.empty() && val[0] == '-';
        if (discard) val = val.substr(1);
        const std::vector<std::string> *alias = nullptr;
        for (const auto &a : option.set_aliases) {
            if (a.first == val) alias = &a.second;
        }
        if (alias || val == "all") {
            std::vector<std::string> expansion = alias ? *alias : option.set_allowed;
            if (val == "all" && alias == nullptr) {
                /* 'all' expands to the allowed values themselves. */
            }
            if (discard) {
                for (std::string &e : expansion) e = !e.empty() && e[0] == '-' ? e.substr(1) : "-" + e;
            }
            ordered_set_update(requested, expansion, option);
            continue;
        }
        if (std::find(option.set_allowed.begin(), option.set_allowed.end(), val) == option.set_allowed.end()) {
            throw ValueError{"wrong " + option.metavar + " for %OPT%: " + val};
        }
        if (discard) {
            requested.erase(std::remove(requested.begin(), requested.end(), val), requested.end());
        } else {
            requested.push_back(val);
        }
    }
    std::vector<std::string> unique;
    for (const std::string &r : requested) {
        if (std::find(unique.begin(), unique.end(), r) == unique.end()) unique.push_back(r);
    }
    requested = unique;
}

Value string_list(const std::vector<std::string> &v) {
    Value a = Value::array();
    for (const std::string &s : v) a.push(Value::string(s));
    return a;
}

std::vector<std::string> split_on(const std::string &s, char d) {
    std::vector<std::string> out;
    std::size_t start = 0;
    for (;;) {
        std::size_t p = s.find(d, start);
        out.push_back(s.substr(start, p == std::string::npos ? std::string::npos : p - start));
        if (p == std::string::npos) break;
        start = p + 1;
    }
    return out;
}

/* --extractor-args: "key=a,b;other" into {key: [a, b], other: [""]}. */
Value extractor_args_value(const std::string &val) {
    Value out = Value::object();
    for (const std::string &arg : split_on(val, ';')) {
        std::size_t eq = arg.find('=');
        std::string key = lower(strip(eq == std::string::npos ? arg : arg.substr(0, eq)));
        std::replace(key.begin(), key.end(), '-', '_');
        std::string vals = eq == std::string::npos ? "" : arg.substr(eq + 1);
        Value list = Value::array();
        std::string cur;
        for (std::size_t i = 0; i < vals.size(); ++i) {
            if (vals[i] == ',' && (i == 0 || vals[i - 1] != '\\')) {
                list.push(Value::string(cur));
                cur.clear();
            } else {
                cur += vals[i];
            }
        }
        list.push(Value::string(cur));
        for (Value &item : list.items()) {
            std::string s = item.as_string(), r;
            for (std::size_t i = 0; i < s.size(); ++i) {
                if (s[i] == '\\' && i + 1 < s.size() && s[i + 1] == ',') {
                    r += ',';
                    ++i;
                } else {
                    r += s[i];
                }
            }
            item = Value::string(strip(r));
        }
        out.set(key, list);
    }
    return out;
}

/* --use-postprocessor: "NamePP:a=1;b=2" into {a: "1", b: "2", key: "Name"}. */
Value postprocessor_value(const std::string &val) {
    std::size_t colon = val.find(':');
    std::string key = colon == std::string::npos ? val : val.substr(0, colon);
    std::string rest = colon == std::string::npos ? "" : val.substr(colon + 1);
    Value out = Value::object();
    if (!rest.empty()) {
        for (const std::string &item : split_on(rest, ';')) {
            std::size_t eq = item.find('=');
            if (eq == std::string::npos) {
                throw ValueError{"dictionary update sequence element #0 has length 1; 2 is required"};
            }
            out.set(item.substr(0, eq), Value::string(item.substr(eq + 1)));
        }
    }
    if (key.size() >= 2 && key.compare(key.size() - 2, 2, "PP") == 0) key.erase(key.size() - 2);
    out.set("key", Value::string(key));
    return out;
}

}  // namespace


/* ---- Parser ---- */

Parser::Parser() { groups_.push_back(Group{"", ""}); }

void Parser::group(std::string title) { groups_.push_back(Group{std::move(title), ""}); }

void Parser::remove_names(const std::vector<std::string> &names) {
    for (const std::string &n : names) {
        auto &map = starts_with(n, "--") ? long_opt_ : short_opt_;
        auto it = map.find(n);
        if (it == map.end()) continue;
        Option *old = it->second;
        map.erase(it);
        auto &list = starts_with(n, "--") ? old->longs : old->shorts;
        list.erase(std::remove(list.begin(), list.end(), n), list.end());
        if (old->longs.empty() && old->shorts.empty()) {
            options_.erase(std::remove_if(options_.begin(), options_.end(),
                                          [old](const std::unique_ptr<Option> &p) { return p.get() == old; }),
                           options_.end());
        }
    }
}

Option &Parser::add(std::vector<std::string> names, Act act, std::string dest) {
    remove_names(names);
    auto option = std::make_unique<Option>();
    for (const std::string &n : names) {
        if (starts_with(n, "--")) option->longs.push_back(n);
        else option->shorts.push_back(n);
    }
    option->act = act;
    option->dest = std::move(dest);
    option->group = static_cast<int>(groups_.size()) - 1;
    option->has_value = act == Act::Store || act == Act::Append || act == Act::List || act == Act::Set ||
                        act == Act::Dict || act == Act::Alias || act == Act::Preset;
    if (act == Act::Alias) option->nargs = 2;
    Option *raw = option.get();
    options_.push_back(std::move(option));
    for (const std::string &n : raw->longs) long_opt_[n] = raw;
    for (const std::string &n : raw->shorts) short_opt_[n] = raw;
    if (!raw->dest.empty() && raw->dest != "_" && !defaults_.find(raw->dest)) defaults_.set(raw->dest, Value());
    return *raw;
}

void Parser::set_default(const std::string &dest, Value v) { defaults_.set(dest, std::move(v)); }

std::string Parser::usage() const { return "Usage: " + prog + " [OPTIONS] URL [URL...]\n"; }

std::string Parser::usage_error(const std::string &msg) const {
    return usage() + "\n" + prog + ": error: " + strip(msg) + "\n";
}

std::string Parser::match_long(const std::string &opt) const {
    if (long_opt_.count(opt)) return opt;
    std::vector<std::string> possible;
    for (auto it = long_opt_.lower_bound(opt); it != long_opt_.end() && starts_with(it->first, opt); ++it) {
        possible.push_back(it->first);
    }
    if (possible.size() == 1) return possible.front();
    if (possible.empty()) throw BadOption{opt, {}};
    /* yt-dlp: names of one option are not ambiguous. */
    const Option *first = long_opt_.at(possible.front());
    bool same = std::all_of(possible.begin(), possible.end(), [&](const std::string &p) { return long_opt_.at(p) == first; });
    if (same) return possible.front();
    throw BadOption{opt, possible};
}

Value Parser::convert(const Option &option, const std::string &opt, const std::string &value) const {
    switch (option.kind) {
    case Kind::Int: {
        auto v = parse_option_int(value);
        if (!v) throw ValueError{"option " + opt + ": invalid integer value: " + repr(value)};
        return Value::integer(*v);
    }
    case Kind::Float: {
        auto v = parse_python_float(value);
        if (!v) throw ValueError{"option " + opt + ": invalid floating-point value: " + repr(value)};
        return Value::number(*v);
    }
    case Kind::Choice: {
        if (std::find(option.choices.begin(), option.choices.end(), value) == option.choices.end()) {
            std::string list;
            for (const std::string &c : option.choices) list += (list.empty() ? "" : ", ") + repr(c);
            throw ValueError{"option " + opt + ": invalid choice: " + repr(value) + " (choose from " + list + ")"};
        }
        return Value::string(value);
    }
    default:
        return Value::string(value);
    }
}

void Parser::define_alias(const std::string &opt, const std::string &aliases, const std::string &opts) {
    std::vector<FormatField> fields;
    int nargs = 0;
    try {
        fields = parse_format(opts);
        nargs = count_format_args(fields);
        std::vector<std::string> probe;
        for (int i = 0; i < nargs; ++i) probe.push_back(std::to_string(i));
        format_with(fields, probe);
    } catch (const ValueError &e) {
        throw ValueError{"wrong " + opt + " OPTIONS formatting; " + e.msg};
    }
    if (alias_group_ < 0) {
        groups_.push_back(Group{"Aliases", ""});
        alias_group_ = static_cast<int>(groups_.size()) - 1;
    }
    std::vector<std::string> names;
    for (const std::string &raw : split_on(aliases, ',')) {
        std::string a = strip(raw);
        names.push_back(starts_with(a, "-") ? a : "--" + a);
    }
    for (const std::string &n : names) {
        /* optparse's own checks on option strings. */
        if (n.size() < 2) throw ValueError{"wrong " + opt + " formatting; invalid option string " + repr(n) + ": must be at least two characters long"};
        if (n[0] != '-' || (n[1] == '-' ? n.size() < 3 : n.size() != 2)) {
            if (n[1] != '-') {
                throw ValueError{"wrong " + opt + " formatting; invalid short option string " + repr(n) +
                                 ": must be of the form -x, (x any non-dash char)"};
            }
            throw ValueError{"wrong " + opt + " formatting; invalid long option string " + repr(n) +
                             ": must start with --, followed by non-dash"};
        }
        if (n[1] != '-' && n[1] == '-') {
        }
        if (starts_with(n, "--") && n[2] == '-') {
            throw ValueError{"wrong " + opt + " formatting; invalid long option string " + repr(n) +
                             ": must start with --, followed by non-dash"};
        }
        if (!starts_with(n, "--") && n[1] == '-') {
            throw ValueError{"wrong " + opt + " formatting; invalid short option string " + repr(n) +
                             ": must be of the form -x, (x any non-dash char)"};
        }
    }
    int saved = static_cast<int>(groups_.size());
    (void)saved;
    std::vector<std::string> argnames;
    for (int i = 0; i < nargs; ++i) argnames.push_back("ARG" + std::to_string(i));
    std::string metavar;
    for (const std::string &a : argnames) metavar += (metavar.empty() ? "" : " ") + a;
    Option &o = add(names, Act::AliasUse, "_triggered_aliases");
    o.group = alias_group_;
    o.nargs = nargs;
    o.has_value = nargs > 0;
    o.metavar = metavar;
    o.alias_template = opts;
    o.help = format_with(fields, argnames);
    defaults_.erase("_triggered_aliases");
}

void Parser::take(Option &option, const std::string &opt, std::vector<std::string> value, bool has_value, Value &values,
                  std::vector<std::string> &rargs) {
    auto current = [&]() -> Value & {
        Value *v = values.find(option.dest);
        if (!v) {
            values.set(option.dest, Value());
            v = values.find(option.dest);
        }
        return *v;
    };
    Value converted;
    if (has_value && option.nargs == 1 && option.act != Act::AliasUse) converted = convert(option, opt, value.front());

    switch (option.act) {
    case Act::StoreTrue: current() = Value::boolean(true); break;
    case Act::StoreFalse: current() = Value::boolean(false); break;
    case Act::StoreConst: current() = option.konst; break;
    case Act::Store: current() = converted; break;
    case Act::Append: {
        Value &c = current();
        if (c.is_null()) c = Value::array();
        c.push(converted);
        break;
    }
    case Act::Version: throw VersionRequested{};
    case Act::WriteThumbnail: {
        Value &c = current();
        bool truthy = (c.type() == Value::Type::Bool && c.as_bool()) || (c.is_string() && !c.as_string().empty());
        if (!truthy) c = Value::boolean(true);
        break;
    }
    case Act::Deprecated: {
        Value *d = values.find("_deprecated_options");
        if (!d) {
            values.set("_deprecated_options", Value::array());
            d = values.find("_deprecated_options");
        }
        d->push(Value::string(opt));
        break;
    }
    case Act::List: {
        const std::string &v = value.front();
        std::vector<std::string> parts = option.list_split ? split_on(v, ',') : std::vector<std::string>{v};
        Value added = Value::array();
        for (const std::string &p : parts) {
            if (option.list_postprocessor) {
                added.push(postprocessor_value(p));
            } else {
                std::string s = strip(p);
                if (!s.empty()) added.push(Value::string(s));
            }
        }
        Value &c = current();
        Value result = Value::array();
        const Value::Array old = c.type() == Value::Type::Array && option.list_append != 0 ? c.items() : Value::Array{};
        if (option.list_append == -1) {
            for (const Value &a : added.items()) result.push(a);
            for (const Value &a : old) result.push(a);
        } else {
            for (const Value &a : old) result.push(a);
            for (const Value &a : added.items()) result.push(a);
        }
        c = result;
        break;
    }
    case Act::Set: {
        std::vector<std::string> requested;
        Value &c = current();
        if (c.type() == Value::Type::Array) {
            for (const Value &x : c.items()) requested.push_back(x.as_string());
        }
        std::vector<std::string> names;
        for (const std::string &p : split_on(value.front(), ',')) names.push_back(lower(strip(p)));
        try {
            ordered_set_update(requested, names, option);
        } catch (ValueError &e) {
            std::size_t at = e.msg.find("%OPT%");
            if (at != std::string::npos) e.msg.replace(at, 5, opt);
            throw;
        }
        c = string_list(requested);
        break;
    }
    case Act::Dict: {
        Value out = current().is_object() ? current() : Value::object();
        std::string keys_re = option.dict_keys;
        if (option.dict_multiple) keys_re = "(" + keys_re + ")(,(" + keys_re + "))*";
        const std::string &first = value.front();
        PyRegex re("(?is)\\A(?P<keys>" + keys_re + "):(?P<val>.*)$");
        std::vector<std::string> keys;
        Value val;
        auto m = re.search(first);
        if (m) {
            auto group = [&](const std::string &name) {
                for (const auto &n : re.names()) {
                    if (n.first == name) return m->groups[n.second].value_or("");
                }
                return std::string();
            };
            keys = split_on(group("keys"), ',');
            std::string v = group("val");
            if (value.size() > 1) {
                val = Value::array();
                val.push(Value::string(v));
                for (std::size_t i = 1; i < value.size(); ++i) val.push(Value::string(value[i]));
            } else {
                val = Value::string(v);
            }
        } else if (!option.dict_default.empty()) {
            keys = option.dict_default;
            val = value.size() > 1 ? string_list(value) : Value::string(first);
        } else {
            std::string shown = first;
            if (value.size() > 1) {
                shown = "(";
                for (std::size_t i = 0; i < value.size(); ++i) shown += (i ? ", " : "") + repr(value[i]);
                shown += ")";
            }
            throw ValueError{"wrong " + opt + " formatting; it should be " + option.metavar + ", not \"" + shown + "\""};
        }
        for (std::string &k : keys) k = lower(k);
        switch (option.dict_process) {
        case Option::DictProcess::Strip: val = Value::string(strip(val.as_string())); break;
        case Option::DictProcess::Split:
            try {
                val = string_list(shlex_split(val.as_string(), false));
            } catch (const std::runtime_error &e) {
                throw ValueError{"wrong " + opt + " formatting; " + e.what()};
            }
            break;
        case Option::DictProcess::ExtractorArgs: val = extractor_args_value(val.as_string()); break;
        default: break;
        }
        for (const std::string &k : keys) {
            if (option.dict_append) {
                Value *existing = out.find(k);
                Value list = existing && existing->type() == Value::Type::Array ? *existing : Value::array();
                list.push(val);
                out.set(k, list);
            } else {
                out.set(k, val);
            }
        }
        current() = out;
        break;
    }
    case Act::Alias: define_alias(opt, value[0], value[1]); break;
    case Act::AliasUse: {
        int &count = alias_count_[opt];
        if (++count > 100) throw ValueError{"Alias " + opt + " exceeded invocation limit"};
        std::string text;
        if (!has_value) {
            text = option.alias_template;
        } else {
            std::vector<std::string> quoted;
            for (const std::string &v : value) quoted.push_back(shlex_quote(v));
            text = format_with(parse_format(option.alias_template), quoted);
        }
        std::vector<std::string> expansion;
        try {
            expansion = shlex_split(text, false);
        } catch (const std::runtime_error &e) {
            throw ValueError{e.what()};
        }
        rargs.insert(rargs.begin(), expansion.begin(), expansion.end());
        break;
    }
    case Act::Preset: {
        const std::string &name = value.front();
        if (name.empty()) break;
        for (const auto &p : preset_aliases()) {
            if (p.first == name) {
                rargs.insert(rargs.begin(), p.second.begin(), p.second.end());
                return;
            }
        }
        throw ValueError{"Unknown preset alias: " + name};
    }
    }
}

void Parser::process_long(std::vector<std::string> &rargs, Value &values, bool known, std::vector<std::string> &largs) {
    (void)known;
    (void)largs;
    std::string arg = rargs.front();
    rargs.erase(rargs.begin());
    std::string opt = arg;
    bool explicit_value = false;
    std::size_t eq = arg.find('=');
    if (eq != std::string::npos) {
        opt = arg.substr(0, eq);
        rargs.insert(rargs.begin(), arg.substr(eq + 1));
        explicit_value = true;
    }
    opt = match_long(opt);
    Option &option = *long_opt_.at(opt);
    std::vector<std::string> value;
    if (option.has_value) {
        std::size_t n = static_cast<std::size_t>(option.nargs);
        if (rargs.size() < n) {
            throw Formatted{usage_error(opt + " option requires " + std::to_string(n) + (n == 1 ? " argument" : " arguments"))};
        }
        value.assign(rargs.begin(), rargs.begin() + static_cast<std::ptrdiff_t>(n));
        rargs.erase(rargs.begin(), rargs.begin() + static_cast<std::ptrdiff_t>(n));
    } else if (explicit_value) {
        throw Formatted{usage_error(opt + " option does not take a value")};
    }
    take(option, opt, value, option.has_value, values, rargs);
}

void Parser::process_short(std::vector<std::string> &rargs, Value &values, bool known, std::vector<std::string> &largs) {
    (void)known;
    (void)largs;
    std::string arg = rargs.front();
    rargs.erase(rargs.begin());
    std::size_t i = 1;
    while (i < arg.size()) {
        std::size_t len = utf8_len(static_cast<unsigned char>(arg[i]));
        std::string opt = "-" + arg.substr(i, len);
        i += len;
        auto it = short_opt_.find(opt);
        if (it == short_opt_.end()) throw BadOption{opt, {}};
        Option &option = *it->second;
        bool stop = false;
        std::vector<std::string> value;
        if (option.has_value) {
            if (i < arg.size()) {
                rargs.insert(rargs.begin(), arg.substr(i));
                stop = true;
            }
            std::size_t n = static_cast<std::size_t>(option.nargs);
            if (rargs.size() < n) {
                throw Formatted{usage_error(opt + " option requires " + std::to_string(n) + (n == 1 ? " argument" : " arguments"))};
            }
            value.assign(rargs.begin(), rargs.begin() + static_cast<std::ptrdiff_t>(n));
            rargs.erase(rargs.begin(), rargs.begin() + static_cast<std::ptrdiff_t>(n));
        }
        take(option, opt, value, option.has_value, values, rargs);
        if (stop) break;
    }
}

ParseResult Parser::run(std::vector<std::string> rargs, bool known) {
    Value values = defaults_;
    std::vector<std::string> largs;
    while (!rargs.empty()) {
        const std::string arg = rargs.front();
        try {
            if (arg == "--") {
                rargs.erase(rargs.begin());
                break;
            } else if (starts_with(arg, "--")) {
                process_long(rargs, values, known, largs);
            } else if (arg.size() > 1 && arg[0] == '-') {
                process_short(rargs, values, known, largs);
            } else {
                largs.push_back(arg);
                rargs.erase(rargs.begin());
            }
        } catch (const BadOption &e) {
            if (!known) throw UsageError{usage_error(e.text())};
            largs.push_back(e.opt);
        } catch (const ValueError &e) {
            throw UsageError{usage_error(e.msg)};
        } catch (const Formatted &e) {
            throw UsageError{e.message};
        }
    }
    largs.insert(largs.end(), rargs.begin(), rargs.end());
    return ParseResult{values, largs};
}

ParseResult Parser::parse_known(std::vector<std::string> args) { return run(std::move(args), true); }
ParseResult Parser::parse(std::vector<std::string> args) { return run(std::move(args), false); }

/* ---- Help ---- */

namespace {

std::vector<std::string> wrap(const std::string &text, std::size_t width) {
    std::vector<std::string> lines;
    std::string line;
    std::size_t i = 0;
    while (i < text.size()) {
        while (i < text.size() && text[i] == ' ') ++i;
        std::size_t e = text.find(' ', i);
        if (e == std::string::npos) e = text.size();
        std::string word = text.substr(i, e - i);
        i = e;
        if (word.empty()) continue;
        if (!line.empty() && line.size() + 1 + word.size() > width) {
            lines.push_back(line);
            line.clear();
        }
        line += (line.empty() ? "" : " ") + word;
    }
    if (!line.empty()) lines.push_back(line);
    return lines;
}

}  // namespace

std::string Parser::format_help(int width) const {
    std::string out = usage() + "\nOptions:\n";
    const std::size_t help_col = static_cast<std::size_t>(std::max(24, width * 45 / 100));
    const std::size_t help_width = static_cast<std::size_t>(std::max(20, width)) - help_col;
    for (std::size_t g = 0; g < groups_.size(); ++g) {
        std::string body;
        for (const auto &opt : options_) {
            if (opt->hidden || static_cast<std::size_t>(opt->group) != g) continue;
            std::string names;
            if (!opt->shorts.empty()) names = opt->shorts.front();
            if (!opt->longs.empty()) names += (names.empty() ? "" : ", ") + opt->longs.front();
            if (opt->has_value && !opt->metavar.empty()) names += " " + opt->metavar;
            std::string first = (g == 0 ? "  " : "    ") + names;
            std::vector<std::string> lines = wrap(opt->help, help_width);
            if (first.size() + 2 > help_col) {
                body += first + "\n";
                for (const std::string &l : lines) body += std::string(help_col, ' ') + l + "\n";
            } else {
                body += first + std::string(help_col - first.size(), ' ');
                if (lines.empty()) body += "\n";
                for (std::size_t k = 0; k < lines.size(); ++k) {
                    body += (k ? std::string(help_col, ' ') : "") + lines[k] + "\n";
                }
            }
        }
        if (body.empty()) continue;
        if (!groups_[g].title.empty()) out += "\n  " + groups_[g].title + ":\n";
        out += body;
    }
    out += "\n  Preset Aliases:\n    Option sets that come with MMRL. Later versions may add presets or change what one does,\n"
           "    but no name will be taken away.\n\n";
    for (const auto &p : preset_aliases()) {
        std::string first = "    -t " + p.first;
        std::string joined;
        for (const std::string &a : p.second) joined += (joined.empty() ? "" : " ") + shlex_quote(a);
        std::vector<std::string> lines = wrap(joined, help_width);
        out += first + std::string(help_col > first.size() ? help_col - first.size() : 1, ' ');
        for (std::size_t k = 0; k < lines.size(); ++k) out += (k ? std::string(help_col, ' ') : "") + lines[k] + "\n";
    }
    out += "\nFull documentation: https://github.com/Patrick-W-McMahon/mmrl\n";
    return out;
}

}  // namespace mmrl::cli
