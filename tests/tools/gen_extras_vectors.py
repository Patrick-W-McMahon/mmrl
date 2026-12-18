"""
Writes tests/fixtures/extras_vectors.json from yt-dlp itself, so MMRL's
subtitle choice and the files it writes beside a video can be checked
against yt-dlp.

Run with a Python that has yt-dlp installed:
    python -I tests/tools/gen_extras_vectors.py > tests/fixtures/extras_vectors.json
"""
import copy
import io
import json
import os
import shutil
import sys
import tempfile

import yt_dlp
from yt_dlp.networking import Response
from yt_dlp.networking.exceptions import HTTPError


class Logger:
    def __init__(self):
        self.lines = []

    def debug(self, msg):
        if not msg.startswith('[debug] '):
            self.lines.append(['info', msg])

    def info(self, msg):
        self.lines.append(['info', msg])

    def warning(self, msg):
        self.lines.append(['warning', msg])

    def error(self, msg):
        self.lines.append(['error', msg])


def track(ext, url=None, **kw):
    t = {'ext': ext, 'url': url or f'https://subs.example/{ext}/{kw.pop("lang", "x")}.{ext}'}
    t.update(kw)
    return t


SUBS = {
    'de': [track('vtt', lang='de'), track('srt', lang='de')],
    'en-US': [track('vtt', lang='en-US'), track('ttml', lang='en-US')],
    'fr': [track('srv3', lang='fr'), track('vtt', lang='fr', name='Français')],
    'live_chat': [track('json', lang='live_chat')],
}
SUBS_EN = {'ja': [track('vtt', lang='ja')], 'en': [track('vtt', lang='en'), track('srt', lang='en')]}
AUTO = {
    'en': [track('vtt', lang='en-auto'), track('json3', lang='en-auto')],
    'de': [track('vtt', lang='de-auto')],
    'es': [track('srv1', lang='es'), track('vtt', lang='es')],
    'en-orig': [track('vtt', lang='en-orig')],
}

SUB_CASES = [
    ('nothing asked', {}, SUBS, AUTO),
    ('write subs default', {'writesubtitles': True}, SUBS, AUTO),
    ('write subs default en', {'writesubtitles': True}, SUBS_EN, AUTO),
    ('auto only default', {'writeautomaticsub': True}, SUBS, AUTO),
    ('both default', {'writesubtitles': True, 'writeautomaticsub': True}, SUBS, AUTO),
    ('no subtitles', {'writesubtitles': True}, {}, AUTO),
    ('no subtitles none', {'writesubtitles': True}, None, None),
    ('auto none', {'writeautomaticsub': True}, SUBS, None),
    ('all subs', {'writesubtitles': True, 'allsubtitles': True}, SUBS, AUTO),
    ('all subs and auto', {'writesubtitles': True, 'writeautomaticsub': True, 'allsubtitles': True}, SUBS, AUTO),
    ('langs list', {'writesubtitles': True, 'subtitleslangs': 'fr,de'}, SUBS, AUTO),
    ('langs regex', {'writesubtitles': True, 'writeautomaticsub': True, 'subtitleslangs': 'en.*'}, SUBS, AUTO),
    ('langs regex case', {'writesubtitles': True, 'subtitleslangs': 'EN-us'}, SUBS, AUTO),
    ('langs all minus', {'writesubtitles': True, 'subtitleslangs': 'all,-live_chat'}, SUBS, AUTO),
    ('langs minus all', {'writesubtitles': True, 'subtitleslangs': '-all,de'}, SUBS, AUTO),
    ('langs minus regex', {'writesubtitles': True, 'writeautomaticsub': True, 'subtitleslangs': 'all,-en.*,-d.'}, SUBS, AUTO),
    ('langs missing', {'writesubtitles': True, 'subtitleslangs': 'it'}, SUBS, AUTO),
    ('langs spaces', {'writesubtitles': True, 'subtitleslangs': ' de , , fr '}, SUBS, AUTO),
    ('langs dup', {'writesubtitles': True, 'subtitleslangs': 'de,de,d.'}, SUBS, AUTO),
    ('langs bad regex', {'writesubtitles': True, 'subtitleslangs': 'en(,de'}, SUBS, AUTO),
    ('format srt', {'writesubtitles': True, 'subtitleslangs': 'all', 'subtitlesformat': 'srt'}, SUBS, AUTO),
    ('format pref', {'writesubtitles': True, 'subtitleslangs': 'all', 'subtitlesformat': 'ttml/vtt/best'}, SUBS, AUTO),
    ('format none match', {'writesubtitles': True, 'subtitleslangs': 'de,fr', 'subtitlesformat': 'ass'}, SUBS, AUTO),
    ('format empty', {'writesubtitles': True, 'subtitleslangs': 'de', 'subtitlesformat': ''}, SUBS, AUTO),
    ('format best then srt', {'writesubtitles': True, 'subtitleslangs': 'de', 'subtitlesformat': 'best/srt'}, SUBS, AUTO),
    ('auto langs', {'writeautomaticsub': True, 'subtitleslangs': 'es,en-orig'}, SUBS, AUTO),
    ('normal wins over auto', {'writesubtitles': True, 'writeautomaticsub': True, 'subtitleslangs': 'de'}, SUBS, AUTO),
]


