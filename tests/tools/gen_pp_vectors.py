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
  - "ffprobe ... -print_format json FILE" prints case["probe_json"], or, when that is an
    object, case["probe_json"][basename(FILE)].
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
    FFmpegConcatPP,
    FFmpegExtractAudioPP,
    FFmpegFixupDuplicateMoovPP,
    FFmpegFixupDurationPP,
    FFmpegFixupM3u8PP,
    FFmpegFixupM4aPP,
    FFmpegFixupStretchedPP,
    FFmpegFixupTimestampPP,
    FFmpegEmbedSubtitlePP,
    FFmpegMergerPP,
    FFmpegMetadataPP,
    FFmpegPostProcessor,
    FFmpegSubtitlesConvertorPP,
    FFmpegThumbnailsConvertorPP,
    FFmpegVideoConvertorPP,
    FFmpegVideoRemuxerPP,
)
from yt_dlp.postprocessor import embedthumbnail
from yt_dlp.postprocessor.embedthumbnail import EmbedThumbnailPP
from yt_dlp.utils import Popen, dfxp2srt

# mmrl embeds thumbnails the way yt-dlp does without mutagen and AtomicParsley.
assert embedthumbnail.mutagen is None
embedthumbnail.check_executable = lambda exe, args=[]: False


def ordered_delete(self, *files_to_delete, info={}, msg=None):
    # YoutubeDL._delete_downloaded_files goes through a set(), in no fixed order. mmrl goes in the
    # order given; this does the same, so the logs can be compared.
    for filename in dict.fromkeys(filter(None, files_to_delete)):
        if msg:
            self.to_screen(msg % filename)
        try:
            os.remove(filename)
        except OSError:
            self.report_warning(f'Unable to delete file {filename}')
        if filename in info.get('__files_to_move', []):
            del info['__files_to_move'][filename]


YoutubeDL._delete_downloaded_files = ordered_delete

STATE = {}


def fake_run(cls, cmd, *args, **kwargs):
    case = STATE['case']
    cmd = list(cmd)
    STATE['commands'].append(cmd)
    if cmd[0] == 'ffprobe':
        if '-print_format' in cmd:
            pj = case.get('probe_json', '{}')
            if isinstance(pj, dict):
                pj = pj.get(os.path.basename(cmd[-1][len('file:'):]), '{}')
            return pj, '', 0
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
        return FFmpegMetadataPP(ydl, a.get('add_metadata', True), a.get('add_chapters', True), a.get('add_infojson', False))
    if pp == 'SubtitlesConvertor':
        return FFmpegSubtitlesConvertorPP(ydl, a['format'])
    if pp == 'EmbedSubtitle':
        return FFmpegEmbedSubtitlePP(ydl, a.get('already_have', False))
    if pp == 'ThumbnailsConvertor':
        return FFmpegThumbnailsConvertorPP(ydl, a['mapping'])
    if pp == 'EmbedThumbnail':
        return EmbedThumbnailPP(ydl, a.get('already_have', False))
    if pp == 'Concat':
        return FFmpegConcatPP(ydl, a.get('only_multi_video', False))
    raise ValueError(pp)


def put_dir(value, d):
    if isinstance(value, str):
        return value.replace('{DIR}', d)
    if isinstance(value, list):
        return [put_dir(v, d) for v in value]
    if isinstance(value, dict):
        return {put_dir(k, d): put_dir(v, d) for k, v in value.items()}
    return value


def take_dir(value, d):
    if isinstance(value, str):
        return value.replace(d, '{DIR}')
    if isinstance(value, (list, tuple)):
        return [take_dir(v, d) for v in value]
    if isinstance(value, dict):
        return {take_dir(k, d): take_dir(v, d) for k, v in value.items()}
    return value


