"""
Writes tests/fixtures/manifest_vectors.json from yt-dlp itself, so MMRL's
HLS, DASH and Smooth Streaming manifest parsers can be checked against it.

Run with a Python that has yt-dlp installed:
    python -I tests/tools/gen_manifest_vectors.py > tests/fixtures/manifest_vectors.json

Every input is synthetic: written here by hand or built at random from a fixed seed.
"""
import json
import math
import random
import sys
from xml.sax.saxutils import quoteattr, escape

from yt_dlp import YoutubeDL
from yt_dlp.compat import compat_etree_fromstring
from yt_dlp.downloader.hls import HlsFD
from yt_dlp.downloader import ism as ism_module
from yt_dlp.extractor import common as common_module
from yt_dlp.extractor.common import InfoExtractor
from yt_dlp.utils import ExtractorError, base_url, parse_codecs, parse_duration, parse_m3u8_attributes

IE = InfoExtractor(YoutubeDL({'quiet': True, 'no_warnings': True}))
# The same with --hls-split-discontinuity. It reads each media playlist a master playlist names,
# which come from split_playlist below, so every case can say what was fetched.
IE_SPLIT = InfoExtractor(YoutubeDL({'quiet': True, 'no_warnings': True, 'hls_split_discontinuity': True}))
FETCHED = {}


def split_playlist(url):
    """A media playlist for url with 0 to 3 discontinuities, or None for a fetch that fails."""
    if 'missing' in url:
        return None
    n = sum(map(ord, url)) % 4
    doc = '#EXTM3U\n#EXT-X-TARGETDURATION:4\n#EXTINF:4,\na.ts\n'
    for i in range(n):
        doc += '#EXT-X-DISCONTINUITY\n#EXTINF:4,\nd%d.ts\n' % i
    return doc


def fake_download_webpage(url, video_id, *args, **kwargs):
    doc = split_playlist(url)
    FETCHED[url] = doc
    if doc is None:
        raise ExtractorError('Failed to download m3u8 playlist information: HTTP Error 404: Not Found')
    return doc


IE_SPLIT._download_webpage = fake_download_webpage

# The same with --ignore-dynamic-mpd.
IE_NO_DYNAMIC = InfoExtractor(YoutubeDL({'quiet': True, 'no_warnings': True, 'dynamic_mpd': False}))


class TooMany(Exception):
    """A random manifest asked for more segments than a test vector should hold."""


class _Math:
    """math for yt-dlp's DASH parser, refusing segment counts too large to keep."""

    def __getattr__(self, name):
        return getattr(math, name)

    @staticmethod
    def ceil(x):
        n = math.ceil(x)
        if n > 400:
            raise TooMany
        return n


common_module.math = _Math()

M3U8_URL = 'https://cdn.example.com/live/show/master.m3u8?token=abc'
MPD_URL = 'https://media.example.com/dash/movie/manifest.mpd?sig=1'
ISM_URL = 'https://ss.example.com/vod/film.ism/Manifest'


def finite(value):
    """True when a parsed value holds no NaN or infinity, which JSON can't carry."""
    if isinstance(value, float):
        return math.isfinite(value)
    if isinstance(value, dict):
        return all(finite(v) for v in value.values())
    if isinstance(value, (list, tuple)):
        return all(finite(v) for v in value)
    return True


def fragment(frag):
    key = 'url' if 'url' in frag else 'path'
    return [key, frag[key], frag.get('duration')]


def entry(f):
    fields = {k: v for k, v in f.items() if k not in ('fragments', '_download_params')}
    out = {'fields': fields}
    if 'fragments' in f:
        out['fragments'] = [fragment(x) for x in f['fragments']]
    if '_download_params' in f:
        params = dict(f['_download_params'])
        for key in ('width', 'height', 'sampling_rate', 'channels', 'bits_per_sample', 'nal_unit_length_field'):
            if key in params and params[key] is None:
                params[key] = 0
        params['codec_private_data'] = params.get('codec_private_data') or ''
        out['ism'] = params
    return out


def result(formats, subtitles):
    return {
        'formats': [entry(f) for f in formats],
        'subtitles': [[lang, entry(s)] for lang, subs in subtitles.items() for s in subs],
    }


def run(fn):
    try:
        out = fn()
    except TooMany:
        return None
    except Exception as e:  # yt-dlp raised: MMRL must fail too.
        return {'error': type(e).__name__}
    if not finite(out):
        return None
    return out


# ---------------------------------------------------------------- HLS

