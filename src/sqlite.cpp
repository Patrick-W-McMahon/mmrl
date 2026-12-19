/* A read-only SQLite file reader; see sqlite.hpp. */
#include "sqlite.hpp"

#include <cctype>
#include <cstring>
#include <set>

namespace mmrl::sqlite {

namespace {

const char kMalformed[] = "database disk image is malformed";
const char kNotDatabase[] = "file is not a database";

std::uint32_t be16(const unsigned char *p) { return (std::uint32_t(p[0]) << 8) | p[1]; }
std::uint32_t be32(const unsigned char *p) {
    return (std::uint32_t(p[0]) << 24) | (std::uint32_t(p[1]) << 16) | (std::uint32_t(p[2]) << 8) | p[3];
}

/* A varint at p, at most end - p bytes. */
std::uint64_t varint(const unsigned char *&p, const unsigned char *end) {
    std::uint64_t v = 0;
    for (int i = 0; i < 9; ++i) {
        if (p >= end) throw DatabaseError(kMalformed);
        const unsigned char b = *p++;
        if (i == 8) return (v << 8) | b;
        v = (v << 7) | (b & 0x7f);
        if (!(b & 0x80)) return v;
    }
    return v;
}

std::string lower(std::string s) {
    for (char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool iequal(const std::string &a, const std::string &b) { return lower(a) == lower(b); }

void put_utf8(std::string &out, std::uint32_t cp) {
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xc0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3f));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xe0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3f));
        out += static_cast<char>(0x80 | (cp & 0x3f));
    } else {
        out += static_cast<char>(0xf0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3f));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3f));
        out += static_cast<char>(0x80 | (cp & 0x3f));
    }
}

/* UTF-16 text as SQLite gives it in UTF-8: an unpaired surrogate becomes U+FFFD. */
std::string utf16_to_utf8(const std::string &in, bool big_endian) {
    std::string out;
    const std::size_t n = in.size() / 2;
    auto unit = [&](std::size_t i) {
        const unsigned char a = static_cast<unsigned char>(in[2 * i]), b = static_cast<unsigned char>(in[2 * i + 1]);
        return big_endian ? std::uint32_t((a << 8) | b) : std::uint32_t((b << 8) | a);
    };
    for (std::size_t i = 0; i < n; ++i) {
        std::uint32_t u = unit(i);
        if (u >= 0xd800 && u < 0xdc00 && i + 1 < n) {
            const std::uint32_t v = unit(i + 1);
            if (v >= 0xdc00 && v < 0xe000) {
                put_utf8(out, 0x10000 + ((u - 0xd800) << 10) + (v - 0xdc00));
                ++i;
                continue;
            }
        }
        if (u >= 0xd800 && u < 0xe000) u = 0xfffd;
        put_utf8(out, u);
    }
    return out;
}

/* A record's values, in the order stored. */
std::vector<Value> decode_record(const std::string &record, int encoding) {
    const auto *p = reinterpret_cast<const unsigned char *>(record.data());
    const auto *end = p + record.size();
    const unsigned char *q = p;
    const std::uint64_t header = varint(q, end);
    if (header > record.size() || header == 0) throw DatabaseError(kMalformed);
    std::vector<std::uint64_t> types;
    while (q < p + header) types.push_back(varint(q, p + header));
    const unsigned char *body = p + header;
    std::vector<Value> values;
    values.reserve(types.size());
    for (std::uint64_t st : types) {
        Value x;
        std::size_t len = 0;
        if (st >= 1 && st <= 6) {
            static const std::size_t kLen[] = {0, 1, 2, 3, 4, 6, 8};
            len = kLen[st];
            x.type = Value::Integer;
        } else if (st == 7) {
            len = 8;
            x.type = Value::Real;
        } else if (st == 8 || st == 9) {
            x.type = Value::Integer;
            x.integer = st == 9;
        } else if (st == 10 || st == 11) {
            throw DatabaseError(kMalformed);
        } else if (st >= 12) {
            len = static_cast<std::size_t>((st - 12) / 2);
            x.type = st % 2 ? Value::Text : Value::Blob;
        }
        if (static_cast<std::size_t>(end - body) < len) throw DatabaseError(kMalformed);
        if (x.type == Value::Integer && st >= 1 && st <= 6) {
            unsigned long long n = (body[0] & 0x80) ? ~0ULL : 0;
            for (std::size_t k = 0; k < len; ++k) n = (n << 8) | body[k];
            x.integer = static_cast<long long>(n);
        } else if (x.type == Value::Real) {
            unsigned long long n = 0;
            for (std::size_t k = 0; k < 8; ++k) n = (n << 8) | body[k];
            std::memcpy(&x.real, &n, 8);
        } else if (x.type == Value::Text || x.type == Value::Blob) {
            x.bytes.assign(reinterpret_cast<const char *>(body), len);
            if (x.type == Value::Text && encoding != 1) x.bytes = utf16_to_utf8(x.bytes, encoding == 3);
        }
        body += len;
        values.push_back(std::move(x));
    }
    return values;
}

