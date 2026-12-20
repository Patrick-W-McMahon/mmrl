"""Record what Python's urllib.parse and yt-dlp's URL helpers give, for mmrl's URL test.

Each case names a helper, as mmrl's Lua helpers name it ("urllib.urljoin" is
mmrl.urllib.urljoin), and its arguments; Python's answer is kept with it: the
value, or the text of the error it raised. A Python dict of query values is
written as a list of [name, value] pairs, as the Lua helpers take it. The
corpus is handwritten cases plus random ones, seeded so the file is the same
on every run. Run with the Python and yt-dlp mmrl is checked against:

    python -I tests/tools/gen_url_vectors.py > tests/fixtures/pages/urls.example.com/vectors.json
"""
import json
import random
import re
import urllib.parse

from yt_dlp.utils import (
    base_url,
    format_field,
    join_nonempty,
    parse_qs,
    sanitize_url,
    str_or_none,
    strftime_or_none,
    update_url,
    update_url_query,
    url_basename,
    urljoin,
)

COMPONENTS = ('scheme', 'netloc', 'path', 'params', 'query', 'fragment')


def plain(value):
    if isinstance(value, str):
        return re.sub('[\ud800-\udfff]', '\ufffd', value)
    if isinstance(value, (list, tuple)):
        return [plain(v) for v in value]
    if isinstance(value, dict):
        return {k: plain(v) for k, v in value.items()}
    return value


def call(fn, a):
    if fn == 'urllib.urlsplit':
        r = urllib.parse.urlsplit(*a)
        return dict(zip(COMPONENTS[:3] + COMPONENTS[4:], r))
    if fn == 'urllib.urlparse':
        return dict(zip(COMPONENTS, urllib.parse.urlparse(*a)))
    if fn == 'urllib.urlunsplit':
        return urllib.parse.urlunsplit(tuple(a[0][c] for c in ('scheme', 'netloc', 'path', 'query', 'fragment')))
    if fn == 'urllib.urlunparse':
        return urllib.parse.urlunparse(tuple(a[0][c] for c in COMPONENTS))
    if fn == 'urllib.urljoin':
        return urllib.parse.urljoin(*a)
    if fn in ('urllib.quote', 'urllib.quote_plus', 'urllib.unquote', 'urllib.unquote_plus'):
        return getattr(urllib.parse, fn[7:])(*a)
    if fn == 'urllib.parse_qsl':
        return [list(p) for p in urllib.parse.parse_qsl(a[0], **a[1])]
    if fn == 'urllib.parse_qs':
        return urllib.parse.parse_qs(a[0], **a[1])
    if fn == 'urllib.urlencode':
        return urllib.parse.urlencode([tuple(p) for p in a[0]], a[1], a[2])
    if fn == 'urljoin':
        return urljoin(*a)
    if fn == 'parse_qs':
        return parse_qs(a[0])
    if fn == 'update_url_query':
        return update_url_query(a[0], dict(a[1]))
    if fn == 'update_url':
        opts = dict(a[1])
        if 'query_update' in opts:
            opts['query_update'] = dict(opts['query_update'])
        return update_url(a[0], **opts)
    if fn == 'url_basename':
        return url_basename(a[0])
    if fn == 'base_url':
        try:
            return base_url(a[0])
        except AttributeError:
            return None
    if fn == 'sanitize_url':
        return sanitize_url(a[0], **a[1])
    if fn == 'proto_relative_url':
        return sanitize_url(a[0], scheme=a[1][:-1])
    if fn == 'str_or_none':
        return str_or_none(*a)
    if fn == 'join_nonempty':
        return join_nonempty(*a[0], **a[1])
    if fn == 'format_field':
        opts = dict(a[3])
        if opts.pop('default_none', False):
            opts['default'] = None
        return format_field(a[0], a[1], a[2], **opts)
    if fn == 'strftime_or_none':
        return strftime_or_none(*a)
    raise KeyError(fn)


def record(fn, *args):
    case = {'fn': fn, 'args': list(args)}
    try:
        case['value'] = plain(call(fn, list(args)))
    except ValueError as e:
        case['error'] = str(e)
    return case