def sub_langs(value):
    # optparse's _list_from_options_callback with delim ',' and str.strip
    return list(filter(None, map(str.strip, value.split(','))))


def run_sub_case(name, params, subs, auto):
    logger = Logger()
    p = {'logger': logger, 'quiet': False, 'no_warnings': False}
    p.update(params)
    if 'subtitleslangs' in p:
        p['subtitleslangs'] = sub_langs(p['subtitleslangs'])
    case = {'name': name, 'params': params, 'subtitles': subs, 'automatic_captions': auto}
    with yt_dlp.YoutubeDL(p) as ydl:
        try:
            case['result'] = ydl.process_subtitles('vid1', copy.deepcopy(subs), copy.deepcopy(auto))
        except ValueError as e:
            case['error'] = str(e)
    case['logs'] = logger.lines
    return case


# ---- Files written beside a video ----

def thumb(i, url, **kw):
    t = {'url': url, 'id': str(i)}
    t.update(kw)
    return t


BASE_INFO = {
    'id': 'vid1',
    'title': 'Clip One: “Café”',
    'ext': 'mp4',
    'format_id': '0',
    'url': 'https://media.example/v/clip.mp4',
    'protocol': 'https',
    'webpage_url': 'https://pages.example/watch/clip one?x=ü&y=1#t=2',
    'webpage_url_basename': 'clip one',
    'extractor': 'generic',
    'extractor_key': 'Generic',
    'description': 'Line one\nLine two\n',
    'duration': 12.5,
    'uploader': None,
    'tags': ['a', 'b'],
    'formats': [{'format_id': '0', 'url': 'https://media.example/v/clip.mp4', 'ext': 'mp4', 'protocol': 'https',
                 'http_headers': {'User-Agent': 'UA'}, 'filesize': None}],
    'http_headers': {'User-Agent': 'UA'},
    '__private': 'hidden',
    'original_url': 'https://pages.example/watch/clip one',
    'thumbnails': [
        thumb(0, 'https://img.example/t/small.jpg', width=120, height=90, resolution='120x90'),
        thumb(1, 'https://img.example/t/medium', preference=1),
        thumb(2, 'https://img.example/t/large.webp?size=big', preference=2),
    ],
    'thumbnail': 'https://img.example/t/large.webp?size=big',
    'requested_subtitles': None,
}

SUB_EN = {'ext': 'vtt', 'url': 'https://subs.example/en.vtt', 'name': 'English'}
SUB_DE = {'ext': 'srt', 'data': '1\r\n00:00:00,000 --> 00:00:01,000\r\nHallo\r\n'}

BODIES = {
    'https://img.example/t/small.jpg': 'SMALL',
    'https://img.example/t/medium': 'MEDIUM',
    'https://img.example/t/large.webp?size=big': 404,
    'https://img.example/t/broken.png': 500,
    'https://subs.example/en.vtt': 'WEBVTT\n\n00:00.000 --> 00:01.000\nHello\n',
    'https://media.example/v/clip.mp4': 'VIDEO',
}


def info_with(**kw):
    info = copy.deepcopy(BASE_INFO)
    for k, v in kw.items():
        if v is DROP:
            info.pop(k, None)
        else:
            info[k] = v
    return info


DROP = object()
SUBS_REQ = {'en': SUB_EN, 'de': SUB_DE}

