/*
 * Checks mmrl's regular expressions against Python's re
 * (tests/tools/gen_regex_vectors.py): for each pattern, the error
 * re.compile gives, or every match re.finditer finds with all its groups,
 * re.match and re.fullmatch, and what re.sub makes of a replacement.
 */
#include "regex.hpp"
#include "value.hpp"

#include <fstream>
#include <iostream>
#include <string>

using mmrl::Value;
namespace rx = mmrl::regex;

namespace {

int failures = 0;
int checked = 0;

std::string read_all(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

unsigned flags_of(const std::string &spec) {
    unsigned f = 0;
    for (char c : spec) {
        if (c == 'i') f |= rx::kIgnoreCase;
        if (c == 'm') f |= rx::kMultiline;
        if (c == 's') f |= rx::kDotAll;
        if (c == 'x') f |= rx::kVerbose;
        if (c == 'a') f |= rx::kAscii;
    }
    return f;
}

std::string spans_text(const std::vector<std::ptrdiff_t> &v) {
    std::string s = "[";
    for (std::size_t i = 0; i < v.size(); ++i) s += (i ? "," : "") + std::to_string(v[i]);
    return s + "]";
}

std::string spans_text(const Value &v) {
    std::vector<std::ptrdiff_t> out;
    for (const auto &x : v.items()) out.push_back(static_cast<std::ptrdiff_t>(x.as_int()));
    return spans_text(out);
}

void fail(const std::string &pattern, const std::string &what, const std::string &want, const std::string &got) {
    if (++failures <= 400)
        std::cerr << "pattern " << Value::string(pattern).as_string() << ": " << what << "\n  python: " << want
                  << "\n  mmrl:   " << got << "\n";
}

void check(const Value &c) {
    const std::string pattern = c.find("p")->as_string();
    const std::string text = c.find("t")->as_string();
    const unsigned flags = flags_of(c.find("f")->as_string());
    ++checked;
    std::optional<rx::Pattern> compiled;
    std::string error;
    try {
        compiled = rx::Pattern::compile(pattern, flags);
    } catch (const rx::PatternError &e) {
        error = e.what();
    }
    if (const Value *want = c.find("error")) {
        if (compiled) fail(pattern, "compiles", want->as_string(), "no error");
        else if (error != want->as_string()) fail(pattern, "error text", want->as_string(), error);
        return;
    }
    if (!compiled) {
        fail(pattern, "refused", "compiles", error);
        return;
    }
    const rx::Text t = rx::Text::from_utf8(text);
    std::string want, got;
    for (const auto &m : c.find("iter")->items()) want += spans_text(m);
    for (const auto &m : rx::find_all(*compiled, t)) got += spans_text(m.spans);
    if (want != got) fail(pattern, "finditer on " + text, want, got);

    for (auto [key, mode] : {std::pair{"match", rx::Pattern::Mode::kMatch}, std::pair{"full", rx::Pattern::Mode::kFullMatch}}) {
        const Value *w = c.find(key);
        std::string ws = w->is_null() ? "none" : spans_text(*w);
        auto m = compiled->exec(t, 0, mode);
        std::string gs = m ? spans_text({m->start(), m->end()}) : "none";
        if (ws != gs) fail(pattern, std::string(key) + " on " + text, ws, gs);
    }

    if (const Value *repl = c.find("r")) {
        std::string out, err;
        try {
            rx::Template tpl = rx::Template::parse(repl->as_string(), *compiled);
            out = rx::substitute(*compiled, t, [&](const rx::Pattern::Match &m) { return tpl.expand(t, m); });
        } catch (const rx::PatternError &e) {
            err = e.what();
        }
        if (const Value *w = c.find("suberr")) {
            if (err != w->as_string()) fail(pattern, "sub " + repl->as_string() + " error", w->as_string(), err.empty() ? out : err);
        } else if (!err.empty() || out != c.find("sub")->as_string()) {
            fail(pattern, "sub " + repl->as_string(), c.find("sub")->as_string(), err.empty() ? out : err);
        }
    }
}

}  // namespace

int main() {
    Value doc;
    if (!mmrl::read_json(read_all(MMRL_TEST_FIXTURES "/regex_vectors.json"), doc) || !doc.find("cases")) {
        std::cerr << "cannot read regex_vectors.json\n";
        return 1;
    }
    for (const auto &c : doc.find("cases")->items()) check(c);

    /* A slow pattern ends with TooSlow instead of running on. */
    {
        auto p = rx::Pattern::compile("(a*)*b");
        p.set_step_budget(100000);
        bool slow = false;
        try {
            p.exec(rx::Text::from_utf8(std::string(40, 'a')), 0);
        } catch (const rx::TooSlow &) {
            slow = true;
        }
        if (!slow) fail("(a*)*b", "step budget", "TooSlow", "finished");
    }
    /* A long text does not overflow the stack. */
    {
        auto p = rx::Pattern::compile("(?:a|b)*c");
        std::string s(1'000'000, 'a');
        s += 'c';
        auto m = p.exec(rx::Text::from_utf8(s), 0);
        if (!m || m->end() != static_cast<std::ptrdiff_t>(s.size())) fail("(?:a|b)*c", "long text", "whole text", "no match");
    }

    if (failures) {
        std::cerr << failures << " of " << checked << " regex cases differ from Python\n";
        return 1;
    }
    std::cout << "all " << checked << " regex cases match Python\n";
    return 0;
}
