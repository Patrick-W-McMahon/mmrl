/*
 * Checks the mmrl command's option handling against vectors made by yt-dlp's
 * own parse_options (tests/tools/gen_cli_vectors.py): the settings handed on
 * (under yt-dlp's names), the URLs, the warnings, and the usage errors.
 */
#include "cli.hpp"
#include "value.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

using mmrl::Value;
namespace cli = mmrl::cli;

namespace {

int failures = 0;
int checked = 0;

std::string json(const Value &v) {
    std::string s;
    mmrl::write_json(v, s);
    return s;
}

std::string replace_all(std::string s, const std::string &from, const std::string &to) {
    for (std::size_t p = 0; (p = s.find(from, p)) != std::string::npos; p += to.size()) s.replace(p, from.size(), to);
    return s;
}

bool is_inf_string(const Value &v, double &out) {
    if (!v.is_string()) return false;
    if (v.as_string() == "inf") out = HUGE_VAL;
    else if (v.as_string() == "-inf") out = -HUGE_VAL;
    else return false;
    return true;
}

bool equal(const Value &want, const Value &got) {
    double inf = 0;
    if (is_inf_string(want, inf) && got.is_number()) return got.as_double() == inf;
    if (want.is_number() && got.is_number()) {
        double a = want.as_double(), b = got.as_double();
        return a == b || std::fabs(a - b) <= 1e-9 * std::max(std::fabs(a), std::fabs(b));
    }
    if (want.type() != got.type()) return false;
    switch (want.type()) {
    case Value::Type::Null: return true;
    case Value::Type::Bool: return want.as_bool() == got.as_bool();
    case Value::Type::String: return want.as_string() == got.as_string();
    case Value::Type::Array: {
        const auto &a = want.items(), &b = got.items();
        if (a.size() != b.size()) return false;
        for (std::size_t i = 0; i < a.size(); ++i)
            if (!equal(a[i], b[i])) return false;
        return true;
    }
    case Value::Type::Object: {
        if (want.members().size() != got.members().size()) return false;
        for (const auto &kv : want.members()) {
            const Value *g = got.find(kv.first);
            if (!g || !equal(kv.second, *g)) return false;
        }
        return true;
    }
    default: return false;
    }
}

/* yt-dlp hands on functions for --retry-sleep; the vectors hold their values at 0, 1, 2 and 5. */
Value retry_values(const Value &spec) {
    Value out = Value::array();
    double start = spec.find("start")->as_double(), step = spec.find("step")->as_double(),
           limit = spec.find("limit")->as_double();
    bool exp = spec.find("kind")->as_string() == "exp";
    for (int n : {0, 1, 2, 5}) {
        double v = exp ? start * std::pow(step, n) : start + step * n;
        out.push(Value::number(std::min(v, limit)));
    }
    return out;
}

/* mmrl spells its own name where yt-dlp spells its own. */
std::string ours(std::string s) {
    s = replace_all(s, "yt-dlp --help", "mmrl --help");
    s = replace_all(s, "Usage: yt-dlp", "Usage: mmrl");
    s = replace_all(s, "yt-dlp: error", "mmrl: error");
    s = replace_all(s, "let yt-dlp", "let MMRL");
    return s;
}

/* Errors whose wording comes from Python itself (its regex engine, strptime,
   int()): only the part mmrl writes is compared. */
std::size_t python_worded(const std::string &e) {
    static const char *const marks[] = {"invalid literal for int()", "could not convert string to float",
                                        "bad escape", "unterminated", "nothing to repeat", "missing >", "missing )",
                                        "incomplete format key", "Single '{' encountered", "Single '}' encountered"};
    std::size_t at = std::string::npos;
    for (const char *m : marks) at = std::min(at, e.find(m));
    return at;
}

bool same_error(const std::string &want, const std::string &got) {
    if (want == got) return true;
    std::size_t at = python_worded(want);
    return at != std::string::npos && got.compare(0, at, want, 0, at) == 0;
}

void fail(const Value &argv, const std::string &what) {
    ++failures;
    if (failures <= 60) std::cerr << "FAIL " << json(argv) << ": " << what << "\n";
}

cli::Environment test_env(const std::string &home, const std::string &stdin_text) {
    cli::Environment env;
    env.getenv = [home](const std::string &k) -> std::optional<std::string> {
        if (k == "HOME") return home;
        return std::nullopt;
    };
    env.read_file = [](const std::string &) -> std::optional<std::string> { return std::nullopt; };
    env.is_dir = [](const std::string &) { return false; };
    env.exists = [](const std::string &) { return false; };
    env.realpath = [](const std::string &p) { return p; };
    env.read_stdin = [stdin_text](const std::string &) { return stdin_text; };
    env.get_password = [](const std::string &) { return std::string(); };
    env.executable_dir = "/nonexistent";
    return env;
}

/* Settings mmrl refuses on purpose, or that yt-dlp keeps for a feature mmrl leaves out. */
bool skipped(const Value &argv) {
    for (const auto &a : argv.items()) {
        const std::string &s = a.as_string();
        if (s.rfind("--xff", 0) == 0 || s.rfind("--geo-bypass-country", 0) == 0 ||
            s.rfind("--geo-bypass-ip-block", 0) == 0 || s.rfind("--ap-mso", 0) == 0)
            return true;
    }
    return false;
}

}  // namespace

