#include "chapters.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <regex>

#include "internal.hpp"
#include "manifest.hpp"
#include "mmrl/mmrl.h"
#include "outtmpl.hpp"
#include "process.hpp"
#include "pyregex.hpp"

namespace mmrl {

const SponsorCategory kSponsorCategories[11] = {
    {"sponsor", "Sponsor"},
    {"intro", "Intermission/Intro Animation"},
    {"outro", "Endcards/Credits"},
    {"selfpromo", "Unpaid/Self Promotion"},
    {"preview", "Preview/Recap"},
    {"filler", "Filler Tangent"},
    {"interaction", "Interaction Reminder"},
    {"music_offtopic", "Non-Music Section"},
    {"hook", "Hook/Greetings"},
    {"poi_highlight", "Highlight"},
    {"chapter", "Chapter"},
};

bool sponsor_category_skippable(const std::string &key) {
    if (key == "poi_highlight" || key == "chapter") return false;
    for (const SponsorCategory &c : kSponsorCategories) {
        if (key == c.key) return true;
    }
    return false;
}

std::string sponsor_category_name(const std::string &key) {
    for (const SponsorCategory &c : kSponsorCategories) {
        if (key == c.key) return c.name;
    }
    return key;
}

namespace {

std::string strip_ascii(const std::string &s) {
    std::size_t b = 0, e = s.size();
    while (b < e && (s[b] == ' ' || (s[b] >= '\t' && s[b] <= '\r'))) ++b;
    while (e > b && (s[e - 1] == ' ' || (s[e - 1] >= '\t' && s[e - 1] <= '\r'))) --e;
    return s.substr(b, e - b);
}

std::string lower_ascii(std::string s) {
    for (char &ch : s) {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    }
    return s;
}

void add_unique(std::vector<std::string> &list, const std::string &item) {
    if (std::find(list.begin(), list.end(), item) == list.end()) list.push_back(item);
}

/* orderedSet_from_options with an alias table. Throws the value it doesn't know. */
struct UnknownValue {
    std::string value;
};

std::vector<std::string> from_options(const std::vector<std::string> &values,
                                      const std::vector<std::pair<std::string, std::vector<std::string>>> &aliases,
                                      const std::vector<std::string> &all, std::vector<std::string> requested) {
    for (std::string val : values) {
        const bool discard = !val.empty() && val[0] == '-';
        if (discard) val.erase(0, 1);
        const std::vector<std::string> *alias = nullptr;
        for (const auto &a : aliases) {
            if (a.first == val) alias = &a.second;
        }
        if (alias) {
            std::vector<std::string> expanded;
            for (const std::string &item : *alias) {
                if (!discard) expanded.push_back(item);
                else expanded.push_back(!item.empty() && item[0] == '-' ? item.substr(1) : "-" + item);
            }
            requested = from_options(expanded, aliases, all, std::move(requested));
            continue;
        }
        if (std::find(all.begin(), all.end(), val) == all.end()) throw UnknownValue{val};
        if (discard) requested.erase(std::remove(requested.begin(), requested.end(), val), requested.end());
        else requested.push_back(val);
    }
    std::vector<std::string> out;
    for (const std::string &item : requested) add_unique(out, item);
    return out;
}

/* Python's numbers: an int stays an int until a float joins in. */
double d(const Value &v) { return v.is_number() ? v.as_double() : 0.0; }
bool both_int(const Value &a, const Value &b) { return a.type() == Value::Type::Int && b.type() == Value::Type::Int; }
Value add(const Value &a, const Value &b) {
    return both_int(a, b) ? Value::integer(a.as_int() + b.as_int()) : Value::number(d(a) + d(b));
}
Value sub(const Value &a, const Value &b) {
    return both_int(a, b) ? Value::integer(a.as_int() - b.as_int()) : Value::number(d(a) - d(b));
}
bool lt(const Value &a, const Value &b) {
    if (both_int(a, b)) return a.as_int() < b.as_int();
    return d(a) < d(b);
}
bool eq(const Value &a, const Value &b) {
    if (both_int(a, b)) return a.as_int() == b.as_int();
    return d(a) == d(b);
}
const Value &py_min(const Value &a, const Value &b) { return lt(b, a) ? b : a; }
const Value &py_max(const Value &a, const Value &b) { return lt(a, b) ? b : a; }
/* parse_duration returns an int when the total is whole. */
Value duration_value(double x) {
    if (std::isfinite(x) && x == std::floor(x) && std::fabs(x) < 9e15) return Value::integer(static_cast<std::int64_t>(x));
    return Value::number(x);
}
bool truthy_number(const Value *v) { return v && v->is_number() && v->as_double() != 0.0; }

std::string str_of(const Value *v) { return v && v->is_string() ? v->as_string() : std::string(); }

/* ---- SHA-256 ---- */

struct Sha256 {
    std::uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};