SPLIT = [
    'https://example.com/a/b;p?q=1#f', 'http://user:pw@host:80/path', '//host/path', '/just/path?x', 'path;a;b',
    'HTTPS://EXAMPLE.COM/A', 'mailto:someone@example.com', 'tel:+1-555;ext=1', 'a:b', '1a:b', ':x', 'x:',
    '  \x00https://e.com/', 'ht\ttp://e.com/a\nb', 'https://[::1]:8080/x', 'https://[::1/x', 'https://::1]/x',
    'https://[v1.fe]/', 'https://[vx.fe]/', 'https://[1.2.3.4]/', 'https://[a]@[::1]/', 'https://x[::1]/',
    'https://[::1]x/', 'https://[fe80::1%eth0]/', 'https://[fe80::1%]/', 'https://[::ffff:1.2.3.4]/',
    'https://[1:2:3:4:5:6:7:8]/', 'https://[1:2:3:4:5:6:7:8:9]/', 'https://[1::2::3]/', 'https://[:1:2:3:4:5:6:7]/',
    'https://[1:2:3:4:5:6:7:]/', 'https://[12345::]/', 'https://[g::]/', 'https://[::]/', 'https://[1::]/',
    'https://[::1.2.3]/', 'https://[::01.2.3.4]/', 'https://[]/', 'https://[1:2:3:4:5:6:7::]/',
    'https://e.com#a#b?c', 'https://e.com?a?b#c', 'file:///etc/x', 'svn+ssh://h/x', 'git+ssh://h/x', 'x+y.z-w://h',
    'https://e.com/a;b/c;d', 'https://e.com/\u00e9?\u00e9=\u00e9', '', '#', '?', '//', 'https:', 'https:x',
]

JOIN = [
    ('http://a/b/c/d;p?q', 'g'), ('http://a/b/c/d;p?q', './g'), ('http://a/b/c/d;p?q', 'g/'),
    ('http://a/b/c/d;p?q', '/g'), ('http://a/b/c/d;p?q', '//g'), ('http://a/b/c/d;p?q', '?y'),
    ('http://a/b/c/d;p?q', 'g?y'), ('http://a/b/c/d;p?q', '#s'), ('http://a/b/c/d;p?q', 'g#s'),
    ('http://a/b/c/d;p?q', ';x'), ('http://a/b/c/d;p?q', 'g;x'), ('http://a/b/c/d;p?q', ''),
    ('http://a/b/c/d;p?q', '.'), ('http://a/b/c/d;p?q', './'), ('http://a/b/c/d;p?q', '..'),
    ('http://a/b/c/d;p?q', '../'), ('http://a/b/c/d;p?q', '../g'), ('http://a/b/c/d;p?q', '../..'),
    ('http://a/b/c/d;p?q', '../../g'), ('http://a/b/c/d;p?q', '../../../g'), ('http://a/b/c/d;p?q', '/./g'),
    ('http://a/b/c/d;p?q', '/../g'), ('http://a/b/c/d;p?q', 'g.'), ('http://a/b/c/d;p?q', '..g'),
    ('http://a/b/c/d;p?q', './../g'), ('http://a/b/c/d;p?q', 'g/./h'), ('http://a/b/c/d;p?q', 'g;x=1/../y'),
    ('http://a/b/c/d;p?q', 'http:g'), ('http://a/b/c/d;p?q', 'https:g'), ('http://a/b//c/d', '../x'),
    ('http://a/b//c/d', 'x//y'), ('mailto:a@b', 'c'), ('', 'x'), ('http://a/', ''), ('http://a', 'b'),
    ('https://e.com/a/', 'https://f.com/'), ('https://e.com/a', '//f.com/x'), ('tel:1', 'tel:2'),
]

YT_JOIN = [
    ('https://e.com/a/b', 'c'), ('https://e.com/a/b', '/c'), ('https://e.com/a/b', '//f.com/c'),
    ('https://e.com/a/b', 'rtmp://f.com/c'), ('https://e.com/a/b', 'x:y'), ('//e.com/a', 'b'), ('e.com/a', 'b'),
    ('ftp://e.com/a', 'b'), (None, 'b'), ('https://e.com/', None), ('https://e.com/', ''), ('https://e.com/', '?a=1'),
    ('https://artist.bandcamp.com/album/x', '/track/y'), ('http://e.com', 'a b'),
]

