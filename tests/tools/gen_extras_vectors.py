"""
Writes tests/fixtures/extras_vectors.json from yt-dlp itself, so MMRL's
subtitle choice and the files it writes beside a video can be checked
against yt-dlp.

Run with a Python that has yt-dlp installed:
    python -I tests/tools/gen_extras_vectors.py > tests/fixtures/extras_vectors.json
"""
import copy
import json
import sys

import yt_dlp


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


def main():
    out = {'subtitles': [run_sub_case(*c) for c in SUB_CASES]}
    json.dump(out, sys.stdout, indent=1, ensure_ascii=False)
    sys.stdout.write('\n')


main()