    static std::uint32_t rotr(std::uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

    void block(const unsigned char *p) {
        static const std::uint32_t k[64] = {
            0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
            0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
            0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
            0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
            0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
            0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
            0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
            0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
        std::uint32_t w[64];
        for (int i = 0; i < 16; ++i) {
            w[i] = (std::uint32_t(p[4 * i]) << 24) | (std::uint32_t(p[4 * i + 1]) << 16) | (std::uint32_t(p[4 * i + 2]) << 8) |
                   std::uint32_t(p[4 * i + 3]);
        }
        for (int i = 16; i < 64; ++i) {
            std::uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            std::uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        std::uint32_t a = h[0], b = h[1], c = h[2], dd = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 64; ++i) {
            std::uint32_t t1 = hh + (rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25)) + ((e & f) ^ (~e & g)) + k[i] + w[i];
            std::uint32_t t2 = (rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
            hh = g, g = f, f = e, e = dd + t1, dd = c, c = b, b = a, a = t1 + t2;
        }
        h[0] += a, h[1] += b, h[2] += c, h[3] += dd, h[4] += e, h[5] += f, h[6] += g, h[7] += hh;
    }
};

std::string quote_plus(const std::string &s) {
    static const char *hex = "0123456789ABCDEF";
    std::string out;
    for (unsigned char ch : s) {
        if ((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '_' || ch == '.' ||
            ch == '-' || ch == '~') {
            out += static_cast<char>(ch);
        } else if (ch == ' ') {
            out += '+';
        } else {
            out += '%';
            out += hex[ch >> 4];
            out += hex[ch & 15];
        }
    }
    return out;
}

/* json.dumps of a list of plain ASCII strings. */
std::string json_list(const std::vector<std::string> &items) {
    std::string out = "[";
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (i) out += ", ";
        out += '"';
        for (char ch : items[i]) {
            if (ch == '"' || ch == '\\') out += '\\';
            out += ch;
        }
        out += '"';
    }
    return out + "]";
}

void say(const ChapterLogger &log, ChapterLog level, const std::string &msg) {
    if (log) log(level, msg);
}

/* ---- The chapters ModifyChapters works on ---- */

struct Cat {
    std::string key;
    Value start, end;
    std::string name;
};

bool same_cats(const std::vector<Cat> &a, const std::vector<Cat> &b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (a[i].key != b[i].key || !eq(a[i].start, b[i].start) || !eq(a[i].end, b[i].end) || a[i].name != b[i].name) {
            return false;
        }
    }
    return true;
}

/* A chapter, a SponsorBlock chapter or a cut. The flags are the keys yt-dlp keeps in the dict. */
struct Ch {
    Value obj = Value::object();
    bool remove = false;
    bool was_cut = false;
    bool has_cats = false;
    std::vector<Cat> cats;
    std::optional<std::size_t> cut_idx;