def run_case(case):
    d = tempfile.mkdtemp(prefix='mmrlpp')
    try:
        for name in case.get('files', []):
            with open(os.path.join(d, name), 'w', newline='') as f:
                f.write(case.get('contents', {}).get(name, 'media'))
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
            'outtmpl': {'default': os.path.join(d, '%(title)s [%(id)s].%(ext)s')},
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


# ---- Info JSON in mkv
JSON_STREAMS = '{"streams": [{"index": 0, "codec_type": "video"}, {"index": 1, "codec_type": "attachment", "tags": {"MIMETYPE": "application/json", "filename": "info.json"}}]}'
NO_JSON = '{"streams": [{"index": 0, "codec_type": "video"}, {"index": 1, "codec_type": "audio"}]}'
case('infojson attached when it exists', 'Metadata',
     single('mkv', title='T', infojson_filename='{DIR}/Clip [abc].info.json'), ['Clip [abc].mkv', 'Clip [abc].info.json'],
     args={'add_chapters': False, 'add_infojson': 'if_exists'}, probe_json=NO_JSON)
case('infojson replaces an attached one', 'Metadata',
     single('mka', vcodec='none', title='T', infojson_filename='{DIR}/Clip [abc].info.json'),
     ['Clip [abc].mka', 'Clip [abc].info.json'], args={'add_chapters': False, 'add_infojson': True}, probe_json=JSON_STREAMS)
case('infojson if_exists without the file', 'Metadata', single('mkv', title='T'), ['Clip [abc].mkv'],
     args={'add_chapters': False, 'add_infojson': 'if_exists'}, probe_json=NO_JSON)
case('infojson written for the embed', 'Metadata',
     single('mkv', title='Clip', epoch=1700000000, _type='video', _version={'version': 'x'}), ['Clip [abc].mkv'],
     args={'add_chapters': False, 'add_metadata': False, 'add_infojson': True}, probe_json=NO_JSON)
case('infojson only for mkv', 'Metadata', single('mp4', title='T'), ['Clip [abc].mp4'],
     args={'add_chapters': False, 'add_infojson': True})
case('infojson if_exists on mp4 says nothing', 'Metadata', single('mp4'), ['Clip [abc].mp4'],
     args={'add_chapters': False, 'add_metadata': False, 'add_infojson': 'if_exists'})

# ---- Converting subtitles
def subs_info(subs, ext='mp4', move=True, **extra):
    info = single(ext, **extra)
    info['requested_subtitles'] = subs
    info['__files_to_move'] = {}
    if move:
        for sub in (subs or {}).values():
            if 'filepath' in sub:
                info['__files_to_move'][sub['filepath']] = sub['filepath'].replace('{DIR}/', '{DIR}/final/')
    return info


def sub(lang, ext, **extra):
    d = {'ext': ext, 'url': f'https://subs.example/{lang}.{ext}', 'filepath': f'{{DIR}}/Clip [abc].{lang}.{ext}'}
    d.update(extra)
    return d


TTML = """<?xml version="1.0" encoding='UTF-16'?>
<tt xmlns="http://www.w3.org/2006/10/ttaf1" xmlns:tts="http://www.w3.org/ns/ttml#style">
 <head><styling>
  <style xml:id="s1" tts:fontWeight="bold" tts:color="#ffffff"/>
  <style id="s2" style="s1" tts:fontStyle="italic"/>
 </styling></head>
 <body><div>
  <p begin="00:00:01.000" end="00:00:02.500">Hello <span tts:textDecoration="underline">there</span><br/>second line</p>
  <p begin="3s" dur="1.25s" style="s2">Styled &amp; fine</p>
  <p begin="10" end="0">no end</p>
  <p end="4">no begin</p>
  <p begin="01:02:03:5" end="01:02:04.25">Frames as a fraction</p>
 </div></body>
</tt>
"""
case('convert srt to vtt', 'SubtitlesConvertor', subs_info({'en': sub('en', 'srt')}), ['Clip [abc].mp4', 'Clip [abc].en.srt'],
     args={'format': 'vtt'})