HLS_HANDWRITTEN = [
    '#EXTM3U\n#EXT-X-TARGETDURATION:10\n#EXTINF:10,\nseg0.ts\n',
    '#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=1280000,CODECS="avc1.4d401f,mp4a.40.2",RESOLUTION=640x360\nlow/index.m3u8\n'
    '#EXT-X-STREAM-INF:BANDWIDTH=2560000,AVERAGE-BANDWIDTH=2000000,RESOLUTION=1280x720,FRAME-RATE=29.970\n'
    'https://other.example.com/hi/index.m3u8\n',
    '#EXTM3U\r\n#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID="aac",NAME="English",LANGUAGE="en",DEFAULT=YES,URI="audio/en.m3u8"\r\n'
    '#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID="aac",NAME="Deutsch",LANGUAGE="de",DEFAULT=NO,URI="audio/de.m3u8"\r\n'
    '#EXT-X-MEDIA:TYPE=SUBTITLES,GROUP-ID="subs",NAME="English",LANGUAGE="en",URI="subs/en.m3u8"\r\n'
    '#EXT-X-MEDIA:TYPE=SUBTITLES,GROUP-ID="subs",NAME="French",URI="subs/fr.vtt"\r\n'
    '#EXT-X-STREAM-INF:BANDWIDTH=800000,CODECS="avc1.64001f,mp4a.40.2",AUDIO="aac",SUBTITLES="subs"\r\n'
    'v/800.m3u8\r\n',
    '#EXTM3U\n#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID="lo",NAME="a",URI="lo.m3u8"\n'
    '#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID="hi",NAME="a",URI="hi.m3u8"\n'
    '#EXT-X-STREAM-INF:BANDWIDTH=500000,CODECS="avc1.42e01e,mp4a.40.5",AUDIO="lo"\nv1.m3u8\n'
    '#EXT-X-STREAM-INF:BANDWIDTH=3000000,CODECS="avc1.640028,mp4a.40.2",AUDIO="hi"\nv2.m3u8\n',
    '#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=200000,PROGRESSIVE-URI="https://dl.example.com/f.mp4",NAME="hls-low"\n'
    'hls-low.m3u8\n',
    '#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=900000\nmanifest(format=m3u8-aapl,audio=128000-video=750000).m3u8\n'
    '#EXT-X-STREAM-INF:BANDWIDTH=90000\nx/audio%3D64000.m3u8\n',
    '#EXTM3U\n#EXT-X-SESSION-KEY:METHOD=SAMPLE-AES,URI="skd://key",KEYFORMAT="com.apple.streamingkeydelivery"\n'
    '#EXT-X-STREAM-INF:BANDWIDTH=1000\na.m3u8\n',
    '#EXTM3U\n#EXT-X-MEDIA:TYPE=VIDEO,GROUP-ID="cam",NAME="Angle 1",URI="cam1.m3u8"\n'
    '#EXT-X-STREAM-INF:BANDWIDTH=1000000,VIDEO="cam"\ncam1.m3u8\n'
    '#EXT-X-STREAM-INF:BANDWIDTH=1000000,VIDEO="missing"\ncam2.m3u8\n'
    '#EXT-X-STREAM-INF:YT-EXT-AUDIO-CONTENT-ID="en.4"\nyt.m3u8\n',
    '#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=nan,NAME="x"\nnan.m3u8\n',
    '#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=12x\nbad.m3u8\n\n  spaced.m3u8  \n#comment\n/abs/path.m3u8\n../up.m3u8\n'
    '//proto.example.com/rel.m3u8\n?only=query\n',
]

# For --hls-split-discontinuity: a media playlist with parts, and a master playlist with one that can't be read.
HLS_DISCONTINUOUS = [
    '#EXTM3U\n#EXT-X-TARGETDURATION:4\n#EXTINF:4,\na.ts\n#EXT-X-DISCONTINUITY\n#EXTINF:4,\nb.ts\n'
    '#EXT-X-DISCONTINUITY-SEQUENCE:3\n#EXTINF:4,\nc.ts\n',
    '#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=1000\nok.m3u8\n#EXT-X-STREAM-INF:BANDWIDTH=2000\nmissing.m3u8\n',
    '#EXTM3U\n#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID="a",NAME="x"\n#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID="a",NAME="y",URI="y.m3u8"\n'
    '#EXT-X-STREAM-INF:BANDWIDTH=1000,CODECS="avc1.4d401f,mp4a.40.2",AUDIO="a"\nv.m3u8\n',
]

HLS_OPTIONS = [
    {},
    {'id': 'hls'},
    {'id': 'hls', 'ext': 'mp4', 'preference': -1, 'quality': 2.5},
    {'id': 'live', 'live': True},
]

RANDOM_URIS = [
    'v/index.m3u8', 'audio/aac.m3u8', 'sub.vtt', 'sub.m3u8', 'https://abs.example.com/a/b.m3u8',
    '/root/x.m3u8', '../p.m3u8', 'manifest(audio=96000-video=1500000).m3u8', 'x/audio=48000/y.m3u8',
    'noext', 'a.b.c?x=1.m3u8', 'hls-high.m3u8',
]
RANDOM_CODECS = [
    'avc1.4d401f,mp4a.40.2', 'avc1.640028', 'mp4a.40.5', 'hvc1.2.4.L123.B0,ec-3', 'dvh1.05.06,ac-3',
    'av01.0.08M.10', 'vp09.02.10.10', 'vp9.2', 'stpp.ttml.im1t', 'wvtt', 'mystery,other', 'opus,vp9',
    'AVC1.4D401F , MP4A.40.2', ',flac,', 'h264,aac,mp3', '', 'avc1.00042,mp4a.040.02',
]


def random_m3u8(rng):
    lines = ['#EXTM3U']
    groups = ['aud', 'aud2', 'vid', 'subs']
    for _ in range(rng.randint(0, 6)):
        attrs = []
        if rng.random() < 0.95:
            attrs.append('TYPE=' + rng.choice(['AUDIO', 'VIDEO', 'SUBTITLES', 'CLOSED-CAPTIONS']))
        if rng.random() < 0.95:
            attrs.append('GROUP-ID="%s"' % rng.choice(groups))
        if rng.random() < 0.9:
            attrs.append('NAME="%s"' % rng.choice(['English', 'Main', 'Alt cam', 'low', 'hi, quality']))
        if rng.random() < 0.6:
            attrs.append('LANGUAGE="%s"' % rng.choice(['en', 'de', 'pt-BR', 'und']))
        if rng.random() < 0.5:
            attrs.append('DEFAULT=' + rng.choice(['YES', 'NO']))
        if rng.random() < 0.3:
            attrs.append('AUTOSELECT=' + rng.choice(['YES', 'NO']))
        if rng.random() < 0.8:
            attrs.append('URI="%s"' % rng.choice(RANDOM_URIS))
        rng.shuffle(attrs)
        lines.append('#EXT-X-MEDIA:' + ','.join(attrs))
    for _ in range(rng.randint(0, 6)):
        attrs = []
        if rng.random() < 0.85:
            attrs.append('BANDWIDTH=%d' % rng.choice([0, 64000, 128000, 800000, 1500000, 1500000, 6000000]))
        if rng.random() < 0.3:
            attrs.append('AVERAGE-BANDWIDTH=%d' % rng.choice([0, 700000, 1400000]))
        if rng.random() < 0.6:
            attrs.append('RESOLUTION=%s' % rng.choice(['1920x1080', '640X360', 'x720', '1280x', 'a1280x720b']))
        if rng.random() < 0.7:
            attrs.append('CODECS="%s"' % rng.choice(RANDOM_CODECS))
        if rng.random() < 0.3:
            attrs.append('FRAME-RATE=%s' % rng.choice(['25', '29.97', '59.940', 'fast']))
        if rng.random() < 0.5:
            attrs.append('AUDIO="%s"' % rng.choice(groups))
        if rng.random() < 0.3:
            attrs.append('VIDEO="%s"' % rng.choice(groups))
        if rng.random() < 0.2:
            attrs.append('NAME="%s"' % rng.choice(['hls-720p', 'best', 'x']))
        if rng.random() < 0.1:
            attrs.append('PROGRESSIVE-URI="https://dl.example.com/%d.mp4"' % rng.randint(1, 9))
        if rng.random() < 0.1:
            attrs.append('YT-EXT-AUDIO-CONTENT-ID="%s"' % rng.choice(['en.3', 'fr', 'de-DE.1.x']))
        rng.shuffle(attrs)
        lines.append('#EXT-X-STREAM-INF:' + ','.join(attrs))
        if rng.random() < 0.2:
            lines.append('')
        lines.append(rng.choice(RANDOM_URIS))
    if rng.random() < 0.1:
        lines.insert(1, '#EXT-X-KEY:METHOD=SAMPLE-AES,URI="skd://x"')
    if rng.random() < 0.05:
        lines.insert(1, '#EXT-X-TARGETDURATION:6')
    rng.shuffle(lines[1:3]) if rng.random() < 0.2 else None
    return rng.choice(['\n', '\r\n', '\n']).join(lines) + '\n'


