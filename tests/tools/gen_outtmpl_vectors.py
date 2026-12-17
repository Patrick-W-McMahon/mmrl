"""
Writes tests/fixtures/outtmpl_vectors.json from yt-dlp itself, so MMRL's
output templates and file name rules can be checked against it.

Run with a Python that has yt-dlp installed:
    python -I tests/tools/gen_outtmpl_vectors.py > tests/fixtures/outtmpl_vectors.json
"""
import json
import random
import sys

import yt_dlp
from yt_dlp.utils import sanitize_filename, sanitize_path

INFO = {
    'id': '1234',
    'title': 'A/B: "quoted" <video> | part 2?',
    'ext': 'mp4',
    'width': 1920,
    'height': 1080,
    'fps': 29.97,
    'duration': 3725.6,
    'view_count': 1234567,
    'like_count': 0,
    'filesize': 123456789,
    'upload_date': '20240131',
    'timestamp': 1706710000,
    'epoch': 1706800000,
    'autonumber': 0,
    'video_autonumber': 0,
    'playlist_index': 3,
    '__last_playlist_index': 120,
    'n_entries': 9,
    'playlist_autonumber': 2,
    'uploader': 'Ünïcödé Uploader',
    'uploader_id': '',
    'description': 'Line one\nLine two & more',
    'tags': ['news', 'tech', 'a/b'],
    'categories': [],
    'chapters': [
        {'title': 'Intro', 'start_time': 0.0, 'end_time': 10.5},
        {'title': 'Main', 'start_time': 10.5, 'end_time': 3725.6},
    ],
    'formats': [
        {'format_id': '137', 'height': 1080, 'vcodec': 'avc1'},
        {'format_id': '140', 'height': None, 'vcodec': 'none', 'acodec': 'mp4a'},
    ],
    'meta': {'a': 1, 'b': {'c': 'deep'}, 'empty': {}},
    'score': -2.5,
    'big': 123456789012345678,
    'zero_str': '0',
    'num_str': ' 42.5 ',
    'neg': -7,
    'flag': True,
    'nothing': None,
    'emoji': 'Music 🎵 time',
    'accent': 'Café Æther – naïve',
    'path_like': '../../etc/passwd',
    'dots': '...',
    'time': '12:34:56 and 1:2',
    'spaces': '  padded  ',
    'quote': "it's",
}

TEMPLATES = [
    '%(title)s [%(id)s].%(ext)s',
    '%(title)s',
    '%(id)s',
    '%%(id)s and %% and %',
    'plain %d text',
    '%(missing)s',
    '%(missing|default)s',
    '%(missing,title)s',
    '%(missing,nothing,id)s',
    '%(missing,nothing|fallback)s',
    '%(id&has id)s',
    '%(missing&has|none)s',
    '%(id&[{}])s',
    '%(id&{0} {0!r})s',
    '%(id&{:>8})s',
    '%(id&{:*^9})s',
    '%(id&{bad})s',
    '%(height)d',
    '%(height)05d',
    '%(height)-6d|',
    '%(height)+d',
    '%(height) d',
    '%(height)x',
    '%(height)X',
    '%(height)#x',
    '%(height)o',
    '%(height)#o',
    '%(fps)f',
    '%(fps).1f',
    '%(fps)10.3f',
    '%(fps)e',
    '%(fps)g',
    '%(fps)G',
    '%(big)d',
    '%(big)s',
    '%(score)d',
    '%(score).2f',
    '%(neg)05d',
    '%(fps)d',
    '%(zero_str)d',
    '%(num_str)d',
    '%(num_str).2f',
    '%(title)d',
    '%(nothing)d',
    '%(flag)s',
    '%(flag)d',
    '%(like_count)s',
    '%(like_count)d',
    '%(title).10s',
    '%(title)30s|',
    '%(title)-30s|',
    '%(uploader).5s',
    '%(emoji).7s',
    '%(title)r',
    '%(title)a',
    '%(uploader)r',
    '%(uploader)a',
    '%(quote)r',
    '%(title)c',
    '%(uploader)c',
    '%(tags)l',
    '%(tags)#l',
    '%(tags)s',
    '%(tags)r',
    '%(meta)l',
    '%(meta)s',
    '%(meta)j',
    '%(meta)#j',
    '%(uploader)j',
    '%(uploader)+j',
    '%(description)h',
    '%(title)h',
    '%(title)q',
    '%(tags)#q',
    '%(quote)q',
    '%(uploader)B',
    '%(uploader).3B',
    '%(uploader).4B',
    '%(filesize)D',
    '%(filesize)#D',
    '%(filesize).2D',
    '%(view_count)D',
    '%(like_count)D',
    '%(title)S',
    '%(title)#S',
    '%(accent)S',
    '%(accent)#S',
    '%(tags.0)s',
    '%(tags.-1)s',
    '%(tags.5)s',
    '%(tags.:2)s',
    '%(tags.::-1)s',
    '%(tags.1:)l',
    '%(tags.:)s',
    '%(title.0)s',
    '%(title.:5)s',
    '%(title.::2)s',
    '%(id.-2:)s',
    '%(height.1)s',
    '%(meta.a)s',
    '%(meta.b.c)s',
    '%(meta.b.missing)s',
    '%(meta.empty)s',
    '%(meta.{a,b})s',
    '%(meta.{a,nope})j',
    '%(meta.{nope})s',
    '%(chapters.0.title)s',
    '%(chapters.:.title)l',
    '%(chapters.:.start_time)s',
    '%(formats.:.height)s',
    '%(formats.-1.format_id)s',
    '%(formats.:.{format_id,height})j',
    '%(formats.{x})s',
    '%(categories)s',
    '%(categories)l',
    '%(uploader_id)s',
    '%(uploader_id|empty)s',
    '%(-height)d',
    '%(-score)s',
    '%(height+1)d',
    '%(height-width)d',
    '%(height*2)s',
    '%(height+width*2)d',
    '%(height+-80)d',
    '%(height+0.5)s',
    '%(duration-10)s',
    '%(height+missing)s',
    '%(height+missing|x)s',
    '%(timestamp>%Y-%m-%d)s',
    '%(timestamp>%H:%M:%S)s',
    '%(timestamp>%Y-%m-%d %H\\,%M)s',
    '%(upload_date>%Y)s',
    '%(upload_date>%d %B %Y)s',
    '%(upload_date>%A, %j)s',
    '%(epoch>%Y%m%d|x)s',
    '%(missing>%Y|no date)s',
    '%(title>%Y|bad date)s',
    '%(duration_string)s',
    '%(duration)s',
    '%(resolution)s',
    '%(autonumber)s',
    '%(autonumber)03d',
    '%(playlist_index)s',
    '%(playlist_index)d',
    '%(playlist_autonumber)s',
    '%(video_autonumber)s',
    '%(description)s',
    '%(path_like)s',
    '%(dots)s',
    '%(time)s',
    '%(spaces)s',
    '%(emoji)s',
    '%(accent)s',
    '%(title)s/%(id)s.%(ext)s',
    '%(uploader)s - %(title)s',
    '%()s',
    '%(.)s',
    '%(id,)s',
    '%(a b)s',
    '%(title)ls',
    '%(title)hs',
]

