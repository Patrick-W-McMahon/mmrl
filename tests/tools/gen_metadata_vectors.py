#!/usr/bin/env python3
"""Writes tests/fixtures/metadata_vectors.json from yt-dlp itself.

Covers yt-dlp's MetadataParser postprocessor (--parse-metadata and
--replace-in-metadata): option parsing and its errors, the helpers that turn
a field into a template and a format into a regex, Python's re.search and
re.subn on the patterns people use, and whole runs on an info dict with the
messages yt-dlp prints.

Run with a yt-dlp checkout or install on the path:
    python3 tests/tools/gen_metadata_vectors.py > tests/fixtures/metadata_vectors.json
"""
import copy
import json
import re
import sys

import yt_dlp
from yt_dlp.postprocessor.metadataparser import MetadataParserPP

LOGS = []


class Logger:
    def debug(self, msg):
        if not msg.startswith('[debug] '):
            LOGS.append(['info', msg])

    def info(self, msg):
        LOGS.append(['info', msg])

    def warning(self, msg):
        LOGS.append(['warning', msg])

    def error(self, msg):
        LOGS.append(['error', msg])


def parse(args):
    """--parse-metadata / --replace-in-metadata as yt-dlp's option parser takes them."""
    try:
        po = yt_dlp.parse_options(args)
    except BaseException as e:  # optparse exits through OptParseError
        msg = str(e).strip().splitlines()[-1]
        return {'error': msg.split('error: ', 1)[1] if 'error: ' in msg else msg}
    out = []
    for pp in po.ydl_opts['postprocessors']:
        if pp['key'] != 'MetadataParser':
            continue
        for action in pp['actions']:
            kind = 'interpret' if action[0] is MetadataParserPP.Actions.INTERPRET else 'replace'
            out.append([pp['when'], kind, *action[1:]])
    return {'actions': out}


OPTIONS = [
    ['--parse-metadata', 'title:%(artist)s - %(title)s'],
    ['--parse-metadata', 'description:(?s)(?P<meta_comment>.+)'],
    ['--parse-metadata', 'VIDEO:title:%(x)s'],
    ['--parse-metadata', 'post_process:%(title)s - %(id)s:%(meta_title)s'],
    ['--parse-metadata', 'after_move:uploader:(?P<artist>.+)'],
    ['--parse-metadata', 'bad:x:y'],
    ['--parse-metadata', 'a\\:b:c'],
    ['--parse-metadata', 'a\\::b'],
    ['--parse-metadata', 'title:'],
    ['--parse-metadata', ':title'],
    ['--parse-metadata', 'nocolon'],
    ['--parse-metadata', 'title:(?P<x'],
    ['--parse-metadata', '%(title:x'],
    ['--parse-metadata', '%(title)s:%(a)s'],
    ['--parse-metadata', 'title:%(a)s:%(b)s'],
    ['--parse-metadata', 'pre_process:'],
    ['--parse-metadata', 'title:a(b'],
    ['--replace-in-metadata', 'title,uploader', '[ _]', '-'],
    ['--replace-in-metadata', 'post_process:title', '(\\w+) (\\w+)', '\\2 \\1'],
    ['--replace-in-metadata', 'Before_DL:title', '^', '>'],
    ['--replace-in-metadata', 'title', '(', 'x'],
    ['--replace-in-metadata', 'title', 'a', 'b'],
    ['--replace-in-metadata', 'title,', 'a', 'b'],
    ['--parse-metadata', 'title:x', '--replace-in-metadata', 'video:title', 'a', 'b', '--parse-metadata', 'video:id:y'],
]

FIELD_TO_TEMPLATE = ['title', 'meta_artist', 'title2', '%(title)s', '%(title)s - %(id)s', 'plain text', '%(title', '%(a)d',
                     '%(title|)s', '%(duration>%H:%M)s']
FORMAT_TO_REGEX = ['title', 'meta2', '%(artist)s - %(title)s', '%(a)s:%(b)s', 'no fields here', '(?P<x>.+)',
                   '%(a)s.(%(b)s) [%(c)s]', 'x %(a)s', '%(a)s y', '%(a-b)s %(c)s', '%(a)d %(b)s', 'é %(a)s & ~#\t', '%()s']