    Value start() const {
        const Value *v = obj.find("start_time");
        return v && v->is_number() ? *v : Value::integer(0);
    }
    Value end() const {
        const Value *v = obj.find("end_time");
        return v && v->is_number() ? *v : Value::integer(0);
    }
    void set_start(Value v) { obj.set("start_time", std::move(v)); }
    void set_end(Value v) { obj.set("end_time", std::move(v)); }
};

Ch to_ch(const Value &v) {
    Ch c;
    if (!v.is_object()) return c;
    for (const auto &m : v.members()) {
        if (m.first == "remove") {
            c.remove = true;
        } else if (m.first == "_was_cut") {
            c.was_cut = true;
        } else if (m.first == "_categories") {
            c.has_cats = true;
            if (m.second.type() == Value::Type::Array) {
                for (const Value &t : m.second.items()) {
                    if (t.type() != Value::Type::Array || t.items().size() < 4) continue;
                    const auto &p = t.items();
                    c.cats.push_back({str_of(&p[0]), p[1].is_number() ? p[1] : Value::integer(0),
                                      p[2].is_number() ? p[2] : Value::integer(0), str_of(&p[3])});
                }
            }
        } else if (m.first == "cut_idx") {
            /* Never in an info dict: yt-dlp pops it. */
        } else {
            c.obj.set(m.first, m.second);
        }
    }
    return c;
}

Value cats_value(const std::vector<Cat> &cats) {
    Value out = Value::array();
    for (const Cat &c : cats) {
        Value t = Value::array();
        t.push(Value::string(c.key));
        t.push(c.start);
        t.push(c.end);
        t.push(Value::string(c.name));
        out.push(std::move(t));
    }
    return out;
}

struct Entry {
    Value start;
    std::size_t index;
    Ch ch;
};

/* heapq orders by (start_time, index). */
bool later(const Entry &a, const Entry &b) {
    if (lt(b.start, a.start)) return true;
    if (lt(a.start, b.start)) return false;
    return a.index > b.index;
}

class Arranger {
public:
    explicit Arranger(const ChapterRemoval &r) : r_(r) {}

    ArrangedChapters run(std::vector<Ch> chapters) {
        ArrangedChapters out;
        if (chapters.empty()) return out;
        std::vector<Entry> heap;
        for (std::size_t i = 0; i < chapters.size(); ++i) heap.push_back({chapters[i].start(), i, std::move(chapters[i])});
        std::make_heap(heap.begin(), heap.end(), later);
        auto pop = [&heap]() {
            std::pop_heap(heap.begin(), heap.end(), later);
            Entry e = std::move(heap.back());
            heap.pop_back();
            return e;
        };
        auto push = [&heap](Ch c, std::size_t index) {
            Value s = c.start();
            heap.push_back({std::move(s), index, std::move(c)});
            std::push_heap(heap.begin(), heap.end(), later);
        };
        auto flush = [this](Ch &c) {
            if (c.remove) append_cut(c);
            else append_chapter(c);
        };

        Entry first = pop();
        std::size_t cur_i = first.index;
        Ch cur = std::move(first.ch);
        while (!heap.empty()) {
            Entry e = pop();
            std::size_t i = e.index;
            Ch c = std::move(e.ch);
            /* Apart, or touching: the current one is done. */
            if (!lt(c.start(), cur.end())) {
                flush(cur);
                cur_i = i, cur = std::move(c);
                continue;
            }
            if (cur.remove) {
                if (c.remove) {
                    /* Two cuts overlap: one longer cut. */
                    cur.set_end(py_max(cur.end(), c.end()));
                } else if (lt(cur.end(), c.end())) {
                    /* A cut overlaps the start of a chapter: that part goes, and the rest waits its turn. */
                    c.set_start(cur.end());
                    c.was_cut = true;
                    push(std::move(c), i);
                }
            } else if (c.remove) {
                cur.was_cut = true;
                if (!lt(c.end(), cur.end())) {
                    /* The cut runs past the chapter's end: the chapter ends where the cut starts. */
                    cur.set_end(c.start());
                    append_chapter(cur);
                    cur_i = i, cur = std::move(c);
                    continue;
                }
                /* The cut is inside the chapter. A SponsorBlock chapter whose categories differ on each side splits. */
                if (cur.has_cats) {
                    Ch after = cur;
                    after.set_start(c.end());
                    after.cats.clear();
                    std::vector<Cat> before;
                    for (const Cat &cat : cur.cats) {
                        if (lt(cat.start, c.start())) before.push_back(cat);
                        if (lt(c.end(), cat.end)) after.cats.push_back(cat);
                    }
                    cur.cats = before;
                    if (!same_cats(cur.cats, after.cats)) {
                        push(std::move(after), cur_i);
                        cur.set_end(c.start());
                        append_chapter(cur);
                        cur_i = i, cur = std::move(c);
                        continue;
                    }
                }
                /* Otherwise the chapter just gets shorter by the cut. */
                std::size_t idx = append_cut(c);
                if (!cur.cut_idx) cur.cut_idx = idx;
            } else if (cur.has_cats && !c.has_cats) {
                /* A SponsorBlock chapter overlaps the start of a chapter. */
                if (lt(cur.end(), c.end())) {
                    c.set_start(cur.end());
                    c.was_cut = true;
                    push(std::move(c), i);
                }
            } else {
                /* A SponsorBlock chapter starts inside a chapter or another SponsorBlock chapter. */
                cur.was_cut = true;
                c.was_cut = true;
                if (lt(c.end(), cur.end())) {
                    Ch after = cur;
                    after.set_start(c.end());
                    push(std::move(after), cur_i);
                } else if (lt(cur.end(), c.end())) {
                    Ch after = c;
                    after.set_start(cur.end());
                    push(std::move(after), cur_i);
                    c.set_end(cur.end());
                }
                if (cur.has_cats) {
                    std::vector<Cat> merged = cur.cats;
                    merged.insert(merged.end(), c.cats.begin(), c.cats.end());
                    c.cats = std::move(merged);
                }
                if (cur.cut_idx) c.cut_idx = cur.cut_idx;
                cur.set_end(c.start());
                append_chapter(cur);
                cur_i = i, cur = std::move(c);
            }
        }
        flush(cur);
        out.chapters = rename(std::move(chapters_));
        out.cuts = std::move(cuts_);
        return out;
    }

private:
    std::size_t append_cut(const Ch &c) {
        if (!cuts_.empty() && !lt(cuts_.back().second, c.start())) {
            cuts_.back().second = py_max(cuts_.back().second, c.end());
        } else {
            cuts_.emplace_back(c.start(), c.end());
        }
        return cuts_.size() - 1;
    }

