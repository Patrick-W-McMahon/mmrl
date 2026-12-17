/*
 * yt-dlp's MetadataParser postprocessor. See metadata.hpp.
 */
#include "metadata.hpp"

#include <cctype>
#include <cstdint>
#include <ctime>
#include <cstring>

#include "internal.hpp"
#include "outtmpl.hpp"
#include "process.hpp"
#include "pyregex.hpp"

namespace mmrl {

const char *const kPostprocessWhen[8] = {"pre_process", "after_filter", "video",       "before_dl",
                                         "post_process", "after_move",  "after_video", "playlist"};

namespace {

bool simple_field(const std::string &s, bool digits_too) {
    if (s.empty()) return false;
    for (char c : s) {
        if (std::isalpha(static_cast<unsigned char>(c)) || c == '_') continue;
        if (digits_too && std::isdigit(static_cast<unsigned char>(c))) continue;
        return false;
    }
    return true;
}

/* _dict_from_options_callback with when_prefix: "(?is)(WHEN):(.*)$", the key in lower case. */
std::string split_when(std::string &value) {
    std::size_t colon = value.find(':');
    if (colon != std::string::npos) {
        std::string key = value.substr(0, colon);
        for (char &c : key) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        for (const char *w : kPostprocessWhen) {
            if (key == w) {
                value.erase(0, colon + 1);
                return key;
            }
        }
    }
    return "pre_process";
}

std::string quoted(const std::string &s) { return shell_quote({s}); }

std::string python_type_name(const Value &v) {
    switch (v.type()) {
    case Value::Type::Bool: return "bool";
    case Value::Type::Int: return "int";
    case Value::Type::Double: return "float";
    case Value::Type::Array: return "list";
    case Value::Type::Object: return "dict";
    default: return "str";
    }
}

std::string repr(const std::string &s) { return python_repr(Value::string(s)); }

void validate(const MetadataAction &a) {
    if (a.kind == MetadataAction::Kind::Interpret) {
        metadata_field_to_template(a.a);
        PyRegex re(metadata_format_to_regex(a.b));
    } else {
        PyRegex re(a.b);
        re.subn(a.c, std::string()); /* Checks the replacement's group references. */
    }
}

}  // namespace

std::string metadata_field_to_template(const std::string &tmpl) {
    if (simple_field(tmpl, false)) return "%(" + tmpl + ")s";
    TemplateOptions o;
    o.sanitize = false;
    evaluate_template(tmpl, Value::object(), o); /* Throws for a template yt-dlp would reject. */
    return tmpl;
}

std::string metadata_format_to_regex(const std::string &fmt) {
    if (simple_field(fmt, true)) return "(?s)(?P<" + fmt + ">.+)";
    /* Fields are "%(name)s" with a \w+ name. */
    auto field_at = [&fmt](std::size_t i, std::size_t &end, std::string &name) {
        if (fmt.compare(i, 2, "%(") != 0) return false;
        std::size_t j = i + 2;
        while (j < fmt.size() && (std::isalnum(static_cast<unsigned char>(fmt[j])) || fmt[j] == '_')) ++j;
        if (j == i + 2 || j + 1 >= fmt.size() || fmt[j] != ')' || fmt[j + 1] != 's') return false;
        name = fmt.substr(i + 2, j - i - 2);
        end = j + 2;
        return true;
    };
    bool any = false;
    for (std::size_t i = 0; i < fmt.size(); ++i) {
        std::size_t end;
        std::string name;
        if (field_at(i, end, name)) {
            any = true;
            break;
        }
    }
    if (!any) return fmt;
    /* Python's re.escape: a backslash before the characters that mean something in a regex. */
    auto escape = [](const std::string &s) {
        std::string out;
        for (char c : s) {
            if (c != '\0' && std::strchr("()[]{}?*+-|^$\\.&~# \t\n\r\v\f", c)) out += '\\';
            out += c;
        }
        return out;
    };
    std::string regex;
    std::size_t last = 0;
    for (std::size_t i = 0; i < fmt.size();) {
        std::size_t end;
        std::string name;
        if (field_at(i, end, name)) {
            regex += escape(fmt.substr(last, i - last));
            regex += "(?P<" + name + ">.+)";
            last = i = end;
        } else {
            ++i;
        }
    }
    if (last < fmt.size()) regex += escape(fmt.substr(last));
    return regex;
}

MetadataAction parse_metadata_option(const std::string &value) {
    std::string rest = value;
    MetadataAction a;
    a.when = split_when(rest);
    const std::string cmd = "--parse-metadata " + quoted(rest);
    /* r'(?s)(?P<in>.*?)(?<!\\):(?P<out>.+)$': the first ":" without a backslash before it that has text after it. */
    std::size_t colon = std::string::npos;
    for (std::size_t i = 0; i < rest.size(); ++i) {
        if (rest[i] == ':' && (i == 0 || rest[i - 1] != '\\') && i + 1 < rest.size()) {
            colon = i;
            break;
        }
    }
    if (colon == std::string::npos) {
        throw Error(MMRL_ERR_INVALID_ARGUMENT, cmd + " is invalid; it should be FROM:TO, not " + repr(rest));
    }
    std::string in = rest.substr(0, colon);
    for (std::size_t p = 0; (p = in.find("\\:", p)) != std::string::npos;) in.replace(p, 2, ":"), ++p;
    a.kind = MetadataAction::Kind::Interpret;
    a.a = in;
    a.b = rest.substr(colon + 1);
    try {
        validate(a);
    } catch (const Error &e) {
        throw Error(MMRL_ERR_INVALID_ARGUMENT, cmd + " is invalid; " + e.what());
    }
    return a;
}

std::vector<MetadataAction> replace_in_metadata_option(const std::string &fields, const std::string &regex,
                                                       const std::string &replace) {
    std::string rest = fields;
    std::string when = split_when(rest);
    const std::string cmd = "--replace-in-metadata " + shell_quote({rest, regex, replace});
    std::vector<MetadataAction> out;
    std::size_t pos = 0;
    for (;;) {
        std::size_t comma = rest.find(',', pos);
        MetadataAction a;
        a.kind = MetadataAction::Kind::Replace;
        a.when = when;
        a.a = rest.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos);
        a.b = regex;
        a.c = replace;
        try {
            validate(a);
        } catch (const Error &e) {
            throw Error(MMRL_ERR_INVALID_ARGUMENT, cmd + " is invalid; " + e.what());
        }
        out.push_back(std::move(a));
        if (comma == std::string::npos) break;
        pos = comma + 1;
    }
    return out;
}