def hls_case(doc, options):
    FETCHED.clear()
    ie = IE_SPLIT if options.get('split') else IE

    def go():
        formats, subtitles = ie._parse_m3u8_formats_and_subtitles(
            doc, M3U8_URL, ext=options.get('ext'), preference=options.get('preference'),
            quality=options.get('quality'), m3u8_id=options.get('id'), live=options.get('live', False))
        return result(formats, subtitles)
    out = run(go)
    if out is None:
        return None
    case = {'doc': doc, 'url': M3U8_URL, 'options': options, **({'result': out} if 'error' not in out else out)}
    if options.get('split'):
        case['playlists'] = dict(FETCHED)
    return case


# ---------------------------------------------------------------- DASH

DASH_NS = 'urn:mpeg:dash:schema:mpd:2011'

MPD_HANDWRITTEN = [
    # A live stream, which --ignore-dynamic-mpd leaves out; static is kept, as is a type in another case.
    *(f'''<MPD xmlns="{DASH_NS}" type="{kind}" minimumUpdatePeriod="PT2S">
  <Period><AdaptationSet mimeType="video/mp4">
    <Representation id="v" bandwidth="800000" width="640" height="360" codecs="avc1.4d401e">
      <BaseURL>live/v.mp4</BaseURL>
    </Representation>
  </AdaptationSet></Period>
</MPD>''' for kind in ('dynamic', 'static', 'Dynamic')),
    # A single on-demand file per representation.
    f'''<?xml version="1.0"?>
<MPD xmlns="{DASH_NS}" xmlns:yt="http://youtube.com/yt/2012/10/10" mediaPresentationDuration="PT1M30.5S">
  <Period>
    <AdaptationSet mimeType="video/mp4" contentType="video">
      <Representation id="137" bandwidth="4400000" width="1920" height="1080" codecs="avc1.640028" frameRate="30" sar="1:1">
        <BaseURL yt:contentLength="12345678">video/1080.mp4</BaseURL>
      </Representation>
      <Representation id="136" bandwidth="2200000" width="1280" height="720" codecs="avc1.4d401f" sar="4:3">
        <BaseURL>video/720.mp4</BaseURL>
      </Representation>
    </AdaptationSet>
    <AdaptationSet mimeType="audio/mp4" lang="en">
      <ContentProtection schemeIdUri="urn:mpeg:dash:mp4protection:2011"/>
      <Representation id="140" bandwidth="128000" codecs="mp4a.40.2" audioSamplingRate="44100">
        <BaseURL>audio/aac.m4a</BaseURL>
      </Representation>
    </AdaptationSet>
    <AdaptationSet mimeType="text/vtt" lang="de">
      <Representation id="sub"><BaseURL>subs/de.vtt</BaseURL></Representation>
    </AdaptationSet>
  </Period>
</MPD>''',
    # Numbered segments from a template and a duration.
    f'''<MPD xmlns="{DASH_NS}" mediaPresentationDuration="PT0H0M20S">
  <BaseURL>https://cdn2.example.com/base/</BaseURL>
  <Period>
    <AdaptationSet mimeType="video/webm" codecs="vp9">
      <SegmentTemplate media="$RepresentationID$/seg-$Number%05d$.webm" initialization="$RepresentationID$/init-$Bandwidth$.webm"
                       startNumber="3" timescale="1000" duration="4000"/>
      <Representation id="v1" bandwidth="1000000" width="854" height="480"/>
      <Representation id="v2" bandwidth="2000000" width="1280" height="720"/>
    </AdaptationSet>
  </Period>
</MPD>''',
    # A timeline with repeats and times.
    f'''<MPD xmlns="{DASH_NS}">
  <Period duration="PT10S">
    <AdaptationSet mimeType="audio/mp4" lang="und">
      <SegmentTemplate timescale="48000" media="a/$Time$.m4s?b=$Bandwidth$&amp;p=100%" initialization="/init/a.mp4">
        <SegmentTimeline><S t="0" d="96000" r="2"/><S d="48000"/><S t="500000" d="96000" r="1"/></SegmentTimeline>
      </SegmentTemplate>
      <Representation id="a1" bandwidth="64000" codecs="opus"/>
    </AdaptationSet>
  </Period>
</MPD>''',
    # A segment list, with and without a timeline, and two periods that merge.
    f'''<MPD xmlns="{DASH_NS}" mediaPresentationDuration="PT8S">
  <Period id="p0">
    <AdaptationSet mimeType="video/mp4">
      <Representation id="r" bandwidth="500000" codecs="avc1.42c01e">
        <BaseURL>https://seg.example.com/r/</BaseURL>
        <SegmentList timescale="10" duration="20">
          <Initialization sourceURL="init.mp4"/>
          <SegmentURL media="s1.m4s"/><SegmentURL media="s2.m4s"/><SegmentURL media="https://x.example.com/s3.m4s"/>
        </SegmentList>
      </Representation>
    </AdaptationSet>
  </Period>
  <Period id="p1">
    <AdaptationSet mimeType="video/mp4">
      <Representation id="r" bandwidth="500000" codecs="avc1.42c01e">
        <BaseURL>https://seg.example.com/r/</BaseURL>
        <SegmentList timescale="10">
          <Initialization sourceURL="init.mp4"/>
          <SegmentTimeline><S d="20" r="1"/></SegmentTimeline>
          <SegmentURL media="s4.m4s"/><SegmentURL media="s5.m4s"/>
        </SegmentList>
      </Representation>
    </AdaptationSet>
  </Period>
</MPD>''',
    # No namespace, rawcc captions, storyboards, an unknown type and a missing mimeType.
    '''<MPD><Period>
  <AdaptationSet mimeType="application/x-rawcc" codecs="eia608"><Representation id="cc"/></AdaptationSet>
  <AdaptationSet mimeType="image/jpeg">
    <SegmentTemplate media="sb/$Number$.jpg" duration="10" startNumber="1"/>
    <Representation id="thumbs" bandwidth="1000" width="160" height="90"/>
  </AdaptationSet>
  <AdaptationSet mimeType="application/octet-stream"><Representation id="x"/></AdaptationSet>
  <AdaptationSet mimeType="application/ttml+xml"><Representation id="t" lang="fr"/></AdaptationSet>
  <AdaptationSet mimeType="video/mp4" codecs="avc1,mp4a.40.2"><Representation id="muxed"><BaseURL>/root.mp4</BaseURL></Representation></AdaptationSet>
</Period></MPD>''',
    f'<MPD xmlns="{DASH_NS}"><Period><AdaptationSet><Representation id="1"/></AdaptationSet></Period></MPD>',
    f'''<MPD xmlns="{DASH_NS}" xmlns:scte214="urn:scte:dash:scte214-extensions"><Period>
  <AdaptationSet mimeType="video/mp4" codecs="hvc1.2.4.L153.90" scte214:supplementalCodecs="dvh1.08.07">
    <SegmentTemplate media="$Number$.m4s" startNumber="0" duration="2"/>
    <Representation id="hdr" bandwidth="9000000" width="3840" height="2160"/>
  </AdaptationSet></Period></MPD>''',
]