case('convert several to ass', 'SubtitlesConvertor',
     subs_info({'en': sub('en', 'ass'), 'de': sub('de', 'srt'), 'fr': sub('fr', 'json'), 'es': sub('es', 'vtt', name='Spanish')}),
     ['Clip [abc].mp4', 'Clip [abc].en.ass', 'Clip [abc].fr.json', 'Clip [abc].es.vtt'], args={'format': 'ass'})
case('convert to lrc', 'SubtitlesConvertor', subs_info({'en': sub('en', 'vtt')}), ['Clip [abc].mp4', 'Clip [abc].en.vtt'],
     args={'format': 'lrc'})
case('convert without subtitles', 'SubtitlesConvertor', single('mp4'), ['Clip [abc].mp4'], args={'format': 'srt'})
case('convert empty subtitles', 'SubtitlesConvertor', subs_info({}), ['Clip [abc].mp4'], args={'format': 'srt'})
case('convert ttml to srt', 'SubtitlesConvertor', subs_info({'en': sub('en', 'ttml')}), ['Clip [abc].mp4', 'Clip [abc].en.ttml'],
     contents={'Clip [abc].en.ttml': TTML}, args={'format': 'srt'})
case('convert dfxp to vtt', 'SubtitlesConvertor', subs_info({'en': sub('en', 'dfxp')}), ['Clip [abc].mp4', 'Clip [abc].en.dfxp'],
     contents={'Clip [abc].en.dfxp': TTML}, args={'format': 'vtt'})
case('convert fails', 'SubtitlesConvertor', subs_info({'en': sub('en', 'srt')}), ['Clip [abc].mp4', 'Clip [abc].en.srt'],
     args={'format': 'vtt'}, fail={'code': 1, 'err': 'Invalid data found when processing input\n'})
case('convert with args', 'SubtitlesConvertor', subs_info({'en': sub('en', 'srt')}), ['Clip [abc].mp4', 'Clip [abc].en.srt'],
     args={'format': 'ass'}, ppa=['SubtitlesConvertor:-loglevel error'])

# ---- Embedding subtitles
case('embed subs in mp4', 'EmbedSubtitle',
     subs_info({'en': sub('en', 'srt'), 'de': sub('de', 'vtt', name='Deutsch'), 'iw': sub('iw', 'srt')}),
     ['Clip [abc].mp4', 'Clip [abc].en.srt', 'Clip [abc].de.vtt', 'Clip [abc].iw.srt'])
case('embed subs that are kept', 'EmbedSubtitle', subs_info({'en': sub('en', 'srt')}, 'mkv'),
     ['Clip [abc].mkv', 'Clip [abc].en.srt'], args={'already_have': True})
case('embed subs in webm', 'EmbedSubtitle', subs_info({'en': sub('en', 'srt'), 'fr': sub('fr', 'ass'), 'de': sub('de', 'vtt')}, 'webm'),
     ['Clip [abc].webm', 'Clip [abc].en.srt', 'Clip [abc].fr.ass', 'Clip [abc].de.vtt'])
case('embed ass and json in mp4', 'EmbedSubtitle', subs_info({'en': sub('en', 'ass'), 'x-live': sub('x-live', 'json'), 'fr': sub('fr', 'ass')}),
     ['Clip [abc].mp4', 'Clip [abc].en.ass', 'Clip [abc].x-live.json', 'Clip [abc].fr.ass'])
case('embed only webm srt', 'EmbedSubtitle', subs_info({'en': sub('en', 'srt')}, 'webm'), ['Clip [abc].webm', 'Clip [abc].en.srt'])
case('embed in avi', 'EmbedSubtitle', subs_info({'en': sub('en', 'srt')}, 'avi'), ['Clip [abc].avi', 'Clip [abc].en.srt'])
case('embed in audio', 'EmbedSubtitle', subs_info({'en': sub('en', 'srt')}, 'm4a', vcodec='none'),
     ['Clip [abc].m4a', 'Clip [abc].en.srt'])