WRITE_CASES = [
    ('description', {'writedescription': True}, info_with(), {}),
    ('description missing', {'writedescription': True}, info_with(description=DROP), {}),
    ('description present', {'writedescription': True}, info_with(), {'Clip One： “Café” [vid1].description': 'old'}),
    ('description force', {'writedescription': True, 'overwrites': True}, info_with(),
     {'Clip One： “Café” [vid1].description': 'old'}),
    ('description no overwrites', {'writedescription': True, 'overwrites': False}, info_with(),
     {'Clip One： “Café” [vid1].description': 'old'}),
    ('description no template', {'writedescription': True, 'outtmpl': {'description': ''}}, info_with(), {}),
    ('info json', {'writeinfojson': True}, info_with(), {}),
    ('info json raw', {'writeinfojson': True, 'clean_infojson': False}, info_with(), {}),
    ('info json present', {'writeinfojson': True}, info_with(), {'Clip One： “Café” [vid1].info.json': '{}'}),
    ('info json force', {'writeinfojson': True, 'overwrites': True}, info_with(),
     {'Clip One： “Café” [vid1].info.json': '{}'}),
    ('info json no overwrites', {'writeinfojson': True, 'overwrites': False}, info_with(),
     {'Clip One： “Café” [vid1].info.json': '{}'}),
    ('info json no ext', {'writeinfojson': True}, info_with(ext=DROP), {}),
    ('thumbnail falls back', {'writethumbnail': True}, info_with(), {}),
    ('thumbnail first try', {'writethumbnail': True},
     info_with(thumbnails=[thumb(0, 'https://img.example/t/small.jpg'), thumb(1, 'https://img.example/t/medium', ext='png')]), {}),
    ('thumbnail error warns', {'writethumbnail': True},
     info_with(thumbnails=[thumb(0, 'https://img.example/t/small.jpg'), thumb(1, 'https://img.example/t/broken.png')]), {}),
    ('all thumbnails', {'write_all_thumbnails': True}, info_with(), {}),
    ('all thumbnails one', {'write_all_thumbnails': True},
     info_with(thumbnails=[thumb(0, 'https://img.example/t/small.jpg')]), {}),
    ('no thumbnails', {'writethumbnail': True}, info_with(thumbnails=[]), {}),
    ('thumbnail present', {'writethumbnail': True}, info_with(), {'Clip One： “Café” [vid1].webp': 'OLD'}),
    ('thumbnail present force', {'writethumbnail': True, 'overwrites': True},
     info_with(thumbnails=[thumb(0, 'https://img.example/t/small.jpg')]), {'Clip One： “Café” [vid1].jpg': 'OLD'}),
    ('thumbnail no overwrites', {'writethumbnail': True, 'overwrites': False}, info_with(),
     {'Clip One： “Café” [vid1].jpg': 'OLD'}),
    ('all thumbnails no overwrites', {'write_all_thumbnails': True, 'overwrites': False}, info_with(),
     {'Clip One： “Café” [vid1].1.jpg': 'OLD'}),
    ('subtitles', {'writesubtitles': True}, info_with(requested_subtitles=SUBS_REQ), {}),
    ('subtitles none', {'writesubtitles': True}, info_with(), {}),
    ('subtitles not asked', {}, info_with(requested_subtitles=SUBS_REQ), {}),
    ('subtitle present', {'writeautomaticsub': True}, info_with(requested_subtitles=SUBS_REQ),
     {'Clip One： “Café” [vid1].de.srt': 'OLD'}),
    ('subtitle present force', {'writesubtitles': True, 'overwrites': True}, info_with(requested_subtitles=SUBS_REQ),
     {'Clip One： “Café” [vid1].de.srt': 'OLD'}),
    ('subtitle no overwrites', {'writesubtitles': True, 'overwrites': False}, info_with(requested_subtitles=SUBS_REQ),
     {'Clip One： “Café” [vid1].de.srt': 'OLD'}),
    ('links', {'writeurllink': True, 'writewebloclink': True, 'writedesktoplink': True}, info_with(), {}),
    ('link bad scheme', {'writeurllink': True}, info_with(webpage_url='ftp://files.example/x'), {}),
    ('link ipv6', {'writedesktoplink': True}, info_with(webpage_url='http://[::1]/x'), {}),
    ('link port and user', {'writeurllink': True},
     info_with(webpage_url='https://us er:p@ss@Bücher.Example:8443/a b/c;p=1?q=a b&r=ä#f g'), {}),
    ('link port 80', {'writewebloclink': True}, info_with(webpage_url='http://example.com:80/%41%zz'), {}),
    ('link present', {'writeurllink': True}, info_with(), {'Clip One： “Café” [vid1].url': 'OLD'}),
    ('link present force', {'writeurllink': True, 'overwrites': True}, info_with(),
     {'Clip One： “Café” [vid1].url': 'OLD'}),
    ('link present no overwrites', {'writeurllink': True, 'overwrites': False}, info_with(),
     {'Clip One： “Café” [vid1].url': 'OLD'}),
    ('desktop name escapes', {'writedesktoplink': True, 'outtmpl': {'default': 'a b\\c\td.%(ext)s'}}, info_with(), {}),
    ('type paths', {'writesubtitles': True, 'writethumbnail': True, 'writedescription': True, 'writeinfojson': True,
                    'writeurllink': True,
                    'paths': {'subtitle': 'subs', 'thumbnail': 'thumbs', 'description': 'desc', 'infojson': 'meta',
                              'link': 'links'}},
     info_with(requested_subtitles=SUBS_REQ), {}),
    ('type paths present', {'writesubtitles': True, 'writethumbnail': True,
                            'paths': {'subtitle': 'subs', 'thumbnail': 'thumbs'}},
     info_with(requested_subtitles=SUBS_REQ),
     {'subs/Clip One： “Café” [vid1].de.srt': 'OLD', 'Clip One： “Café” [vid1].webp': 'OLD'}),
    ('type templates', {'writesubtitles': True, 'writethumbnail': True, 'writedescription': True, 'writeinfojson': True,
                        'writedesktoplink': True,
                        'outtmpl': {'default': '%(id)s/%(title)s.%(ext)s', 'subtitle': 'subs/%(id)s.%(ext)s',
                                    'thumbnail': 'art/%(id)s', 'description': '%(id)s.txt',
                                    'infojson': 'json/%(id)s', 'link': 'links/%(webpage_url_basename)s.%(ext)s'}},
     info_with(requested_subtitles={'en': SUB_EN}), {}),
    ('download then move', {'writesubtitles': True, 'writethumbnail': True, 'skip_download': False,
                            'paths': {'subtitle': 'subs', 'thumbnail': 'thumbs'}},
     info_with(requested_subtitles=SUBS_REQ), {}),
    ('download move replaces', {'writesubtitles': True, 'skip_download': False, 'overwrites': True,
                                'paths': {'subtitle': 'subs'}},
     info_with(requested_subtitles={'de': SUB_DE}), {'subs/Clip One： “Café” [vid1].de.srt': 'OLD'}),
    ('download move kept', {'writesubtitles': True, 'skip_download': False, 'overwrites': False,
                            'paths': {'subtitle': 'subs'}},
     info_with(requested_subtitles={'de': SUB_DE}), {'Clip One： “Café” [vid1].de.srt': 'OLD'}),
    ('skip move kept', {'writesubtitles': True, 'overwrites': False, 'paths': {'subtitle': 'subs'}},
     info_with(requested_subtitles={'en': SUB_EN}), {'subs/Clip One： “Café” [vid1].en.vtt': 'OLD'}),
]