/* ---- CREATE TABLE ---- */

struct Token {
    enum Kind { Word, Quoted, String, Number, Punct } kind;
    std::string text;
};

std::vector<Token> tokenize(const std::string &sql) {
    std::vector<Token> out;
    std::size_t i = 0;
    const std::size_t n = sql.size();
    auto bad = [] { return DatabaseError("cannot read the table's SQL"); };
    while (i < n) {
        const unsigned char c = static_cast<unsigned char>(sql[i]);
        if (std::isspace(c)) {
            ++i;
        } else if (c == '-' && i + 1 < n && sql[i + 1] == '-') {
            while (i < n && sql[i] != '\n') ++i;
        } else if (c == '/' && i + 1 < n && sql[i + 1] == '*') {
            const std::size_t e = sql.find("*/", i + 2);
            i = e == std::string::npos ? n : e + 2;
        } else if (c == '\'' || c == '"' || c == '`') {
            std::string text;
            ++i;
            for (;;) {
                if (i >= n) throw bad();
                if (sql[i] == static_cast<char>(c)) {
                    if (i + 1 < n && sql[i + 1] == static_cast<char>(c)) {
                        text += static_cast<char>(c);
                        i += 2;
                        continue;
                    }
                    ++i;
                    break;
                }
                text += sql[i++];
            }
            out.push_back({c == '\'' ? Token::String : Token::Quoted, text});
        } else if (c == '[') {
            const std::size_t e = sql.find(']', i);
            if (e == std::string::npos) throw bad();
            out.push_back({Token::Quoted, sql.substr(i + 1, e - i - 1)});
            i = e + 1;
        } else if (std::isdigit(c) || (c == '.' && i + 1 < n && std::isdigit(static_cast<unsigned char>(sql[i + 1])))) {
            std::size_t s = i;
            while (i < n && (std::isalnum(static_cast<unsigned char>(sql[i])) || sql[i] == '.' ||
                             ((sql[i] == '+' || sql[i] == '-') && (sql[i - 1] == 'e' || sql[i - 1] == 'E'))))
                ++i;
            out.push_back({Token::Number, sql.substr(s, i - s)});
        } else if (std::isalpha(c) || c == '_' || c >= 0x80 || c == '$') {
            std::size_t s = i;
            while (i < n && (std::isalnum(static_cast<unsigned char>(sql[i])) || sql[i] == '_' || sql[i] == '$' ||
                             static_cast<unsigned char>(sql[i]) >= 0x80))
                ++i;
            out.push_back({Token::Word, sql.substr(s, i - s)});
        } else {
            out.push_back({Token::Punct, std::string(1, static_cast<char>(c))});
            ++i;
        }
    }
    return out;
}

bool is_word(const Token &t, const char *word) { return t.kind == Token::Word && iequal(t.text, word); }