QUOTE = ['abc def', 'a/b?c=d&e', '\u00e9\u4e2d\U0001f600', '~_.-', '', '+', '%', ' ', '!*\'();:@&=+$,/?#[]']
UNQUOTE = ['abc%20def', '%C3%A9', '%c3%a9', '%C3', '%C3a%A9', '%E2%82', '%F0%9F%98%80', '%ED%A0%80', '%%41',
           '%4', '%g1', 'a+b%2Bc', '\u00e9%C3%A9', '%C3\u00e9%A9', '%80', '%FF%FE', '%C0%AF', '%E0%80%AF', '%F4%90%80%80',
           '%F0%90%80', '%E1%80%E1%80%80', 'no escapes']

QS = ['a=1&b=2&a=3', 'a=&b', 'a', '&&a=1', 'a=1;b=2', 'a=b=c', '=x', 'a+b=c+d', 'a%20b=%C3%A9', '', 'a=%', 'x=1&x=']
QS_OPTIONS = [{}, {'keep_blank_values': True}, {'strict_parsing': True}, {'separator': ';'}, {'max_num_fields': 2},
              {'keep_blank_values': True, 'strict_parsing': True}, {'separator': ''}]

ENCODE = [
    ([['a', '1'], ['b', 'x y']], False, ''), ([['a', ['1', '2']], ['b', 3]], True, ''),
    ([['a', None], ['b', True], ['c', 1.5]], True, ''), ([['\u00e9', '/?&']], True, '/'), ([], True, ''),
    ([['a', []]], True, ''), ([['k', 'a+b c']], True, '+'),
]

UPDATE = [
    ('https://e.com/x?a=1&b=2', [['b', '3'], ['c', '4']]), ('https://e.com/x', [['a', 'b c']]),
    ('https://e.com/x?a=1&a=2', [['b', 'x']]), ('https://e.com/x?a=1#f', [['a', ['2', '3']]]),
    ('https://e.com/x?a=&b=1', [['c', 5]]), ('https://e.com/x;p?q=%C3%A9', [['r', '\u00e9']]),
    ('https://e.com/x?a=1', []), ('//e.com/x?z=1', [['a', '1']]),
]