MIME_TYPES = [
    'video/mp4', 'video/mp4', 'audio/mp4', 'audio/mp4', 'video/webm', 'audio/webm', 'text/vtt', 'application/ttml+xml',
    'application/mp4', 'image/jpeg', 'video/x-matroska', 'audio/mpeg', 'application/x-rawcc', 'video/MP2T; x=1',
]
DASH_CODECS = ['avc1.640028', 'avc1.4d401f', 'mp4a.40.2', 'opus', 'vp09.00.40.08', 'ec-3', 'stpp', 'wvtt',
               'hev1.1.6.L93.B0', 'avc1.42c01e,mp4a.40.2', 'flac']
MEDIA_TEMPLATES = [
    '$RepresentationID$/$Number$.m4s', '$RepresentationID$/$Number%04d$.m4s', 'seg_$Time$.m4s',
    'chunk-$Bandwidth$-$Number%x$.m4s', 'https://abs.example.com/$RepresentationID$/$Time$.mp4',
    '$Number$-$$-100%.m4s', 't$Time%08d$_n$Number%-5d$.ts', '/root/$Number$.m4s',
]


def attr(name, value):
    return f' {name}={quoteattr(str(value))}'


def random_segments(rng, level):
    if rng.random() < {'period': 0.8, 'set': 0.45, 'rep': 0.45}[level]:
        return ''
    kind = rng.random() * 0.65
    if kind < 0.45:
        out = '<SegmentTemplate'
        media = rng.choice(MEDIA_TEMPLATES)
        if rng.random() < 0.95:
            out += attr('media', media)
        if rng.random() < 0.5:
            out += attr('initialization', rng.choice(['$RepresentationID$/init.mp4', 'init-$Bandwidth$.mp4', 'i.mp4']))
        if rng.random() < 0.5:
            out += attr('startNumber', rng.choice([0, 1, 5]))
        if rng.random() < 0.6:
            out += attr('timescale', rng.choice([1, 1000, 90000]))
        if ('$Number' in media and rng.random() < 0.9) or rng.random() < 0.3:
            out += attr('duration', rng.choice([2, 2000, 180000, 1.5]))
        inner = ''
        if '$Number' not in media or rng.random() < 0.2:
            items = ''
            for _ in range(rng.randint(1, 4)):
                items += '<S'
                if rng.random() < 0.4:
                    items += attr('t', rng.choice([0, 1000, 90000]))
                items += attr('d', rng.choice([1000, 2000, 90000]))
                if rng.random() < 0.4:
                    items += attr('r', rng.choice([0, 1, 3]))
                items += '/>'
            inner += f'<SegmentTimeline>{items}</SegmentTimeline>'
        if rng.random() < 0.2:
            inner += '<Initialization sourceURL="init-list.mp4"/>'
        return out + (f'>{inner}</SegmentTemplate>' if inner else '/>')
    if kind < 0.65:
        out = '<SegmentList'
        if rng.random() < 0.6:
            out += attr('timescale', rng.choice([1, 1000]))
        if rng.random() < 0.6:
            out += attr('duration', rng.choice([4, 4000]))
        inner = ''
        if rng.random() < 0.5:
            inner += '<Initialization sourceURL="%s"/>' % rng.choice(['init.mp4', 'https://i.example.com/init.mp4'])
        n = rng.randint(0, 5)
        if rng.random() < 0.15:
            r = max(0, n - 1)
            inner += f'<SegmentTimeline><S d="1000" r="{r}"/></SegmentTimeline>'
        for i in range(n):
            inner += '<SegmentURL media="%s"/>' % rng.choice([f'list/{i}.m4s', f'https://l.example.com/{i}.m4s'])
        return out + f'>{inner}</SegmentList>'
    return ''


def random_base(rng):
    if rng.random() < 0.6:
        return ''
    return '<BaseURL>%s</BaseURL>' % escape(rng.choice(
        ['v/', 'https://b.example.com/x/', '/abs/', 'file.mp4', 'sub/dir/', '']))