SEARCHES = [
    ['(?P<artist>.+) - (?P<title>.+)', 'Band - Song - Live'],
    ['(?P<artist>.+?) - (?P<title>.+)', 'Band - Song - Live'],
    ['(?s)(?P<x>.+)', 'line one\nline two'],
    ['(?P<x>.+)', 'line one\nline two'],
    ['^(?P<x>\\w+)$', 'word\n'],
    ['(?P<a>a)|(?P<b>b)', 'b'],
    ['(?P<n>\\d+)(?P=n)', '12 1212'],
    ['(?i)(?P<x>ABC)', 'xabcx'],
    ['(?m)^(?P<x>two)$', 'one\ntwo\nthree'],
    ['(?x) (?P<x> a b ) # comment', 'zab'],
    ['(?P<x>a{2,3})', 'aaaa'],
    ['(?P<x>a{,2})b', 'aaab'],
    ['(?P<x>x{})', 'x{}'],
    ['(?P<x>[]a])', ']'],
    ['(?P<x>[^]a]+)', 'a]bc'],
    ['(?P<x>[\\w.-]+)@', 'me.you-x@host'],
    ['\\A(?P<x>a)\\Z', 'a'],
    ['(?P<x>.)', 'é'],
    ['(?P<x>é+)', 'aéé'],
    ['(?P<x>a)(?#comment)b', 'ab'],
    ['(?P<x>\\x41)', 'A'],
    ['(?P<x>a$)', 'ba\n'],
    ['(?P<x>[\\]])', ']'],
    ['(?<=a)b', 'ab'],
    ['(?P<x', 'x'],
    ['a**', 'aa'],
    ['(?P<x>a)(?P<x>b)', 'ab'],
    ['\\q', 'q'],
    ['a++', 'aa'],
]

SUBS = [
    ['x*', '-', 'abxd'],
    ['|a', '-', 'a'],
    ['a{}', '-', 'a{}a'],
    ['a{,}', '-', 'aaa'],
    ['[ _]', '-', 'a b_c'],
    ['(\\w+) (\\w+)', '\\2 \\1', 'one two three four'],
    ['(?P<a>\\w+)', '<\\g<a>>', 'one two'],
    ['(\\w)', '\\g<1>\\g<0>', 'ab'],
    ['(a)|(b)', '[\\1\\2]', 'ab'],
    ['^', '>', 'line\nline'],
    ['(?m)^', '>', 'line\nline'],
    ['$', '<', 'end\n'],
    ['a', '\\n\\t\\\\', 'xax'],
    ['a', '\\-\\&', 'a'],
    ['a', '\\101\\0', 'a'],
    ['b', '\\x', 'b'],
    ['b', '\\2', 'b'],
    ['b', 'x\\', 'b'],
    ['\\s+', ' ', 'a  \t b\n\nc'],
    ['(?i)official (music )?video', '', 'Song (Official Music Video)'],
    [' *\\([^)]*\\)', '', 'Song (Live) (2020)'],
    ['é', 'e', 'café é'],
    ['', '-', 'aé'],
    ['\\b', '|', 'ab cd'],
    ['\\d+', '#', 'a1b22c333'],
    ['(?P<x>a)', '\\g<y>', 'a'],
    ['a', '\\g<1>', 'a'],
]

INFO = {
    'id': 'abc',
    'title': 'Band - Song (Official Video)',
    'uploader': 'Band Official',
    'description': 'First line\nSecond line',
    'duration': 213,
    'view_count': 1000,
    'tags': ['a', 'b'],
    'artist': None,
    'ext': 'mp4',
}

