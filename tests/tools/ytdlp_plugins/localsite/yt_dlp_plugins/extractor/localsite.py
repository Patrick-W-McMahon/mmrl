"""The "localsite" site as a yt-dlp extractor, for generating the mmrl
command's run vectors. It mirrors tests/fixtures/cli_site/localsite.lua."""
from yt_dlp.extractor.common import InfoExtractor
from yt_dlp.utils import ExtractorError

BASE = 'http://localhost:18765'
# The members' part of the site is on its own host.
MBASE = 'http://127.0.0.1:18765'
PLAYLISTS = {
    'one': ['a', 'b', 'c'],
    'two': ['d', 'e', 'multi', 'f'],
    'mixed': ['a', 'broken', 'c'],
}


def video(vid):
    n = sum(vid.encode())
    formats = [{'url': f'{BASE}/media/{vid}.mp4', 'format_id': 'sd', 'ext': 'mp4', 'vcodec': 'avc1.42001E',
                'acodec': 'mp4a.40.2', 'width': 640, 'height': 360, 'tbr': 600}]
    if vid == 'multi':
        formats.append({'url': f'{BASE}/media/multi-hd.webm', 'format_id': 'hd', 'ext': 'webm', 'vcodec': 'vp9',
                        'acodec': 'opus', 'width': 1280, 'height': 720, 'tbr': 1500})
    if vid == 'half':
        # The better format is missing, for --check-formats.
        formats.append({'url': f'{BASE}/media/none.mp4', 'format_id': 'hd', 'ext': 'mp4', 'vcodec': 'avc1.64001F',
                        'acodec': 'mp4a.40.2', 'width': 1280, 'height': 720, 'tbr': 1500})
    if vid == 'broken':
        formats[0]['url'] = f'{BASE}/media/none.mp4'
    if vid == 'hls':
        # Three segments: the first fails twice, the last always (tests/tools/gen_cli_run_vectors.py).
        formats = [{'url': f'{BASE}/hls/play.m3u8', 'format_id': 'hls', 'ext': 'mp4', 'protocol': 'm3u8_native',
                    'vcodec': 'avc1.42001E', 'acodec': 'mp4a.40.2', 'width': 640, 'height': 360, 'tbr': 600}]
    if vid == 'hlsn':
        # Five segments: the second fails once.
        formats = [{'url': f'{BASE}/hls/n.m3u8', 'format_id': 'hls', 'ext': 'mp4', 'protocol': 'm3u8_native',
                    'vcodec': 'avc1.42001E', 'acodec': 'mp4a.40.2', 'width': 640, 'height': 360, 'tbr': 600}]
    if vid == 'slow':
        # The first request of each run trickles (tests/tools/gen_cli_run_vectors.py), for --throttled-rate.
        formats[0]['url'] = f'{BASE}/slow/bigslow.mp4'
    if vid == 'hlsslow':
        # Two segments: the second trickles the first time.
        formats = [{'url': f'{BASE}/hls/slow.m3u8', 'format_id': 'hls', 'ext': 'mp4', 'protocol': 'm3u8_native',
                    'vcodec': 'avc1.42001E', 'acodec': 'mp4a.40.2', 'width': 640, 'height': 360, 'tbr': 600}]
    if vid == 'hlsdisc':
        # Three segments with a discontinuity after the first; only the part after it is the format.
        formats = [{'url': f'{BASE}/hls/disc.m3u8', 'format_id': 'hls', 'format_index': 1, 'ext': 'mp4',
                    'protocol': 'm3u8_native', 'vcodec': 'avc1.42001E', 'acodec': 'mp4a.40.2', 'width': 640,
                    'height': 360, 'tbr': 600}]
    if vid in ('flaky', 'down'):
        # The server answers 503 to the first 2 requests for flaky and to every request for down.
        formats[0]['url'] = f'{BASE}/flaky/{2 if vid == "flaky" else 99}/{vid}.mp4'
    extra = {}
    if vid == 'hdr':
        # Request headers: the video's, and the hd format's own; the server checks them (tests/tools/gen_cli_run_vectors.py).
        formats[0]['url'] = f'{BASE}/hdrmedia/sd.mp4'
        formats.append({'url': f'{BASE}/hdrmedia/hd.mp4', 'format_id': 'hd', 'ext': 'mp4', 'vcodec': 'avc1.64001F',
                        'acodec': 'mp4a.40.2', 'width': 1280, 'height': 720, 'tbr': 1500,
                        'http_headers': {'Referer': f'{BASE}/site/v/hdr', 'X-Format': 'f1'}})
        extra = {'http_headers': {'X-Video': 'v1'}}
    if vid == 'half':
        extra = {'thumbnails': [{'url': f'{BASE}/img/half.jpg', 'width': 120, 'height': 90},
                                {'url': f'{BASE}/img/none.mp4', 'id': 'gone', 'width': 1280, 'height': 720}]}
    if vid == 'rich':
        # Every column of the format, thumbnail and subtitle tables.
        formats += [
            {'url': f'{BASE}/media/rich-hd.mp4', 'format_id': 'hd', 'ext': 'mp4', 'vcodec': 'avc1.640028.a.b.c',
             'acodec': 'none', 'width': 1920, 'height': 1080, 'fps': 60, 'vbr': 2500, 'filesize': 123456789,
             'dynamic_range': 'HDR10', 'format_note': 'Premium'},
            {'url': f'{BASE}/media/rich-aud.m4a', 'format_id': 'aud', 'ext': 'm4a', 'vcodec': 'none',
             'acodec': 'mp4a.40.2', 'abr': 128, 'asr': 44100, 'audio_channels': 2, 'language': 'en',
             'format_note': 'medium', 'container': 'm4a_dash'},
        ]
        extra = {
            'thumbnails': [{'url': f'{BASE}/img/rich-small.jpg', 'width': 120, 'height': 90},
                           {'url': f'{BASE}/img/rich-big.jpg', 'id': 'big', 'width': 1280, 'height': 720}],
            'subtitles': {'en': [{'url': f'{BASE}/subs/rich.en.vtt', 'name': 'English'},
                                 {'url': f'{BASE}/subs/rich.en.srt', 'name': 'English'}],
                          'fr': [{'url': f'{BASE}/subs/rich.fr.vtt'}]},
        }
    return {**extra,
        'id': vid,
        'title': f'Video {vid}',
        'uploader': 'Local Uploader',
        'upload_date': f'2023{n % 12 + 1:02d}{n % 28 + 1:02d}',
        'duration': 30 + n % 600,
        'view_count': n * 10,
        'age_limit': 18 if vid == 'adult' else 0,
        'formats': formats,
    }