def random_mpd(rng):
    ns = rng.random() < 0.85
    root_attrs = attr('xmlns', DASH_NS) if ns else ''
    root_attrs += ' xmlns:yt="http://youtube.com/yt/2012/10/10"'
    if rng.random() < 0.6:
        root_attrs += attr('mediaPresentationDuration', rng.choice(['PT30S', 'PT1M', 'PT0.5S', 'P0D', 'PT2H3M4.5S']))
    body = random_base(rng)
    for _ in range(rng.randint(1, 3)):
        period = '<Period'
        if rng.random() < 0.3:
            period += attr('duration', rng.choice(['PT12S', 'PT0S', 'PT1M']))
        period += '>' + random_base(rng) + random_segments(rng, 'period')
        for _ in range(rng.randint(1, 3)):
            aset = '<AdaptationSet'
            mime = rng.choice(MIME_TYPES)
            if rng.random() < 0.995:
                aset += attr('mimeType', mime)
            if rng.random() < 0.2:
                aset += attr('contentType', rng.choice(['video', 'audio', 'text', 'image']))
            if rng.random() < 0.4:
                aset += attr('lang', rng.choice(['en', 'und', 'mul', 'pt-BR', '']))
            if rng.random() < 0.3:
                aset += attr('codecs', rng.choice(DASH_CODECS))
            aset += '>' + random_base(rng) + random_segments(rng, 'set')
            if rng.random() < 0.1:
                aset += '<ContentProtection schemeIdUri="urn:x"/>'
            for _ in range(rng.randint(1, 3)):
                rep = '<Representation'
                if rng.random() < 0.9:
                    rep += attr('id', rng.choice(['1', '2', 'video=1500', 'a b', 'hd']))
                if rng.random() < 0.97:
                    rep += attr('bandwidth', rng.choice([0, 96000, 1500000, 4000000] * 10 + ['x']))
                if rng.random() < 0.5:
                    rep += attr('width', rng.choice([640, 1280, 1920, 0]))
                    rep += attr('height', rng.choice([360, 720, 1080]))
                if rng.random() < 0.2:
                    rep += attr('sar', rng.choice(['1:1', '4:3', '0:1', '16:0', 'x']))
                if rng.random() < 0.3:
                    rep += attr('frameRate', rng.choice(['25', '30000/1001', '60']))
                if rng.random() < 0.3:
                    rep += attr('audioSamplingRate', rng.choice(['44100', '48000']))
                if rng.random() < 0.5:
                    rep += attr('codecs', rng.choice(DASH_CODECS))
                if rng.random() < 0.15:
                    rep += attr('mimeType', rng.choice(MIME_TYPES))
                rep += '>'
                if rng.random() < 0.4:
                    clen = ' yt:contentLength="%d"' % rng.randint(1, 10 ** 7) if rng.random() < 0.5 else ''
                    rep += '<BaseURL%s>%s</BaseURL>' % (clen, rng.choice(['r.mp4', 'https://r.example.com/r.mp4', '/r/']))
                rep += random_segments(rng, 'rep')
                if rng.random() < 0.05:
                    rep += '<ContentProtection/>'
                aset += rep + '</Representation>'
            period += aset + '</AdaptationSet>'
        body += period + '</Period>'
    return f'<MPD{root_attrs}>{body}</MPD>'


def mpd_case(doc, options):
    def go():
        mpd = compat_etree_fromstring(doc)
        ie = IE if options.get('dynamic_mpd', True) else IE_NO_DYNAMIC
        formats, subtitles = ie._parse_mpd_formats_and_subtitles(mpd, options.get('id'), base_url(MPD_URL), MPD_URL)
        return result(formats, subtitles)
    out = run(go)
    if out is None:
        return None
    return {'doc': doc, 'url': MPD_URL, 'options': options, **({'result': out} if 'error' not in out else out)}


# ---------------------------------------------------------------- Smooth Streaming

ISM_HANDWRITTEN = [
    '''<SmoothStreamingMedia MajorVersion="2" MinorVersion="2" Duration="1200000000">
  <StreamIndex Type="video" Name="video" Chunks="3" Url="QualityLevels({bitrate})/Fragments(video={start time})" MaxWidth="1280">
    <QualityLevel Index="0" Bitrate="2000000" FourCC="AVC1" MaxWidth="1280" MaxHeight="720" CodecPrivateData="000000016742"/>
    <QualityLevel Index="1" Bitrate="1000000" FourCC="WVC1" MaxWidth="640" MaxHeight="360"/>
    <c t="0" d="20000000"/><c d="20000000" r="2"/><c/>
  </StreamIndex>
  <StreamIndex Type="audio" Name="audio_eng" Language="en" Url="QualityLevels({Bitrate})/Fragments(audio_eng={start_time})">
    <QualityLevel Bitrate="128000" AudioTag="255" SamplingRate="48000" Channels="6" BitsPerSample="16"/>
    <QualityLevel Bitrate="96000" AudioTag="65534"/>
    <c t="0" d="20000000" r="3"/><c t="70000000"/>
  </StreamIndex>
  <StreamIndex Type="text" Language="deu" Url="QualityLevels({bitrate})/Fragments(text={start time})">
    <QualityLevel Bitrate="1000" FourCC="TTML"/>
    <c t="0" d="600000000"/>
  </StreamIndex>
</SmoothStreamingMedia>''',
    '<SmoothStreamingMedia Duration="100" IsLive="TRUE"/>',
    '<SmoothStreamingMedia><StreamIndex Type="video" Url="x"/></SmoothStreamingMedia>',
    '''<SmoothStreamingMedia Duration="900" TimeScale="10">
  <Protection><ProtectionHeader SystemID="x">AAAA</ProtectionHeader></Protection>
  <StreamIndex Type="video" TimeScale="1000" Url="/abs/{bitrate}/{start time}" Language="xx-yy">
    <QualityLevel Bitrate="1999" FourCC="H264" Width="320" Height="240"/>
    <c t="5" r="0"/><c t="1000" d="0"/>
  </StreamIndex>
</SmoothStreamingMedia>''',
]