/* A DEFAULT value: a literal, or NULL for anything else. */
Value default_of(const std::vector<Token> &def, std::size_t i) {
    Value v;
    if (i >= def.size()) return v;
    bool negative = false;
    if (def[i].kind == Token::Punct && (def[i].text == "-" || def[i].text == "+")) {
        negative = def[i].text == "-";
        ++i;
        if (i >= def.size()) return v;
    }
    const Token &t = def[i];
    if (t.kind == Token::String) {
        v.type = Value::Text;
        v.bytes = t.text;
    } else if (t.kind == Token::Number) {
        const std::string &s = t.text;
        const bool is_real = s.find_first_of(".eE") != std::string::npos && s.rfind("0x", 0) != 0;
        try {
            if (is_real) {
                v.type = Value::Real;
                v.real = std::stod(s) * (negative ? -1 : 1);
            } else {
                v.type = Value::Integer;
                v.integer = static_cast<long long>(std::stoull(s, nullptr, 0)) * (negative ? -1 : 1);
            }
        } catch (const std::exception &) {
            v = Value{};
        }
    } else if (is_word(t, "TRUE") || is_word(t, "FALSE")) {
        v.type = Value::Integer;
        v.integer = is_word(t, "TRUE") ? 1 : 0;
    }
    return v;
}

}  // namespace