case('embed in images', 'EmbedSubtitle', subs_info({'en': sub('en', 'srt')}, 'mp4', vcodec='none', acodec='none'),
     ['Clip [abc].mp4', 'Clip [abc].en.srt'])
case('embed without subtitles', 'EmbedSubtitle', single('mkv'), ['Clip [abc].mkv'])
case('embed with a missing file', 'EmbedSubtitle', subs_info({'en': sub('en', 'srt'), 'de': sub('de', 'srt')}, 'mkv'),
     ['Clip [abc].mkv', 'Clip [abc].de.srt'])
case('embed fails', 'EmbedSubtitle', subs_info({'en': sub('en', 'srt')}, 'mkv'), ['Clip [abc].mkv', 'Clip [abc].en.srt'],
     fail={'code': 1, 'err': 'Error\n'})
case('embed with args', 'EmbedSubtitle', subs_info({'en': sub('en', 'srt')}, 'mov'), ['Clip [abc].mov', 'Clip [abc].en.srt'],
     ppa=['EmbedSubtitle+ffmpeg_o:-disposition:s:0 default'])

# ---- Converting thumbnails
WEBP = 'RIFF....WEBPVP8 data'


def thumbs_info(names, ext='mp4', move=True, **extra):
    info = single(ext, **extra)
    info['thumbnails'] = []
    info['__files_to_move'] = {}
    for i, n in enumerate(names):
        t = {'url': f'https://img.example/{i}', 'id': str(i)}
        if n:
            t['filepath'] = '{DIR}/' + n
            if move:
                info['__files_to_move'][t['filepath']] = '{DIR}/final/' + n
        info['thumbnails'].append(t)
    return info


case('thumbnail jpg to png', 'ThumbnailsConvertor', thumbs_info(['Clip [abc].jpg']), ['Clip [abc].mp4', 'Clip [abc].jpg'],
     args={'mapping': 'png'})
case('thumbnail webp named jpg', 'ThumbnailsConvertor', thumbs_info(['Clip [abc].jpg']), ['Clip [abc].mp4', 'Clip [abc].jpg'],
     contents={'Clip [abc].jpg': WEBP}, args={'mapping': 'jpg'})
case('thumbnail mapping picks png', 'ThumbnailsConvertor', thumbs_info(['Clip [abc].jpg']), ['Clip [abc].mp4', 'Clip [abc].jpg'],
     args={'mapping': 'webp>jpg/png'})
case('thumbnail already png', 'ThumbnailsConvertor', thumbs_info(['Clip [abc].png']), ['Clip [abc].mp4', 'Clip [abc].png'],
     args={'mapping': 'png'})
case('thumbnail jpeg counts as jpg', 'ThumbnailsConvertor', thumbs_info(['Clip [abc].jpeg']), ['Clip [abc].mp4', 'Clip [abc].jpeg'],
     args={'mapping': 'jpg'})
case('thumbnail gif to webp', 'ThumbnailsConvertor', thumbs_info(['Clip [abc].gif']), ['Clip [abc].mp4', 'Clip [abc].gif'],
     args={'mapping': 'webp'})
case('thumbnail without a mapping for it', 'ThumbnailsConvertor', thumbs_info(['Clip [abc].jpg']),
     ['Clip [abc].mp4', 'Clip [abc].jpg'], args={'mapping': 'webp>png'})
case('thumbnail uppercase ext', 'ThumbnailsConvertor', thumbs_info(['Clip [abc].JPG']), ['Clip [abc].mp4', 'Clip [abc].JPG'],
     args={'mapping': 'png'})
case('thumbnails, some on disk', 'ThumbnailsConvertor', thumbs_info([None, 'Clip [abc].1.webp', 'Clip [abc].2.png']),
     ['Clip [abc].mp4', 'Clip [abc].1.webp', 'Clip [abc].2.png'], contents={'Clip [abc].1.webp': WEBP}, args={'mapping': 'jpg'})