void run_metadata_actions(const std::vector<MetadataAction> &actions, const std::string &when, Value &info,
                          const MetadataLogger &log, const std::string &na_placeholder) {
    auto say = [&log](MetadataLog level, const std::string &text) {
        if (!log) return;
        log(level, level == MetadataLog::Debug ? "[debug] " + text : level == MetadataLog::Info ? "[MetadataParser] " + text : text);
    };
    for (const MetadataAction &a : actions) {
        if (a.when != when) continue;
        if (a.kind == MetadataAction::Kind::Interpret) {
            const std::string tmpl = metadata_field_to_template(a.a);
            PyRegex re(metadata_format_to_regex(a.b));
            TemplateOptions o;
            o.sanitize = false;
            o.na_placeholder = na_placeholder;
            /* prepare_outtmpl sets epoch on the info dict itself the first time a template is filled. */
            if (!info.find("epoch")) info.set("epoch", Value::integer(static_cast<std::int64_t>(std::time(nullptr))));
            const std::string data = evaluate_template(tmpl, info, o);
            say(MetadataLog::Debug, "Searching for " + repr(re.pattern()) + " in " + repr(tmpl));
            auto m = re.search(data);
            if (!m) {
                say(MetadataLog::Info, "Could not interpret " + repr(a.a) + " as " + repr(a.b));
                continue;
            }
            for (const auto &g : m->named()) {
                if (!g.second) continue;
                info.set(g.first, Value::string(*g.second));
                say(MetadataLog::Info, "Parsed " + g.first + " from " + repr(tmpl) + ": " + repr(*g.second));
            }
        } else {
            const Value *v = info.find(a.a);
            if (!v || v->is_null()) {
                say(MetadataLog::Info, "Video does not have a " + a.a);
                continue;
            }
            if (!v->is_string()) {
                say(MetadataLog::Warning, "Cannot replace in field " + a.a + " since it is a " + python_type_name(*v));
                continue;
            }
            PyRegex re(a.b);
            say(MetadataLog::Debug, "Replacing all " + repr(a.b) + " in " + a.a + " with " + repr(a.c));
            auto result = re.subn(a.c, v->as_string());
            info.set(a.a, Value::string(result.first));
            if (result.second) {
                say(MetadataLog::Info, "Changed " + a.a + " to: " + result.first);
            } else {
                say(MetadataLog::Info, "Did not find " + repr(a.b) + " in " + a.a);
            }
        }
    }
}

}  // namespace mmrl
