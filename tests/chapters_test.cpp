/*
 * --remove-chapters, --sponsorblock-mark, --sponsorblock-remove and the
 * chapters ModifyChapters makes. The cases in tests/fixtures/chapters_vectors.json
 * were written by yt-dlp itself (tests/tools/gen_chapters_vectors.py), so MMRL
 * must give the same results.
 */
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "chapters.hpp"
#include "internal.hpp"
#include "value.hpp"

using mmrl::Value;

namespace {

int failures = 0;
int checked = 0;

void fail(const std::string &what, const std::string &input, const std::string &expected, const std::string &got) {
    ++failures;
    if (failures <= 40) {
        std::fprintf(stderr, "%s mismatch for [%s]\n  expected: [%s]\n  got:      [%s]\n", what.c_str(), input.c_str(),
                     expected.c_str(), got.c_str());
    }
}

std::string json(const Value &v) {
    std::string out;
    mmrl::write_json(v, out);
    return out;
}

std::string str(const Value &obj, const char *key) {
    const Value *v = obj.find(key);
    return v && v->is_string() ? v->as_string() : std::string();
}

/* Python's == on JSON values, keeping int and float apart, with "inf" for infinity. */
bool same(const Value &a, const Value &b) {
    if (a.is_string() && (a.as_string() == "inf" || a.as_string() == "-inf") && b.type() == Value::Type::Double) {
        return std::isinf(b.as_double()) && (b.as_double() > 0) == (a.as_string() == "inf");
    }
    if (a.type() != b.type()) return false;
    switch (a.type()) {
        case Value::Type::Null: return true;
        case Value::Type::Bool: return a.as_bool() == b.as_bool();
        case Value::Type::Int: return a.as_int() == b.as_int();
        case Value::Type::Double: return a.as_double() == b.as_double();
        case Value::Type::String: return a.as_string() == b.as_string();
        case Value::Type::Array: {
            if (a.items().size() != b.items().size()) return false;
            for (std::size_t i = 0; i < a.items().size(); ++i) {
                if (!same(a.items()[i], b.items()[i])) return false;
            }
            return true;
        }
        case Value::Type::Object: {
            if (a.members().size() != b.members().size()) return false;
            for (std::size_t i = 0; i < a.members().size(); ++i) {
                if (a.members()[i].first != b.members()[i].first || !same(a.members()[i].second, b.members()[i].second)) {
                    return false;
                }
            }
            return true;
        }
    }
    return false;
}

void check(const std::string &what, const std::string &input, const Value &expected, const Value &got) {
    ++checked;
    if (!same(expected, got)) fail(what, input, json(expected), json(got));
}

Value strings(const std::vector<std::string> &items) {
    Value out = Value::array();
    for (const std::string &s : items) out.push(Value::string(s));
    return out;
}

std::vector<std::string> string_list(const Value *v) {
    std::vector<std::string> out;
    if (v && v->type() == Value::Type::Array) {
        for (const Value &s : v->items()) out.push_back(s.is_string() ? s.as_string() : std::string());
    }
    return out;
}

double number(const Value &v) {
    if (v.is_string()) return v.as_string() == "inf" ? HUGE_VAL : -HUGE_VAL;
    return v.as_double();
}

Value range_value(double x) {
    if (std::isinf(x)) return Value::string(x > 0 ? "inf" : "-inf");
    if (x == std::floor(x)) return Value::integer(static_cast<long long>(x));
    return Value::number(x);
}

std::string rstrip(std::string s) {
    while (!s.empty() && s.back() == ' ') s.pop_back();
    return s;
}

void check_options(const Value &cases) {
    for (const Value &c : cases.items()) {
        std::vector<std::string> args = string_list(c.find("args"));
        const std::string input = json(*c.find("args"));
        mmrl::RemoveChapters remove;
        std::vector<std::string> mark, sb_remove;
        std::string error;
        try {
            for (std::size_t i = 0; i < args.size(); ++i) {
                if (args[i] == "--remove-chapters") mmrl::add_remove_chapters(remove, args[++i]);
                else if (args[i] == "--sponsorblock-mark") mmrl::add_sponsorblock_categories(mark, args[++i], false);
                else if (args[i] == "--sponsorblock-remove") mmrl::add_sponsorblock_categories(sb_remove, args[++i], true);
                else if (args[i] == "--no-sponsorblock") mark.clear(), sb_remove.clear();
            }
        } catch (const mmrl::Error &e) {
            error = e.what();
        }
        ++checked;
        if (const Value *expected = c.find("error")) {
            const std::string want = rstrip(expected->as_string());
            /* Python's messages for bad regexes are not copied word for word. */
            const bool regex = want.find(" regex \"") != std::string::npos;
            const std::string got = rstrip(error);
            if (regex ? got.rfind(want.substr(0, want.find(" - ")), 0) != 0 : got != want) fail("option error", input, want, got);
            continue;
        }
        if (!error.empty()) {
            fail("option", input, "no error", error);
            continue;
        }
        Value ranges = Value::array();
        for (const auto &r : remove.ranges) {
            Value pair = Value::array();
            pair.push(range_value(r.first));
            pair.push(range_value(r.second));
            ranges.push(std::move(pair));
        }
        Value got = Value::object();
        got.set("patterns", strings(remove.patterns));
        got.set("ranges", std::move(ranges));
        std::vector<std::string> m = mark, r = sb_remove;
        std::sort(m.begin(), m.end());
        std::sort(r.begin(), r.end());
        got.set("mark", strings(m));
        got.set("remove", strings(r));
        Value want = Value::object();
        for (const char *k : {"patterns", "ranges", "mark", "remove"}) want.set(k, *c.find(k));
        --checked;
        check("options", input, want, got);
    }
}

void check_sponsorblock(const Value &cases) {
    for (const Value &c : cases.items()) {
        const std::string id = str(c, "id");
        const Value *dur = c.find("duration");
        Value logs = Value::array();
        mmrl::ChapterLogger log = [&logs](mmrl::ChapterLog level, const std::string &msg) {
            Value row = Value::array();
            row.push(Value::string(level == mmrl::ChapterLog::Warning ? "warning" : "info"));
            row.push(Value::string(msg));
            logs.push(std::move(row));
        };
        Value fetching = Value::array();
        fetching.push(Value::string("info"));
        fetching.push(Value::string("[SponsorBlock] Fetching SponsorBlock segments"));
        logs.push(std::move(fetching));
        Value chapters = mmrl::sponsor_chapters(*c.find("segments"), dur && !dur->is_null() ? dur : nullptr, log);
        const std::string input = id + " " + json(*c.find("segments"));
        check("sponsor chapters", input, *c.find("chapters"), chapters);
        check("sponsor logs", input, *c.find("logs"), logs);

        std::vector<std::string> cats = string_list(c.find("categories"));
        if (cats.empty()) {
            for (const mmrl::SponsorCategory &sc : mmrl::kSponsorCategories) cats.emplace_back(sc.key);
        }
        const std::string url = mmrl::sponsorblock_url(str(c, "api"), id, cats);
        std::vector<std::string> sorted = cats;
        std::sort(sorted.begin(), sorted.end());
        /* yt-dlp passes a set, so its order in the query is arbitrary; MMRL keeps the order given. */
        std::string want = str(c, "url_base") + "?service=" + str(c, "service") + "&categories=";
        std::string list = "[";
        for (std::size_t i = 0; i < cats.size(); ++i) list += (i ? "%2C+%22" : "%22") + cats[i] + "%22";
        want += "%5B" + list.substr(1) + "%5D&actionTypes=%5B%22skip%22%2C+%22poi%22%2C+%22chapter%22%5D";
        check("sponsorblock url", id, Value::string(want), Value::string(url));
        check("sponsorblock categories", id, *c.find("url_categories"), strings(sorted));
    }
}

void check_arrange(const Value &cases) {
    for (const Value &c : cases.items()) {
        mmrl::ChapterRemoval r;
        r.patterns = string_list(c.find("patterns"));
        r.sponsor_categories = string_list(c.find("remove"));
        for (const Value &p : c.find("ranges")->items()) r.ranges.emplace_back(number(p.items()[0]), number(p.items()[1]));
        r.chapter_title = str(c, "title");
        Value logs = Value::array();
        mmrl::ChapterLogger log = [&logs](mmrl::ChapterLog level, const std::string &msg) {
            Value row = Value::array();
            row.push(Value::string(level == mmrl::ChapterLog::Warning ? "warning" : "info"));
            row.push(Value::string(msg));
            logs.push(std::move(row));
        };
        const std::string input = json(*c.find("chapters")) + " + " + json(*c.find("sponsors")) + " remove " +
                                  json(*c.find("remove")) + " " + json(*c.find("patterns")) + " " + json(*c.find("ranges"));
        mmrl::MarkedChapters marked = mmrl::mark_chapters_to_remove(r, *c.find("chapters"), *c.find("sponsors"), log);
        check("mark logs", input, *c.find("mark_logs"), logs);
        const bool empty = marked.chapters.items().empty() && marked.sponsors.items().empty();
        ++checked;
        if (empty != (c.find("empty") != nullptr)) {
            fail("nothing to do", input, c.find("empty") ? "empty" : "chapters", empty ? "empty" : "chapters");
            continue;
        }
        if (empty) continue;
        mmrl::ArrangedChapters got = mmrl::arrange_chapters(r, marked.chapters, marked.sponsors);
        check("chapters", input, *c.find("result"), got.chapters);
        Value cuts = Value::array();
        for (const auto &cut : got.cuts) {
            Value o = Value::object();
            o.set("start_time", cut.first);
            o.set("end_time", cut.second);
            cuts.push(std::move(o));
        }
        Value want_cuts = Value::array();
        for (const Value &cut : c.find("cuts")->items()) {
            Value o = Value::object();
            o.set("start_time", cut.find("start_time")->is_string() ? Value::number(number(*cut.find("start_time"))) : *cut.find("start_time"));
            o.set("end_time", cut.find("end_time")->is_string() ? Value::number(number(*cut.find("end_time"))) : *cut.find("end_time"));
            want_cuts.push(std::move(o));
        }
        check("cuts", input, want_cuts, cuts);
    }
}

void check_concat(const Value &cases) {
    for (const Value &c : cases.items()) {
        std::vector<std::pair<Value, Value>> cuts;
        for (const Value &p : c.find("cuts")->items()) {
            auto conv = [](const Value &v) { return v.is_string() ? Value::number(number(v)) : v; };
            cuts.emplace_back(conv(p.items()[0]), conv(p.items()[1]));
        }
        std::vector<Value> opts = mmrl::make_concat_opts(cuts, c.find("duration")->as_double());
        Value got = Value::array();
        for (Value &o : opts) got.push(std::move(o));
        check("concat opts", json(*c.find("cuts")), *c.find("opts"), got);
    }
}

}  // namespace

int main() {
    std::ifstream in(std::string(MMRL_TEST_FIXTURES) + "/chapters_vectors.json", std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    Value doc;
    if (text.empty() || !mmrl::read_json(text, doc)) {
        std::fprintf(stderr, "cannot read chapters_vectors.json\n");
        return 1;
    }
    check_options(*doc.find("options"));
    check_sponsorblock(*doc.find("sponsorblock"));
    check_arrange(*doc.find("arrange"));
    check_concat(*doc.find("concat"));
    ++checked;
    if (mmrl::sha256_hex("abc") != "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") {
        fail("sha256", "abc", "ba7816bf...", mmrl::sha256_hex("abc"));
    }
    std::printf("%d checks, %d failures\n", checked, failures);
    return failures ? 1 : 0;
}
