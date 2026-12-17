"""Generates tests/fixtures/match_filter_vectors.json from yt-dlp's own
match_str (the language of --match-filters) and the filter part of
YoutubeDL._match_entry.

Run with the yt-dlp the vectors should match, from an empty directory:
    python -I gen_match_filter_vectors.py OUT.json
"""
import json
import re
import sys

import yt_dlp
from yt_dlp.utils import match_str

INFOS = [
    {'id': 'abc123', 'title': 'Big Buck Bunny & Friends', 'duration': 596, 'like_count': 190,
     'view_count': None, 'is_live': False, 'was_live': True, 'tags': ['animation', 'blender', 'Short'],
     'average_rating': 4.5, 'upload_date': '20240115', 'description': 'Grüße "quoted" text',
     'filesize': 1572864, 'uploader': 'Blender', 'age_limit': 0, 'channel_id': None,
     'categories': [], 'comment_count': 0},
    {'id': 'x', 'title': 'Live: 24/7', 'is_live': True, 'duration': None, 'like_count': 5,
     'view_count': 1200000, 'tags': None, 'average_rating': 3.0, 'upload_date': None,
     'release_timestamp': 1700000000, 'format': 'b'},
    {'id': 'y', '_type': 'url', 'url': 'https://example.com/y'},
]

FILTERS = [
    'duration', '!duration', 'is_live', '!is_live', 'was_live', '!was_live', 'view_count', '!view_count',
    'tags', '!tags', 'missing', '!missing', ' duration ', '! is_live', 'categories', 'comment_count',
    'like_count>100', 'like_count>=190', 'like_count<190', 'like_count<=190', 'like_count=190',
    'like_count!=190', 'like_count != 190', 'like_count ! = 190', 'like_count!<100',
    'like_count>?100', 'view_count>?100', 'view_count>100', 'view_count<?100', 'view_count!=?5',
    'duration<10m', 'duration>9:00', 'duration<1h', 'duration>=596', 'duration<5:00.5', 'duration>1:02:03',
    'duration<PT10M', 'duration<10 min', 'duration>2 hours', 'duration<1.5hours',
    'filesize>1MiB', 'filesize<2M', 'filesize>1.5M', 'filesize<1.5MiB', 'filesize>1k', 'filesize<2000kB',
    'filesize=1572864', 'filesize<1,6MB', 'filesize>10bytes', 'filesize<2 GiB', 'filesize<1mb',
    'average_rating>4', 'average_rating>=4.5', 'average_rating=4.5', 'average_rating<4.6',
    'like_count=+190', 'like_count=1_90', 'like_count= 190', 'like_count>abc', 'like_count=abc',
    'title=Big Buck Bunny \\& Friends', 'title*=Bunny', 'title^=Big', 'title$=Friends', 'title~=B.g',
    'title~=^bunny', 'title~=(?i)^big', 'title!*=Bunny', 'title!^=Live', 'title*=?Bunny',
    'title="Big Buck Bunny & Friends"', "title='Live: 24/7'", 'title="Live: 24/7"',
    'description*="quoted"', 'description*=\\"quoted\\"', 'description*="\\"quoted\\""',
    'title<C', 'title>A', 'title<=Big', 'title>=Live', 'uploader=Blender', 'uploader!=Blender',
    'upload_date>20231231', 'upload_date<20240101', 'upload_date=20240115', 'upload_date>=?20240101',
    'tags*=blender', 'tags*=Blender', 'tags*=?blend', 'id=abc123', 'id=x', 'id*=c1',
    'like_count>100 & duration<10m', 'like_count>100&!is_live', 'is_live & like_count>1',
    'title*=&', 'title*=\\&', 'description*=Grüße', 'description^=Gr',
    'like_count*=19', 'like_count~=1', 'duration^=5', 'release_timestamp>1600000000',
    'title=', '', '=5', 'like count>5', 'Title=x', 'title==x', 'like_count>', 'title*', '!!is_live',
    'like_count<?10 & view_count>?10', 'format=b', 'format', 'is_live=true', 'is_live=1', 'is_live=0',
    'is_live>0', 'is_live<1', 'was_live=True', 'tags=animation', 'tags^=anim', 'average_rating<abc',
    'title<5', 'like_count=190B', 'like_count=0.19KB', 'duration=9:56', 'url*=example', '_type=url',
]


def outcome(f, info, incomplete):
    try:
        r = match_str(f, info, incomplete)
        return {'result': bool(r)}
    except ValueError as e:
        return {'error': str(e)}
    except (TypeError, AttributeError, re.error):
        return {'type_error': True}


def main():
    cases = []
    for f in FILTERS:
        for i, info in enumerate(INFOS):
            for inc in (False, True):
                cases.append({'filter': f, 'info': i, 'incomplete': inc, **outcome(f, info, inc)})
    for f in ['duration', 'like_count>?100', 'title*=Bunny & duration']:
        for i, info in enumerate(INFOS):
            cases.append({'filter': f, 'info': i, 'incomplete': ['duration', 'title'],
                          **outcome(f, info, {'duration', 'title'})})
    with open(sys.argv[1], 'w', encoding='utf-8') as fh:
        json.dump({'version': yt_dlp.version.__version__, 'infos': INFOS, 'cases': cases}, fh, indent=0,
                  ensure_ascii=False)
        fh.write('\n')
    print(len(cases), 'cases')


main()
