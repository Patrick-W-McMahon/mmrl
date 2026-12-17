"""
Writes tests/fixtures/pp_vectors.json from yt-dlp itself, so MMRL's ffmpeg
postprocessors can be checked against yt-dlp's: the ffmpeg and ffprobe
command lines they run, the messages they print, the files they hand back
for deletion and the info dict they leave behind.

Run with a Python that has yt-dlp installed:
    python -I tests/tools/gen_pp_vectors.py > tests/fixtures/pp_vectors.json

No real ffmpeg runs. Every program call goes to a fake that answers the way
the test case says, and that the C++ test copies:
  - "ffprobe -show_streams FILE" prints case["probe"][basename(FILE)], or
    case["probe"]["*"], with exit code 0.
  - "ffprobe ... -print_format json FILE" prints case["probe_json"].
  - "ffmpeg -i FILE" (the audio codec fallback) prints case["ffmpeg_i"] to
    stderr with exit code 1.
  - Any other ffmpeg run fails with case["fail"] when the case has one, and
    otherwise writes "x" to its output file (the last argument without its
    "file:" prefix) and exits 0. Before that, the text of every input file
    ending in ".meta" is kept in the vector's "meta" list.
Paths are written as {DIR}, the case's own temporary directory.
"""
import json
import os
import shutil
import sys
import tempfile

from yt_dlp import YoutubeDL
from yt_dlp.options import parseOpts
from yt_dlp.postprocessor.common import PostProcessingError
from yt_dlp.postprocessor.ffmpeg import (
    FFmpegExtractAudioPP,
    FFmpegFixupDuplicateMoovPP,
    FFmpegFixupDurationPP,
    FFmpegFixupM3u8PP,
    FFmpegFixupM4aPP,
    FFmpegFixupStretchedPP,
    FFmpegFixupTimestampPP,
    FFmpegMergerPP,
    FFmpegMetadataPP,
    FFmpegPostProcessor,
    FFmpegVideoConvertorPP,
    FFmpegVideoRemuxerPP,
)
from yt_dlp.utils import Popen

STATE = {}


def fake_run(cls, cmd, *args, **kwargs):
    case = STATE['case']
    cmd = list(cmd)
    STATE['commands'].append(cmd)
    if cmd[0] == 'ffprobe':
        if '-print_format' in cmd:
            return case.get('probe_json', '{}'), '', 0
        name = os.path.basename(cmd[-1][len('file:'):])
        probe = case.get('probe', {})
        return probe.get(name, probe.get('*', '')), '', 0
    if len(cmd) == 3 and cmd[1] == '-i':
        return '', case.get('ffmpeg_i', ''), 1
    for i, arg in enumerate(cmd):
        if arg == '-i' and cmd[i + 1].endswith('.meta'):
            with open(cmd[i + 1][len('file:'):], encoding='utf-8') as f:
                STATE['meta'].append(f.read())
    if 'fail' in case:
        return '', case['fail']['err'], case['fail']['code']
    out = cmd[-1][len('file:'):]
    with open(out, 'w') as f:
        f.write('x')
    return '', '', 0


Popen.run = classmethod(fake_run)


class Logger:
    def debug(self, msg):
        if not msg.startswith('[debug] '):
            STATE['logs'].append(['info', msg])

    def info(self, msg):
        STATE['logs'].append(['info', msg])

    def warning(self, msg):
        STATE['logs'].append(['warning', msg])

    def error(self, msg):
        STATE['logs'].append(['error', msg])


def make_pp(case, ydl):
    pp = case['pp']
    a = case.get('args', {})
    if pp == 'Merger':
        return FFmpegMergerPP(ydl)
    if pp == 'FixupStretched':
        return FFmpegFixupStretchedPP(ydl)
    if pp == 'FixupM4a':
        return FFmpegFixupM4aPP(ydl)
    if pp == 'FixupM3u8':
        return FFmpegFixupM3u8PP(ydl)
    if pp == 'FixupTimestamp':
        return FFmpegFixupTimestampPP(ydl, a.get('trim', 0.001))
    if pp == 'FixupDuration':
        return FFmpegFixupDurationPP(ydl)
    if pp == 'FixupDuplicateMoov':
        return FFmpegFixupDuplicateMoovPP(ydl)
    if pp == 'ExtractAudio':
        return FFmpegExtractAudioPP(ydl, a.get('codec', 'best'), a.get('quality'), ydl.params.get('nopostoverwrites'))
    if pp == 'VideoRemuxer':
        return FFmpegVideoRemuxerPP(ydl, a['mapping'])
    if pp == 'VideoConvertor':
        return FFmpegVideoConvertorPP(ydl, a['mapping'])
    if pp == 'Metadata':
        return FFmpegMetadataPP(ydl, a.get('add_metadata', True), a.get('add_chapters', True), False)
    raise ValueError(pp)


