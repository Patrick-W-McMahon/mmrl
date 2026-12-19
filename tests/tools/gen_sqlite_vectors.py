"""Writes SQLite files with Python's sqlite3 module and what sqlite3 reads back from them.

Run: python -I tests/tools/gen_sqlite_vectors.py tests/fixtures

It writes tests/fixtures/sqlite/*.db and tests/fixtures/sqlite_vectors.json. For
each file the JSON gives PRAGMA user_version, and for each table its columns
(PRAGMA table_info) and every row of SELECT *, or the error sqlite3 raises.
"""
import json
import os
import random
import sqlite3
import sys
import tempfile


def value(v):
    if v is None:
        return None
    if isinstance(v, int):
        return {'i': str(v)}
    if isinstance(v, float):
        return {'r': repr(v)}
    if isinstance(v, str):
        return {'t': v}
    return {'b': bytes(v).hex()}


def build(path, statements, pragmas=()):
    con = sqlite3.connect(path)
    for p in pragmas:
        con.execute(p)
    for s in statements:
        if isinstance(s, tuple):
            con.executemany(s[0], s[1])
        else:
            con.execute(s)
    con.commit()
    con.close()


def expect(path):
    out = {}
    try:
        con = sqlite3.connect(path)
        out['user_version'] = con.execute('PRAGMA user_version').fetchone()[0]
        tables = [r[0] for r in con.execute("SELECT name FROM sqlite_schema WHERE type = 'table' ORDER BY rowid")]
        out['tables'] = {}
        for t in tables:
            q = t.replace('"', '""')
            cols = [r[1] for r in con.execute(f'PRAGMA table_info("{q}")')]
            rows = [[value(v) for v in r] for r in con.execute(f'SELECT * FROM "{q}"')]
            out['tables'][t] = {'columns': cols, 'rows': rows}
        con.close()
    except sqlite3.Error as e:
        out = {'error': str(e)}
    return out


def ints():
    vals = [0, 1, -1, 127, 128, -128, -129, 255, 256, 32767, 32768, -32769, 2 ** 23, -2 ** 23 - 1,
            2 ** 31 - 1, 2 ** 31, -2 ** 31 - 1, 2 ** 47, -2 ** 47 - 1, 2 ** 48, 2 ** 63 - 1, -2 ** 63]
    return [(v,) for v in vals]