std::vector<Column> parse_create_table(const std::string &sql, bool &without_rowid) {
    const std::vector<Token> t = tokenize(sql);
    without_rowid = false;
    std::size_t i = 0;
    auto bad = [] { return DatabaseError("cannot read the table's SQL"); };
    if (i >= t.size() || !is_word(t[i], "CREATE")) throw bad();
    while (i < t.size() && !(t[i].kind == Token::Punct && t[i].text == "(")) {
        if (is_word(t[i], "AS")) throw bad();
        ++i;
    }
    if (i >= t.size()) throw bad();
    ++i;
    /* Split the definitions at top-level commas. */
    std::vector<std::vector<Token>> defs(1);
    int depth = 0;
    for (; i < t.size(); ++i) {
        if (t[i].kind == Token::Punct && t[i].text == "(") {
            ++depth;
        } else if (t[i].kind == Token::Punct && t[i].text == ")") {
            if (depth == 0) break;
            --depth;
        } else if (depth == 0 && t[i].kind == Token::Punct && t[i].text == ",") {
            defs.emplace_back();
            continue;
        }
        defs.back().push_back(t[i]);
    }
    if (i >= t.size()) throw bad();
    for (std::size_t j = i + 1; j + 1 < t.size(); ++j) {
        if (is_word(t[j], "WITHOUT") && is_word(t[j + 1], "ROWID")) without_rowid = true;
    }

    std::vector<Column> columns;
    std::vector<std::string> types;
    std::vector<std::string> table_pk;
    static const char *const kTableConstraint[] = {"CONSTRAINT", "PRIMARY", "UNIQUE", "CHECK", "FOREIGN"};
    static const char *const kColumnConstraint[] = {"CONSTRAINT", "PRIMARY", "NOT",        "NULL",      "UNIQUE",
                                                    "CHECK",      "DEFAULT", "COLLATE",    "REFERENCES", "GENERATED",
                                                    "AS"};
    for (const auto &def : defs) {
        if (def.empty()) throw bad();
        bool constraint = false;
        if (def[0].kind == Token::Word) {
            for (const char *k : kTableConstraint) constraint = constraint || is_word(def[0], k);
        }
        if (constraint) {
            /* A table PRIMARY KEY of one column. */
            for (std::size_t j = 0; j + 1 < def.size(); ++j) {
                if (is_word(def[j], "PRIMARY") && is_word(def[j + 1], "KEY")) {
                    std::size_t k = j + 2;
                    if (k < def.size() && def[k].text == "(") {
                        ++k;
                        std::vector<std::string> names;
                        int d = 0;
                        bool first = true;
                        for (; k < def.size(); ++k) {
                            if (def[k].text == "(" && def[k].kind == Token::Punct) ++d;
                            if (def[k].text == ")" && def[k].kind == Token::Punct) {
                                if (d == 0) break;
                                --d;
                            }
                            if (d == 0 && def[k].kind == Token::Punct && def[k].text == ",") {
                                first = true;
                                continue;
                            }
                            if (first && (def[k].kind == Token::Word || def[k].kind == Token::Quoted ||
                                          def[k].kind == Token::String)) {
                                names.push_back(def[k].text);
                                first = false;
                            }
                        }
                        table_pk = names;
                    }
                }
            }
            continue;
        }
        if (def[0].kind != Token::Word && def[0].kind != Token::Quoted && def[0].kind != Token::String) throw bad();
        Column c;
        c.name = def[0].text;
        std::size_t j = 1;
        std::string type;
        for (; j < def.size(); ++j) {
            bool stop = false;
            for (const char *k : kColumnConstraint) stop = stop || is_word(def[j], k);
            if (stop) break;
            if (!type.empty() && def[j].kind == Token::Word) type += ' ';
            type += def[j].text;
        }
        bool generated = false, stored = false, pk = false, pk_desc = false;
        for (std::size_t k = j; k < def.size(); ++k) {
            if (is_word(def[k], "PRIMARY") && k + 1 < def.size() && is_word(def[k + 1], "KEY")) {
                pk = true;
                if (k + 2 < def.size() && is_word(def[k + 2], "DESC")) pk_desc = true;
            }
            if (is_word(def[k], "DEFAULT")) c.default_value = default_of(def, k + 1);
            if (is_word(def[k], "GENERATED") || is_word(def[k], "AS")) generated = true;
            if (is_word(def[k], "STORED")) stored = true;
        }
        if (generated && !stored) c.stored = false;
        {
            /* The affinity rules of section 3.1 of SQLite's datatype document. */
            const std::string up = lower(type);
            const bool has_int = up.find("int") != std::string::npos;
            const bool has_text = up.find("char") != std::string::npos || up.find("clob") != std::string::npos ||
                                  up.find("text") != std::string::npos;
            const bool has_blob = up.find("blob") != std::string::npos || up.empty();
            c.real = !has_int && !has_text && !has_blob &&
                     (up.find("real") != std::string::npos || up.find("floa") != std::string::npos ||
                      up.find("doub") != std::string::npos);
        }
        c.rowid_alias = pk && !pk_desc && iequal(type, "INTEGER");
        columns.push_back(c);
        types.push_back(type);
    }
    if (table_pk.size() == 1) {
        for (std::size_t k = 0; k < columns.size(); ++k) {
            if (iequal(columns[k].name, table_pk[0]) && iequal(types[k], "INTEGER")) columns[k].rowid_alias = true;
        }
    }
    if (without_rowid) {
        for (Column &c : columns) c.rowid_alias = false;
    }
    /* Only one column can be the rowid. */
    bool seen = false;
    for (Column &c : columns) {
        if (c.rowid_alias && seen) c.rowid_alias = false;
        seen = seen || c.rowid_alias;
    }
    return columns;
}

bool like(const std::string &text, const std::string &pattern) {
    /* Iterative matching with backtracking to the last %. Letters fold as ASCII; _ is one UTF-8 character. */
    auto fold = [](unsigned char c) { return static_cast<unsigned char>(std::tolower(c)); };
    auto char_len = [](const std::string &s, std::size_t i) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        std::size_t n = c < 0x80 ? 1 : c >= 0xf0 ? 4 : c >= 0xe0 ? 3 : c >= 0xc0 ? 2 : 1;
        return std::min(n, s.size() - i);
    };
    std::size_t t = 0, p = 0, star_p = std::string::npos, star_t = 0;
    while (t < text.size()) {
        if (p < pattern.size() && pattern[p] == '%') {
            star_p = ++p;
            star_t = t;
        } else if (p < pattern.size() && pattern[p] == '_') {
            t += char_len(text, t);
            ++p;
        } else if (p < pattern.size() && fold(static_cast<unsigned char>(pattern[p])) ==
                                             fold(static_cast<unsigned char>(text[t]))) {
            ++t;
            ++p;
        } else if (star_p != std::string::npos) {
            star_t += char_len(text, star_t);
            t = star_t;
            p = star_p;
        } else {
            return false;
        }
    }
    while (p < pattern.size() && pattern[p] == '%') ++p;
    return p == pattern.size();
}