RUNS = [
    ('artist and title', [('interpret', 'title', '%(artist)s - %(title)s')]),
    ('no match', [('interpret', 'title', '%(artist)s :: %(title)s')]),
    ('template input', [('interpret', '%(uploader)s|%(id)s', '%(who)s|%(vid)s')]),
    ('whole description', [('interpret', 'description', 'meta_comment')]),
    ('regex with optional group', [('interpret', 'title', '(?P<artist>.+?) - (?P<track>.+?)(?: \\((?P<note>[^)]+)\\))?$')]),
    ('optional group missing', [('interpret', 'id', '(?P<x>a)(?P<y>z)?')]),
    ('missing field', [('interpret', 'album', '(?P<x>.+)')]),
    ('field from a number', [('interpret', 'duration', '(?P<d>\\d)')]),
    ('replace', [('replace', 'title', ' \\(Official Video\\)', '')]),
    ('replace not found', [('replace', 'title', 'xyz', '')]),
    ('replace none field', [('replace', 'artist', 'a', 'b')]),
    ('replace missing field', [('replace', 'album', 'a', 'b')]),
    ('replace number', [('replace', 'duration', '2', '3')]),
    ('replace list', [('replace', 'tags', 'a', 'b')]),
    ('replace groups', [('replace', 'uploader', '(\\w+) (\\w+)', '\\2: \\1')]),
    ('chain', [('interpret', 'title', '%(artist)s - %(title)s'), ('replace', 'title', ' \\(.*\\)', ''),
               ('interpret', '%(artist)s - %(title)s', '%(meta_title)s')]),
    ('new field kept order', [('interpret', 'id', '(?P<zzz>.)(?P<aaa>.)')]),
    ('empty match value', [('interpret', 'id', '(?P<x>z*)abc')]),
    ('replace empty pattern', [('replace', 'id', '', '-')]),
    ('interpret na placeholder', [('interpret', '%(album)s', '%(alb)s')]),
]


def run_case(name, actions):
    ydl = yt_dlp.YoutubeDL({'logger': Logger(), 'quiet': False})
    pp_actions = []
    for a in actions:
        kind = MetadataParserPP.Actions.INTERPRET if a[0] == 'interpret' else MetadataParserPP.Actions.REPLACE
        pp_actions.append((kind, *a[1:]))
    pp = MetadataParserPP(ydl, pp_actions)
    LOGS.clear()
    info = copy.deepcopy(INFO)
    _, info = pp.run(info)
    return {'name': name, 'actions': [list(a) for a in actions], 'info': copy.deepcopy(INFO), 'expected': info,
            'logs': list(LOGS)}


def main():
    out = {'options': [], 'field_to_template': [], 'format_to_regex': [], 'search': [], 'subn': [], 'runs': []}
    for args in OPTIONS:
        out['options'].append({'args': args, **parse(args)})
    for t in FIELD_TO_TEMPLATE:
        try:
            out['field_to_template'].append([t, MetadataParserPP.field_to_template(t)])
        except Exception:
            out['field_to_template'].append([t, None])
    for f in FORMAT_TO_REGEX:
        out['format_to_regex'].append([f, MetadataParserPP.format_to_regex(f)])
    for pattern, text in SEARCHES:
        try:
            m = re.search(pattern, text)
        except re.error:
            out['search'].append({'pattern': pattern, 'text': text, 'error': True})
            continue
        row = {'pattern': pattern, 'text': text, 'match': None}
        if m:
            row['match'] = {'span': [len(text[:m.start()].encode()), len(text[:m.end()].encode())],
                            'groups': [m.group(0), *m.groups()], 'named': [[k, v] for k, v in m.groupdict().items()]}
        out['search'].append(row)
    for pattern, repl, text in SUBS:
        try:
            res, n = re.subn(pattern, repl, text)
            out['subn'].append({'pattern': pattern, 'repl': repl, 'text': text, 'result': res, 'count': n})
        except (re.error, IndexError):
            out['subn'].append({'pattern': pattern, 'repl': repl, 'text': text, 'error': True})
    for name, actions in RUNS:
        out['runs'].append(run_case(name, actions))
    json.dump(out, sys.stdout, indent=1, ensure_ascii=False)
    sys.stdout.write('\n')


if __name__ == '__main__':
    main()