int main() {
    std::ifstream in(MMRL_TEST_FIXTURES "/cli_vectors.json", std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    Value doc;
    if (!mmrl::read_json(ss.str(), doc)) {
        std::cerr << "cannot read cli_vectors.json\n";
        return 1;
    }
    const auto &cases = doc.find("cases")->items();
    const Value base = *cases.at(0).find("opts");

    for (const auto &c : cases) {
        const Value &argv = *c.find("argv");
        if (c.find("exit") || skipped(argv)) continue;
        const Value *err = c.find("error");
        if (err && err->as_string().empty()) continue; /* getpass found no terminal */
        std::vector<std::string> args;
        bool batch = false;
        for (const auto &a : argv.items()) {
            args.push_back(a.as_string());
            if (a.as_string() == "-a" || a.as_string() == "--batch-file") batch = true;
        }
        /* The text the generator puts on standard input. */
        cli::Environment env = test_env(doc.find("home")->as_string(),
                                        batch ? "https://example.com/a\n# comment\n  https://example.com/b  \n" : "");
        ++checked;
        auto parser = cli::make_parser();
        cli::ParsedOptions r;
        try {
            r = cli::parse_options(*parser, args, true, env);
        } catch (const cli::UsageError &e) {
            if (!err) fail(argv, "unexpected error: " + e.message);
            else if (!same_error(ours(err->as_string()), e.message))
                fail(argv, "error\n  want: " + ours(err->as_string()) + "  got:  " + e.message);
            continue;
        } catch (const cli::ExitRequest &e) {
            fail(argv, "unexpected exit: " + e.message);
            continue;
        } catch (const std::exception &e) {
            fail(argv, std::string("exception: ") + e.what());
            continue;
        }
        if (err) {
            fail(argv, "no error; want " + err->as_string());
            continue;
        }
        Value want = base;
        for (const auto &kv : c.find("opts")->members()) want.set(kv.first, kv.second);
        Value got = r.ydl_opts;
        if (Value *rs = got.find("retry_sleep_functions"))
            for (auto &kv : rs->members()) kv.second = retry_values(kv.second);
        for (const auto &kv : want.members()) {
            const Value *g = got.find(kv.first);
            if (!g) fail(argv, "missing setting " + kv.first + " (want " + json(kv.second) + ")");
            else if (!equal(kv.second, *g))
                fail(argv, kv.first + "\n  want: " + json(kv.second) + "\n  got:  " + json(*g));
        }
        for (const auto &kv : got.members())
            if (!want.find(kv.first)) fail(argv, "extra setting " + kv.first + " = " + json(kv.second));
        if (const Value *extra = c.find("extra"))
            for (const auto &kv : extra->members()) {
                const Value *g = r.options.find(kv.first);
                Value null_value;
                if (!equal(kv.second, g ? *g : null_value))
                    fail(argv, "option " + kv.first + "\n  want: " + json(kv.second) + "\n  got:  " + (g ? json(*g) : "absent"));
            }
        std::vector<std::string> urls;
        for (const auto &u : c.find("urls")->items()) urls.push_back(u.as_string());
        if (urls != r.urls) fail(argv, "urls differ");
        std::vector<std::string> warnings, deprecations;
        if (const Value *w = c.find("warnings"))
            for (const auto &x : w->items()) warnings.push_back(ours(x.as_string()));
        if (const Value *d = c.find("deprecations"))
            for (const auto &x : d->items()) deprecations.push_back(x.as_string());
        if (warnings != r.warnings) {
            std::string s = "warnings\n  want:";
            for (auto &w : warnings) s += " [" + w + "]";
            s += "\n  got: ";
            for (auto &w : r.warnings) s += " [" + w + "]";
            fail(argv, s);
        }
        if (deprecations.size() != r.deprecations.size()) fail(argv, "deprecation count differs");
    }
    std::cout << checked << " command lines checked, " << failures << " differences\n";
    return failures == 0 ? 0 : 1;
}