def random_ism(rng):
    root = '<SmoothStreamingMedia'
    if rng.random() < 0.99:
        root += attr('Duration', rng.choice([0, 600000000, 1200000000, 77]))
    if rng.random() < 0.3:
        root += attr('TimeScale', rng.choice([10000000, 1000, 0]))
    if rng.random() < 0.05:
        root += attr('IsLive', 'TRUE')
    body = ''
    if rng.random() < 0.1:
        body += '<Protection/>'
    for _ in range(rng.randint(1, 3)):
        stype = rng.choice(['video', 'audio', 'text', 'video', 'audio', 'other'])
        s = '<StreamIndex' + attr('Type', stype)
        s += attr('Url', rng.choice([
            'QualityLevels({bitrate})/Fragments(%s={start time})' % stype,
            'q/{Bitrate}/f/{start_time}.mp4', 'https://abs.example.com/{bitrate}/{start time}', 'plain']))
        if rng.random() < 0.3:
            s += attr('TimeScale', rng.choice([1000, 90000]))
        if rng.random() < 0.6:
            s += attr('Name', rng.choice([stype, 'main', 'a_b']))
        if rng.random() < 0.6:
            s += attr('Language', rng.choice(['en', 'eng', 'de', 'zz', 'e', 'english', '']))
        s += '>'
        for _ in range(rng.randint(1, 3)):
            q = '<QualityLevel' + attr('Bitrate', rng.choice([96000, 128000, 1500000, 999, 0]))
            if rng.random() < 0.7:
                q += attr('FourCC', rng.choice(['AVC1', 'H264', 'AACL', 'EC-3', 'TTML', 'WVC1', '']))
            if rng.random() < 0.3:
                q += attr('AudioTag', rng.choice(['255', '65534', '1']))
            if rng.random() < 0.5:
                q += attr('MaxWidth', rng.choice([1280, 1920])) + attr('MaxHeight', rng.choice([720, 1080]))
            if rng.random() < 0.2:
                q += attr('Width', 640) + attr('Height', 360)
            if rng.random() < 0.3:
                q += attr('SamplingRate', 48000) + attr('Channels', rng.choice([2, 6]))
            if rng.random() < 0.2:
                q += attr('CodecPrivateData', '1190')
            s += q + '/>'
        for _ in range(rng.randint(0, 4)):
            c = '<c'
            if rng.random() < 0.85:
                c += attr('t', rng.choice([0, 20000000, 40000000, 123]))
            if rng.random() < 0.85:
                c += attr('d', rng.choice([20000000, 0, 1000]))
            if rng.random() < 0.3:
                c += attr('r', rng.choice([1, 2, 4]))
            s += c + '/>'
        body += s + '</StreamIndex>'
    return f'{root}>{body}</SmoothStreamingMedia>'


def ism_case(doc, options):
    def go():
        ism = compat_etree_fromstring(doc)
        formats, subtitles = IE._parse_ism_formats_and_subtitles(ism, ISM_URL, options.get('id'))
        return result(formats, subtitles)
    out = run(go)
    if out is None:
        return None
    return {'doc': doc, 'url': ISM_URL, 'options': options, **({'result': out} if 'error' not in out else out)}


# ---------------------------------------------------------------- Small helpers

def random_text(rng, tokens, n):
    return ''.join(rng.choice(tokens) for _ in range(rng.randint(0, n)))


DURATION_TOKENS = ['1', '2', '05', '12', '0', '9', ':', ':', '.', ' ', 'h', 'hours', 'hr', 'm', 'min', 'mins.', 'minutes',
                   's', 'sec', 'seconds', 'P', 'T', 'Y', 'years', 'M', 'months', 'W', 'week', 'D', 'days', 'Z', ',', 'x']
CODEC_TOKENS = ['avc1', 'AVC1', 'mp4a', 'vp9', 'vp09', 'av01', 'av1', 'dvh1', 'hev1', 'opus', 'ec-3', 'stpp', 'wvtt', 'x',
                '.', '.', '0', '00', '2', '10', '4d', ',', ',', ' ']
ATTR_TOKENS = ['A', 'B-C', 'URI', '=', '=', '"', '"', ',', ',', 'x', 'y z', '1', ' ', 'a']


# ---- HLS media playlists (the fragment list HlsFD builds) ----

MEDIA_URL = 'https://cdn.example.com/vod/a/index.m3u8?x=1'

HLS_MEDIA_HANDWRITTEN = [
    '#EXTM3U\n#EXT-X-TARGETDURATION:6\n#EXTINF:6,\nseg0.ts\n#EXTINF:6,\nseg1.ts\n#EXT-X-ENDLIST\n',
    '#EXTM3U\n#EXT-X-MEDIA-SEQUENCE:7\n#EXT-X-KEY:METHOD=AES-128,URI="key.bin"\n#EXTINF:4,\na.ts\n#EXT-X-KEY:METHOD=AES-128,URI="https://k.example.com/k2",IV=0x0123456789abcdef0123456789abcdef\nb.ts\n#EXT-X-KEY:METHOD=NONE\nc.ts\n',
    '#EXTM3U\n#EXT-X-MAP:URI="init.mp4",BYTERANGE="720@0"\n#EXT-X-BYTERANGE:1000@720\nmain.mp4\n#EXT-X-BYTERANGE:500\nmain.mp4\n#EXT-X-BYTERANGE:300@4000\nmain.mp4\n',
    '#EXTM3U\n#EXTINF:5,\nx.ts\n#EXT-X-DISCONTINUITY\n#EXTINF:5,\ny.ts\n#EXT-X-DISCONTINUITY\nz.ts\n',
    '#EXTM3U\n#ANVATO-SEGMENT-INFO: type=ad\nad1.ts\nad2.ts\n#ANVATO-SEGMENT-INFO: type=master\nmain1.ts\n#UPLYNK-SEGMENT:abc,0,ad\nad3.ts\n#UPLYNK-SEGMENT:abc,1,segment\nmain2.ts\n',
    '#EXTM3U\n#EXT-X-KEY:METHOD=SAMPLE-AES,URI="skd://x",KEYFORMAT="com.apple.streamingkeydelivery"\na.ts\n',
    '#EXTM3U\n#EXT-X-KEY:METHOD=SAMPLE-AES,URI="k"\na.ts\n',
    '#EXTM3U\nhttps://other.example.com/abs.ts\n//proto.example.com/rel.ts\n/root.ts\n../up.ts\n',
    '#EXTM3U\r\n#EXT-X-KEY:METHOD=AES-128,URI="k",IV=0x1\r\n  spaced.ts  \r\n\r\n',
    '#EXTM3U\nfirst.ts\n#EXT-X-MAP:URI="late.mp4"\n',
    '#EXTM3U\n#EXT-X-MEDIA-SEQUENCE:abc\nx.ts\n',
    '#EXTM3U\n#EXT-X-KEY:URI="k"\nx.ts\n',
]