def put_dir(value, d):
    if isinstance(value, str):
        return value.replace('{DIR}', d)
    if isinstance(value, list):
        return [put_dir(v, d) for v in value]
    if isinstance(value, dict):
        return {k: put_dir(v, d) for k, v in value.items()}
    return value


def take_dir(value, d):
    if isinstance(value, str):
        return value.replace(d, '{DIR}')
    if isinstance(value, (list, tuple)):
        return [take_dir(v, d) for v in value]
    if isinstance(value, dict):
        return {k: take_dir(v, d) for k, v in value.items()}
    return value


def run_case(case):
    d = tempfile.mkdtemp(prefix='mmrlpp')
    try:
        for name in case.get('files', []):
            with open(os.path.join(d, name), 'w') as f:
                f.write('media')
        STATE.update(case=case, commands=[], logs=[], meta=[])
        tools = case.get('tools', {})
        FFmpegPostProcessor._version_cache.clear()
        FFmpegPostProcessor._features_cache.clear()
        FFmpegPostProcessor._version_cache[None] = None
        FFmpegPostProcessor._version_cache['ffmpeg'] = tools.get('version', '6.1.1')
        FFmpegPostProcessor._features_cache['ffmpeg'] = {
            'fdk': tools.get('fdk', False),
            'setts': tools.get('setts', True),
            'needs_adtstoasc': tools.get('needs_adtstoasc', False),
        }
        FFmpegPostProcessor._version_cache['ffprobe'] = tools.get('probe_version', '6.1.1')
        ppa = []
        for p in case.get('ppa', []):
            ppa += ['--ppa', p]
        opts = parseOpts(ppa, ignore_config_files=True)[1]
        if 'default-compat' in opts.postprocessor_args and 'default' not in opts.postprocessor_args:
            opts.postprocessor_args['default'] = opts.postprocessor_args.pop('default-compat')
        params = {
            'logger': Logger(),
            'postprocessor_args': opts.postprocessor_args,
            'keepvideo': case.get('keep_video', False),
            'nopostoverwrites': case.get('no_post_overwrites', False),
        }
        ydl = YoutubeDL(params)
        pp = make_pp(case, ydl)
        paths = {'ffmpeg': 'ffmpeg', 'ffprobe': 'ffprobe'}
        if not tools.get('probe', True):
            paths['ffprobe'] = None
        pp._paths = paths
        info = put_dir(case['info'], d)
        out = {k: v for k, v in case.items() if k not in ('tools',)}
        out['tools'] = {
            'version': tools.get('version', '6.1.1'),
            'probe': tools.get('probe', True),
            'fdk': tools.get('fdk', False),
            'setts': tools.get('setts', True),
            'needs_adtstoasc': tools.get('needs_adtstoasc', False),
        }
        try:
            files, info = pp.run(info)
            out['expect'] = {'files_to_delete': take_dir(list(files), d), 'info': take_dir(info, d)}
        except PostProcessingError as e:
            out['expect'] = {'error': take_dir(str(e.msg), d)}
        out['expect']['commands'] = take_dir(STATE['commands'], d)
        out['expect']['logs'] = take_dir(STATE['logs'], d)
        out['expect']['meta'] = take_dir(STATE['meta'], d)
        out['expect']['dir'] = sorted(os.listdir(d))
        return out
    finally:
        shutil.rmtree(d)


STREAMS_AAC = '[STREAM]\nindex=0\ncodec_name=h264\ncodec_type=video\n[/STREAM]\n[STREAM]\nindex=1\ncodec_name=aac\ncodec_type=audio\n[/STREAM]\n'
STREAMS_OPUS = '[STREAM]\nindex=0\ncodec_name=vp9\ncodec_type=video\n[/STREAM]\n[STREAM]\nindex=1\ncodec_name=opus\ncodec_type=audio\n[/STREAM]\n'


