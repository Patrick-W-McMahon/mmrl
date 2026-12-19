/*
 * SQLite reader tests. tests/tools/gen_sqlite_vectors.py wrote the files in
 * tests/fixtures/sqlite with Python's sqlite3 module, and what sqlite3 reads
 * back from them is in tests/fixtures/sqlite_vectors.json.
 */
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>

#include "sqlite.hpp"
#include "value.hpp"

using mmrl::Value;
namespace sq = mmrl::sqlite;

namespace {

int failures = 0;
int checked = 0;

void expect(const std::string &what, const std::string &want, const std::string &got) {
    ++checked;
    if (want == got) return;
    ++failures;
    std::fprintf(stderr, "%s\n  want: [%s]\n  got:  [%s]\n", what.c_str(), want.c_str(), got.c_str());
}

std::string read_file(const std::string &path) {
    std::ifstream f(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(f), {});
}

std::string hex(const std::string &s) {
    static const char d[] = "0123456789abcdef";
    std::string out;
    for (unsigned char c : s) {
        out += d[c >> 4];
        out += d[c & 15];
    }
    return out;
}

std::string show(const sq::Value &v) {
    switch (v.type) {
    case sq::Value::Null: return "null";
    case sq::Value::Integer: return "i:" + std::to_string(v.integer);
    case sq::Value::Real: return "r:" + mmrl::python_float(v.real);
    case sq::Value::Text: return "t:" + v.bytes;
    case sq::Value::Blob: return "b:" + hex(v.bytes);
    }
    return "?";
}

std::string show(const Value &v) {
    if (v.is_null()) return "null";
    if (const Value *x = v.find("i")) return "i:" + x->as_string();
    if (const Value *x = v.find("r")) return "r:" + x->as_string();
    if (const Value *x = v.find("t")) return "t:" + x->as_string();
    if (const Value *x = v.find("b")) return "b:" + x->as_string();
    return "?";
}

void like_tests() {
    struct L {
        const char *text, *pattern;
        bool match;
    } cases[] = {
        {"userContextId=5", "%userContextId=5", true},
        {"^userContextId=5", "%userContextId=5", true},
        {"^userContextId=55", "%userContextId=5", false},
        {"^userContextId=5&firstPartyDomain=x", "%userContextId=5&%", true},
        {"^USERCONTEXTID=5", "%usercontextid=5", true},
        {"abc", "a_c", true},
        {"a\xc3\xa9" "c", "a_c", true},
        {"ac", "a_c", false},
        {"", "%", true},
        {"", "", true},
        {"x", "", false},
        {"aXbXc", "a%b%c", true},
        {"aXbXd", "a%b%c", false},
        {"mississippi", "%iss%ppi", true},
    };
    for (const L &l : cases) {
        ++checked;
        if (sq::like(l.text, l.pattern) != l.match) {
            ++failures;
            std::fprintf(stderr, "LIKE '%s' '%s': want %d\n", l.text, l.pattern, l.match);
        }
    }
}

}  // namespace

int main() {
    const std::string fixtures = MMRL_TEST_FIXTURES;
    Value doc;
    if (!mmrl::read_json(read_file(fixtures + "/sqlite_vectors.json"), doc)) {
        std::fprintf(stderr, "cannot read sqlite_vectors.json\n");
        return 1;
    }
    for (const auto &kv : doc.find("cases")->members()) {
        const std::string &name = kv.first;
        const Value &want = kv.second;
        std::string error = "<none>";
        std::string got_version, got_tables;
        std::string want_tables;
        try {
            sq::Database db(read_file(fixtures + "/sqlite/" + name + ".db"));
            got_version = std::to_string(db.user_version());
            if (const Value *tables = want.find("tables")) {
                for (const auto &t : tables->members()) {
                    std::string cols;
                    for (const sq::Column &c : db.columns(t.first)) cols += c.name + "|";
                    std::string want_cols;
                    for (const Value &c : t.second.find("columns")->items()) want_cols += c.as_string() + "|";
                    expect(name + ": columns of " + t.first, want_cols, cols);
                    std::size_t row = 0;
                    const auto &want_rows = t.second.find("rows")->items();
                    db.scan(t.first, [&](const std::vector<sq::Value> &values) {
                        std::string got, w;
                        for (const sq::Value &v : values) got += show(v) + ", ";
                        if (row < want_rows.size()) {
                            for (const Value &v : want_rows[row].items()) w += show(v) + ", ";
                        } else {
                            w = "<no row>";
                        }
                        expect(name + ": " + t.first + " row " + std::to_string(row), w, got);
                        ++row;
                    });
                    expect(name + ": rows of " + t.first, std::to_string(want_rows.size()), std::to_string(row));
                }
            } else {
                /* sqlite3 gave an error: reading every table must give it too. */
                for (const std::string &t : db.tables()) db.scan(t, [](const std::vector<sq::Value> &) {});
            }
        } catch (const sq::DatabaseError &e) {
            error = e.what();
        }
        const Value *want_error = want.find("error");
        expect(name + ": error", want_error ? want_error->as_string() : "<none>", error);
        if (!want_error) expect(name + ": user_version", std::to_string(want.find("user_version")->as_int()), got_version);
    }
    {
        /* A table the file doesn't have. */
        std::string error;
        try {
            sq::Database db(read_file(fixtures + "/sqlite/types.db"));
            db.scan("moz_cookies", [](const std::vector<sq::Value> &) {});
        } catch (const sq::DatabaseError &e) {
            error = e.what();
        }
        expect("missing table", "no such table: moz_cookies", error);
    }
    like_tests();
    std::printf("sqlite: %d checks, %d failures\n", checked, failures);
    return failures ? 1 : 0;
}
