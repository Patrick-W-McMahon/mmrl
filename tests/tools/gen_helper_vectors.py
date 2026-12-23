"""Record what yt-dlp's page helpers give, for mmrl's page helper test.

Each case names a helper, its arguments and options; yt-dlp's answer is
kept with it: the value, the warning it printed, or the error it raised.
The corpus is handwritten cases plus random ones, seeded so the file is the
same on every run. Run with the Python and yt-dlp mmrl is checked against:

    python -I tests/tools/gen_helper_vectors.py > tests/fixtures/pages/pagehelpers.example.com/vectors.json
"""
import base64
import binascii
import datetime as dt
import json
import math
import random
import re
import sys

from yt_dlp import YoutubeDL
from yt_dlp.extractor.common import InfoExtractor
from yt_dlp.utils import (
    ExtractorError,
    bug_reports_message,
    clean_html,
    determine_ext,
    float_or_none,
    js_to_json,
    jwt_decode_hs256,
    merge_dicts,
    mimetype2ext,
    qualities,
    smuggle_url,
    unsmuggle_url,
    int_or_none,
    parse_count,
    parse_duration,
    parse_filesize,
    parse_iso8601,
    str_to_int,
    strip_or_none,
    unescapeHTML,
    unified_strdate,
    unified_timestamp,
    url_or_none,
)
from yt_dlp.utils._utils import DATE_FORMATS_DAY_FIRST, DATE_FORMATS_MONTH_FIRST

FLAGS = {'i': re.I, 'm': re.M, 's': re.S, 'x': re.X, 'a': re.A}

ie = InfoExtractor(YoutubeDL({'quiet': True, 'no_warnings': True}))
warnings = []
ie.report_warning = lambda msg, video_id=None, *args, **kwargs: warnings.append(msg)
SUFFIX = bug_reports_message()


def ie_options(opts):
    """The keyword arguments yt-dlp takes for a case's options."""
    kw = {}
    for key, value in opts.items():
        if key == 'flags':
            f = 0
            for c in value:
                f |= FLAGS[c]
            kw['flags'] = f
        elif key == 'default_none':
            kw['default'] = None
        elif key == 'group' and isinstance(value, list):
            kw['group'] = tuple(value)
        elif key == 'video_id':
            pass
        else:
            kw[key] = value
    return kw


def call(fn, args):
    opts = args[-1] if args and isinstance(args[-1], dict) and fn in IE_FUNCTIONS else {}
    if fn == 'unescape_html':
        return unescapeHTML(args[0])
    if fn == 'clean_html':
        return clean_html(args[0])
    if fn in ('int_or_none', 'float_or_none'):
        f = int_or_none if fn == 'int_or_none' else float_or_none
        return f(args[0], **(args[1] if len(args) > 1 else {}))
    if fn == 'str_to_int':
        return str_to_int(args[0])
    if fn == 'parse_count':
        return parse_count(args[0])
    if fn == 'parse_filesize':
        return parse_filesize(args[0])
    if fn == 'url_or_none':
        return url_or_none(args[0])
    if fn == 'strip_or_none':
        return strip_or_none(*args)
    if fn == 'determine_ext':
        return determine_ext(*args)
    if fn == 'js_to_json':
        return js_to_json(args[0], args[1] or {}, strict=bool(args[2]))
    if fn == 'mimetype2ext':
        return mimetype2ext(args[0]) if len(args) < 2 else mimetype2ext(args[0], args[1])
    if fn == 'parse_duration':
        return parse_duration(args[0])
    if fn == 'unified_strdate':
        return unified_strdate(args[0], args[1])
    if fn == 'unified_timestamp':
        return unified_timestamp(args[0], args[1], args[2])
    if fn == 'parse_iso8601':
        tz = None if args[2] is None else dt.timedelta(seconds=args[2])
        return parse_iso8601(args[0], args[1], tz)
    kw = ie_options(opts)
    video_id = opts.get('video_id')
    if fn == 'search_regex':
        pattern = tuple(args[0]) if isinstance(args[0], list) else args[0]
        return ie._search_regex(pattern, args[1], args[2], **kw)
    if fn == 'html_search_regex':
        pattern = tuple(args[0]) if isinstance(args[0], list) else args[0]
        return ie._html_search_regex(pattern, args[1], args[2], **kw)
    if fn == 'og_search_property':
        prop = tuple(args[0]) if isinstance(args[0], list) else args[0]
        return ie._og_search_property(prop, args[1], args[2], **kw)
    if fn in ('og_search_title', 'og_search_description', 'og_search_thumbnail', 'og_search_url',
              'og_search_video_url', 'html_extract_title'):
        return getattr(ie, '_' + fn)(args[0], **kw)
    if fn == 'html_search_meta':
        name = tuple(args[0]) if isinstance(args[0], list) else args[0]
        return ie._html_search_meta(name, args[1], args[2], **kw)
    if fn == 'search_json':
        return ie._search_json(args[0], args[1], args[2], video_id, **kw)
    if fn == 'search_json_ld':
        return ie._search_json_ld(args[0], args[1], **kw)
    if fn == 'parse_json':
        return ie._parse_json(args[0], video_id, **kw)
    if fn == 'merge_dicts':
        return merge_dicts(*args[0])
    if fn == 'smuggle_url':
        return smuggle_url(args[0], args[1])
    if fn == 'unsmuggle_url':
        return unsmuggle_url(args[0], args[1])
    if fn == 'b64encode':
        return base64.b64encode(args[0].encode()).decode()
    if fn == 'b64decode':
        decode = base64.urlsafe_b64decode if len(args) > 1 and args[1] else base64.b64decode
        return decode(args[0]).hex()
    if fn == 'jwt_decode_hs256':
        return jwt_decode_hs256(args[0])
    if fn == 'qualities':
        return qualities(args[0])(args[1])
    raise KeyError(fn)


