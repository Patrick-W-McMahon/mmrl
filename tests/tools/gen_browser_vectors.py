"""Writes browser cookie stores and what yt-dlp reads from them.

Run it with the yt-dlp under test:
    python -I tests/tools/gen_browser_vectors.py tests/fixtures

It writes tests/fixtures/browser/ (Firefox profiles and Safari cookie files,
built here with Python's sqlite3 and struct) and
tests/fixtures/browser_vectors.json: for each case, the cookies that yt-dlp's
extract_cookies_from_browser or parse_safari_cookies returns, in the jar's
order, and the messages it logs, or the error it raises.
"""
import json
import os
import shutil
import sqlite3
import struct
import sys

from yt_dlp import cookies as ytc

OUT = sys.argv[1]
BROWSER = os.path.join(OUT, 'browser')

MOZ_COOKIES = ('CREATE TABLE moz_cookies (id INTEGER PRIMARY KEY, originAttributes TEXT NOT NULL DEFAULT \'\', '
               'name TEXT, value TEXT, host TEXT, path TEXT, expiry INTEGER, lastAccessed INTEGER, '
               'creationTime INTEGER, isSecure INTEGER, isHttpOnly INTEGER, inBrowserElement INTEGER DEFAULT 0, '
               'sameSite INTEGER DEFAULT 0, rawSameSite INTEGER DEFAULT 0, schemeMap INTEGER DEFAULT 0, '
               'CONSTRAINT moz_uniqueid UNIQUE (name, host, path, originAttributes))')

# host, name, value, path, expiry in seconds (None for none), isSecure, originAttributes
FIREFOX_ROWS = [
    ('127.0.0.1', 'sid', 'abc', '/', 2000000000, 0, ''),
    ('127.0.0.1', 'work', 'w1', '/', 2000000000, 0, '^userContextId=2'),
    ('127.0.0.1', 'shop', 's1', '/', 2000000000, 0, '^userContextId=12&privateBrowsingId=0'),
    ('127.0.0.1', 'part', 'p1', '/media', 2000000500, 0, '^partitionKey=%28http%2Clocalhost%29'),
    ('.example.com', 'h', 'x y', '/', 2000000001, 1, ''),
    ('.example.com', 'gone', 'old', '/', 1000, 0, ''),
    ('example.org', 'lonely', 'é ü', '/a', None, 0, ''),
    ('example.org', 'lonely', 'dup', '/a', 1900000000, 0, '^userContextId=1'),
    ('', 'nohost', 'v', '', 2000000000, 0, ''),
]

CONTAINERS = {'version': 5, 'lastUserContextId': 12, 'identities': [
    {'userContextId': 1, 'public': True, 'icon': 'fingerprint', 'color': 'blue', 'l10nID': 'userContextPersonal.label', 'accessKey': 'userContextPersonal.accesskey'},
    {'userContextId': 2, 'public': True, 'icon': 'briefcase', 'color': 'orange', 'l10nID': 'userContextWork.label', 'accessKey': 'userContextWork.accesskey'},
    {'userContextId': 12, 'public': True, 'icon': 'cart', 'color': 'green', 'name': 'Shopping'},
    {'userContextId': '7', 'public': True, 'icon': 'dollar', 'color': 'red', 'name': 'Bad id'},
    {'userContextId': 4294967295, 'public': False, 'name': 'userContextIdInternal.thumbnail'},
]}


def firefox_db(path, version, ms=None):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    if ms is None:
        ms = version >= 16
    con = sqlite3.connect(path)
    con.execute(MOZ_COOKIES)
    for host, name, value, cpath, expiry, secure, attrs in FIREFOX_ROWS:
        if expiry is not None and ms:
            expiry = expiry * 1000 + 250
        con.execute('INSERT INTO moz_cookies (originAttributes, name, value, host, path, expiry, lastAccessed, creationTime, isSecure, isHttpOnly) '
                    'VALUES (?, ?, ?, ?, ?, ?, 0, 0, ?, 0)', (attrs, name, value, host, cpath, expiry, secure))
    con.execute(f'PRAGMA user_version = {version}')
    con.commit()
    con.close()


def mac_time(posix):
    return float(posix - 978307200)


def safari_record(domain, name, path, value, expires, secure, created=0):
    strings = b''
    offsets = []
    head = 56
    for s in (domain, name, path, value):
        offsets.append(head + len(strings))
        strings += s.encode() + b'\x00' if isinstance(s, str) else s + b'\x00'
    size = head + len(strings)
    rec = struct.pack('<IIII', size, 0, 1 if secure else 0, 0)
    rec += struct.pack('<IIII', *offsets)
    rec += b'\x00' * 8
    rec += struct.pack('<dd', mac_time(expires), mac_time(created))
    return rec + strings


def safari_page(records, gap=b''):
    head = b'\x00\x00\x01\x00' + struct.pack('<I', len(records))
    start = len(head) + 4 * len(records) + 4 + len(gap)
    offsets = []
    body = b''
    for r in records:
        offsets.append(start + len(body))
        body += r
    return head + b''.join(struct.pack('<I', o) for o in offsets) + b'\x00\x00\x00\x00' + gap + body