    /* How much of the chapter the cuts inside it take away. Overlapping cuts were merged, so none counts twice. */
    Value excess_duration(Ch &c) {
        std::size_t idx = c.cut_idx.value_or(cuts_.size());
        c.cut_idx.reset();
        Value excess = Value::integer(0);
        for (; idx < cuts_.size(); ++idx) {
            const auto &cut = cuts_[idx];
            if (!lt(cut.first, c.end())) break;
            if (lt(c.start(), cut.second)) {
                excess = add(excess, py_min(cut.second, c.end()));
                excess = sub(excess, py_max(cut.first, c.start()));
            }
        }
        return excess;
    }

    void append_chapter(Ch &c) {
        Value length = sub(sub(c.end(), c.start()), excess_duration(c));
        if (!lt(Value::integer(0), length)) return; /* Cut away completely. */
        Value start = chapters_.empty() ? Value::integer(0) : chapters_.back().end();
        c.set_start(start);
        c.set_end(add(start, length));
        chapters_.push_back(c);
    }

    /* _remove_tiny_rename_sponsors */
    Value rename(std::vector<Ch> chapters) {
        std::vector<Ch> kept;
        const Value one = Value::integer(1);
        for (std::size_t i = 0; i < chapters.size(); ++i) {
            Ch &c = chapters[i];
            const bool last = i + 1 == chapters.size();
            if ((c.was_cut || c.has_cats) && lt(sub(c.end(), c.start()), one)) {
                /* A tiny piece left by a cut joins a neighbour. */
                if (kept.empty()) {
                    if (!last) {
                        chapters[i + 1].set_start(c.start());
                        continue;
                    }
                } else {
                    Ch &prev = kept.back();
                    if (!last) {
                        Ch &next = chapters[i + 1];
                        const bool prev_is_sponsor = prev.obj.find("categories") != nullptr;
                        const bool next_is_sponsor = next.has_cats;
                        if ((!c.has_cats && prev_is_sponsor && !next_is_sponsor) ||
                            (c.has_cats && !prev_is_sponsor && next_is_sponsor)) {
                            next.set_start(c.start());
                            continue;
                        }
                    }
                    prev.set_end(c.end());
                    continue;
                }
            }
            if (c.has_cats && !c.cats.empty()) {
                /* Named after the shortest category in it. */
                const Cat *shortest = &c.cats.front();
                Value best = sub(shortest->end, shortest->start);
                for (const Cat &cat : c.cats) {
                    Value len = sub(cat.end, cat.start);
                    if (lt(len, best)) best = len, shortest = &cat;
                }
                std::vector<std::string> keys, names;
                for (const Cat &cat : c.cats) {
                    add_unique(keys, cat.key);
                    add_unique(names, cat.name);
                }
                Value key_list = Value::array(), name_list = Value::array();
                for (const std::string &k : keys) key_list.push(Value::string(k));
                for (const std::string &n : names) name_list.push(Value::string(n));
                c.obj.set("category", Value::string(shortest->key));
                c.obj.set("categories", std::move(key_list));
                c.obj.set("name", Value::string(shortest->name));
                c.obj.set("category_names", std::move(name_list));
                TemplateOptions t;
                t.sanitize = false;
                t.na_placeholder = r_.na_placeholder;
                std::string title = evaluate_template(r_.chapter_title, c.obj, t);
                c.obj.set("title", Value::string(title));
                /* SponsorBlock chapters with the same title in a row become one. */
                if (!kept.empty() && kept.back().obj.find("categories") && str_of(kept.back().obj.find("title")) == title) {
                    kept.back().set_end(c.end());
                    continue;
                }
            }
            kept.push_back(c);
        }
        Value out = Value::array();
        for (Ch &c : kept) out.push(std::move(c.obj));
        return out;
    }