def streams(codec):
    return f'[STREAM]\nindex=0\ncodec_name={codec}\ncodec_type=audio\n[/STREAM]\n'


V = {'format_id': '137', 'ext': 'mp4', 'vcodec': 'avc1.640028', 'acodec': 'none', 'protocol': 'https'}
A = {'format_id': '140', 'ext': 'm4a', 'vcodec': 'none', 'acodec': 'mp4a.40.2', 'protocol': 'https'}
VW = {'format_id': '248', 'ext': 'webm', 'vcodec': 'vp9', 'acodec': 'none', 'protocol': 'https'}
AW = {'format_id': '251', 'ext': 'webm', 'vcodec': 'none', 'acodec': 'opus', 'protocol': 'https'}


def merge_info(ext, fmts, names):
    reqs = []
    for f, n in zip(fmts, names):
        r = dict(f)
        r['filepath'] = '{DIR}/' + n
        reqs.append(r)
    return {
        'id': 'abc', 'title': 'Clip', 'ext': ext, 'vcodec': fmts[0]['vcodec'], 'acodec': fmts[-1]['acodec'],
        'filepath': '{DIR}/Clip [abc].' + ext, 'requested_formats': reqs,
        '__files_to_merge': ['{DIR}/' + n for n in names],
    }


def single(ext, vcodec='avc1', acodec='mp4a.40.2', protocol='https', **extra):
    info = {'id': 'abc', 'title': 'Clip', 'ext': ext, 'vcodec': vcodec, 'acodec': acodec,
            'protocol': protocol, 'filepath': '{DIR}/Clip [abc].' + ext}
    info.update(extra)
    return info


CASES = []


def case(name, pp, info, files, **kw):
    c = {'name': name, 'pp': pp, 'info': info, 'files': files}
    c.update(kw)
    CASES.append(c)


# ---- Merger
case('merge mp4 + m4a', 'Merger', merge_info('mp4', [V, A], ['Clip [abc].f137.mp4', 'Clip [abc].f140.m4a']),
     ['Clip [abc].f137.mp4', 'Clip [abc].f140.m4a'])
case('merge webm + webm', 'Merger', merge_info('webm', [VW, AW], ['Clip [abc].f248.webm', 'Clip [abc].f251.webm']),
     ['Clip [abc].f248.webm', 'Clip [abc].f251.webm'])
case('merge hls aac gets adtstoasc', 'Merger',
     merge_info('mp4', [dict(V, protocol='m3u8_native'), dict(A, protocol='m3u8_native')],
                ['Clip [abc].fv.mp4', 'Clip [abc].fa.mp4']),
     ['Clip [abc].fv.mp4', 'Clip [abc].fa.mp4'], probe={'*': streams('aac')})
case('merge hls opus has no bsf', 'Merger',
     merge_info('mkv', [dict(VW, protocol='m3u8'), dict(AW, protocol='m3u8_native')],
                ['Clip [abc].fv.webm', 'Clip [abc].fa.webm']),
     ['Clip [abc].fv.webm', 'Clip [abc].fa.webm'], probe={'*': streams('opus')})
case('merge two audio streams', 'Merger',
     merge_info('mkv', [V, A, dict(AW, format_id='251-drc')],
                ['C.f137.mp4', 'C.f140.m4a', 'C.f251-drc.webm']),
     ['C.f137.mp4', 'C.f140.m4a', 'C.f251-drc.webm'])
case('merge with postprocessor args', 'Merger', merge_info('mp4', [V, A], ['v.mp4', 'a.m4a']), ['v.mp4', 'a.m4a'],
     ppa=['Merger+ffmpeg_o:-threads 2', 'ffmpeg_i1:-ss 5', 'default:-nostats'])
case('merge with merger args', 'Merger', merge_info('mp4', [V, A], ['v.mp4', 'a.m4a']), ['v.mp4', 'a.m4a'],
     ppa=['merger:-metadata comment="hi there"', 'ffmpeg:-hide_banner'])