def hls_media(doc, format_index=None, skip=0):
    fd = HlsFD(YoutubeDL({'quiet': True, 'no_warnings': True}), {})
    captured = {}

    def prepare(ctx, info_dict):
        ctx['fragment_index'] = skip
        captured['ctx'] = dict(ctx)

    def collect(ctx, fragments, info_dict):
        captured['fragments'] = fragments
        return True

    fd._prepare_and_start_frag_download = prepare
    fd.download_and_append_fragments = collect
    fd.report_error = lambda *a, **k: captured.setdefault('error', a[0] if a else 'error')
    fd.report_warning = lambda *a, **k: None
    fd.to_screen = lambda *a, **k: None
    info = {'url': MEDIA_URL, 'hls_media_playlist_data': doc, 'ext': 'mp4', 'id': 'x', 'extractor_key': 'Test'}
    if format_index is not None:
        info['format_index'] = format_index
    case = {'doc': doc, 'url': MEDIA_URL, 'format_index': format_index, 'skip': skip,
            'has_drm': bool(HlsFD._has_drm(doc)), 'can_download': bool(HlsFD.can_download(doc, {}))}
    if not case['can_download']:
        return case
    try:
        fd.real_download('out.mp4', info)
    except Exception as e:
        case['raises'] = type(e).__name__
        return case
    if 'error' in captured:
        case['raises'] = 'error'
        return case
    case['media_frags'] = captured['ctx']['total_frags']
    case['ad_frags'] = captured['ctx']['ad_frags']
    frags = []
    for f in captured['fragments']:
        d = f['decrypt_info']
        item = {'frag_index': f['frag_index'], 'url': f['url'], 'media_sequence': f['media_sequence'],
                'method': d.get('METHOD')}
        if f['byte_range']:
            item['byte_range'] = [f['byte_range']['start'], f['byte_range']['end']]
        if d.get('METHOD') == 'AES-128':
            item['key_uri'] = d.get('URI')
            if d.get('IV') is not None:
                item['iv'] = d['IV'].hex()
        frags.append(item)
    case['fragments'] = frags
    return case


def random_media_playlist(rng):
    lines = ['#EXTM3U']
    if rng.random() < 0.4:
        lines.append('#EXT-X-MEDIA-SEQUENCE:%d' % rng.randint(0, 50))
    if rng.random() < 0.3:
        lines.append('#EXT-X-MAP:URI="init%d.mp4"%s' % (rng.randint(0, 9), rng.choice(['', ',BYTERANGE="100@0"', ',BYTERANGE="50"'])))
    offset_ok = False
    for _ in range(rng.randint(0, 12)):
        r = rng.random()
        if r < 0.12:
            if rng.random() < 0.5:
                lines.append('#EXT-X-KEY:METHOD=NONE')
            else:
                iv = rng.choice(['', ',IV=0x%x' % rng.getrandbits(rng.choice([8, 64, 128]))])
                lines.append('#EXT-X-KEY:METHOD=AES-128,URI="%s"%s' % (rng.choice(['k1', 'k2', 'https://k.example.com/k']), iv))
        elif r < 0.2:
            lines.append('#EXT-X-DISCONTINUITY')
        elif r < 0.3:
            if offset_ok or rng.random() < 0.5:
                lines.append('#EXT-X-BYTERANGE:%d' % rng.randint(1, 999))
            else:
                lines.append('#EXT-X-BYTERANGE:%d@%d' % (rng.randint(1, 999), rng.randint(0, 9999)))
            offset_ok = True
        elif r < 0.35:
            lines.append(rng.choice(['#ANVATO-SEGMENT-INFO: type=ad', '#ANVATO-SEGMENT-INFO: type=master',
                                     '#UPLYNK-SEGMENT:a,1,ad', '#UPLYNK-SEGMENT:a,1,segment']))
        elif r < 0.4:
            lines.append('')
        lines.append('#EXTINF:%s,' % rng.choice(['4', '6.006', '2.5']))
        lines.append(rng.choice(['s%d.ts' % rng.randint(0, 99), 'dir/s%d.m4s' % rng.randint(0, 99),
                                 'https://edge.example.com/p/s%d.ts' % rng.randint(0, 9), '../s.ts?q=%d' % rng.randint(0, 9)]))
    if rng.random() < 0.7:
        lines.append('#EXT-X-ENDLIST')
    return rng.choice(['\n', '\r\n']).join(lines) + '\n'


# ---- Smooth Streaming headers (write_piff_header) ----

def piff_case(params, creation_time):
    import io
    real_time = ism_module.time.time
    ism_module.time.time = lambda: creation_time
    try:
        stream = io.BytesIO()
        try:
            ism_module.write_piff_header(stream, dict(params))
        except Exception as e:
            return {'params': params, 'time': creation_time, 'raises': type(e).__name__}
        return {'params': params, 'time': creation_time, 'hex': stream.getvalue().hex()}
    finally:
        ism_module.time.time = real_time