    const ChapterRemoval &r_;
    std::vector<std::pair<Value, Value>> cuts_;
    std::vector<Ch> chapters_;
};

}  // namespace

void add_sponsorblock_categories(std::vector<std::string> &set, const std::string &value, bool remove) {
    std::vector<std::string> allowed;
    for (const SponsorCategory &c : kSponsorCategories) {
        if (!remove || sponsor_category_skippable(c.key)) allowed.emplace_back(c.key);
    }
    std::vector<std::pair<std::string, std::vector<std::string>>> aliases = {
        {"default", remove ? std::vector<std::string>{"all", "-filler"} : std::vector<std::string>{"all"}},
        {"all", allowed},
    };
    std::vector<std::string> values;
    std::size_t pos = 0;
    while (true) {
        std::size_t comma = value.find(',', pos);
        values.push_back(lower_ascii(strip_ascii(value.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos))));
        if (comma == std::string::npos) break;
        pos = comma + 1;
    }
    try {
        set = from_options(values, aliases, allowed, set);
    } catch (const UnknownValue &u) {
        throw Error(MMRL_ERR_INVALID_ARGUMENT,
                    std::string("wrong CATS for --sponsorblock-") + (remove ? "remove" : "mark") + ": " + u.value);
    }
}

std::vector<std::string> sorted_sponsor_categories(const std::vector<std::string> &set) {
    std::vector<std::string> out;
    for (const SponsorCategory &c : kSponsorCategories) {
        if (std::find(set.begin(), set.end(), c.key) != set.end()) out.emplace_back(c.key);
    }
    return out;
}