/* ---- The file ---- */

Database::Database(std::string data) : data_(std::move(data)) {
    if (data_.empty()) return; /* sqlite3 opens an empty file as an empty database. */
    if (data_.size() < 100 || std::memcmp(data_.data(), "SQLite format 3", 16) != 0) throw DatabaseError(kNotDatabase);
    const auto *h = reinterpret_cast<const unsigned char *>(data_.data());
    std::uint32_t size = be16(h + 16);
    if (size == 1) size = 65536;
    if (size < 512 || size > 65536 || (size & (size - 1)) || h[21] != 64 || h[22] != 32 || h[23] != 32)
        throw DatabaseError(kNotDatabase);
    page_size_ = size;
    if (h[20] > size - 480) throw DatabaseError(kNotDatabase);
    usable_ = size - h[20];
    const std::uint32_t in_header = be32(h + 28);
    pages_ = static_cast<std::uint32_t>(data_.size() / size);
    if (in_header && be32(h + 24) == be32(h + 92)) pages_ = in_header;
    if (pages_ == 0) throw DatabaseError(kNotDatabase);
    encoding_ = static_cast<int>(be32(h + 56));
    if (encoding_ == 0) encoding_ = 1;
    if (encoding_ < 1 || encoding_ > 3) throw DatabaseError(kMalformed);

    /* The schema table: type, name, tbl_name, rootpage, sql. */
    walk(1, [&](long long, const std::string &record) {
        const std::vector<Value> v = decode_record(record, encoding_);
        if (v.size() < 5 || v[0].type != Value::Text || v[0].bytes != "table") return;
        if (v[3].type != Value::Integer || v[4].type != Value::Text) return;
        Table t;
        t.name = v[1].bytes;
        t.root = static_cast<std::uint32_t>(v[3].integer);
        if (v[3].integer <= 0 || v[3].integer > pages_) throw DatabaseError(kMalformed);
        t.columns = parse_create_table(v[4].bytes, t.without_rowid);
        tables_.push_back(std::move(t));
    });
}

const unsigned char *Database::page(std::uint32_t number) const {
    if (number == 0 || number > pages_ || std::size_t(number) * page_size_ > data_.size()) throw DatabaseError(kMalformed);
    return reinterpret_cast<const unsigned char *>(data_.data()) + std::size_t(number - 1) * page_size_;
}

std::int32_t Database::user_version() const {
    if (data_.empty()) return 0;
    return static_cast<std::int32_t>(be32(reinterpret_cast<const unsigned char *>(data_.data()) + 60));
}

const Database::Table *Database::find(const std::string &name) const {
    for (const Table &t : tables_) {
        if (iequal(t.name, name)) return &t;
    }
    return nullptr;
}

std::vector<std::string> Database::tables() const {
    std::vector<std::string> out;
    for (const Table &t : tables_) out.push_back(t.name);
    return out;
}

std::vector<Column> Database::columns(const std::string &table) const {
    const Table *t = find(table);
    return t ? t->columns : std::vector<Column>{};
}