case('merge with default args only', 'Merger', merge_info('mp4', [V, A], ['v.mp4', 'a.m4a']), ['v.mp4', 'a.m4a'],
     ppa=["-v 'quiet'"])
case('unnamed args lose to named default', 'Merger', merge_info('mp4', [V, A], ['v.mp4', 'a.m4a']),
     ['v.mp4', 'a.m4a'], ppa=['-v quiet', 'default:-nostats', 'DEFAULT:-stats'])
case('merge fails', 'Merger', merge_info('mp4', [V, A], ['v.mp4', 'a.m4a']), ['v.mp4', 'a.m4a'],
     fail={'code': 1, 'err': 'ffmpeg version 6\n[mp4 @ 0x1] Could not find tag for codec\nConversion failed!\n'})
case('merge on audio-only info is skipped', 'Merger',
     dict(merge_info('m4a', [A], ['a.m4a']), vcodec='none'), ['a.m4a'])

# ---- Fixups
case('stretched ratio', 'FixupStretched', single('mp4', stretched_ratio=1.3333333), ['Clip [abc].mp4'])
case('stretched ratio 1 is skipped', 'FixupStretched', single('mp4', stretched_ratio=1), ['Clip [abc].mp4'])
case('stretched on mkv', 'FixupStretched', single('mkv', stretched_ratio=0.75), ['Clip [abc].mkv'])
case('m4a dash container', 'FixupM4a', single('m4a', vcodec='none', container='m4a_dash'), ['Clip [abc].m4a'])
case('m4a without dash container', 'FixupM4a', single('m4a', vcodec='none'), ['Clip [abc].m4a'])
TS = '{"format": {"format_name": "mpegts", "duration": "10.0"}, "streams": []}'
case('m3u8 aac in mp4', 'FixupM3u8', single('mp4', protocol='m3u8_native'), ['Clip [abc].mp4'],
     probe={'*': STREAMS_AAC}, probe_json=TS)
case('m3u8 opus in mp4', 'FixupM3u8', single('mp4', protocol='m3u8_native'), ['Clip [abc].mp4'],
     probe={'*': STREAMS_OPUS}, probe_json=TS)
case('m3u8 mp4 that is not mpegts', 'FixupM3u8', single('mp4', protocol='m3u8_native'), ['Clip [abc].mp4'],
     probe={'*': STREAMS_AAC}, probe_json='{"format": {"format_name": "mov,mp4,m4a,3gp,3g2,mj2"}}')
case('m3u8 format name is compared exactly', 'FixupM3u8', single('mp4', protocol='m3u8'), ['Clip [abc].mp4'],
     probe={'*': STREAMS_AAC}, probe_json='{"FORMAT": {"Format_Name": "MPEGTS"}}')
case('m3u8 format name key case', 'FixupM3u8', single('mp4', protocol='m3u8'), ['Clip [abc].mp4'],
     probe={'*': STREAMS_AAC}, probe_json='{"Format": {"FORMAT_NAME": "mpegts"}}')
case('m3u8 on https is skipped', 'FixupM3u8', single('mp4', protocol='https'), ['Clip [abc].mp4'],
     probe={'*': STREAMS_AAC}, probe_json=TS)
case('m3u8 in ts is skipped', 'FixupM3u8', single('ts', protocol='m3u8_native'), ['Clip [abc].ts'],
     probe={'*': STREAMS_AAC})
case('m3u8 aac without ffprobe', 'FixupM3u8', single('m4a', vcodec='none', protocol='m3u8'), ['Clip [abc].m4a'],
     tools={'probe': False},
     ffmpeg_i='Input #0, hls\n  Stream #0:0[0x101](und): Audio: aac (LC) ([15][0][0][0] / 0x000F), 48000 Hz\n')
case('duplicate moov', 'FixupDuplicateMoov', single('mp4', protocol='http_dash_segments', is_live=True),
     ['Clip [abc].mp4'])
case('timestamp with setts', 'FixupTimestamp', single('mp4'), ['Clip [abc].mp4'])
case('timestamp without setts', 'FixupTimestamp', single('mp4'), ['Clip [abc].mp4'], tools={'setts': False})
case('timestamp trim', 'FixupTimestamp', single('mp4'), ['Clip [abc].mp4'], args={'trim': 2.5})
case('duration', 'FixupDuration', single('mp4'), ['Clip [abc].mp4'])
case('fixup with args', 'FixupM4a', single('m4a', vcodec='none', container='m4a_dash'), ['Clip [abc].m4a'],
     ppa=['FixupM4a:-strict -2'])