void add_remove_chapters(RemoveChapters &out, const std::string &value) {
    const std::string name = "--remove-chapters";
    if (value.empty() || value[0] != '*') {
        try {
            PyRegex check(value);
        } catch (const Error &e) {
            throw Error(MMRL_ERR_INVALID_ARGUMENT, "invalid " + name + " regex \"" + value + "\" - " + e.what());
        }
        out.patterns.push_back(value);
        return;
    }
    static const std::regex timestamp(R"(^(?:(-?)([^-]+))?\s*-\s*(?:(-?)([^-]+))?$)");
    auto parse_timestamp = [](const std::string &x) -> std::optional<double> {
        if (x == "inf" || x == "infinite") return HUGE_VAL;
        return parse_duration(x);
    };
    std::size_t pos = 1;
    while (true) {
        std::size_t comma = value.find(',', pos);
        std::string range = strip_ascii(value.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos));
        std::smatch m;
        std::string err;
        if (range == "-" || !std::regex_match(range, m, timestamp)) {
            err = "Must be of the form \"*start-end\"";
        } else {
            auto start = parse_timestamp(m[2].matched ? m[2].str() : "0");
            auto end = parse_timestamp(m[4].matched ? m[4].str() : "inf");
            if (!start || !end) err = "Must be of the form \"*start-end\"";
            else if (m[1].length() || m[3].length()) err = "Negative timestamps are not allowed";
            else out.ranges.emplace_back(*start, *end);
        }
        if (!err.empty()) throw Error(MMRL_ERR_INVALID_ARGUMENT, "invalid " + name + " time range \"" + value + "\". " + err);
        if (comma == std::string::npos) break;
        pos = comma + 1;
    }
}

std::string sha256_hex(const std::string &bytes) {
    Sha256 s;
    std::string data = bytes;
    const std::uint64_t bits = static_cast<std::uint64_t>(bytes.size()) * 8;
    data += static_cast<char>(0x80);
    while (data.size() % 64 != 56) data += '\0';
    for (int i = 7; i >= 0; --i) data += static_cast<char>((bits >> (8 * i)) & 0xff);
    for (std::size_t i = 0; i < data.size(); i += 64) s.block(reinterpret_cast<const unsigned char *>(data.data() + i));
    static const char *hex = "0123456789abcdef";
    std::string out;
    for (std::uint32_t word : s.h) {
        for (int i = 28; i >= 0; i -= 4) out += hex[(word >> i) & 15];
    }
    return out;
}

std::string sponsorblock_url(const std::string &api, const std::string &video_id, const std::vector<std::string> &categories) {
    std::string base = api.rfind("http://", 0) == 0 || api.rfind("https://", 0) == 0 ? api : "https://" + api;
    return base + "/api/skipSegments/" + sha256_hex(video_id).substr(0, 4) + "?service=YouTube&categories=" +
           quote_plus(json_list(categories)) + "&actionTypes=" + quote_plus(json_list({"skip", "poi", "chapter"}));
}

Value sponsor_chapters(const Value &segments, const Value *duration, const ChapterLogger &log) {
    Value chapters = Value::array();
    std::size_t total = 0;
    if (segments.type() == Value::Type::Array) {
        for (const Value &s : segments.items()) {
            if (!s.is_object()) continue;
            ++total;
            const Value *seg = s.find("segment");
            if (!seg || seg->type() != Value::Type::Array || seg->items().size() < 2) continue;
            Value start = seg->items()[0], end = seg->items()[1];
            const std::string cat = str_of(s.find("category"));
            /* yt-dlp means to skip whole-video segments here, but its check never matches. */
            if (!lt(Value::integer(1), start)) start = Value::integer(0); /* Milliseconds off at the start. */
            if (cat == "poi_highlight") end = add(end, Value::integer(1)); /* A point becomes one second. */
            if (truthy_number(duration) && !lt(Value::integer(1), sub(*duration, end))) end = *duration;
            const Value *vd = s.find("videoDuration");
            double diff = 0;
            if (truthy_number(vd) && duration && duration->is_number()) diff = std::fabs(d(sub(*duration, *vd)));
            double span = d(sub(end, start));
            bool keep = diff < 1 || (diff < 5 && span != 0 && diff / span < 0.05);
            if (!keep) continue;
            Value c = Value::object();
            c.set("start_time", start);
            c.set("end_time", end);
            c.set("category", Value::string(cat));
            Value title = cat == "chapter" ? (s.find("description") ? *s.find("description") : Value()) : Value::string(sponsor_category_name(cat));
            c.set("title", title);
            const Value *type = s.find("actionType");
            c.set("type", type ? *type : Value());
            Value cats = Value::array();
            Value t = Value::array();
            t.push(Value::string(cat));
            t.push(start);
            t.push(end);
            t.push(title);
            cats.push(std::move(t));
            c.set("_categories", std::move(cats));
            chapters.push(std::move(c));
        }
    }
    if (chapters.items().size() != total) {
        say(log, ChapterLog::Warning,
            "Some SponsorBlock segments are from a video of different duration, maybe from an old version of this video");
    }
    if (chapters.items().empty()) {
        say(log, ChapterLog::Info, "[SponsorBlock] No matching segments were found in the SponsorBlock database");
    } else {
        say(log, ChapterLog::Info,
            "[SponsorBlock] Found " + std::to_string(chapters.items().size()) + " segments in the SponsorBlock database");
    }
    return chapters;
}