def safari_file(pages, footer=b'\x07\x17\x20\x05\x00\x00\x00\x4b'):
    return b'cook' + struct.pack('>I', len(pages)) + b''.join(struct.pack('>I', len(p)) for p in pages) + b''.join(pages) + footer


class Log:
    def __init__(self):
        self.lines = []

    def debug(self, message):
        self.lines.append(['debug', message])

    def info(self, message):
        self.lines.append(['info', message])

    def warning(self, message, only_once=False):
        self.lines.append(['warning', message])

    def error(self, message):
        self.lines.append(['error', message])

    def progress_bar(self):
        return None


def jar_cookies(jar):
    out = []
    for c in jar:
        out.append({'domain': c.domain, 'name': c.name, 'value': c.value, 'path': c.path,
                    'expires': c.expires, 'secure': bool(c.secure), 'initial_dot': c.domain_initial_dot,
                    'domain_specified': c.domain_specified, 'path_specified': c.path_specified})
    return out


def run(fn):
    log = Log()
    try:
        jar = fn(log)
        return {'cookies': jar_cookies(jar), 'log': log.lines}
    except Exception as e:
        return {'error': str(e), 'log': log.lines}


def main():
    shutil.rmtree(BROWSER, ignore_errors=True)
    firefox_db(os.path.join(BROWSER, 'ff17', 'cookies.sqlite'), 17)
    with open(os.path.join(BROWSER, 'ff17', 'containers.json'), 'w', encoding='utf8') as f:
        json.dump(CONTAINERS, f, indent=1)
    firefox_db(os.path.join(BROWSER, 'ff15', 'Profiles', 'abc.default', 'cookies.sqlite'), 15)
    firefox_db(os.path.join(BROWSER, 'ff18', 'x', 'cookies.sqlite'), 18)
    os.makedirs(os.path.join(BROWSER, 'ffempty', 'nothing'), exist_ok=True)
    with open(os.path.join(BROWSER, 'ffempty', 'nothing', 'readme'), 'w') as f:
        f.write('no cookies here\n')
    os.makedirs(os.path.join(BROWSER, 'ffnojson'), exist_ok=True)
    shutil.copy(os.path.join(BROWSER, 'ff17', 'cookies.sqlite'), os.path.join(BROWSER, 'ffnojson', 'cookies.sqlite'))

    safari = {
        'basic': safari_file([safari_page([
            safari_record('127.0.0.1', 'sid', '/', 'abc', 2000000000, False),
            safari_record('.example.com', 'h', '/', 'x', 2000000001, True),
        ]), safari_page([
            safari_record('example.org', 'a', '/p', 'é', 1900000000.75, False),
        ], gap=b'\x00' * 4)]),
        'emptypage': safari_file([safari_page([])]),
        'nopages': safari_file([]),
        'badsig': b'kooc' + b'\x00' * 12,
        'badpage': safari_file([b'\x00\x00\x02\x00' + b'\x00' * 8]),
        'truncated': safari_file([safari_page([safari_record('a.com', 'n', '/', 'v', 2000000000, False)])])[:40],
        'badutf8': safari_file([safari_page([
            safari_record('a.com', b'\xff\xfe', '/', 'v', 2000000000, False),
            safari_record('b.com', 'ok', '/', 'v', 2000000000, False),
        ])]),
        'padded': safari_file([safari_page([
            safari_record('a.com', 'n', '/', 'v', 2000000000, False) + b'\x00' * 6,
        ])]),
    }
    os.makedirs(os.path.join(BROWSER, 'safari'), exist_ok=True)
    for name, data in safari.items():
        with open(os.path.join(BROWSER, 'safari', name + '.binarycookies'), 'wb') as f:
            f.write(data)

    cases = []

    def firefox(profile, container=None):
        path = os.path.abspath(os.path.join(BROWSER, profile))
        result = run(lambda log: ytc.extract_cookies_from_browser('firefox', path + os.sep, log, container=container))
        text = json.dumps(result).replace(json.dumps(path + os.sep)[1:-1], '{PROFILE}')
        cases.append({'kind': 'firefox', 'profile': profile, 'container': container, **json.loads(text)})

    firefox('ff17')
    firefox('ff17', 'Shopping')
    firefox('ff17', 'Work')
    firefox('ff17', 'userContextPersonal.label')
    firefox('ff17', 'none')
    firefox('ff17', 'Bad id')
    firefox('ff17', 'Nope')
    firefox('ff15')
    firefox('ff18')
    firefox('ffempty')
    firefox('ffnojson', 'Work')
    firefox('ffnojson', 'none')
    for name in safari:
        data = safari[name]
        cases.append({'kind': 'safari', 'file': name, **run(lambda log: ytc.parse_safari_cookies(data, logger=log))})
    with open(os.path.join(OUT, 'browser_vectors.json'), 'w', encoding='utf-8') as f:
        json.dump({'cases': cases}, f, indent=1, ensure_ascii=False)
        f.write('\n')


if __name__ == '__main__':
    main()