# ---- Extract audio
case('extract best from m4a copies', 'ExtractAudio', single('m4a', vcodec='none'), ['Clip [abc].m4a'],
     probe={'*': streams('aac')})
case('extract best from mp4', 'ExtractAudio', single('mp4'), ['Clip [abc].mp4'], probe={'*': STREAMS_AAC})
case('extract best from webm opus', 'ExtractAudio', single('webm', vcodec='vp9', acodec='opus'),
     ['Clip [abc].webm'], probe={'*': STREAMS_OPUS})
case('extract best vorbis', 'ExtractAudio', single('webm', vcodec='vp8', acodec='vorbis'),
     ['Clip [abc].webm'], probe={'*': streams('vorbis')})
case('extract best mp3 source', 'ExtractAudio', single('mp3', vcodec='none', acodec='mp3'),
     ['Clip [abc].mp3'], probe={'*': streams('mp3')})
case('extract best unknown codec', 'ExtractAudio', single('mkv'), ['Clip [abc].mkv'],
     probe={'*': streams('pcm_s16le')})
case('extract mp3 quality 5', 'ExtractAudio', single('webm', vcodec='vp9', acodec='opus'), ['Clip [abc].webm'],
     probe={'*': STREAMS_OPUS}, args={'codec': 'mp3', 'quality': 5})
case('extract mp3 quality 0', 'ExtractAudio', single('webm'), ['Clip [abc].webm'],
     probe={'*': STREAMS_OPUS}, args={'codec': 'mp3', 'quality': 0})
case('extract mp3 bitrate 128', 'ExtractAudio', single('webm'), ['Clip [abc].webm'],
     probe={'*': STREAMS_OPUS}, args={'codec': 'mp3', 'quality': 128})
case('extract mp3 quality 7.5', 'ExtractAudio', single('mp4'), ['Clip [abc].mp4'],
     probe={'*': STREAMS_AAC}, args={'codec': 'mp3', 'quality': 7.5})
case('extract vorbis quality 3', 'ExtractAudio', single('mp4'), ['Clip [abc].mp4'],
     probe={'*': STREAMS_AAC}, args={'codec': 'vorbis', 'quality': 3})
case('extract aac quality 2', 'ExtractAudio', single('webm'), ['Clip [abc].webm'],
     probe={'*': STREAMS_OPUS}, args={'codec': 'aac', 'quality': 2})
case('extract aac with fdk', 'ExtractAudio', single('webm'), ['Clip [abc].webm'],
     probe={'*': STREAMS_OPUS}, args={'codec': 'aac', 'quality': 2}, tools={'fdk': True})
case('extract m4a from aac copies', 'ExtractAudio', single('mp4'), ['Clip [abc].mp4'],
     probe={'*': STREAMS_AAC}, args={'codec': 'm4a', 'quality': 5})
case('extract opus from opus copies', 'ExtractAudio', single('webm'), ['Clip [abc].webm'],
     probe={'*': STREAMS_OPUS}, args={'codec': 'opus'})
case('extract opus from aac', 'ExtractAudio', single('mp4'), ['Clip [abc].mp4'],
     probe={'*': STREAMS_AAC}, args={'codec': 'opus', 'quality': 64})
case('extract wav', 'ExtractAudio', single('mp4'), ['Clip [abc].mp4'],
     probe={'*': STREAMS_AAC}, args={'codec': 'wav'})
case('extract flac', 'ExtractAudio', single('mp4'), ['Clip [abc].mp4'],
     probe={'*': STREAMS_AAC}, args={'codec': 'flac'})
case('extract alac', 'ExtractAudio', single('mp4'), ['Clip [abc].mp4'],
     probe={'*': STREAMS_AAC}, args={'codec': 'alac'})
case('extract mapping vorbis to ogg', 'ExtractAudio', single('webm'), ['Clip [abc].webm'],
     probe={'*': streams('vorbis')}, args={'codec': 'vorbis>ogg/mp3'})