INFO_VARIANTS = [
    {},
    {'resolution': None, 'width': None, 'height': None, 'vcodec': 'none', 'acodec': 'opus'},
    {'width': 640, 'height': None},
    {'duration': 59.999},
    {'duration': 0.5},
    {'duration': None},
]


def evaluate(ydl, tmpl, info, sanitize):
    try:
        return {'output': ydl.evaluate_outtmpl(tmpl, dict(info), sanitize)}
    except Exception as e:  # noqa: BLE001 - any error is an expected rejection
        return {'error': type(e).__name__}


def main():
    cases = []
    option_sets = [
        {},
        {'restrictfilenames': True},
        {'outtmpl_na_placeholder': 'none'},
    ]
    for params in option_sets:
        ydl = yt_dlp.YoutubeDL(dict(params, quiet=True))
        for sanitize in (True, False):
            for tmpl in TEMPLATES:
                case = {'template': tmpl, 'sanitize': sanitize, 'params': params}
                case.update(evaluate(ydl, tmpl, INFO, sanitize))
                cases.append(case)
    ydl = yt_dlp.YoutubeDL({'quiet': True})
    for variant in INFO_VARIANTS:
        info = dict(INFO, **variant)
        for tmpl in ('%(resolution)s', '%(duration_string)s'):
            case = {'template': tmpl, 'sanitize': True, 'params': {}, 'info_overrides': variant}
            case.update(evaluate(ydl, tmpl, info, True))
            cases.append(case)

    rng = random.Random(1234)
    # No lone combining marks here: yt-dlp's NFKC step can compose them into letters
    # outside its accent table, which MMRL spells out instead (see docs/getting-started.md).
    alphabet = list('ab:/\\|*<>?"\n\t\x01 _-.!&\'()[]{}$;`^,#%09') + ['é', 'Æ', '–', 'ﬁ', '\u200b', '🎵', '：']
    names = [
        '', 'abc', 'a:b', '12:34', '12:34:56', 'a/b', 'a\\b', '???', 'a?b', '"quoted"', '<tag>', 'a|b', 'x*y',
        'line\nbreak', 'tab\there', 'ctrl\x01char', 'del\x7f', ' lead space', 'trail space ', '_under_', '-dash-',
        '__double__', '--', '.hidden', '..', '...', 'Café Æther', 'naïve – dash', 'ﬁle', 'A：B', 'mixed :/: end',
        '[brackets] & (parens)', "it's #1!", 'dollar $5; caret^', 'comma, here', 'emoji 🎵', 'e\u0301', 'zero\u200bwidth',
        '1:2:3:4', 'a: b', ': lead colon', 'trail colon:', '/lead slash', 'trail slash/', '/', '\\', ':', '\n', ' ',
    ]
    for _ in range(400):
        names.append(''.join(rng.choice(alphabet) for _ in range(rng.randint(1, 12))))
    filenames = []
    for name in names:
        for restricted in (False, True):
            filenames.append({'input': name, 'restricted': restricted, 'output': sanitize_filename(name, restricted)})

    paths = [
        '', '.', '..', 'a/b/c', '/abs/path', 'a/../b', '../up', 'a/./b', 'a//b', 'trail.', 'dir./file', 'a b /c',
        'what?/is<this>', 'a:b/c|d', 'x*y/"z"', '/', '../../x', 'a/b/../../..', 'name ', 'tab\t',
    ]
    path_cases = [{'input': p, 'output': sanitize_path(p, force=True)} for p in paths]

    json.dump({
        'yt_dlp_version': yt_dlp.version.__version__,
        'info': INFO,
        'templates': cases,
        'filenames': filenames,
        'paths': path_cases,
    }, sys.stdout, ensure_ascii=False, indent=1)
    sys.stdout.write('\n')


if __name__ == '__main__':
    main()