def http_error(url, status):
    return HTTPError(Response(io.BytesIO(b''), url, {}, status=status))


def run_write_case(name, params, info, existing):
    root = tempfile.mkdtemp(prefix='mmrl-x-')
    root = os.path.realpath(root)
    try:
        for rel, content in existing.items():
            path = os.path.join(root, rel)
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, 'w', encoding='utf-8', newline='') as f:
                f.write(content)
        logger = Logger()
        p = {'logger': logger, 'quiet': False, 'no_warnings': False, 'skip_download': True,
             'fixup': 'never', 'outtmpl': {'default': '%(title)s [%(id)s].%(ext)s'}}
        p.update(copy.deepcopy(params))
        if isinstance(p['outtmpl'], dict) and 'default' not in p['outtmpl']:
            p['outtmpl']['default'] = '%(title)s [%(id)s].%(ext)s'
        p['paths'] = dict(p.get('paths') or {}, home=root)
        case = {'name': name, 'params': params, 'info': info, 'existing': existing, 'bodies': BODIES}
        with yt_dlp.YoutubeDL(p) as ydl:
            def urlopen(req):
                url = req.url if hasattr(req, 'url') else req
                body = BODIES.get(url)
                if isinstance(body, int) or body is None:
                    raise http_error(url, body or 404)
                return io.BytesIO(body.encode())

            def dl(name, info, subtitle=False, test=False):
                with open(name, 'w', encoding='utf-8', newline='') as f:
                    f.write(BODIES[info['url']])
                return True if subtitle else (True, True)

            ydl.urlopen = urlopen
            ydl.dl = dl
            ydl._num_downloads = 0
            work = copy.deepcopy(info)
            try:
                ydl.process_info(work)
            except Exception as e:  # noqa: BLE001
                case['error'] = f'{type(e).__name__}: {e}'
        files = {}
        for dirpath, _, names in os.walk(root):
            for n in names:
                path = os.path.join(dirpath, n)
                rel = os.path.relpath(path, root).replace(os.sep, '/')
                with open(path, 'rb') as f:
                    data = f.read().decode('utf-8')
                data = data.replace(root, '{DIR}')
                if rel.endswith('.info.json') and data.startswith('{') and data != '{}':
                    data = json.loads(data)
                    data.pop('epoch', None)
                    data.pop('_version', None)
                files[rel] = data
        sub = lambda s: s.replace(root, '{DIR}') if isinstance(s, str) else s
        case['files'] = dict(sorted(files.items()))
        case['logs'] = [[lv, sub(m)] for lv, m in logger.lines if not m.startswith('[download]')]
        keep = {}
        for k in ('filepath', 'infojson_filename', '__infojson_filename', 'format'):
            if k in work:
                keep[k] = sub(work[k])
        keep['thumbnails'] = [{k: sub(v) for k, v in t.items()} for t in work.get('thumbnails') or []]
        keep['requested_subtitles'] = (
            {lang: {k: sub(v) for k, v in s.items()} for lang, s in work['requested_subtitles'].items()}
            if work.get('requested_subtitles') else work.get('requested_subtitles'))
        case['after'] = keep
        return case
    finally:
        shutil.rmtree(root, ignore_errors=True)


