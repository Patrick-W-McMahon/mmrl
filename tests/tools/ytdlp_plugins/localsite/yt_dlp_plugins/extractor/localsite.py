"""The "localsite" site as a yt-dlp extractor, for generating the mmrl
command's run vectors. It mirrors tests/fixtures/cli_site/localsite.lua."""
from yt_dlp.extractor.common import InfoExtractor

BASE = 'http://localhost:18765'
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
    if vid == 'broken':
        formats[0]['url'] = f'{BASE}/media/none.mp4'
    return {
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
        if kind == 'v':
            return video(name)
        ids = PLAYLISTS[name]
        entries = [self.url_result(f'{BASE}/site/v/{i}', LocalsiteIE, i, f'Video {i}') for i in ids]
        return self.playlist_result(entries, f'PL{name}', f'Playlist {name}', uploader='Local Uploader')