case('no thumbnails to convert', 'ThumbnailsConvertor', thumbs_info([None]), ['Clip [abc].mp4'], args={'mapping': 'png'})
case('no thumbnail list to convert', 'ThumbnailsConvertor', single('mp4'), ['Clip [abc].mp4'], args={'mapping': 'png'})
case('thumbnail convert fails', 'ThumbnailsConvertor', thumbs_info(['Clip [abc].webp']), ['Clip [abc].mp4', 'Clip [abc].webp'],
     args={'mapping': 'png'}, fail={'code': 1, 'err': 'Error\n'})

# ---- Embedding thumbnails
PIC0 = '{"streams": [{"index": 0, "disposition": {"attached_pic": 0}}, {"index": 1, "disposition": {"attached_pic": 0}}]}'
PIC1 = '{"streams": [{"index": 0, "disposition": {"attached_pic": 0}}, {"index": 1, "disposition": {"ATTACHED_PIC": 1}}, {"index": 2}]}'
COVER = '{"streams": [{"index": 0}, {"index": 1, "tags": {"mimetype": "image/png"}}]}'
case('embed thumbnail in mp4', 'EmbedThumbnail', thumbs_info(['Clip [abc].jpg']), ['Clip [abc].mp4', 'Clip [abc].jpg'],
     probe_json=PIC0)
case('embed thumbnail replaces a cover', 'EmbedThumbnail', thumbs_info(['Clip [abc].png'], 'm4a', vcodec='none'),
     ['Clip [abc].m4a', 'Clip [abc].png'], probe_json=PIC1, args={'already_have': True})
case('embed webp thumbnail in mp4', 'EmbedThumbnail', thumbs_info(['Clip [abc].webp']), ['Clip [abc].mp4', 'Clip [abc].webp'],
     probe_json=PIC0, contents={'Clip [abc].webp': WEBP})
case('embed converted thumbnail that is kept', 'EmbedThumbnail', thumbs_info(['Clip [abc].webp']),
     ['Clip [abc].mp4', 'Clip [abc].webp'], probe_json=PIC0, args={'already_have': True})
case('embed webp named jpg', 'EmbedThumbnail', thumbs_info(['Clip [abc].jpg'], 'mov'), ['Clip [abc].mov', 'Clip [abc].jpg'],
     probe_json=PIC0, contents={'Clip [abc].jpg': WEBP})
case('embed thumbnail in mkv', 'EmbedThumbnail', thumbs_info(['Clip [abc].jpg'], 'mkv'), ['Clip [abc].mkv', 'Clip [abc].jpg'],
     probe_json=NO_JSON)
case('embed thumbnail replaces mkv cover', 'EmbedThumbnail', thumbs_info(['Clip [abc].png'], 'mka', vcodec='none'),
     ['Clip [abc].mka', 'Clip [abc].png'], probe_json=COVER)
case('embed webp in mkv', 'EmbedThumbnail', thumbs_info(['Clip [abc].webp'], 'mkv'), ['Clip [abc].mkv', 'Clip [abc].webp'],
     probe_json=NO_JSON)
case('embed thumbnail in mp3', 'EmbedThumbnail', thumbs_info(['Clip [abc].jpg'], 'mp3', vcodec='none'),
     ['Clip [abc].mp3', 'Clip [abc].jpg'])
case('embed thumbnail in webm', 'EmbedThumbnail', thumbs_info(['Clip [abc].jpg'], 'webm'), ['Clip [abc].webm', 'Clip [abc].jpg'])
case('embed thumbnail in opus', 'EmbedThumbnail', thumbs_info(['Clip [abc].jpg'], 'opus', vcodec='none'),
     ['Clip [abc].opus', 'Clip [abc].jpg'],
     mmrl_error='Embedding a thumbnail in ogg, opus and flac files is not supported yet')
