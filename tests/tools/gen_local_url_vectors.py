"""Writes tests/fixtures/local_url_vectors.json: what yt-dlp's urlopen answers for file: and data: URLs
(urllib's FileHandler and DataHandler), for tests/local_url_test.cpp. Run with yt-dlp importable:

    python -I tests/tools/gen_local_url_vectors.py > tests/fixtures/local_url_vectors.json

File cases name paths under a folder the test makes; "{dir}" in a URL or a message stands for it.
"""
import json
import mimetypes
import os
import sys
import tempfile

# Python's own type table alone, so the cases do not depend on this system's mime.types or registry.
mimetypes.knownfiles = []
mimetypes.MimeTypes.read_windows_registry = lambda self, strict=True: None

from yt_dlp import YoutubeDL

# Files the test makes too: name, bytes. Every file's modification time is set to MTIME.
FILES = [
    ('a.mp4', b'abc'),
    ('B.MP4', b'\x00\x01\x02\x03'),
    ('x.mp4.gz', b'gz'),
    ('x.tgz', b'tar'),
    ('a b.webm', b'webm'),
    ('noext', b'plain'),
    ('x.unknownext', b''),
    ('list.m3u8', b'#EXTM3U\n'),
    ('.hidden', b'h'),
    ('x.mkv', b'mkv'),
]
DIRS = ['sub']
MTIME = 1797700000

FILE_CASES = [
    'file://{dir}/a.mp4',
    'file://localhost{dir}/a.mp4',
    'file:{dir}/a.mp4',
    'file://{dir}/B.MP4',
    'file://{dir}/x.mp4.gz',
    'file://{dir}/x.tgz',
    'file://{dir}/a%20b.webm',
    'file://{dir}/noext',
    'file://{dir}/x.unknownext',
    'file://{dir}/list.m3u8',
    'file://{dir}/.hidden',
    'file://{dir}/x.mkv',
    'file://{dir}/a.mp4#frag',
    'file://{dir}/a.mp4?x=1',
    'file://{dir}/missing.mp4',
    'file://{dir}/sub',
    'file://otherhost{dir}/a.mp4',
    'file://localhost:80{dir}/a.mp4',
    'file://otherhost{dir}/missing.mp4',
]
DATA_CASES = [
    'data:text/plain;base64,aGVsbG8=',
    'data:,hi%20there',
    'data:video/mp4;base64,AAAA',
    'data:text/html;charset=utf-8,<p>x',
    'data:;base64,YQ==',
    'data:;base64,YQ',
    'data:;base64,Y',
    'data:;base64,bad*',
    'data:;base64,Y%20Q%20=%20=',
    'data:audio/mpeg,%zz%41',
    'data:foo',
    'data:;base64,',
    'DATA:,upper',
]


def answer(ydl, url):
    try:
        with ydl.urlopen(url) as r:
            body = r.read()
            headers = [[k, v] for k, v in r.headers.items()]
            return {'ok': True, 'final_url': r.url, 'headers': headers, 'body': body.hex()}
    except Exception as e:  # what yt-dlp prints after "Unable to download webpage: "
        return {'ok': False, 'error': str(e).split(' (caused by ')[0]}


def main():
    cases = []
    with tempfile.TemporaryDirectory() as base:
        for name, data in FILES:
            path = os.path.join(base, name)
            with open(path, 'wb') as f:
                f.write(data)
            os.utime(path, (MTIME, MTIME))
        for name in DIRS:
            os.mkdir(os.path.join(base, name))
        with YoutubeDL({'enable_file_urls': True, 'quiet': True}) as ydl:
            for case in FILE_CASES:
                got = answer(ydl, case.replace('{dir}', base))
                text = json.dumps(got).replace(base, '{dir}')
                cases.append({'url': case, 'file_urls': True, **json.loads(text)})
            for case in DATA_CASES:
                cases.append({'url': case, 'file_urls': False, **answer(ydl, case)})
        with YoutubeDL({'quiet': True}) as ydl:
            cases.append({'url': 'file://{dir}/a.mp4', 'file_urls': False,
                          **json.loads(json.dumps(answer(ydl, 'file://' + base + '/a.mp4')).replace(base, '{dir}'))})
    json.dump({'files': [[n, d.hex()] for n, d in FILES], 'dirs': DIRS, 'mtime': MTIME, 'cases': cases},
              sys.stdout, indent=1)
    sys.stdout.write('\n')


main()
