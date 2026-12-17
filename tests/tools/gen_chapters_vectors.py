#!/usr/bin/env python3
"""Writes tests/fixtures/chapters_vectors.json from yt-dlp itself.

Covers --remove-chapters, --sponsorblock-mark and --sponsorblock-remove as
yt-dlp's option parser takes them, SponsorBlockPP turning the API's segments
into chapters (with the query URL it builds), ModifyChaptersPP marking,
cutting and renaming chapters, and the concat spec it cuts the file with.

Run with a yt-dlp checkout or install on the path:
    python3 tests/tools/gen_chapters_vectors.py > tests/fixtures/chapters_vectors.json
"""
import copy
import json
import math
import random
import sys
import urllib.parse

import yt_dlp
from yt_dlp.postprocessor.modify_chapters import ModifyChaptersPP, DEFAULT_SPONSORBLOCK_CHAPTER_TITLE
from yt_dlp.postprocessor.sponsorblock import SponsorBlockPP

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


YDL = yt_dlp.YoutubeDL({'logger': Logger(), 'quiet': False})


def num(x):
    """JSON keeps Python's int/float split; inf has no JSON form."""
    if isinstance(x, float) and math.isinf(x):
        return 'inf' if x > 0 else '-inf'
    return x


def clean(v):
    if isinstance(v, dict):
        return {k: clean(x) for k, x in v.items()}
    if isinstance(v, (list, tuple)):
        return [clean(x) for x in v]
    return num(v)


def parse(args):
    try:
        po = yt_dlp.parse_options(args)
    except BaseException as e:  # optparse exits through OptParseError
        msg = str(e).strip().splitlines()[-1]
        return {'error': msg.split('error: ', 1)[1] if 'error: ' in msg else msg}
    o = po.options
    return {
        'patterns': [p.pattern for p in o.remove_chapters],
        'ranges': clean(o.remove_ranges),
        'mark': sorted(o.sponsorblock_mark),
        'remove': sorted(o.sponsorblock_remove),
    }


OPTIONS = [
    ['--remove-chapters', 'Intro'],
    ['--remove-chapters', '(?i)sponsor', '--remove-chapters', 'Outro$'],
    ['--remove-chapters', '*10-20'],
    ['--remove-chapters', '*0:10-1:00, 2:00-inf'],
    ['--remove-chapters', '*-30'],
    ['--remove-chapters', '*90-'],
    ['--remove-chapters', '*1h2m-1h3m'],
    ['--remove-chapters', '*1.5-2.25'],
    ['--remove-chapters', '*10-infinite'],
    ['--remove-chapters', '*-'],
    ['--remove-chapters', '*abc'],
    ['--remove-chapters', '*-10--5'],
    ['--remove-chapters', '*10'],
    ['--remove-chapters', '(unclosed'],
    ['--remove-chapters', '*1:00:00-2:00:00,30-40'],
    ['--sponsorblock-mark', 'all'],
    ['--sponsorblock-mark', 'default'],
    ['--sponsorblock-mark', 'all,-preview'],
    ['--sponsorblock-mark', 'Sponsor, Intro'],
    ['--sponsorblock-mark', 'sponsor', '--sponsorblock-mark', 'outro'],
    ['--sponsorblock-mark', 'nope'],
    ['--sponsorblock-mark', 'sponsor,,intro'],
    ['--sponsorblock-mark', '-all'],
    ['--sponsorblock-mark', 'poi_highlight,chapter'],
    ['--sponsorblock-remove', 'default'],
    ['--sponsorblock-remove', 'all'],
    ['--sponsorblock-remove', '-default'],
    ['--sponsorblock-remove', 'chapter'],
    ['--sponsorblock-remove', 'sponsor,selfpromo', '--sponsorblock-mark', 'all'],
    ['--sponsorblock-mark', 'all', '--no-sponsorblock'],
    ['--sponsorblock-remove', 'all,-sponsor,-intro,hook'],
]


def sponsor_case(segments, duration, video_id='abc123', categories=None, api='https://sponsor.ajay.app'):
    LOGS.clear()
    pp = SponsorBlockPP(YDL, categories, api)
    urls = []

    def fake_json(url, **kwargs):
        urls.append(url)
        return [{'videoID': 'other', 'segments': []}, {'videoID': video_id, 'segments': copy.deepcopy(segments)}]

    pp._download_json = fake_json
    info = {'id': video_id, 'extractor_key': 'Youtube', 'duration': duration}
    _, info = pp.run(info)
    q = urllib.parse.urlsplit(urls[0])
    params = urllib.parse.parse_qs(q.query)
    return {
        'segments': segments, 'duration': duration, 'id': video_id, 'api': api,
        'categories': list(categories) if categories else None,
        'url_base': f'{q.scheme}://{q.netloc}{q.path}',
        'service': params['service'][0],
        'url_categories': sorted(json.loads(params['categories'][0])),
        'action_types': json.loads(params['actionTypes'][0]),
        'chapters': clean(info['sponsorblock_chapters']),
        'logs': list(LOGS),
    }