case('embed the last thumbnail on disk', 'EmbedThumbnail', thumbs_info(['Clip [abc].0.jpg', 'Clip [abc].1.png', None]),
     ['Clip [abc].mp4', 'Clip [abc].0.jpg', 'Clip [abc].1.png'], probe_json=PIC0)
case('embed without thumbnails', 'EmbedThumbnail', single('mp4'), ['Clip [abc].mp4'])
case('embed without thumbnails on disk', 'EmbedThumbnail', thumbs_info([None]), ['Clip [abc].mp4'])
case('embed a missing thumbnail', 'EmbedThumbnail', thumbs_info(['Clip [abc].jpg']), ['Clip [abc].mp4'])
case('embed thumbnail in images', 'EmbedThumbnail', thumbs_info(['Clip [abc].jpg'], vcodec='none', acodec='none'),
     ['Clip [abc].mp4', 'Clip [abc].jpg'])
case('embed thumbnail fails', 'EmbedThumbnail', thumbs_info(['Clip [abc].jpg']), ['Clip [abc].mp4', 'Clip [abc].jpg'],
     probe_json=PIC0, fail={'code': 1, 'err': 'Error\n'})
case('embed thumbnail with args', 'EmbedThumbnail', thumbs_info(['Clip [abc].webp']), ['Clip [abc].mp4', 'Clip [abc].webp'],
     probe_json=PIC0, ppa=['EmbedThumbnail:-loglevel error', 'ThumbnailsConvertor:-q:v 2'])

# ---- Concatenating a playlist (--concat-playlist)
def pl_entry(vid, ext='mp4', **extra):
    e = {'id': vid, 'title': 'Video ' + vid, 'ext': ext,
         'requested_downloads': [{'filepath': '{DIR}/' + vid + '.' + ext, 'ext': ext}]}
    e.update(extra)
    return e


def playlist(entries, kind='playlist', **extra):
    p = {'_type': kind, 'id': 'PL1', 'title': 'List', 'webpage_url': 'https://example.com/list/PL1',
         'extractor': 'example', 'extractor_key': 'Example', 'entries': entries}
    p.update(extra)
    return p


PROBE_H264 = '{"streams": [{"codec_name": "h264"}, {"codec_name": "aac"}]}'
PROBE_VP9 = '{"streams": [{"codec_name": "vp9"}, {"codec_name": "opus"}]}'
case('concat three files', 'Concat', playlist([pl_entry('a'), pl_entry('b'), pl_entry('c')]),
     ['a.mp4', 'b.mp4', 'c.mp4'], probe_json=PROBE_H264)
case('concat a multi_video only', 'Concat', playlist([pl_entry('a'), pl_entry('b')], 'multi_video'),
     ['a.mp4', 'b.mp4'], probe_json=PROBE_H264, args={'only_multi_video': True})
case('concat skips a plain playlist with multi_video', 'Concat', playlist([pl_entry('a'), pl_entry('b')]),
     ['a.mp4', 'b.mp4'], args={'only_multi_video': True})
case('concat one file is moved', 'Concat', playlist([pl_entry('a')]), ['a.mp4'])
case('concat mixed extensions make mkv', 'Concat', playlist([pl_entry('a'), pl_entry('b', 'webm')]),
     ['a.mp4', 'b.webm'], probe_json=PROBE_H264)
case('concat different codecs', 'Concat', playlist([pl_entry('a'), pl_entry('b'), pl_entry('c')]),
     ['a.mp4', 'b.mp4', 'c.mp4'], probe_json={'a.mp4': PROBE_H264, 'b.mp4': PROBE_VP9, 'c.mp4': PROBE_H264})
case('concat with a failed download', 'Concat', playlist([pl_entry('a'), None, pl_entry('c')]), ['a.mp4', 'c.mp4'])
case('concat with no file for an entry', 'Concat', playlist([pl_entry('a'), {'id': 'b', 'ext': 'mp4'}]), ['a.mp4'])
case('concat several formats', 'Concat',
     playlist([pl_entry('a'), dict(pl_entry('b'), requested_downloads=[{'filepath': '{DIR}/b.f1.mp4', 'ext': 'mp4'},
                                                                      {'filepath': '{DIR}/b.f2.m4a', 'ext': 'm4a'}])]),
     ['a.mp4'])
