/*
 * Tests for the files written beside a video and the subtitle choice. The
 * cases in tests/fixtures/extras_vectors.json were written by yt-dlp itself
 * (tests/tools/gen_extras_vectors.py).
 */
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "extras.hpp"
#include "internal.hpp"
#include "value.hpp"

using mmrl::Value;

namespace {

int failures = 0;
int checked = 0;

std::string json(const Value &v) {
    std::string out;
    mmrl::write_json(v, out);
    return out;
}

void fail(const std::string &what, const std::string &name, const std::string &expected, const std::string &got) {
    ++failures;
    if (failures <= 60) {
        std::fprintf(stderr, "%s mismatch in [%s]\n  expected: %s\n  got:      %s\n", what.c_str(), name.c_str(),
                     expected.c_str(), got.c_str());
    }
}

/* Equal, with objects' keys in the same order. */
bool same(const Value &a, const Value &b) {
    if (a.is_number() && b.is_number()) return a.as_double() == b.as_double();
    if (a.type() != b.type()) return false;
    switch (a.type()) {
        case Value::Type::Null: return true;
        case Value::Type::Bool: return a.as_bool() == b.as_bool();
        case Value::Type::String: return a.as_string() == b.as_string();
        case Value::Type::Array:
        case Value::Type::Object: {
            bool obj = a.type() == Value::Type::Object;
            std::size_t n = obj ? a.members().size() : a.items().size();
            if (n != (obj ? b.members().size() : b.items().size())) return false;
            for (std::size_t i = 0; i < n; ++i) {
                if (obj) {
                    if (a.members()[i].first != b.members()[i].first) return false;
                    if (!same(a.members()[i].second, b.members()[i].second)) return false;
                } else if (!same(a.items()[i], b.items()[i])) {
                    return false;
                }
            }
            return true;
        }
        default: return false;
    }
}

void expect(const std::string &what, const std::string &name, const Value &expected, const Value &got) {
    ++checked;
    if (!same(expected, got)) fail(what, name, json(expected), json(got));
}

std::string str(const Value &obj, const char *key, const std::string &fallback = "") {
    const Value *v = obj.find(key);
    return v && v->is_string() ? v->as_string() : fallback;
}

bool flag(const Value &obj, const char *key) {
    const Value *v = obj.find(key);
    return v && v->type() == Value::Type::Bool && v->as_bool();
}

const char *level_name(mmrl::ExtrasLevel l) {
    switch (l) {
        case mmrl::ExtrasLevel::Info: return "info";
        case mmrl::ExtrasLevel::Warning: return "warning";
        default: return "debug";
    }
}

void run_subtitle_cases(const Value &cases) {
    for (const Value &c : cases.items()) {
        const std::string name = str(c, "name");
        const Value &p = *c.find("params");
        mmrl::SubtitleOptions o;
        o.write_subs = flag(p, "writesubtitles");
        o.write_auto_subs = flag(p, "writeautomaticsub");
        o.all_subs = flag(p, "allsubtitles");
        if (const Value *langs = p.find("subtitleslangs")) o.langs = mmrl::split_sub_langs(langs->as_string());
        if (const Value *f = p.find("subtitlesformat")) o.format = f->as_string();
        Value logs = Value::array();
        auto log = [&logs](mmrl::ExtrasLevel level, const std::string &msg) {
            if (level == mmrl::ExtrasLevel::Debug) return;
            Value line = Value::array();
            line.push(Value::string(level_name(level)));
            line.push(Value::string(msg));
            logs.push(std::move(line));
        };
        Value result, error;
        try {
            result = mmrl::select_subtitles("vid1", c.find("subtitles"), c.find("automatic_captions"), o, log);
        } catch (const mmrl::Error &e) {
            error = Value::string(e.what());
        }
        const Value *want_error = c.find("error");
        expect("error", name, want_error ? *want_error : Value(), error);
        if (!want_error) expect("result", name, *c.find("result"), result);
        expect("logs", name, *c.find("logs"), logs);
    }
}

}  // namespace

int main() {
    std::ifstream in(MMRL_TEST_FIXTURES "/extras_vectors.json", std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    Value root;
    if (!mmrl::read_json(text, root)) {
        std::fprintf(stderr, "cannot read extras_vectors.json\n");
        return 1;
    }
    run_subtitle_cases(*root.find("subtitles"));
    std::printf("%d checks, %d failures\n", checked, failures);
    return failures ? 1 : 0;
}