class LocalsiteIE(InfoExtractor):
    IE_NAME = 'localsite'
    _VALID_URL = r'http://localhost:18765/site/(?P<kind>v|pl)/(?P<id>\w+)$'

    def _real_extract(self, url):
        kind, name = self._match_valid_url(url).group('kind', 'id')
        if kind == 'v' and name in ('soon', 'past'):
            # Upcoming the first time in each run, for --wait-for-video.
            if self._download_webpage(f'{BASE}/count/{name}', name, note=False) == '1':
                info = {'id': name, 'title': f'Video {name}', 'live_status': 'is_upcoming'}
                if name == 'past':
                    info['release_timestamp'] = 1600000000
                return info
        if kind == 'v' and name == 'needhdr':
            # The server echoes some of the request's headers.
            answer = self._download_webpage(f'{BASE}/need', name, note=False)
            return {**video(name), 'title': f'Video needhdr {answer}'}
        if kind == 'v':
            return video(name)
        ids = PLAYLISTS[name]
        entries = [self.url_result(f'{BASE}/site/v/{i}', LocalsiteIE, i, f'Video {i}') for i in ids]
        return self.playlist_result(entries, f'PL{name}', f'Playlist {name}', uploader='Local Uploader')


class LocalmembersIE(InfoExtractor):
    """The members' part of the site, for signing in. It mirrors
    tests/fixtures/cli_site/localmembers.lua."""
    IE_NAME = 'localmembers'
    _NETRC_MACHINE = 'localmembers'
    _VALID_URL = r'http://127\.0\.0\.1:18765/members/(?P<id>\w+)$'
    _signed_in = False

    def _perform_login(self, username, password):
        self.to_screen(f'Signing in as {username}')
        form = f'username={username}&password={password}'
        answer = self._download_webpage(f'{MBASE}/login', None, note=False, data=form.encode())
        if answer == 'code':
            code = self._get_tfa_info('the code from your app')
            answer = self._download_webpage(f'{MBASE}/login', None, note=False, data=f'{form}&code={code}'.encode())
        if answer != 'ok':
            raise ExtractorError('Wrong username, password or code', expected=True)
        self._signed_in = True

    def _real_extract(self, url):
        vid = self._match_id(url)
        if not self._signed_in:
            self.raise_login_required()
        if vid == 'locked':
            password = self.get_param('videopassword')
            if not password:
                raise ExtractorError('This video is protected by a password, use the --video-password option',
                                     expected=True)
            if password != 'opensesame':
                raise ExtractorError('Wrong video password', expected=True)
        return {
            'id': vid,
            'title': f'Members video {vid}',
            'formats': [{'url': f'{MBASE}/media/{vid}.mp4', 'format_id': 'sd', 'ext': 'mp4', 'vcodec': 'avc1.42001E',
                         'acodec': 'mp4a.40.2', 'width': 640, 'height': 360, 'tbr': 600}],
        }