MarkedChapters mark_chapters_to_remove(const ChapterRemoval &r, const Value &chapters, const Value &sponsors,
                                       const ChapterLogger &log) {
    MarkedChapters out;
    if (chapters.type() == Value::Type::Array) out.chapters = chapters;
    if (sponsors.type() == Value::Type::Array) out.sponsors = sponsors;
    const std::string tag = "[ModifyChapters] ";
    if (!r.patterns.empty()) {
        std::vector<PyRegex> regexes;
        for (const std::string &p : r.patterns) regexes.emplace_back(p);
        bool warn = true;
        if (out.chapters.items().empty()) {
            say(log, ChapterLog::Info, tag + "Chapter information is unavailable");
            warn = false;
        }
        for (Value &c : out.chapters.items()) {
            const std::string title = str_of(c.find("title"));
            for (const PyRegex &re : regexes) {
                if (re.search(title)) {
                    c.set("remove", Value::boolean(true));
                    warn = false;
                    break;
                }
            }
        }
        if (warn) say(log, ChapterLog::Info, tag + "There are no chapters matching the regex");
    }
    std::vector<std::string> remove;
    for (const std::string &cat : r.sponsor_categories) {
        if (sponsor_category_skippable(cat)) remove.push_back(cat);
    }
    if (!remove.empty()) {
        bool warn = true;
        if (out.sponsors.items().empty()) {
            say(log, ChapterLog::Info, tag + "SponsorBlock information is unavailable");
            warn = false;
        }
        for (Value &c : out.sponsors.items()) {
            if (std::find(remove.begin(), remove.end(), str_of(c.find("category"))) != remove.end()) {
                c.set("remove", Value::boolean(true));
                warn = false;
            }
        }
        if (warn) say(log, ChapterLog::Info, tag + "There are no matching SponsorBlock chapters");
    }
    for (const auto &range : r.ranges) {
        Value start = duration_value(range.first), end = duration_value(range.second);
        Value c = Value::object();
        c.set("start_time", start);
        c.set("end_time", end);
        c.set("category", Value::string("manually_removed"));
        c.set("_categories", cats_value({{"manually_removed", start, end, "Manually removed"}}));
        c.set("remove", Value::boolean(true));
        out.sponsors.push(std::move(c));
    }
    return out;
}

ArrangedChapters arrange_chapters(const ChapterRemoval &r, const Value &marked_chapters, const Value &marked_sponsors) {
    std::vector<Ch> all;
    for (const Value *list : {&marked_chapters, &marked_sponsors}) {
        if (list->type() != Value::Type::Array) continue;
        for (const Value &v : list->items()) all.push_back(to_ch(v));
    }
    return Arranger(r).run(std::move(all));
}

std::vector<Value> make_concat_opts(const std::vector<std::pair<Value, Value>> &cuts, double duration) {
    auto fmt = [](const Value &v) {
        char buf[64];
        std::snprintf(buf, sizeof buf, "%.6f", d(v));
        return Value::string(buf);
    };
    std::vector<Value> opts{Value::object()};
    for (const auto &cut : cuts) {
        if (eq(cut.first, Value::integer(0))) {
            opts.back().set("inpoint", fmt(cut.second));
            continue;
        }
        opts.back().set("outpoint", fmt(cut.first));
        if (d(cut.second) < duration) {
            Value next = Value::object();
            next.set("inpoint", fmt(cut.second));
            opts.push_back(std::move(next));
        }
    }
    return opts;
}

}  // namespace mmrl