IE_FUNCTIONS = {
    'search_json_ld', 'search_regex', 'html_search_regex', 'og_search_property', 'og_search_title', 'og_search_description',
    'og_search_thumbnail', 'og_search_url', 'og_search_video_url', 'html_extract_title', 'html_search_meta',
    'search_json', 'parse_json',
}


def plain(value):
    # mmrl turns a lone surrogate from a numeric entity into U+FFFD: UTF-8 can't hold one.
    if isinstance(value, str):
        return re.sub('[\ud800-\udfff]', '\ufffd', value)
    if isinstance(value, tuple):
        return [plain(v) for v in value]
    if isinstance(value, float) and not math.isfinite(value):
        return {'float': repr(value)}
    return value


def record(fn, *args):
    warnings.clear()
    case = {'fn': fn, 'args': list(args)}
    try:
        value = call(fn, list(args))
    except ExtractorError as e:
        # _parse_json's error keeps the JSON reader's message as its cause, and _search_json passes that cause on.
        caused = fn == 'parse_json' or (fn == 'search_json' and e.cause is not None)
        case['error'] = '%s (caused by %r)' % (e.orig_msg, e.cause) if caused else e.orig_msg
    except (binascii.Error, ValueError, TypeError, OverflowError, AttributeError, IndexError, StopIteration, RuntimeError,
            ZeroDivisionError):
        case['raises'] = True
    else:
        if isinstance(value, tuple):
            case['values'] = plain(value)
        else:
            case['value'] = plain(value)
    if warnings:
        case['warnings'] = [w[:-len(SUFFIX)] if SUFFIX and w.endswith(SUFFIX) else w for w in warnings]
    return case


def text_cases(out):
    for s in [
        '', 'plain', '&amp;&lt;&gt;&quot;&apos;&#39;&#x27;', '&nbsp;&eacute;&Eacute;&hellip;&NotNestedGreaterGreater;',
        '&lang;&rang;&LeftAngleBracket;', '&#x1F600;&#128512;&#xD800;&#1114111;&#1114112;&#99999999999999999999;',
        '&#X41;&#65z;&#x;&#;&;&&amp;;&amp', '&amp &lt;x&gt; & ; &bogus; &AMP;&Amp;', '&#0;&#00065;&#x0041;',
        'a & b & c;', '&a&b;', '<b>x</b>', 'caf\u00e9 &copy; 2024',
    ]:
        out.append(record('unescape_html', s))
    for s in [
        '', '  ', 'Hello <b>world</b>', 'a<br>b<br/>c<br />d< br >e', 'one</p><p class="x">two</p> <p>three',
        '  lots\n\n of \t space  ', '&amp; &lt;tag&gt; <i>it</i>', 'x<!-- c -->y<script>z</script>',
        '<p>para</p>\n<p>next</p>', 'line1 <BR> line2', '<a href="x">link</a> &nbsp; end', '\u3000wide\u3000',
        'tab\u00a0nbsp', '<unclosed', 'a > b < c', 'multi\nline <br>\n text',
    ]:
        out.append(record('clean_html', s))