def main():
    out_dir = sys.argv[1]
    db_dir = os.path.join(out_dir, 'sqlite')
    os.makedirs(db_dir, exist_ok=True)
    rnd = random.Random(8)
    cases = {}

    def case(name, statements, pragmas=(), raw=None):
        path = os.path.join(db_dir, name + '.db')
        if os.path.exists(path):
            os.remove(path)
        if raw is not None:
            with open(path, 'wb') as f:
                f.write(raw)
        else:
            build(path, statements, pragmas)
        cases[name] = expect(path)

    case('empty', [])
    case('types', [
        'CREATE TABLE t (a, b, c)',
        ('INSERT INTO t (a) VALUES (?)', ints()),
        ('INSERT INTO t (b) VALUES (?)', [(x,) for x in (0.0, -0.0, 1.5, -2.25, 1e300, 5e-324, 3.141592653589793)]),
        ('INSERT INTO t (c) VALUES (?)', [('',), ('caf\u00e9 \u2248 \U0001f600',), (b'',), (b'\x00\xff\x10',)]),
        'INSERT INTO t VALUES (NULL, NULL, NULL)',
        'INSERT INTO t VALUES (1, 0, 1)',
    ])
    case('rowid', [
        'CREATE TABLE a (id INTEGER PRIMARY KEY, v TEXT)',
        ('INSERT INTO a VALUES (?, ?)', [(5, 'five'), (2, 'two'), (900000, 'big'), (-3, 'neg')]),
        'INSERT INTO a (v) VALUES (\'next\')',
        'CREATE TABLE b (id integer primary key desc, v)',
        ('INSERT INTO b VALUES (?, ?)', [(7, 'x'), (1, 'y')]),
        'CREATE TABLE c (v, id INTEGER, PRIMARY KEY (id))',
        ('INSERT INTO c VALUES (?, ?)', [('p', 3), ('q', 1)]),
        'CREATE TABLE d (id INT PRIMARY KEY, v)',
        ('INSERT INTO d VALUES (?, ?)', [(4, 'r'), (2, 's')]),
    ])
    case('overflow', [
        'CREATE TABLE t (id INTEGER PRIMARY KEY, text, blob)',
        ('INSERT INTO t (text, blob) VALUES (?, ?)', [
            ('x' * 10000, bytes(range(256)) * 80),
            ('\u00e9' * 4000, b''),
            ('y' * 4057, b'z' * 4061),
            ('short', bytes(rnd.getrandbits(8) for _ in range(20000))),
        ]),
    ])
    case('many', [
        'CREATE TABLE t (id INTEGER PRIMARY KEY, name TEXT, n INTEGER)',
        ('INSERT INTO t (name, n) VALUES (?, ?)', [(f'row {i} ' + 'w' * (i % 23), i * 7919) for i in range(1500)]),
        'DELETE FROM t WHERE id % 5 = 0',
    ], pragmas=['PRAGMA page_size = 512'])
    for size in (1024, 65536):
        case(f'page{size}', [
            'CREATE TABLE t (a, b)',
            ('INSERT INTO t VALUES (?, ?)', [(i, 'v' * (i % 40 * 3) + 'w' * (70000 if i == 7 else 0)) for i in range(300)]),
        ], pragmas=[f'PRAGMA page_size = {size}'])
    for enc in ('UTF-16le', 'UTF-16be'):
        case(enc.lower().replace('-', ''), [
            'CREATE TABLE "t\u00e9" (a TEXT, b)',
            ('INSERT INTO "t\u00e9" VALUES (?, ?)', [('caf\u00e9', 1), ('\U0001f600 smile', 'x' * 3000), ('', None)]),
        ], pragmas=[f"PRAGMA encoding = '{enc}'"])
    case('altered', [
        'CREATE TABLE t (a)',
        ('INSERT INTO t VALUES (?)', [(1,), (2,)]),
        "ALTER TABLE t ADD COLUMN b TEXT DEFAULT 'x'",
        'ALTER TABLE t ADD COLUMN c INTEGER DEFAULT 5',
        'ALTER TABLE t ADD COLUMN d REAL DEFAULT -2.5',
        'ALTER TABLE t ADD COLUMN e',
        'ALTER TABLE t ADD COLUMN f DEFAULT NULL',
        'ALTER TABLE t ADD COLUMN g INTEGER NOT NULL DEFAULT -7',
        'ALTER TABLE t ADD COLUMN h DEFAULT TRUE',
        "INSERT INTO t VALUES (3, 'y', 6, 1.0, 'e', 'f', 1, 0)",
    ])
    case('names', [
        'CREATE TABLE "a table" ("a column" TEXT, "we""ird" INT, [brack et], `back`, plain)',
        'INSERT INTO "a table" VALUES (1, 2, 3, 4, 5)',
        'CREATE TABLE IF NOT EXISTS x(\n  -- a comment\n  y /* type */ VARCHAR(10) NOT NULL DEFAULT \'(,)\',\n  z NUMERIC(10, 2) CHECK (z > 0),\n  CONSTRAINT u UNIQUE (y, z)\n)',
        "INSERT INTO x VALUES ('q', 1.5)",
    ])
    case('firefox', [
        """CREATE TABLE moz_cookies (id INTEGER PRIMARY KEY, originAttributes TEXT NOT NULL DEFAULT '', name TEXT,
        value TEXT, host TEXT, path TEXT, expiry INTEGER, lastAccessed INTEGER, creationTime INTEGER, isSecure INTEGER,
        isHttpOnly INTEGER, inBrowserElement INTEGER DEFAULT 0, sameSite INTEGER DEFAULT 0,
        schemeMap INTEGER DEFAULT 0, isPartitionedAttributeSet INTEGER DEFAULT 0,
        CONSTRAINT moz_uniqueid UNIQUE (name, host, path, originAttributes))""",
        ('INSERT INTO moz_cookies (originAttributes, name, value, host, path, expiry, lastAccessed, creationTime, '
         'isSecure, isHttpOnly) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?)',
         [('', f'n{i}', 'v' * (i % 30), f'.site{i % 7}.example', '/', 2000000000000 + i, 1, 1, i % 2, 0) for i in range(300)]),
        'PRAGMA user_version = 17',
    ])
    case('autovacuum', [
        'CREATE TABLE t (a, b)',
        ('INSERT INTO t VALUES (?, ?)', [(i, 'q' * 500) for i in range(200)]),
        'DELETE FROM t WHERE a < 50',
        'PRAGMA user_version = -5',
    ], pragmas=['PRAGMA auto_vacuum = FULL'])
    case('garbage', [], raw=b'this is not an sqlite file at all, just text that is long enough' * 4)
    case('short', [], raw=b'SQLite format 3\x00' + b'\x00' * 20)
    with open(os.path.join(db_dir, 'many.db'), 'rb') as f:
        many = f.read()
    case('truncated', [], raw=many[:len(many) // 2])

    with open(os.path.join(out_dir, 'sqlite_vectors.json'), 'w', encoding='utf-8') as f:
        json.dump({'sqlite_version': sqlite3.sqlite_version, 'cases': cases}, f, indent=1, ensure_ascii=False)
        f.write('\n')


if __name__ == '__main__':
    main()