# yt-dlp's timeconvert, for --mtime's Last-Modified header. Every case names a zone: a date
# without one is read as local time, which depends on the machine.
TIME_CASES = [
    'Wed, 15 Mar 2023 10:00:00 GMT', 'Wed, 15 Mar 2023 10:00:00 +0200', 'Wed, 15 Mar 2023 10:00:00 -0530',
    '15 Mar 2023 10:00 UTC', 'Wednesday, 15-Mar-23 10:00:00 GMT', 'Wed Mar 15 10:00:00 2023 EST',
    '15 March 2023 10:00:00 PDT', 'Mar 15 2023 10:00:00 Z', 'Wed, 15 Mar 2023 10:00:00+0100',
    'Thu, 01 Jan 1970 00:00:00 GMT', 'Fri, 31 Dec 1999 23:59:59 GMT', 'Sun, 06 Nov 94 08:49:37 GMT',
    'Sun, 06 Nov 69 08:49:37 GMT', 'Wed, 15 Mar 2023 10.00.30 GMT', 'Wed, 31 Feb 2023 10:00:00 GMT',
    'Wed, 15 Mar 2023 25:61:61 GMT', 'Wed, 15 Mar 2023 10:00:00 +9999',
    '2023-03-15T10:00:00Z', '', 'garbage', 'Wed, 15 Foo 2023 10:00:00 GMT', 'Wed, 15 Mar 2023 GMT',
    'Wed, 15 Mar 2023 10 GMT', 'wed, 15 mar 2023 10:00:00 gmt', '  Wed,  15  Mar  2023  10:00:00  GMT  ',
]


def time_case(text):
    from yt_dlp.utils import timeconvert
    try:
        value = timeconvert(text)
    except Exception:
        value = None
    return {'text': text, 'time': value}


def main():
    out = {'subtitles': [run_sub_case(*c) for c in SUB_CASES],
           'writes': [run_write_case(*c) for c in WRITE_CASES],
           'times': [time_case(t) for t in TIME_CASES]}
    json.dump(out, sys.stdout, indent=1, ensure_ascii=False)
    sys.stdout.write('\n')


main()