def number_cases(out, rng):
    values = [
        '12', ' 12 ', '+7', '-7', '1_000', '1__0', '_1', '1_', '0x1f', '010', '1.5', '1e3', '', ' ', 'abc',
        '\u0663\u0664', '\uff11\uff12', '\u00a012\u2003', '9223372036854775807', '-9223372036854775808',
        '12abc', 'inf', 'nan', '-Infinity', '1.5e2', '.5', '5.', '1_0.2_5', '1._5', '0', '00', '-0', True, False,
        3, 3.7, -3.7, 1e20, None, 'ff', '0b101', '0o17',
    ]
    for v in values:
        out.append(record('int_or_none', v))
        out.append(record('float_or_none', v))
        out.append(record('str_to_int', v))
    for v, opts in [
        ('1500', {'scale': 1000}), ('1500', {'invscale': 1000}), ('-1500', {'scale': 1000}), ('7', {'scale': 0.001}),
        ('bad', {'default': 0}), (None, {'default': 5}), ('ff', {'base': 16}), ('0xff', {'base': 16}),
        ('0xff', {'base': 0}), ('010', {'base': 0}), ('z', {'base': 36}), ('12', {'base': 2}), ('3', {'scale': 2}),
        ('-3', {'scale': 2}), ('1234', {'scale': 10, 'invscale': 3}), (2.5, {'invscale': 2}),
    ]:
        out.append(record('int_or_none', v, opts))
    for v, opts in [
        ('1500', {'scale': 1000}), ('1.5', {'invscale': 1000}), ('7', {'scale': 0.001}), ('x', {'default': 1.5}),
        (None, {'default': 2}), ('3', {'scale': 4}), (2, {'scale': 8, 'invscale': 3}),
    ]:
        out.append(record('float_or_none', v, opts))
    for s in ['1,234', '1.234', '+5', '1,2.3+4', 'x', '12 345']:
        out.append(record('str_to_int', s))
    for s in [
        '1,234 views', '1.234', '12K', '1.5M', '2,5 k', '3 KK', '1.2B', '7 B likes', 'Views: 1,024', '1.5', 'abc',
        '1.5Kb', '1.5 kk', '12 m', '', ' 5 ', '5 k5', 'liked by 3.2M people', '10M+', '\u0661\u0662 views',
        '1 234', '42\n', 'about 1.5k',
    ]:
        out.append(record('parse_count', s))
    for s in [
        '1.5 MiB', '1,5 GB', '10 kB', '10KB', '3 bytes', '7 B', '2.5 TiB', '1 kilobytes', '4 mebibytes', '1.5Mb',
        '1.5 mb', '5.5 PB', '1 EiB', '2 ZB', '3 YiB', '0.5 B', '2.5 B', '3.5 B', 'big', '12', '1.5 MiBs',
    ]:
        out.append(record('parse_filesize', s))
    for s in [
        'http://x.example/a', ' https://x.example/ ', '//cdn.example/v.mp4', 'rtmp://s/x', 'rtmpe://s', 'rtmfp://s',
        'ftp://f', 'ftps://f', 'wss://w', 'file:///etc', 'javascript:x', 'example.com', '', 'HTTP://UP',
        'mms://m', 'rtmpts://x',
    ]:
        out.append(record('url_or_none', s))
    for v in [' a ', '\u3000b\n', '', 5, None]:
        out.append(record('strip_or_none', v))
        out.append(record('strip_or_none', v, 'dflt'))
    for u in [
        'http://x/v.mp4', 'http://x/v.MP4?x=1', 'http://x/v', 'http://x/v.mp4/?download', 'http://x/a.b/c',
        'http://x/v.m3u8?a.b', 'noext', 'http://x/file.tar.gz', 'http://x/v.mp4/', 'http://x/v.weird-ext',
        'http://x/v.webm//', 'http://x/v.mp4\n', '', None, 'a.', 'http://x/v.mpd?y',
    ]:
        out.append(record('determine_ext', u))
        out.append(record('determine_ext', u, 'mp3'))
    for s in [
        '1:30', '01:02:03', '1:02:03:04', '90', '1:5', '1:05.5', '12:34:56.789', '3 min', '1 hour', '1.5 hours',
        '2 mins.', 'PT1H2M3S', 'PT1H2M3.5S', 'P1DT2H', '1h 2m 3s', '5 seconds', '1 day, 2 hours', 'T5M', '',
        '  ', 'abc', '2:3:4', '1:60', '00:00:00Z', '1:02:03:04.5', '3m', '1y 2m 3w 4d', '1.5.5 hours', '7S',
        '1:02:03,5', '1:02:03:5', '12.5', 'P3W', 'PT0.5S', '1:02:03.', '10 MIN',
    ]:
        out.append(record('parse_duration', s))
    alphabet = '0123456789 _.,+-eEkKMmBbx\u0663\u00a0inftyNAaIl:hsdTPZ'
    for _ in range(1500):
        s = ''.join(rng.choice(alphabet) for _ in range(rng.randint(0, 8)))
        fn = rng.choice(['int_or_none', 'float_or_none', 'str_to_int', 'parse_count', 'parse_filesize',
                         'parse_duration'])
        if fn == 'parse_filesize':
            s += rng.choice(['', ' ', '']) + rng.choice(['B', 'KiB', 'kb', 'MB', 'gB', 'bytes', 'Tb', ''])
        out.append(record(fn, s))


MONTHS = ['January', 'February', 'March', 'April', 'May', 'June', 'July', 'August', 'September', 'October',
          'November', 'December']