PIFF_PARAMS = [
    {'stream_type': 'video', 'duration': 600000000, 'timescale': 10000000, 'width': 1280, 'height': 720, 'fourcc': 'H264',
     'language': 'und', 'codec_private_data': '000000016742E01E96540280B7FE0220000003002000000651E3060C28000000000168CE3880',
     'nal_unit_length_field': 4, 'track_id': 1},
    {'stream_type': 'audio', 'duration': 600000000, 'timescale': 10000000, 'fourcc': 'AACL', 'language': 'eng',
     'sampling_rate': 48000, 'channels': 2, 'bits_per_sample': 16, 'codec_private_data': '1190', 'track_id': 2},
    {'stream_type': 'audio', 'duration': 5, 'fourcc': 'EC-3', 'language': 'fra', 'sampling_rate': 44100,
     'channels': 6, 'bits_per_sample': 16, 'codec_private_data': '', 'track_id': 7},
    {'stream_type': 'text', 'duration': 100, 'timescale': 1000, 'fourcc': 'TTML', 'language': 'deu', 'track_id': 3,
     'codec_private_data': ''},
    {'stream_type': 'video', 'duration': 1, 'width': 640, 'height': 360, 'fourcc': 'AVC1', 'language': 'und',
     'codec_private_data': '00000001674D401FAB400000000168EE3C80', 'nal_unit_length_field': 2, 'track_id': 9},
    {'stream_type': 'video', 'duration': 1, 'width': 1, 'height': 1, 'fourcc': 'WVC1', 'language': 'und',
     'codec_private_data': '00', 'track_id': 1},
    {'stream_type': 'audio', 'duration': 1, 'fourcc': 'WMAP', 'language': 'und', 'sampling_rate': 44100, 'track_id': 1},
    {'stream_type': 'audio', 'duration': 1, 'fourcc': 'AACL', 'language': 'en', 'sampling_rate': 44100, 'track_id': 1},
    {'stream_type': 'video', 'duration': 1, 'fourcc': 'H264', 'language': 'und', 'codec_private_data': '0000000167', 'track_id': 1},
    {'stream_type': 'audio', 'duration': 2 ** 40, 'timescale': 90000, 'fourcc': 'AACL', 'language': 'spa',
     'sampling_rate': 22050, 'channels': 1, 'bits_per_sample': 8, 'codec_private_data': '1388', 'track_id': 4294967295},
]


def main():
    rng = random.Random(int(sys.argv[1]) if len(sys.argv) > 1 else 20261217)
    out = {'m3u8': [], 'mpd': [], 'ism': [], 'codecs': [], 'durations': [], 'attributes': [], 'drm': [],
           'hls_media': [], 'piff': []}

    for doc in HLS_HANDWRITTEN:
        for options in HLS_OPTIONS:
            case = hls_case(doc, options)
            if case:
                out['m3u8'].append(case)
    for _ in range(500):
        case = hls_case(random_m3u8(rng), rng.choice(HLS_OPTIONS))
        if case:
            out['m3u8'].append(case)
    for doc in HLS_HANDWRITTEN + HLS_DISCONTINUOUS:
        for options in ({'split': True}, {'id': 'hls', 'split': True}, {'id': 'live', 'live': True, 'split': True}):
            case = hls_case(doc, options)
            if case:
                out['m3u8'].append(case)
    split_rng = random.Random(rng.random())
    for _ in range(150):
        case = hls_case(random_m3u8(split_rng), {**split_rng.choice(HLS_OPTIONS), 'split': True})
        if case:
            out['m3u8'].append(case)

    for doc in MPD_HANDWRITTEN:
        for options in ({}, {'id': 'dash'}, {'dynamic_mpd': False}):
            case = mpd_case(doc, options)
            if case:
                out['mpd'].append(case)
    for _ in range(500):
        case = mpd_case(random_mpd(rng), rng.choice([{}, {'id': 'dash'}]))
        if case:
            out['mpd'].append(case)

    for doc in ISM_HANDWRITTEN:
        for options in ({}, {'id': 'mss'}):
            case = ism_case(doc, options)
            if case:
                out['ism'].append(case)
    for _ in range(300):
        case = ism_case(random_ism(rng), rng.choice([{}, {'id': 'mss'}]))
        if case:
            out['ism'].append(case)

    for codec in RANDOM_CODECS + [random_text(rng, CODEC_TOKENS, 10) for _ in range(1500)]:
        out['codecs'].append([codec, parse_codecs(codec)])

    durations = ['1:02:03', '1:2:3.5', '01:02:03:04', '90', '1.5', 'PT1H2M3.5S', 'P1DT2H', '3 hours', '2.5 hours',
                 '12 mins', '5 min.', '1 minute', 'PT', 'Z', 'T', 'P', '1h 30m', '1 hr, 2 min, 3 sec', '1:2:3:4:5',
                 '12:345', '10:00Z', 'P1Y2M3W4DT5H6M7S', '1y 2d T', '  42  ', '1.2.3 hours', '. mins']
    durations += [random_text(rng, DURATION_TOKENS, 8) for _ in range(3000)]
    for d in durations:
        try:
            value = parse_duration(d)
            out['durations'].append([d, value])
        except Exception:
            out['durations'].append([d, 'raises'])

    attr_lines = ['TYPE=AUDIO,GROUP-ID="a",NAME="x, y"', 'A="",B=1', 'URI="a"b",C=2', 'lower=1,UP=2', 'X=1,X=2',
                  'A=1 ,B=2', 'A="q"x,B=3', 'BANDWIDTH=1280000,CODECS="avc1.4d401f,mp4a.40.2"']
    attr_lines += [random_text(rng, ATTR_TOKENS, 12) for _ in range(2000)]
    for line in attr_lines:
        out['attributes'].append([line, list(parse_m3u8_attributes(line).items())])

    drm_docs = ['#EXT-X-KEY:METHOD=AES-128,URI="k"', '#EXT-X-KEY:METHOD=SAMPLE-AES,URI="skd://a"',
                '#EXT-X-SESSION-KEY:KEYFORMAT="com.microsoft.playready"', 'x#EXT-X-FAXS-CM:y',
                '#EXT-X-KEY:\nURI="skd://a"', '#EXT-X-KEY:KEYFORMAT="com.apple.streamingkeydelivery"',
                '#EXT-X-KEY:KEYFORMAT="com.widevine"']
    for doc in HLS_MEDIA_HANDWRITTEN:
        for format_index in (None, 0, 1):
            out['hls_media'].append(hls_media(doc, format_index))
        out['hls_media'].append(hls_media(doc, None, 1))
    for _ in range(400):
        out['hls_media'].append(hls_media(random_media_playlist(rng), rng.choice([None, None, 0, 1]), rng.choice([0, 0, 2])))

    for params in PIFF_PARAMS:
        out['piff'].append(piff_case(params, 1765000000))

    for doc in drm_docs:
        out['drm'].append([doc, bool(HlsFD._has_drm(doc))])

    json.dump(out, sys.stdout, separators=(',', ':'))
    sys.stdout.write('\n')


if __name__ == '__main__':
    main()