def seg(start, end, cat='sponsor', vd=0, action='skip', desc=''):
    return {'segment': [start, end], 'category': cat, 'videoDuration': vd, 'actionType': action,
            'description': desc, 'UUID': 'x', 'locked': 0, 'votes': 0}


SPONSOR = [
    sponsor_case([seg(0.4, 10.5), seg(30, 40, 'intro', 100), seg(99.5, 100, 'outro', 100.2)], 100),
    sponsor_case([seg(0, 0, 'sponsor'), seg(20, 20, 'poi_highlight', 0, 'poi')], 60.0),
    sponsor_case([seg(5, 15, 'selfpromo', 130), seg(50, 70, 'chapter', 100, 'chapter', 'My part')], 100),
    sponsor_case([seg(5, 15, 'filler', 103)], 100),  # diff 3 over a 10 s segment: dropped
    sponsor_case([seg(5, 95, 'music_offtopic', 103)], 100),  # diff 3 over 90 s: kept
    sponsor_case([], 50),
    sponsor_case([seg(2, 8)], None),
    sponsor_case([seg(1, 9, 'hook')], 30, 'XyZ-_09', ('sponsor', 'hook'), 'sb.example.org'),
    sponsor_case([seg(10, 12, 'interaction', 0)], 0),
]


def arrange_case(chapters, sponsors, patterns=(), remove=(), ranges=(), title=DEFAULT_SPONSORBLOCK_CHAPTER_TITLE):
    import re
    LOGS.clear()
    pp = ModifyChaptersPP(YDL, [re.compile(p) for p in patterns], set(remove), [tuple(r) for r in ranges],
                          sponsorblock_chapter_title=title)
    marked, marked_sponsors = pp._mark_chapters_to_remove(copy.deepcopy(chapters), copy.deepcopy(sponsors))
    case = {
        'chapters': clean(chapters), 'sponsors': clean(sponsors), 'patterns': list(patterns),
        'remove': sorted(remove), 'ranges': clean([list(r) for r in ranges]), 'title': title,
        'mark_logs': list(LOGS),
    }
    LOGS.clear()
    if not marked and not marked_sponsors:
        case['empty'] = True
        return case
    try:
        new_chapters, cuts = pp._remove_marked_arrange_sponsors(marked + marked_sponsors)
    except (AssertionError, TypeError) as e:
        case['crash'] = str(e)
        return case
    case['result'] = clean(new_chapters)
    case['cuts'] = clean([{'start_time': c['start_time'], 'end_time': c['end_time']} for c in cuts])
    case['logs'] = list(LOGS)
    return case


def ch(start, end, title):
    return {'start_time': start, 'end_time': end, 'title': title}


def sp(start, end, cat, name=None):
    name = name or SponsorBlockPP.CATEGORIES[cat]
    return {'start_time': start, 'end_time': end, 'category': cat, 'title': name, 'type': 'skip',
            '_categories': [(cat, start, end, name)]}


def chapters_of(*bounds):
    return [ch(a, b, f'c{i}') for i, (a, b) in enumerate(zip(bounds, bounds[1:]), 1)]