def date_cases(out, rng):
    texts = [
        '2024-03-05', '20240305', '2024/03/05', '05.03.2024', '05/03/2024', '03/05/2024', '5 March 2024',
        'March 5, 2024', 'Mar 5th, 2024', 'Mar 1st 2024 10:30', 'March 22nd 2024', 'Sep 3rd, 2024',
        '2024-03-05T10:20:30Z', '2024-03-05T10:20:30.123Z', '2024-03-05T10:20:30.1230Z', '2024-03-05T10:20:30+02:00',
        '2024-03-05T10:20:30.123456789Z', '2024-03-05 10:20:30 +0100', '2024-03-05 10:20 EST', 'Tue, 05 Mar 2024 10:20:30 GMT',
        'Tuesday, March 5, 2024 at 10:20 PM', '10:20 05-Mar-2024', '10:20 05/03/2024', '05-03-2024 10:20',
        'Mar 5 2024 at 10:20:30', '2024.03.05.', '202403051020', '20240305102030', '29.02.2023', '29 February 2024',
        '31/04/2024', '2024-13-01', '0000-01-01', '0005-01-02', '9999-12-31T23:59:59Z', '9999-12-31 11:30 PM -0500',
        '05.03.24', '05/03/68', '05/03/69', '12/31/1999', 'Mon, 5 Mar 2024 10:20 PM PST', '5 Mar 2024 10:20:30 UT',
        '2024-03-05 10:20:30.5', '2024-03-05 10:20:30:250', '05.03.2024 10.20', '2024-03-05T10:20', '2024 03 05',
        'Jan 1 2024 12:00 AM', 'Jan 1 2024 12:00 PM', 'Jan 1st 2024 12:30 AM', '2024-03-05 10:20:61',
        '2024-03-05 10:20:60', 'not a date', '', '5 Mar', 'Mar 5', '2024-03-05Z', '2024-03-05 10:20:30 z',
        '05 Mar 2024 10:20:30 -0000', '05 Mar 2024 10:20:30 +0530', '05 Mar 2024 10:20:30 EDT',
        '05-Mar-24 10:20:30 GMT', 'Fri, 31 Dec 9999 23:59:59 -0100', '2024-03-05T10:20:30+0200', '2024-03-05 10:20:30.123+05:30',
        '2024-03-05T10:20:30 CET', '1 Jan 2024 25:00:00 GMT', '\u0662\u0660\u0662\u0664-03-05', 'SEPTEMBER 9 2024',
        'sept 9 2024', 'May 5 2024', '2024-3-5', ' 2024-03-05 ', 'Thursday 7 March 2024', 'Wednesday, Mar 6th, 2024',
        '2024-03-05 | 10:20', '2024-03-05T10:20:30.000000123+00:00', '7th Mar 2024',
    ]
    for t in texts:
        for day_first in (True, False):
            out.append(record('unified_strdate', t, day_first))
            out.append(record('unified_timestamp', t, day_first, 0))
        out.append(record('unified_timestamp', t, True, 5.5))
        out.append(record('parse_iso8601', t, 'T', None))
        out.append(record('parse_iso8601', t, ' ', 3600))
    formats = sorted(set(DATE_FORMATS_DAY_FIRST + DATE_FORMATS_MONTH_FIRST))
    zones = ['', '', '', ' UTC', 'Z', ' +0100', '-05:00', ' PST', ' GMT', '+0530', ' CEST', ' -0000']
    for _ in range(2500):
        when = dt.datetime(rng.randint(1900, 2100), rng.randint(1, 12), rng.randint(1, 28), rng.randint(0, 23),
                           rng.randint(0, 59), rng.randint(0, 59), rng.randint(0, 999999))
        fmt = rng.choice(formats)
        text = when.strftime(fmt)
        r = rng.random()
        if r < 0.15:
            text = rng.choice(['Mon ', 'Tuesday, ', 'Sat, ', '']) + text
        elif r < 0.3:
            text += rng.choice([' AM', ' PM', 'pm', ' am EST'])
        elif r < 0.45:
            text += rng.choice(zones)
        elif r < 0.55:
            i = rng.randrange(len(text) + 1)
            text = text[:i] + rng.choice([' ', ',', '0', 'x', '1', '.', ':']) + text[i:]
        elif r < 0.6:
            text = text.replace(str(when.day), str(rng.randint(29, 32)), 1)
        elif r < 0.65:
            text = text.upper() if rng.random() < 0.5 else text.lower()
        fn = rng.choice(['unified_strdate', 'unified_timestamp', 'parse_iso8601'])
        if fn == 'unified_strdate':
            out.append(record(fn, text, rng.random() < 0.6))
        elif fn == 'unified_timestamp':
            out.append(record(fn, text, rng.random() < 0.6, rng.choice([0, 0, 1, -8, 5.5])))
        else:
            out.append(record(fn, text, rng.choice(['T', 'T', ' ']), rng.choice([None, None, 7200, -3600])))