def main():
    cases = []
    for url in SPLIT:
        cases.append(record('urllib.urlsplit', url))
        cases.append(record('urllib.urlparse', url))
    cases.append(record('urllib.urlsplit', 'e.com/a', 'https'))
    cases.append(record('urllib.urlsplit', 'https://e.com/a#b', '', False))
    cases.append(record('urllib.urlparse', '//e.com/a;b', ' http '))
    for parts in (
        {'scheme': 'https', 'netloc': 'e.com', 'path': 'a', 'params': 'p', 'query': 'q', 'fragment': 'f'},
        {'scheme': 'https', 'netloc': '', 'path': '/a', 'params': '', 'query': '', 'fragment': ''},
        {'scheme': 'mailto', 'netloc': '', 'path': 'x', 'params': '', 'query': '', 'fragment': ''},
        {'scheme': '', 'netloc': '', 'path': '//x', 'params': '', 'query': '', 'fragment': ''},
        {'scheme': 'file', 'netloc': '', 'path': '', 'params': '', 'query': 'a', 'fragment': ''},
    ):
        cases.append(record('urllib.urlunparse', parts))
        cases.append(record('urllib.urlunsplit', parts))
    for base, url in JOIN:
        cases.append(record('urllib.urljoin', base, url))
    for base, url in YT_JOIN:
        cases.append(record('urljoin', base, url))
    for s in QUOTE:
        cases.append(record('urllib.quote', s))
        cases.append(record('urllib.quote', s, ''))
        cases.append(record('urllib.quote_plus', s))
        cases.append(record('urllib.quote_plus', s, '/\u00e9'))
    for s in UNQUOTE:
        cases.append(record('urllib.unquote', s))
        cases.append(record('urllib.unquote_plus', s))
    for qs in QS:
        for opts in QS_OPTIONS:
            cases.append(record('urllib.parse_qsl', qs, opts))
            cases.append(record('urllib.parse_qs', qs, opts))
    for args in ENCODE:
        cases.append(record('urllib.urlencode', *args))
    for url, query in UPDATE:
        cases.append(record('update_url_query', url, query))
        cases.append(record('parse_qs', url))
    cases.append(record('update_url', 'https://e.com/a?b=1', {'scheme': 'http', 'fragment': 'x'}))
    cases.append(record('update_url', 'https://e.com/a?b=1', {}))
    cases.append(record('update_url', 'https://e.com/a?b=1', {'query_update': [['c', 'd/e']], 'safe': '/'}))
    cases.append(record('update_url', 'https://e.com/a?b=1', {'query': 'z=9', 'path': '/q'}))
    for url in ('https://e.com/a/b.mp3?x=1', 'https://e.com/', 'https://e.com', 'https://e.com/a//', 'x', ''):
        cases.append(record('url_basename', url))
    for url in ('https://e.com/a/b?c/d', 'https://e.com/a', 'https://e.com', 'ftp://e.com/a/', 'http://e.com/a#b/c'):
        cases.append(record('base_url', url))
    for url in ('//e.com/a', 'httpss://e.com', 'rmtpe://e.com', 'rmtp://e.com', 'https://e.com', 'httpss'):
        cases.append(record('sanitize_url', url, {}))
        cases.append(record('sanitize_url', url, {'scheme': 'https'}))
        cases.append(record('proto_relative_url', url, 'http:'))
    for v in ('a', 1, 1.5, True, None, 0, 1e20, -0.0, 1e-5):
        cases.append(record('str_or_none', v))
    cases.append(record('str_or_none', None, 'd'))
    for values, opts in (
        (['a', 'b'], {}), (['a', None, '', 0, 'b'], {'delim': ', '}), ([1, 2.5, True, False], {}), ([], {}),
        ([None, None], {}), (['x', [], 'y'], {}), (['x', 0.0, 'y'], {'delim': ''}),
    ):
        cases.append(record('join_nonempty', values, opts))
    for obj, field, template, opts in (
        ({'imageId': 123}, 'imageId', 'https://f4.bcbits.com/img/%s_0.jpg', {'default_none': True}),
        ({}, 'imageId', 'https://f4.bcbits.com/img/%s_0.jpg', {'default_none': True}),
        ({'a': ''}, 'a', 'x%s', {}), ({'a': 0}, 'a', 'x%s', {}), ({'a': 0}, 'a', 'x%s', {'ignore': None}),
        ({'a': 'b'}, 'a', '%s%%', {}), ({'a': {'b': 'c'}, 'x': 'y'}, ['z', 'x'], '[%s]', {}),
        ({'a': {'b': 'c'}}, [['a', 'b']], '[%s]', {}),
        ({'a': 'z'}, 'a', '%s', {'ignore': 'z', 'default': 'gone'}), ({'a': 5}, 'a', '%d items', {}),
    ):
        cases.append(record('format_field', obj, field, template, opts))
    for ts, fmt in ((1609459200, '%Y-%m-%d'), (1609459200.5, '%Y%m%d %H:%M:%S.%f'), ('20201231', '%d.%m.%Y'),
                    ('2020123', '%Y-%m-%d'), ('x', '%Y'), (None, '%Y'), (-86400, '%Y-%m-%d %A'),
                    (1700000000, '%s %%s %j %B %b %a %p %I')):
        cases.append(record('strftime_or_none', ts, fmt))

    rng = random.Random(20261221)
    pieces = ['https:', 'http:', 'ftp:', 'x:', '//', '/', 'a', 'b', '.', '..', ';', 'p', '?', 'q=1', '&', '=',
              '#', 'f', '@', ':', '[', ']', '::1', '%', '%2F', '%C3%A9', '\u00e9', ' ', '+', 'e.com', '80', '\t']
    for _ in range(600):
        url = ''.join(rng.choice(pieces) for _ in range(rng.randint(0, 10)))
        cases.append(record(rng.choice(['urllib.urlsplit', 'urllib.urlparse']), url))
    for _ in range(600):
        base = ''.join(rng.choice(pieces) for _ in range(rng.randint(0, 8)))
        url = ''.join(rng.choice(pieces) for _ in range(rng.randint(0, 8)))
        cases.append(record(rng.choice(['urllib.urljoin', 'urljoin']), base, url))
    qpieces = ['a', 'b', '=', '&', '+', '%', '%2', '%20', '%C3', '%A9', '%E2%82%AC', '\u00e9', ';', 'x']
    for _ in range(400):
        s = ''.join(rng.choice(qpieces) for _ in range(rng.randint(0, 12)))
        fn = rng.choice(['urllib.parse_qsl', 'urllib.unquote', 'urllib.unquote_plus', 'urllib.quote_plus'])
        cases.append(record(fn, s, {}) if fn == 'urllib.parse_qsl' else record(fn, s))
    print(json.dumps({'cases': cases}, ensure_ascii=False, indent=0))


if __name__ == '__main__':
    main()