case('extract mapping falls to mp3', 'ExtractAudio', single('webm'), ['Clip [abc].webm'],
     probe={'*': STREAMS_OPUS}, args={'codec': 'vorbis>ogg/mp3', 'quality': 2})
case('extract same extension', 'ExtractAudio', single('m4a', vcodec='none'), ['Clip [abc].m4a'],
     probe={'*': streams('aac')}, args={'codec': 'm4a'})
case('extract keeps video', 'ExtractAudio', single('mp4'), ['Clip [abc].mp4'],
     probe={'*': STREAMS_AAC}, args={'codec': 'mp3'}, keep_video=True)
case('extract no post overwrites', 'ExtractAudio', single('mp4'), ['Clip [abc].mp4', 'Clip [abc].mp3'],
     probe={'*': STREAMS_AAC}, args={'codec': 'mp3'}, no_post_overwrites=True)
case('extract with filetime', 'ExtractAudio', single('mp4', filetime=1700000000), ['Clip [abc].mp4'],
     probe={'*': STREAMS_AAC}, args={'codec': 'mp3'})
case('extract without audio', 'ExtractAudio', single('mp4'), ['Clip [abc].mp4'],
     probe={'*': '[STREAM]\ncodec_name=h264\ncodec_type=video\n[/STREAM]\n'}, args={'codec': 'mp3'})
case('extract fails', 'ExtractAudio', single('mp4'), ['Clip [abc].mp4'],
     probe={'*': STREAMS_AAC}, args={'codec': 'mp3'}, fail={'code': 1, 'err': 'Error while decoding\n'})
case('extract skips images', 'ExtractAudio', single('jpg', vcodec='none', acodec='none'), ['Clip [abc].jpg'],
     args={'codec': 'mp3'})
case('extract with args', 'ExtractAudio', single('mp4'), ['Clip [abc].mp4'],
     probe={'*': STREAMS_AAC}, args={'codec': 'mp3'}, ppa=['ExtractAudio:-ar 44100', 'ExtractAudio+ffmpeg_i:-vn'])

# ---- Remux and recode
case('remux webm to mkv', 'VideoRemuxer', single('webm'), ['Clip [abc].webm'], args={'mapping': 'mkv'})
case('remux mapping keeps mp4', 'VideoRemuxer', single('mp4'), ['Clip [abc].mp4'], args={'mapping': 'webm>mkv/mp4'})
case('remux mapping no match', 'VideoRemuxer', single('flv'), ['Clip [abc].flv'], args={'mapping': 'webm>mkv'})
case('remux mapping webm', 'VideoRemuxer', single('webm'), ['Clip [abc].webm'], args={'mapping': 'webm>mkv/mp4'})
case('remux to mov', 'VideoRemuxer', single('mkv'), ['Clip [abc].mkv'], args={'mapping': 'mov'})
case('remux audio-only to m4a', 'VideoRemuxer', single('mp4', vcodec='none'), ['Clip [abc].mp4'],
     args={'mapping': 'm4a'})
case('recode to avi', 'VideoConvertor', single('mp4'), ['Clip [abc].mp4'], args={'mapping': 'avi'})
case('recode webm to mp4', 'VideoConvertor', single('webm'), ['Clip [abc].webm'], args={'mapping': 'mp4'})
case('recode same format', 'VideoConvertor', single('mp4'), ['Clip [abc].mp4'], args={'mapping': 'mp4'})
case('recode to mp3', 'VideoConvertor', single('m4a', vcodec='none'), ['Clip [abc].m4a'], args={'mapping': 'mp3'})
case('recode with args', 'VideoConvertor', single('mkv'), ['Clip [abc].mkv'], args={'mapping': 'mp4'},
     ppa=['VideoConvertor:-c:v libx264 -crf 23'])
case('remux keeps video', 'VideoRemuxer', single('webm'), ['Clip [abc].webm'], args={'mapping': 'mkv'},
     keep_video=True)

# ---- Metadata
META = {
    'title': 'A "quoted" title', 'description': 'Line one\nLine two', 'uploader': 'Someone',
    'upload_date': '20240131', 'webpage_url': 'https://example.com/watch?v=abc', 'track': 'Song',
    'artist': 'Band', 'album': 'Record', 'album_artist': 'Band', 'track_number': 3, 'genre': 'Rock',
    'season_number': 2, 'episode_id': 'E5', 'show': 'Series', 'uploader_id': 'someone1',
}
case('metadata mp4', 'Metadata', single('mp4', **META), ['Clip [abc].mp4'], args={'add_chapters': False})
case('metadata m4a', 'Metadata', single('m4a', vcodec='none', **META), ['Clip [abc].m4a'],
     args={'add_chapters': False})