ARRANGE = [
    arrange_case(chapters_of(0, 10, 20, 30, 40), []),
    arrange_case(chapters_of(0, 10, 20, 30, 40), [], patterns=['c2']),
    arrange_case(chapters_of(0, 10, 20, 30, 40), [], patterns=['nomatch']),
    arrange_case([], [], patterns=['x']),
    arrange_case(chapters_of(0, 10, 20, 30, 40), [sp(5, 15, 'sponsor')]),
    arrange_case(chapters_of(0, 10, 20, 30, 40), [sp(5, 15, 'sponsor')], remove=['sponsor']),
    arrange_case(chapters_of(0, 10, 20, 30, 40), [sp(5, 15, 'sponsor'), sp(12, 25, 'intro')]),
    arrange_case(chapters_of(0, 10, 20, 30, 40), [sp(5, 15, 'sponsor'), sp(12, 25, 'intro')], remove=['intro']),
    arrange_case(chapters_of(0, 10, 20, 30, 40), [sp(0, 40, 'music_offtopic'), sp(10, 20, 'sponsor')]),
    arrange_case(chapters_of(0, 10, 20, 30, 40), [sp(0, 40, 'music_offtopic'), sp(10, 20, 'sponsor')], remove=['sponsor']),
    arrange_case(chapters_of(0, 10, 20, 30, 40), [], ranges=[(5, 6), (6, 8), (35, 40)]),
    arrange_case(chapters_of(0, 10, 20, 30, 40), [], ranges=[(0, 40)]),
    arrange_case(chapters_of(0, 10, 20, 30, 40), [sp(9.5, 10.3, 'sponsor')]),
    arrange_case(chapters_of(0, 10, 20, 30, 40), [sp(0, 0.5, 'intro')]),
    arrange_case(chapters_of(0, 10, 20, 30, 40), [sp(39.5, 40, 'outro')]),
    arrange_case(chapters_of(0, 0.5, 20, 40), [sp(1, 2, 'sponsor')], remove=['sponsor']),
    arrange_case(chapters_of(0, 10, 20), [sp(2, 4, 'sponsor'), sp(4, 6, 'sponsor')]),
    arrange_case(chapters_of(0, 10, 20), [sp(2, 4, 'sponsor'), sp(4.5, 6, 'sponsor')], title='%(name)s (%(start_time)s)'),
    arrange_case(chapters_of(0, 10, 20), [sp(2, 8, 'selfpromo'), sp(4, 5, 'sponsor')], remove=['sponsor']),
    arrange_case(chapters_of(0, 10, 20), [sp(2, 8, 'selfpromo'), sp(4, 5, 'sponsor'), sp(4.5, 9, 'filler')], remove=['sponsor'],
                 title='%(category)s|%(categories)l|%(category_names)l'),
    arrange_case(chapters_of(0, 10, 20), [sp(0, 20, 'chapter', 'Whole')]),
    arrange_case(chapters_of(0.0, 12.5, 30.25), [sp(3.25, 7.75, 'sponsor')], ranges=[(20.5, 22)]),
]

rng = random.Random(1234)
CATS = [c for c in SponsorBlockPP.CATEGORIES if c != 'chapter']
for n in range(300):
    bounds = sorted(set(rng.choice([rng.randint(1, 199), round(rng.uniform(0.1, 199.9), 2)]) for _ in range(rng.randint(0, 6))))
    chapters = chapters_of(0, *bounds, 200) if rng.random() < 0.85 else []
    sponsors = []
    for _ in range(rng.randint(0, 5)):
        a = rng.choice([rng.randint(0, 195), round(rng.uniform(0, 195), 2)])
        b = min(200, a + rng.choice([rng.randint(1, 40), round(rng.uniform(0.2, 30), 2)]))
        sponsors.append(sp(a, b, rng.choice(CATS)))
    ranges = []
    for _ in range(rng.choice([0, 0, 1, 2])):
        a = rng.randint(0, 190)
        ranges.append((a, min(200, a + rng.randint(1, 30))))
    remove = rng.sample([c for c in CATS if c != 'poi_highlight'], rng.randint(0, 3))
    patterns = rng.choice([[], [], ['c1'], ['c[23]'], ['^c4$']])
    case = arrange_case(chapters, sponsors, patterns, remove, ranges)
    if 'crash' not in case:
        ARRANGE.append(case)


def concat_case(cuts, duration):
    return {'cuts': cuts, 'duration': duration,
            'opts': ModifyChaptersPP._make_concat_opts([{'start_time': a, 'end_time': b} for a, b in cuts], duration)}


CONCAT = [
    concat_case([[0, 10]], 100),
    concat_case([[10, 20]], 100),
    concat_case([[10, 20], [50, 100]], 100),
    concat_case([[0, 5], [10, 20], [90, 100.5]], 100),
    concat_case([[1.2345678, 2.5]], 9.75),
    concat_case([], 30),
]
for case in ARRANGE:
    if case.get('cuts'):
        CONCAT.append(concat_case([[c['start_time'], c['end_time']] for c in case['cuts']], 200))

json.dump({
    'options': [{'args': a, **parse(a)} for a in OPTIONS],
    'sponsorblock': SPONSOR,
    'arrange': ARRANGE,
    'concat': CONCAT,
}, sys.stdout, indent=1, ensure_ascii=False)
sys.stdout.write('\n')
