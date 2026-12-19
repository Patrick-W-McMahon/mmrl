/*
 * Cookie jar tests. The cases in tests/fixtures/cookie_vectors.json were
 * written by yt-dlp's own cookie jar (tests/tools/gen_cookie_vectors.py), so
 * MMRL must keep, send and save the same cookies.
 */
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "cookies.hpp"
#include "internal.hpp"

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

std::string text_or_none(const Value *v) { return v && v->is_string() ? v->as_string() : std::string("<none>"); }

void run_case(const Value &c, double now) {
    const std::string name = c.find("name")->as_string();
    mmrl::CookieJar jar([now] { return now; });
    for (const Value &step : c.find("steps")->items()) {
        if (const Value *load = step.find("load")) {
            std::vector<std::string> warnings;
            std::string error = "<none>";
            try {
                jar.load_netscape(load->as_string(), step.find("filename")->as_string(),
                                  [&](const std::string &w) { warnings.push_back(w); });
            } catch (const mmrl::CookieLoadError &e) {
                error = e.what();
            }
            std::string want_warnings, got_warnings;
            for (const Value &w : step.find("warnings")->items()) want_warnings += w.as_string() + "\n";
            for (const std::string &w : warnings) got_warnings += w + "\n";
            expect(name + ": load warnings", want_warnings, got_warnings);
            expect(name + ": load error", text_or_none(step.find("error")), error);
        } else if (const Value *set = step.find("set")) {
            std::vector<std::string> headers;
            for (const Value &h : step.find("headers")->items()) headers.push_back(h.as_string());
            jar.extract(set->as_string(), headers);
        } else {
            const std::string url = step.find("get")->as_string();
            std::optional<std::string> got = jar.cookie_header(url);
            expect(name + ": Cookie for " + url, text_or_none(step.find("cookie")), got ? *got : "<none>");
            const std::string field = mmrl::cookies_field(jar.cookies_for_url(url));
            expect(name + ": cookies field for " + url, text_or_none(step.find("field")), field.empty() ? "<none>" : field);
        }
    }
    expect(name + ": saved file", c.find("saved")->as_string(), jar.netscape_text("yt-dlp"));
}

void check_http2time(double now) {
    /* A few dates beyond the vectors: the loose formats and their edges. */
    struct Case {
        const char *text;
        long long want; /* -1: invalid. */
    } cases[] = {
        {"Wed, 09 Feb 1994 22:23:32 GMT", 760832612},
        {"Tuesday, 08-Feb-94 14:15:29 GMT", 760716929},
        {"08-Feb-1994 14:15:29 GMT", 760716929},
        {"09 Feb 1994 22:23:32", 760832612},
        {"  09/02/1994 22:23:32 +0100", 760829012},
        {"09 Feb 1994 22:23:32 (UTC)", 760832612},
        {"09 Feb 1969 22:23:32 GMT", -1},
        {"32 Feb 1994", -1},
        {"09 Foo 1994", -1},
        {"09 Feb 1994 25:00", -1},
        {"09 Feb 1994 12:00 PM", -1},
        {"", -1},
    };
    for (const Case &k : cases) {
        std::optional<long long> got = mmrl::http2time(k.text, now);
        expect(std::string("http2time ") + k.text, std::to_string(k.want), std::to_string(got ? *got : -1));
    }
}

}  // namespace

int main(int argc, char **argv) {
    std::ifstream file(argc > 1 ? argv[1] : MMRL_TEST_FIXTURES "/cookie_vectors.json", std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    Value root;
    if (!mmrl::read_json(text, root) || !root.is_object()) {
        std::fprintf(stderr, "cannot read cookie_vectors.json\n");
        return 1;
    }
    const double now = root.find("now")->as_double();
    for (const Value &c : root.find("cases")->items()) run_case(c, now);
    check_http2time(now);
    if (failures) {
        std::fprintf(stderr, "%d of %d checks failed\n", failures, checked);
        return 1;
    }
    std::printf("%d cookie checks passed\n", checked);
    return 0;
}
