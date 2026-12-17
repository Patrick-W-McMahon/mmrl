/*
 * --parse-metadata and --replace-in-metadata tests. The cases in
 * tests/fixtures/metadata_vectors.json were written by yt-dlp itself
 * (tests/tools/gen_metadata_vectors.py), so MMRL must give the same results.
 */
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "internal.hpp"
#include "value.hpp"
#include "metadata.hpp"
#include "pyregex.hpp"

using mmrl::Value;

namespace {

int failures = 0;
int checked = 0;

void fail(const std::string &what, const std::string &input, const std::string &expected, const std::string &got) {
    ++failures;
    if (failures <= 60) {
        std::fprintf(stderr, "%s mismatch for [%s]\n  expected: [%s]\n  got:      [%s]\n", what.c_str(), input.c_str(),
                     expected.c_str(), got.c_str());
    }
}

std::string json(const Value &v) {
    std::string out;
    mmrl::write_json(v, out);
    return out;
}

const std::string &str(const Value &obj, const char *key) {
    static const std::string empty;
    const Value *v = obj.find(key);
    return v && v->is_string() ? v->as_string() : empty;
}

Value str_or_null(const std::optional<std::string> &s) { return s ? Value::string(*s) : Value(); }

/*
 * Cases where MMRL deliberately or unavoidably differs from Python's re:
 * std::regex has no lookbehind or possessive quantifiers (refused), and
 * Python's error messages for bad patterns are not copied word for word.
 */
bool regex_error_message(const std::string &expected) { return expected.find("it should be FROM:TO") == std::string::npos; }

/* Lookbehind and possessive quantifiers: std::regex cannot do them, so MMRL refuses them. */
bool unsupported_pattern(const std::string &pattern) {
    return pattern.find("(?<=") != std::string::npos || pattern.find("(?<!") != std::string::npos ||
           pattern.find("++") != std::string::npos || pattern.find("*+") != std::string::npos;
}

Value action_value(const mmrl::MetadataAction &a) {
    Value row = Value::array();
    row.push(Value::string(a.when));
    row.push(Value::string(a.kind == mmrl::MetadataAction::Kind::Interpret ? "interpret" : "replace"));
    row.push(Value::string(a.a));
    row.push(Value::string(a.b));
    if (a.kind == mmrl::MetadataAction::Kind::Replace) row.push(Value::string(a.c));
    return row;
}

std::string args_text(const Value &args) {
    std::string s;
    for (const Value &a : args.items()) s += (s.empty() ? "" : " ") + a.as_string();
    return s;
}

void check_options(const Value &rows) {
    for (const Value &row : rows.items()) {
        ++checked;
        const std::vector<Value> &args = row.find("args")->items();
        Value got = Value::array();
        std::string error;
        try {
            for (std::size_t i = 0; i < args.size();) {
                if (args[i].as_string() == "--parse-metadata") {
                    got.push(action_value(mmrl::parse_metadata_option(args[i + 1].as_string())));
                    i += 2;
                } else {
                    for (const auto &a : mmrl::replace_in_metadata_option(args[i + 1].as_string(), args[i + 2].as_string(),
                                                                          args[i + 3].as_string())) {
                        got.push(action_value(a));
                    }
                    i += 4;
                }
            }
        } catch (const mmrl::Error &e) {
            error = e.what();
        }
        const std::string input = args_text(*row.find("args"));
        if (const Value *expected = row.find("error")) {
            if (error.empty()) {
                fail("option error", input, expected->as_string(), json(got));
            } else if (!regex_error_message(expected->as_string()) && error != expected->as_string()) {
                fail("option error", input, expected->as_string(), error);
            }
        } else if (!error.empty()) {
            fail("option", input, json(*row.find("actions")), "error: " + error);
        } else if (json(got) != json(*row.find("actions"))) {
            fail("option", input, json(*row.find("actions")), json(got));
        }
    }
}

void check_helpers(const Value &root) {
    for (const Value &row : root.find("field_to_template")->items()) {
        ++checked;
        const std::string &in = row.items()[0].as_string();
        std::string got;
        bool threw = false;
        try {
            got = mmrl::metadata_field_to_template(in);
        } catch (const mmrl::Error &) {
            threw = true;
        }
        const Value &expected = row.items()[1];
        if (expected.is_null() != threw || (!threw && got != expected.as_string())) {
            fail("field_to_template", in, json(expected), threw ? "error" : got);
        }
    }
    for (const Value &row : root.find("format_to_regex")->items()) {
        ++checked;
        const std::string &in = row.items()[0].as_string();
        std::string got = mmrl::metadata_format_to_regex(in);
        if (got != row.items()[1].as_string()) fail("format_to_regex", in, row.items()[1].as_string(), got);
    }
}

void check_regex(const Value &root) {
    for (const Value &row : root.find("search")->items()) {
        ++checked;
        const std::string &pattern = str(row, "pattern");
        const std::string &text = str(row, "text");
        Value got;
        bool threw = false;
        try {
            mmrl::PyRegex re(pattern);
            auto m = re.search(text);
            if (m) {
                got = Value::object();
                Value span = Value::array();
                span.push(Value::integer(static_cast<std::int64_t>(m->start)));
                span.push(Value::integer(static_cast<std::int64_t>(m->end)));
                got.set("span", std::move(span));
                Value groups = Value::array();
                for (const auto &g : m->groups) groups.push(str_or_null(g));
                got.set("groups", std::move(groups));
                Value named = Value::array();
                for (const auto &n : m->named()) {
                    Value pair = Value::array();
                    pair.push(Value::string(n.first));
                    pair.push(str_or_null(n.second));
                    named.push(std::move(pair));
                }
                got.set("named", std::move(named));
            }
        } catch (const mmrl::Error &) {
            threw = true;
        }
        if (row.find("error")) {
            if (!threw) fail("search error", pattern, "error", json(got));
        } else if (threw) {
            if (!unsupported_pattern(pattern)) fail("search", pattern, json(*row.find("match")), "error");
        } else if (json(got) != json(*row.find("match"))) {
            fail("search", pattern + " on " + text, json(*row.find("match")), json(got));
        }
    }
    for (const Value &row : root.find("subn")->items()) {
        ++checked;
        const std::string &pattern = str(row, "pattern");
        std::string got;
        std::size_t count = 0;
        bool threw = false;
        try {
            mmrl::PyRegex re(pattern);
            auto r = re.subn(str(row, "repl"), str(row, "text"));
            got = r.first;
            count = r.second;
        } catch (const mmrl::Error &) {
            threw = true;
        }
        const std::string input = pattern + " -> " + str(row, "repl") + " on " + str(row, "text");
        if (row.find("error")) {
            if (!threw) fail("subn error", input, "error", got);
        } else if (threw) {
            fail("subn", input, str(row, "result"), "error");
        } else if (got != str(row, "result") || static_cast<std::int64_t>(count) != row.find("count")->as_int()) {
            fail("subn", input, str(row, "result") + " x" + std::to_string(row.find("count")->as_int()),
                 got + " x" + std::to_string(count));
        }
    }
}

void check_runs(const Value &rows) {
    for (const Value &row : rows.items()) {
        ++checked;
        std::vector<mmrl::MetadataAction> actions;
        for (const Value &a : row.find("actions")->items()) {
            mmrl::MetadataAction action;
            action.kind = a.items()[0].as_string() == "interpret" ? mmrl::MetadataAction::Kind::Interpret
                                                                   : mmrl::MetadataAction::Kind::Replace;
            action.a = a.items()[1].as_string();
            action.b = a.items()[2].as_string();
            if (a.items().size() > 3) action.c = a.items()[3].as_string();
            actions.push_back(action);
        }
        Value info = *row.find("info");
        Value logs = Value::array();
        mmrl::run_metadata_actions(actions, "pre_process", info, [&logs](mmrl::MetadataLog level, const std::string &msg) {
            if (level == mmrl::MetadataLog::Debug) return;
            Value entry = Value::array();
            entry.push(Value::string(level == mmrl::MetadataLog::Warning ? "warning" : "info"));
            entry.push(Value::string(msg));
            logs.push(std::move(entry));
        });
        const std::string &name = str(row, "name");
        /* epoch is the time yt-dlp ran: take MMRL's. */
        Value expected = *row.find("expected");
        if (expected.find("epoch") && info.find("epoch")) expected.set("epoch", *info.find("epoch"));
        if (json(info) != json(expected)) fail("run info", name, json(expected), json(info));
        if (json(logs) != json(*row.find("logs"))) fail("run logs", name, json(*row.find("logs")), json(logs));
    }
}

}  // namespace

int main() {
    const std::string path = std::string(MMRL_TEST_FIXTURES) + "/metadata_vectors.json";
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        std::fprintf(stderr, "cannot open %s\n", path.c_str());
        return 1;
    }
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    Value root;
    if (!mmrl::read_json(text, root)) {
        std::fprintf(stderr, "bad JSON in %s\n", path.c_str());
        return 1;
    }
    check_options(*root.find("options"));
    check_helpers(root);
    check_regex(root);
    check_runs(*root.find("runs"));
    std::printf("%d checks, %d failures\n", checked, failures);
    return failures == 0 ? 0 : 1;
}