PAGE = '''<!DOCTYPE html>
<html><head>
<title>  The &amp; Title
 page </title>
<meta property="og:title" content="OG &quot;title&quot;">
<meta content='Single quoted description' property='og:description'>
<meta property=og:image content=https://img.example/t.jpg>
<meta name="og:url" content="https://x.example/v/1" />
<meta property="og&#x3A;video" content="https://x.example/v.mp4">
<meta property="og:video:secure_url" content="https://x.example/secure.mp4">
<meta property="og-type" content="video.other">
<meta itemprop="duration" content="PT1M30S">
<meta name="description" content="Meta <b>description</b> &amp; more">
<meta name='keywords' content='a, b, c'>
<meta http-equiv="refresh" content="0;url=/next">
<meta id="uploader" content="Some One">
<meta name="twitter:title" content="Twitter title">
<meta
   name="multi"
   content="across
lines">
</head><body>
<div class="views">1,234 views</div>
<span data-dur="90">1:30</span>
<script>window.__INITIAL_STATE__ = {"video": {"id": "abc", "title": "T", "n": [1, 2.5, null]}, "x": "}"};</script>
<script>var cfg = {"a": 1} ; var other = 2;</script>
<script>player.setup({"file": "https://x.example/v.m3u8", "ctl": "a\tb"});</script>
<script>var broken = {"a": 1,, };</script>
<script>var arr = [1, 2, {"k": "v"}];</script>
</body></html>
'''


def page_cases(out, rng):
    p = PAGE
    for args in [
        (r'<div class="views">([^<]+)</div>', p, 'views', {}),
        (r'data-dur="(\d+)"', p, 'duration', {}),
        (r'data-(?P<key>dur)="(?P<value>\d+)"', p, 'pair', {'group': ['key', 'value']}),
        (r'data-(?P<key>dur)="(?P<value>\d+)"', p, 'pair', {'group': 'value'}),
        (r'data-(?P<key>dur)="(?P<value>\d+)"', p, 'pair', {'group': 0}),
        (r'(a)|(<span)', p, 'first group', {}),
        (r'nothing-here-(\d+)', p, 'missing', {}),
        (r'nothing-here-(\d+)', p, 'missing', {'video_id': 'v1'}),
        (r'nothing-here-(\d+)', p, 'missing', {'fatal': False}),
        (r'nothing-here-(\d+)', p, 'missing', {'default': 'dflt'}),
        (r'nothing-here-(\d+)', p, 'missing', {'default_none': True}),
        (r'nothing-here-(\d+)', p, 'missing', {'default': 'dflt', 'fatal': True}),
        ([r'nope(\d)', r'data-dur="(\d+)"'], p, 'list', {}),
        (r'<TITLE>(.+?)</title>', p, 'flags', {'flags': 'is'}),
        (r'<title>(.+?)</title>', p, 'no dotall', {'fatal': False}),
        (r'(?P<a>x)?(?P<b>dur)', p, 'optional', {'group': ['a', 'b']}),
    ]:
        out.append(record('search_regex', *args))
        out.append(record('html_search_regex', *args))
    out.append(record('search_regex', r'(x)', None, 'none text', {'fatal': False}))
    out.append(record('html_search_regex', r'(?s)<title>(.+?)</title>', p, 'title', {}))
    out.append(record('html_search_regex', r'name="description" content="([^"]+)"', p, 'desc', {}))
    for prop in ['title', 'description', 'image', 'url', 'video', 'type', 'missing', ['missing', 'title'],
                 'video:secure_url']:
        out.append(record('og_search_property', prop, p, None, {'fatal': False}))
        out.append(record('og_search_property', prop, p, None, {}))
    out.append(record('og_search_property', 'missing', p, 'custom name', {'default': 'x'}))
    for fn in ['og_search_title', 'og_search_description', 'og_search_thumbnail', 'og_search_url',
               'og_search_video_url', 'html_extract_title']:
        out.append(record(fn, p, {}))
        out.append(record(fn, '<html></html>', {}))
        out.append(record(fn, '<html></html>', {'default': 'd'}))
    out.append(record('og_search_video_url', p, {'secure': False}))
    out.append(record('og_search_video_url', '<x>', {'name': 'clip', 'fatal': False}))
    out.append(record('og_search_title', '<x>', {'fatal': True}))
    out.append(record('html_extract_title', '<x>', {'name': 'page title', 'fatal': True}))
    for name in ['duration', 'description', 'keywords', 'refresh', 'uploader', 'twitter:title', 'multi', 'missing',
                 ['missing', 'keywords'], 'og:title']:
        out.append(record('html_search_meta', name, p, None, {}))
        out.append(record('html_search_meta', name, p, 'shown', {'fatal': True}))
    out.append(record('html_search_meta', 'missing', p, None, {'default': 'd'}))
    for args in [
        (r'window\.__INITIAL_STATE__\s*=', p, 'state', {}),
        (r'var cfg\s*=', p, 'cfg', {}),
        (r'var cfg\s*=', p, 'cfg', {'end_pattern': ';'}),
        (r'player\.setup\(', p, 'setup', {'end_pattern': r'\)'}),
        (r'var broken\s*=', p, 'broken', {}),
        (r'var broken\s*=', p, 'broken', {'fatal': False}),
        (r'var broken\s*=', p, 'broken', {'default_none': True}),
        (r'var broken\s*=', p, 'broken', {'default': 'd'}),
        (r'var arr\s*=', p, 'arr', {'contains_pattern': r'\[(?s:.+)\]'}),
        (r'var nothing\s*=', p, 'nothing', {}),
        (r'var nothing\s*=', p, 'nothing', {'fatal': False}),
        (r'var nothing\s*=', p, 'nothing', {'default': 'd'}),
        (r'var nothing\s*=', p, 'nothing', {'default_none': True, 'video_id': 'id9'}),
    ]:
        out.append(record('search_json', *args))
    # Random pages built from tag pieces.
    props = ['title', 'description', 'image', 'url', 'video', 'site_name']
    for _ in range(400):
        tags = []
        for _ in range(rng.randint(0, 4)):
            prop = rng.choice(props + ['og:' + x for x in props])
            q = rng.choice(['"', "'", ''])
            value = rng.choice(['Plain', 'a &amp; b', 'https://x.example/i.jpg', 'two words', '&#x41;'])
            if q == '' and ' ' in value:
                value = value.replace(' ', '_')
            attr = rng.choice(['property', 'name', 'itemprop'])
            sep = rng.choice([':', '-', '&#x3A;'])
            name = 'og' + sep + prop if not prop.startswith('og:') else prop
            first = f'{attr}={q}{name}{q}'
            second = f'content={q}{value}{q}'
            pair = [first, second] if rng.random() < 0.5 else [second, first]
            tags.append('<meta ' + ' '.join(pair) + rng.choice(['>', ' />', '/>']))
        page = '\n'.join(tags)
        prop = rng.choice(props)
        out.append(record('og_search_property', prop, page, None, {'fatal': False}))
        out.append(record('html_search_meta', rng.choice(props + ['og:' + x for x in props]), page, None, {}))