case('metadata mkv with languages', 'Metadata',
     dict(merge_info('mkv', [dict(V, language='en'), dict(A, language='de')], ['v.mp4', 'a.m4a']),
          title='Lang', release_year=2020),
     ['Clip [abc].mkv'], args={'add_chapters': False})
case('metadata one language', 'Metadata', single('mkv', language='fr', title='T'), ['Clip [abc].mkv'],
     args={'add_chapters': False})
case('metadata meta fields', 'Metadata',
     single('mp4', title='T', meta_comment='hello', meta1_title='Stream title', meta_x='y'),
     ['Clip [abc].mp4'], args={'add_chapters': False})
case('metadata artists and dates', 'Metadata',
     single('mp3', vcodec='none', title='T', artists=['A', 'B'], creators=['C'], composers=['X', 'Y'],
            release_date='20200102', synopsis='syn', description='desc', episode_number=4, playlist_index=7),
     ['Clip [abc].mp3'], args={'add_chapters': False})
CHAPTERS = [
    {'start_time': 0, 'end_time': 10.5, 'title': 'Intro'},
    {'start_time': 10.5, 'end_time': 70, 'title': 'Part = one; two # three \\ four'},
    {'start_time': 70, 'end_time': 95.25, 'title': 'Line\nbreak'},
]
case('chapters mkv', 'Metadata', single('mkv', title='T', chapters=CHAPTERS), ['Clip [abc].mkv'],
     args={'add_metadata': False})
case('chapters and metadata mp4', 'Metadata', single('mp4', title='T', chapters=CHAPTERS), ['Clip [abc].mp4'])
case('chapters end time from ffprobe', 'Metadata',
     single('mkv', title='T', chapters=[{'start_time': 0, 'end_time': 5, 'title': 'A'},
                                        {'start_time': 5, 'title': 'B'}]),
     ['Clip [abc].mkv'], args={'add_metadata': False},
     probe_json='{"streams": [], "format": {"duration": "123.456000"}}')
case('chapters untitled', 'Metadata',
     single('mkv', chapters=[{'start_time': 0, 'end_time': 5}, {'start_time': 5, 'end_time': 9, 'title': ''}]),
     ['Clip [abc].mkv'], args={'add_metadata': False})
case('nothing to add', 'Metadata', single('mp4'), ['Clip [abc].mp4'], args={'add_metadata': False})
case('metadata empty info', 'Metadata', single('mp4'), ['Clip [abc].mp4'], args={'add_chapters': False})
case('metadata with args', 'Metadata', single('mkv', title='T'), ['Clip [abc].mkv'],
     args={'add_chapters': False}, ppa=['Metadata:-metadata:s:v:0 rotate=90'])
case('metadata fails', 'Metadata', single('mp4', title='T'), ['Clip [abc].mp4'],
     args={'add_chapters': False}, fail={'code': 254, 'err': 'Invalid argument\n'})

# ---- Versions
case('old ffmpeg warns', 'FixupStretched', single('mp4', stretched_ratio=2), ['Clip [abc].mp4'],
     tools={'version': '0.9'})


