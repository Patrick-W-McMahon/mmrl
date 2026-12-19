/*
 * .netrc tests. The cases in tests/fixtures/netrc_vectors.json were written
 * by Python's own netrc module (tests/tools/gen_netrc_vectors.py), so MMRL
 * must find the same logins and the same errors, line numbers included.
 */
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>

#include "internal.hpp"
#include "netrc.hpp"
#include "outtmpl.hpp"

using mmrl::Value;

namespace {

int failures = 0;
int checked = 0;

void expect(const std::string &what, const std::string &expected, const std::string &got) {
    ++checked;
    if (expected == got) return;
    ++failures;
    std::fprintf(stderr, "%s\n  expected: [%s]\n  got:      [%s]\n", what.c_str(), expected.c_str(), got.c_str());
}

std::string show(const mmrl::Netrc &n) {
    std::string out;
    for (const auto &[host, e] : n.hosts()) out += "host " + host + ": " + e.login + " | " + e.account + " | " + e.password + "\n";
    for (const auto &[name, lines] : n.macros()) {
        out += "macro " + name + ":";
        for (const std::string &l : lines) out += " [" + l + "]";
        out += "\n";
    }
    return out;
}

std::string show(const Value &c) {
    std::string out;
    for (const auto &[host, e] : c.find("hosts")->members()) {
        const auto &f = e.items();
        out += "host " + host + ": " + f[0].as_string() + " | " + f[1].as_string() + " | " + f[2].as_string() + "\n";
    }
    for (const auto &[name, lines] : c.find("macros")->members()) {
        out += "macro " + name + ":";
        for (const Value &l : lines.items()) out += " [" + l.as_string() + "]";
        out += "\n";
    }
    return out;
}

}  // namespace

int main(int argc, char **argv) {
    std::ifstream file(argc > 1 ? argv[1] : MMRL_TEST_FIXTURES "/netrc_vectors.json", std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    Value root;
    if (!mmrl::read_json(text, root) || !root.is_object()) {
        std::fprintf(stderr, "cannot read netrc_vectors.json\n");
        return 1;
    }
    for (const Value &c : root.find("cases")->items()) {
        const std::string input = c.find("text")->as_string();
        std::string got, want;
        try {
            got = show(mmrl::Netrc(mmrl::universal_newlines(input), "-"));
        } catch (const mmrl::NetrcParseError &e) {
            got = std::string("error: ") + e.what() + "\n";
        }
        if (const Value *error = c.find("error")) want = "error: " + error->as_string() + "\n";
        else want = show(c);
        expect("netrc " + mmrl::python_repr(Value::string(input)), want, got);
    }
    /* authenticators: the host's entry, then the default entry. */
    mmrl::Netrc n("machine a login ua password pa\ndefault login ud password pd\n", "-");
    expect("authenticators a", "ua", n.authenticators("a")->login);
    expect("authenticators other", "ud", n.authenticators("zz")->login);
    expect("no default", "none", mmrl::Netrc("machine a login u\n", "-").authenticators("b") ? "some" : "none");
    expect("universal newlines", "a\nb\nc\n\n", mmrl::universal_newlines("a\r\nb\rc\n\r\n"));
    if (failures) {
        std::fprintf(stderr, "%d of %d checks failed\n", failures, checked);
        return 1;
    }
    std::printf("%d netrc checks passed\n", checked);
    return 0;
}