case('concat no entries', 'Concat', playlist([]), [])
case('concat only empty entries', 'Concat', playlist([None, {}]), [])
case('concat entry ext when downloads have none', 'Concat',
     playlist([dict(pl_entry('a'), requested_downloads=[{'filepath': '{DIR}/a.mp4'}]),
               dict(pl_entry('b', 'mkv'), requested_downloads=[{'filepath': '{DIR}/b.mkv'}])]),
     ['a.mp4', 'b.mkv'], probe_json=PROBE_H264)
case('concat ffmpeg fails', 'Concat', playlist([pl_entry('a'), pl_entry('b')]), ['a.mp4', 'b.mp4'],
     probe_json=PROBE_H264, fail={'err': 'concat.txt: Invalid data found when processing input\n', 'code': 1})
case('concat with postprocessor args', 'Concat', playlist([pl_entry('a'), pl_entry('b')]), ['a.mp4', 'b.mp4'],
     probe_json=PROBE_H264, ppa=['Concat+ffmpeg_o:-threads 2'])
case('concat title from id', 'Concat', playlist([pl_entry('a'), pl_entry('b')], title=None), ['a.mp4', 'b.mp4'],
     probe_json=PROBE_H264)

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
    out['dfxp2srt'] = []
    for doc in DFXP_DOCS:
        try:
            out['dfxp2srt'].append([doc, dfxp2srt(doc.encode('utf-8'))])
        except Exception:
            out['dfxp2srt'].append([doc, None])
    return out


DFXP_DOCS = [
    TTML,
    '<tt xmlns="http://www.w3.org/ns/ttml"><body><div><p begin="0" end="1">a</p></div></body></tt>',
    '<tt><body><p begin="1.5" end="2">plain p</p><p begin="2" end="3.001">x</p></body></tt>',
    '<tt xmlns="http://www.w3.org/ns/ttml"><body><div><span>no paragraphs</span></div></body></tt>',
    '<tt xmlns="http://www.w3.org/ns/ttml" xmlns:tts="http://www.w3.org/ns/ttml#styling">'
    '<head><styling><style xml:id="b" tts:fontWeight="bold"/><style xml:id="n" tts:fontWeight="normal"/>'
    '<style xml:id="c" style="b" tts:color="red" tts:fontFamily="Arial" tts:fontSize="20px"/></styling></head>'
    '<body style="b"><div><p begin="0" end="1" style="n">first</p><p begin="1" end="2">second <span style="c">red</span> tail</p>'
    '<p begin="2" end="3"><span tts:fontStyle="italic">it</span> <span tts:color="blue">blue</span></p></div></body></tt>',
    '<tt xmlns="http://www.w3.org/ns/ttml" xmlns:tts="http://www.w3.org/ns/ttml#styling">'
    '<head><styling><style xml:id="late" style="early" tts:color="lime"/><style xml:id="early" tts:fontStyle="italic"/></styling></head>'
    '<body><div><p begin="00:00:00.5" end="00:01:00" style="late">  spaced\u00a0 </p></div></body></tt>',
    '<tt xmlns="http://www.w3.org/2004/11/ttaf1"><body><div><p begin="3600s" end="3601.999">long</p>'
    '<p begin="1:00:00" end="1:00:01.1">h</p><p begin="12:34:56.789" dur="0">zero dur</p><p begin=" 1" end="2">space</p></div></body></tt>',
    'not xml at all',
]


def main():
    vectors = [run_case(c) for c in CASES]
    json.dump({'cases': vectors, 'units': units()}, sys.stdout, indent=1, ensure_ascii=False, sort_keys=False)
    sys.stdout.write('\n')


if __name__ == '__main__':
    main()