def js_cases(out, rng):
    for code in [
        '', '{}', '[]', "{a: 1, 'b': \"two\", c: true, d: null, e: undefined, f: void 0}",
        "{abc_def:'1\\'2\\\\3\\'4'}", '{"x":[1,2,3,],}', "{ 'a' : 0x1F, b: 017, c: 0, d: 08 }",
        "{0x1F: 'hex key', 017: 'oct key', 12: 'num key'}", '{ a: /* comment */ 1, // line\n b: 2 }',
        "{a: 'line\\\nbreak', b: '\\x41\\u0042\\n\\t\\v\\''}", '{a: `tmpl ${1} and ${"s"} and ${x}`}',
        "{a: !0, b: !1, c: !!0}", "{a: new Date('2020-01-01'), b: new Foo(1, 2)}", 'new Array(1, 2, 3)',
        'Array()', "new Map([['k', 1], ['j', [2]]])", 'new Map()', "{a: parseInt('42', 10)}",
        "{a: (function(x){return x})('arg')}", '{a: 1e5, b: -2.5E-3, c: .5, d: 5.}', '{gifUrl: "//i.imgur.com/x.gif", size: 1234}',
        "{url:'https://e.x/a?b=1&c=2',title:\"Q \\\"quoted\\\"\"}", '{a: x, b: y.z, c: $v, d: _w}',
        '{ "a": 1, }', '[1, 2, 3, ]', '{a: [ ,1 ]}', "{s: 'caf\u00e9 \u2028 sep'}", '{a: 1}\n/* end */',
        "{ key: 'value' , other : \"v2\" }", '{a: "\\/slash"}', '{nested: {deep: {x: [1, {y: 2}]}}}',
        '{"a":"b"//c\n}', "{a: true, b: false, c: nulls, d: trueish}", '{e: E5, f: e5}', '{0: 1, 00: 2}',
    ]:
        out.append(record('js_to_json', code, None, False))
    out.append(record('js_to_json', '{a: x, b: y, c: z}', {'x': '1', 'y': 'not json', 'z': '{"k": 2}'}, False))
    out.append(record('js_to_json', '{a: x}', {'x': 'raw'}, True))
    out.append(record('js_to_json', '{a: q}', None, True))
    out.append(record('js_to_json', "{a: 1, b: 'x'}", None, True))
    pieces = ['{', '}', '[', ']', ',', ':', ' ', 'a', 'b1', '$c', '0x1A', '017', '42', "'s'", '"d"', '`t`',
              'true', 'null', 'undefined', '/*c*/', '//l\n', '!', '1.5', 'e', '\n', "'q\\'x'"]
    for _ in range(300):
        code = ''.join(rng.choice(pieces) for _ in range(rng.randint(1, 14)))
        out.append(record('js_to_json', code, None, False))
    for mt in ['video/mp4', 'VIDEO/MP4; codecs="avc1"', 'image/gif', 'image/jpeg', 'application/x-mpegURL',
               'application/dash+xml', 'video/x-unknown+thing', 'audio/mpeg', 'video/ogg', 'text/vtt', 'webm',
               '', ' video/webm ', 'application/vnd.apple.mpegurl', 'foo/bar+baz+json']:
        out.append(record('mimetype2ext', mt))
        out.append(record('mimetype2ext', mt, 'dflt'))
        out.append(record('mimetype2ext', mt, None))
    out.append(record('mimetype2ext', None))
    out.append(record('mimetype2ext', None, 'dflt'))
    out.append(record('mimetype2ext', 5))


def ld(*objs, attrs='type="application/ld+json"'):
    return 'x' + ''.join('<script %s>%s</script>' % (attrs, json.dumps(o) if not isinstance(o, str) else o) for o in objs) + 'y'