def units():
    import shlex
    import subprocess
    from yt_dlp.postprocessor.ffmpeg import resolve_mapping
    from yt_dlp.utils import ISO639Utils, detect_exe_version, is_outdated_version, prepend_extension, replace_extension

    words = ['', 'a', 'a b', "a 'b c' d", 'a "b \\" c" d', 'a\\ b', "it's", '"unclosed', "'unclosed", 'x\\',
             '  lots   of\tspace\n', '-c:v libx264 -crf "23"', "a'b'c\"d\"e", '\\"', "''", '""', 'a#b c',
             'é ü', '$HOME `x`', 'trail\\']
    out = {'shlex_split': [], 'shell_quote': [], 'windows_command_line': [], 'resolve_mapping': [],
           'short2long': [], 'versions': [], 'outdated': [], 'extensions': []}
    for w in words:
        try:
            out['shlex_split'].append([w, shlex.split(w)])
        except ValueError as e:
            out['shlex_split'].append([w, None])
    argvs = [['ffmpeg', '-i', 'file:a b.mp4'], ['x', ''], ['a"b', "c'd", 'e\\f', 'g\\'], ['tab\there', 'é'],
             ['-metadata', 'title=It\'s "here"'], ['back\\\\"slash', 'end\\\\'], ['plain_word-1.2/x:y@z'],
             ['a&b|c', '%PATH%', '^x', '(y)']]
    for a in argvs:
        out['shell_quote'].append([a, shlex.join(a)])
        out['windows_command_line'].append([a, subprocess.list2cmdline(a)])
    for src, m in [('webm', 'mkv'), ('mp4', 'webm>mkv/mp4'), ('flv', 'webm>mkv'), ('webm', 'webm>mkv/mp4'),
                   ('mp4', 'aac>m4a/mp3'), ('MP4', 'mp4>mkv'), ('mkv', 'mp4/mkv'), ('aac', 'aac>m4a/mp3'),
                   ('m4a', 'mp4>mkv/webm>mp4'), ('webm', 'mp4>mkv/webm>mp4')]:
        out['resolve_mapping'].append([src, m, list(resolve_mapping(src, m))])
    for code in ['en', 'de', 'fr', 'zh', 'xx', 'en-US', 'pt-BR', 'iw', 'he', 'e', '', 'EN', 'ja', 'sr-Latn']:
        out['short2long'].append([code, ISO639Utils.short2long(code)])
    for text in ['ffmpeg version 6.1.1-3ubuntu5 Copyright (c) 2000-2023', 'ffmpeg version n7.0.2 Copyright',
                 'ffmpeg version 4.4.2-0ubuntu0.22.04.1 Copyright', 'ffmpeg version N-112345-gabcdef Copyright',
                 'ffmpeg version 2:4.3.6-0+deb11u1 Copyright', 'nothing here', 'ffprobe version 5.1 Copyright',
                 'ffmpeg version 7.1-essentials_build-www.gyan.dev Copyright']:
        ver = detect_exe_version(text)
        for regex in [r'(?:\d+:)?([0-9.]+)-[0-9]+ubuntu[0-9.]+$', r'n([0-9.]+)$']:
            import re
            mobj = re.match(regex, ver)
            if mobj:
                ver = mobj.group(1)
        out['versions'].append([text, ver])
    for v, lim, new in [('6.1.1', '1.0', True), ('0.9', '1.0', True), ('N-112345', '1.0', True),
                        ('present', '1.0', True), ('57.28.100', '57.56.100', False), ('58.76.100', '57.56.100', False),
                        ('', '57.56.100', False), ('1.0', '1.0', True), ('1.0.1', '1.0', True), ('1', '1.0', True)]:
        out['outdated'].append([v, lim, new, is_outdated_version(v, lim, new)])
    for name, ext, real in [('a.mp4', 'temp', ''), ('a', 'temp', ''), ('a.b.mp4', 'temp', 'mp4'),
                            ('a.b.mp4', 'temp', 'mkv'), ('dir.x/file', 'temp', ''), ('a.mp4', 'mkv', ''),
                            ('a.mp4', 'mkv', 'webm'), ('.hidden', 'temp', ''), ('a.tar.gz', 'mkv', 'gz'), ('a.mp4', 'exe', ''), ('a.mp4', 'part', ''), ('a.mp4', 'bin', ''),
                            ('a.mp4', 'x.bin', ''), ('a.mp4', 'a/b', ''), ('a.mp4', 'MP4', ''), ('a', 'exe', ''),
                            ('a.mkv', 'exe', 'mp4')]:
        row = [name, ext, real]
        for fn in (prepend_extension, replace_extension):
            try:
                row.append(fn(name, ext, real or None))
            except Exception:
                row.append(None)
        out['extensions'].append(row)
    return out


def main():
    vectors = [run_case(c) for c in CASES]
    json.dump({'cases': vectors, 'units': units()}, sys.stdout, indent=1, ensure_ascii=False, sort_keys=False)
    sys.stdout.write('\n')


if __name__ == '__main__':
    main()