std::string Database::payload(const unsigned char *p, std::size_t avail, std::uint64_t size, std::size_t) const {
    const std::uint64_t u = usable_;
    const std::uint64_t x = u - 35;
    std::uint64_t local = size;
    if (size > x) {
        const std::uint64_t m = ((u - 12) * 32 / 255) - 23;
        const std::uint64_t k = m + ((size - m) % (u - 4));
        local = k <= x ? k : m;
    }
    if (local > avail || (local < size && local + 4 > avail)) throw DatabaseError(kMalformed);
    std::string out(reinterpret_cast<const char *>(p), static_cast<std::size_t>(local));
    if (local == size) return out;
    std::uint32_t next = be32(p + local);
    std::set<std::uint32_t> seen;
    while (out.size() < size) {
        if (!seen.insert(next).second) throw DatabaseError(kMalformed);
        const unsigned char *o = page(next);
        const std::size_t take = static_cast<std::size_t>(std::min<std::uint64_t>(size - out.size(), u - 4));
        out.append(reinterpret_cast<const char *>(o + 4), take);
        next = be32(o);
    }
    return out;
}

void Database::walk(std::uint32_t root, const std::function<void(long long, const std::string &)> &cell) const {
    struct Frame {
        std::uint32_t page;
        std::size_t next; /* The next cell; the cell count means the right-most child. */
    };
    std::vector<Frame> stack{{root, 0}};
    std::set<std::uint32_t> seen{root};
    while (!stack.empty()) {
        Frame &f = stack.back();
        const unsigned char *pg = page(f.page);
        const std::size_t hdr = f.page == 1 ? 100 : 0;
        const unsigned char *bh = pg + hdr;
        const unsigned char kind = bh[0];
        const std::size_t count = be16(bh + 3);
        const unsigned char *end = pg + usable_;
        if (kind == 13) {
            const std::size_t pointers = hdr + 8;
            if (pointers + 2 * count > usable_) throw DatabaseError(kMalformed);
            for (std::size_t i = 0; i < count; ++i) {
                const std::uint32_t off = be16(pg + pointers + 2 * i);
                if (off < pointers + 2 * count || off >= usable_) throw DatabaseError(kMalformed);
                const unsigned char *p = pg + off;
                const std::uint64_t size = varint(p, end);
                const std::uint64_t rowid = varint(p, end);
                cell(static_cast<long long>(rowid), payload(p, static_cast<std::size_t>(end - p), size, usable_));
            }
            stack.pop_back();
        } else if (kind == 5) {
            const std::size_t pointers = hdr + 12;
            if (pointers + 2 * count > usable_) throw DatabaseError(kMalformed);
            std::uint32_t child;
            if (f.next < count) {
                const std::uint32_t off = be16(pg + pointers + 2 * f.next);
                if (off + 4 > usable_) throw DatabaseError(kMalformed);
                child = be32(pg + off);
            } else if (f.next == count) {
                child = be32(bh + 8);
            } else {
                stack.pop_back();
                continue;
            }
            ++f.next;
            if (!seen.insert(child).second || stack.size() > 64) throw DatabaseError(kMalformed);
            stack.push_back({child, 0});
        } else {
            throw DatabaseError(kMalformed);
        }
    }
}

void Database::scan(const std::string &name, const std::function<void(const std::vector<Value> &)> &row) const {
    const Table *t = find(name);
    if (!t) throw DatabaseError("no such table: " + name);
    if (t->without_rowid) throw DatabaseError("MMRL cannot read WITHOUT ROWID tables: " + name);
    walk(t->root, [&](long long rowid, const std::string &record) {
        const std::vector<Value> stored = decode_record(record, encoding_);
        std::vector<Value> values;
        values.reserve(t->columns.size());
        std::size_t field = 0;
        for (const Column &c : t->columns) {
            Value x;
            if (c.stored) x = field < stored.size() ? stored[field++] : c.default_value;
            if (c.real && x.type == Value::Integer) {
                x.type = Value::Real;
                x.real = static_cast<double>(x.integer);
            }
            if (c.rowid_alias && x.type == Value::Null) {
                x.type = Value::Integer;
                x.integer = rowid;
            }
            values.push_back(std::move(x));
        }
        row(values);
    });
}

}  // namespace mmrl::sqlite