def json_ld_cases(out):
    C = 'https://schema.org'
    video = {'@context': C, '@type': 'VideoObject', 'name': 'A &amp; B', 'description': 'Desc &lt;b&gt;',
             'thumbnailUrl': ['https://i.example/1.jpg', '//i.example/2.jpg', 'nope', 7],
             'duration': 'PT1M30S', 'uploadDate': '2024-01-02T03:04:05Z', 'author': {'name': 'Ann'},
             'contentUrl': 'https://v.example/a.mp4', 'encodingFormat': 'video/mp4', 'width': '1280', 'height': 720,
             'contentSize': '1000.5', 'bitrate': '800', 'interactionCount': '12', 'keywords': 'a,b, c',
             'interactionStatistic': [
                 {'@type': 'InteractionCounter', 'interactionType': {'@type': 'http://schema.org/WatchAction'}, 'userInteractionCount': '1,234'},
                 {'@type': 'InteractionCounter', 'interactionType': 'https://schema.org/LikeAction', 'userInteractionCount': 5},
                 {'@type': 'InteractionCounter', 'interactionType': 'https://schema.org/LikeAction', 'userInteractionCount': 9},
                 {'@type': 'InteractionCounter', 'interactionType': 'CommentAction', 'userInteractionCount': 'x'},
                 {'@type': 'Other', 'interactionType': 'DislikeAction', 'userInteractionCount': 3},
             ],
             'aggregateRating': {'ratingValue': '4.5'}}
    for args in [
        (ld(video), 'v', {}),
        (ld(video), 'v', {'default': {}}),
        ('<p>none</p>', 'v', {'default': {}}),
        ('<p>none</p>', 'v', {'fatal': False}),
        ('<p>none</p>', 'v', {}),
        (ld(dict(video, **{'@type': ['AudioObject', 'Thing']})), 'v', {}),
        (ld({'@type': 'VideoObject', 'name': 'no context'}), 'v', {'default': {}}),
        (ld({'@context': C, '@graph': [video, {'@type': 'Movie', 'name': 'M'}]}), 'v', {}),
        (ld({'@context': C, '@graph': [{'@type': 'Movie', 'name': 'M', 'duration': 'PT2H', 'dateCreated': '2020-05-06'}]}), 'v', {}),
        (ld([{'@context': C, '@type': 'TVEpisode', 'name': 'Ep', 'episodeNumber': '3', 'description': 'd',
              'partOfSeason': {'@type': 'TVSeason', 'name': 'S1', 'seasonNumber': 1},
              'partOfTVSeries': {'@type': 'TVSeries', 'name': 'Show'}}]), 'v', {}),
        (ld({'@context': C, '@type': 'NewsArticle', 'headline': 'H', 'datePublished': '2021-02-03T04:05:06+01:00',
             'articleBody': 'Body', 'video': [video]}), 'v', {}),
        (ld({'@context': C, '@type': 'Article', 'headline': 'H', 'description': 'D', 'subjectOf': [video]}), 'v', {}),
        (ld({'@context': C, '@type': 'WebPage', 'video': video}), 'v', {}),
        (ld({'@context': C, '@type': 'WebPage', 'name': 'x'}, video), 'v', {'expected_type': 'VideoObject'}),
        (ld({'@context': C, '@type': 'Movie', 'name': 'first'}, {'@context': C, '@type': 'Movie', 'name': 'second'}), 'v', {'expected_type': 'Movie'}),
        (ld(dict(video, hasPart=[{'@type': 'Clip', 'name': 'One', 'startOffset': 0, 'endOffset': 10},
                                  {'@type': 'Clip', 'name': 'Two', 'startOffset': 10},
                                  {'@type': 'Clip', 'name': 'Three', 'startOffset': 50}])), 'v', {}),
        (ld(dict(video, hasPart=[{'@type': 'Clip', 'startOffset': 0, 'endOffset': 10},
                                  {'@type': 'Clip', 'name': 'Two', 'startOffset': 10}])), 'v', {}),
        (ld(dict(video, hasPart={'@type': 'Clip', 'name': 'Only', 'startOffset': 5})), 'v', {}),
        (ld('{"@context": "x", "@type": "VideoObject", "name": "a\tb	c"}'), 'v', {}),
        (ld('{broken json}', video), 'v', {}),
        (ld(video, attrs="type='application/ld+json'"), 'v', {}),
        (ld(video, attrs='TYPE=application/ld+json data-x="1"'), 'v', {}),
        (ld({'@context': C, '@type': 'VideoObject', 'author': 'Plain', 'byArtist': {'name': 'Art'},
             'thumbnailUrl': {'a': 'https://i.example/x.png'}, 'thumbnail_url': 'https://i.example/y.png',
             'keywords': ['not', 'text']}), 'v', {}),
    ]:
        out.append(record('search_json_ld', *args))
    for dicts in [
        [{'a': 1, 'b': None}, {'a': 2, 'b': 3, 'c': ''}, {'c': 'x', 'd': ''}],
        [{'t': ''}, {'t': ''}, {'t': 'z'}],
        [{}, {'x': [1, 2]}],
    ]:
        out.append(record('merge_dicts', dicts))
    for args in [
        ('https://player.vimeo.com/player/42', {'force_feature_id': True}),
        ('https://vimeo.com/1#__youtubedl_smuggle=%7B%22referer%22%3A+%22https%3A%2F%2Fa.example%2F%22%7D', {'x': 'y z'}),
        ('https://e.example/a?b=c&d=e', {'referer': 'https://w.example/p?q=1#f'}),
    ]:
        out.append(record('smuggle_url', *args))
    for args in [
        ('https://vimeo.com/1', None),
        ('https://vimeo.com/1#__youtubedl_smuggle=%7B%22referer%22%3A+%22https%3A%2F%2Fa.example%2F%22%7D', {}),
        ('https://vimeo.com/1#x#__youtubedl_smuggle=%7B%22a%22%3A+1%7D', {}),
    ]:
        out.append(record('unsmuggle_url', *args))
    for text in ['', 'a', 'ab', 'abc', 'abcd', 'pässwörd', 'secret password!']:
        out.append(record('b64encode', text))
    for args in [('YWJj',), ('YWI=',), ('YWI',), ('YQ==',), ('Y W\nJj',), ('YWJjZA==extra',), ('YWJjZA',),
                 ('_-8=', True), ('YQ===',), ('Y',), ('',), ('YWJjZA==YQ==',), ('YWI=YWJj',),
                 ('YQ=x',), ('Y=Q==',), ('=YQ==',), ('YQ=Q=',)]:
        out.append(record('b64decode', *args))
    def jwt(payload):
        enc = lambda d: base64.urlsafe_b64encode(json.dumps(d).encode()).decode().rstrip('=')
        return '%s.%s.sig' % (enc({'alg': 'HS256'}), enc(payload))
    for token in [jwt({'exp': 4102444800, 'user': 'ü'}), jwt({'exp': 1}), 'a.b', 'only']:
        out.append(record('jwt_decode_hs256', token))
    for args in [(['low', 'medium', 'high'], 'high'), (['low', 'medium', 'high'], 'ultra'), (['a', 'b', 'a'], 'a'),
                 (['low'], None)]:
        out.append(record('qualities', *args))


