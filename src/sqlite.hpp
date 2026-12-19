/*
 * A read-only reader for SQLite database files.
 *
 * yt-dlp reads browser cookie databases with Python's sqlite3 module, from a
 * copy of the database file. MMRL reads the same file itself: the header, the
 * schema table and the table b-trees (with overflow pages), as the SQLite file
 * format document describes them. A table's rows come in rowid order, the
 * order a plain SELECT without ORDER BY gives them. Like a copied file opened
 * by sqlite3, only the main file is read, not a write-ahead log beside it.
 */
#ifndef MMRL_SQLITE_HPP
#define MMRL_SQLITE_HPP

#include <cstdint>
#include <functional>
#include <stdexcept>
#include <string>
#include <vector>

namespace mmrl::sqlite {

struct Value {
    enum Type { Null, Integer, Real, Text, Blob };
    Type type = Null;
    long long integer = 0;
    double real = 0;
    std::string bytes; /* Text (as UTF-8) or blob. */
};

/* What sqlite3 would raise; what() is its message, such as "file is not a database"
   or "no such table: moz_cookies". */
class DatabaseError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

struct Column {
    std::string name;
    bool rowid_alias = false; /* INTEGER PRIMARY KEY: the rowid is its value. */
    bool stored = true;       /* False for a virtual generated column. */
    bool real = false;        /* REAL affinity: an integer stored there reads as a float. */
    Value default_value;      /* For rows written before ALTER TABLE ADD COLUMN. */
};

class Database {
public:
    /* The file's bytes. An empty file is an empty database. Throws DatabaseError. */
    explicit Database(std::string data);

    /* PRAGMA user_version. */
    std::int32_t user_version() const;

    /* The tables, in the schema's order. */
    std::vector<std::string> tables() const;

    /* The columns of a table, as PRAGMA table_info lists them; empty for no such table. */
    std::vector<Column> columns(const std::string &table) const;

    /* Each row of a table, every column in order, in rowid order. Throws DatabaseError. */
    void scan(const std::string &table, const std::function<void(const std::vector<Value> &)> &row) const;

private:
    struct Table {
        std::string name;
        std::uint32_t root = 0;
        std::vector<Column> columns;
        bool without_rowid = false;
    };
    const Table *find(const std::string &name) const;
    void walk(std::uint32_t root, const std::function<void(long long, const std::string &)> &cell) const;
    std::string payload(const unsigned char *p, std::size_t avail, std::uint64_t size, std::size_t page_end) const;
    const unsigned char *page(std::uint32_t number) const;

    std::string data_;
    std::uint32_t page_size_ = 0, usable_ = 0, pages_ = 0;
    int encoding_ = 1; /* 1 UTF-8, 2 UTF-16le, 3 UTF-16be. */
    std::vector<Table> tables_;
};

/* SQL's LIKE without ESCAPE: % and _, case-insensitive for ASCII letters. */
bool like(const std::string &text, const std::string &pattern);

/* Parses the column definitions of a CREATE TABLE statement. without_rowid is set for
   WITHOUT ROWID tables. Throws DatabaseError for SQL it cannot read. */
std::vector<Column> parse_create_table(const std::string &sql, bool &without_rowid);

}  // namespace mmrl::sqlite

#endif