def json_cases(out, rng):
    texts = [
        '{"a": 1}', '[1, 2]', '', '   ', '{nope', '{"a" 1}', '{"a": 1 "b": 2}', '{"a": 1,}', '[1, 2,]', '[1 2]',
        '"open', '"bad \\q escape"', '"\\u12"', '"\\uZZZZ"', '{"a": 1} extra', '[1] [2]', '\ufeff{}', 'nul',
        'tru', 'NaN', '-Infinity', '{"a":\n  [1,\n   2,,]}', '{"k\u00e9y": "v\u00e4l", }', 'x' * 40, '[' * 3,
        '{"a": {"b": [1, {"c": }]}}', '{"a"', '{"a":', '[', '{', '"\\', '01', '-', '1.', '1e', '1.5e+', '[1,]',
        '{"a": 1}}', "{'a': 1}", '<html>', 'null', '1 2', '\t\n {"x": 2}\n\t', '"tab\there"', '"\\ud83d"',
        '[-]', '[1e5, -0.5, 1E-2]', '{"\\u00e9": 1, "x": [true, false, null]}', '"\u00e9\u00e8\u00ea',
    ]
    for _ in range(80):
        pieces = ['{', '}', '[', ']', '"a"', ':', ',', '1', ' ', 'true', '"\\n"', 'x', '\n', '\u00e9', '-', '.5']
        texts.append(''.join(rng.choice(pieces) for _ in range(rng.randint(1, 12))))
    for text in texts:
        out.append(record('parse_json', text, {'fatal': False}))
        out.append(record('parse_json', text, {'fatal': False, 'video_id': 'v1'}))
    for text in ['{nope', '', '[1, 2,]', '{"a": 1} extra', '"open', '\ufeff{}']:
        out.append(record('parse_json', text, {}))
        out.append(record('parse_json', text, {'video_id': 'v1', 'errnote': 'Unable to read the data'}))
        out.append(record('parse_json', text, {'fatal': False, 'errnote': 'Unable to read the data'}))
    for text in ['  {"a": 1} trailing', '[1, 2] [3]', '{"a" 1} x', '  ', '\n["x"]junk']:
        out.append(record('parse_json', text, {'fatal': False, 'ignore_extra': True}))


def main():
    rng = random.Random(20261220)
    out = []
    text_cases(out)
    number_cases(out, rng)
    date_cases(out, rng)
    page_cases(out, rng)
    js_cases(out, rng)
    json_ld_cases(out)
    json_cases(out, rng)
    json.dump({'python': '%d.%d' % sys.version_info[:2], 'cases': out}, sys.stdout, ensure_ascii=False, indent=0)
    sys.stdout.write('\n')


main()
