"""Generates tests/fixtures/cli_vectors.json: command lines run through
yt-dlp's own option parser (parse_options), with the options it hands to
YoutubeDL, the URLs and the warnings, or the error it prints.

Run with the yt-dlp the vectors should match, from an empty directory:
    HOME=/home/test python -I gen_cli_vectors.py OUT.json
"""
import contextlib
import datetime as dt
import enum
import io
import json
import math
import os
import re
import sys

OUT_FILE = sys.argv[1] if len(sys.argv) > 1 else 'cli_vectors.json'
sys.argv = ['yt-dlp']
import yt_dlp
import yt_dlp.__init__ as main
from yt_dlp.utils import DateRange

# Functions and objects become plain data both sides can compare.
main.match_filter_func = lambda f, b=None: None if not f and not b else {'filters': f, 'breaking': b}
main.download_range_func = lambda chapters, ranges, from_url=False: {
    'chapters': [c.pattern for c in chapters], 'ranges': ranges, 'from_url': from_url}


def plain(v):
    if isinstance(v, float) and math.isinf(v):
        return '-inf' if v < 0 else 'inf'
    if isinstance(v, enum.Enum):
        return v.name
    if isinstance(v, re.Pattern):
        return v.pattern
    if isinstance(v, DateRange):
        return [v.start.isoformat(), v.end.isoformat()]
    if isinstance(v, (set, frozenset)):
        return sorted(plain(x) for x in v)
    if isinstance(v, (list, tuple)):
        return [plain(x) for x in v]
    if isinstance(v, dict):
        return {str(k): plain(x) for k, x in v.items()}
    if callable(v) and getattr(v, '__name__', '') == '<lambda>':  # retry_sleep_functions
        return [plain(v(n)) for n in (0, 1, 2, 5)]
    if callable(v):  # MetadataParserPP.Actions
        return getattr(v, '__name__', None) or str(v)
    if v is None or isinstance(v, (bool, int, float, str)):
        return v
    return str(v)  # ImpersonateTarget


EXTRA = ('update_self', 'load_info_filename', 'list_extractors', 'list_extractor_descriptions',
         'ap_list_mso', 'rm_cachedir', 'dump_user_agent', 'print_json', 'ignoreconfig')


def run(argv, stdin=''):
    err = io.StringIO()
    out = io.StringIO()
    sys.stdin = io.StringIO(stdin)
    try:
        with contextlib.redirect_stderr(err), contextlib.redirect_stdout(out):
            parsed = main.parse_options(argv)
    except SystemExit as e:
        text = err.getvalue() + out.getvalue()
        return {'exit': e.code if isinstance(e.code, int) else 1, 'output': text}
    except Exception as e:  # OptParseError carries the usage and the message
        msg = str(e)
        return {'error': msg}
    opts = plain(parsed.ydl_opts)
    warnings = opts.pop('_warnings')
    deprecations = opts.pop('_deprecation_warnings')
    res = {'urls': parsed.urls, 'opts': opts}
    if warnings:
        res['warnings'] = warnings
    if deprecations:
        res['deprecations'] = deprecations
    res['extra'] = {k: plain(getattr(parsed.options, k, None)) for k in EXTRA}
    return res


def cases():
    U = 'https://example.com/v'
    import optparse
    from yt_dlp.options import create_parser
    parser = create_parser()
    samples = {
        'update_self': 'stable@latest', 'default_search': 'ytsearch', 'wait_for_video': '10-60',
        'proxy': 'socks5://127.0.0.1:1080', 'socket_timeout': '7.5', 'source_address': '10.0.0.1',
        'impersonate': 'chrome-110:windows-10', 'geo_verification_proxy': 'http://p:1',
        'playliststart': '2', 'playlistend': '9', 'playlist_items': '1:3,7,-2::2',
        'matchtitle': 'cat', 'rejecttitle': 'dog', 'min_filesize': '50k', 'max_filesize': '1.5M',
        'date': '20200101', 'datebefore': '20201231', 'dateafter': '20190101', 'min_views': '10',
        'max_views': '99', 'age_limit': '18', 'download_archive': '~/archive.txt', 'max_downloads': '3',
        'skip_playlist_after_errors': '2', 'concurrent_fragment_downloads': '4', 'ratelimit': '2M',
        'throttledratelimit': '100K', 'retries': 'infinite', 'file_access_retries': '5',
        'fragment_retries': '7', 'buffersize': '16K', 'http_chunk_size': '10M',
        'outtmpl_na_placeholder': '-', 'autonumber_size': '3', 'autonumber_start': '0',
        'trim_file_name': '40', 'load_info_filename': 'x.info.json', 'cookiefile': 'c.txt',
        'cookiesfrombrowser': 'firefox+gnomekeyring:default::Personal', 'cachedir': '/tmp/c',
        'progress_delta': '0.5', 'encoding': 'utf-8', 'user_agent': 'UA/1', 'referer': 'https://r/',
        'sleep_interval_requests': '0.75', 'sleep_interval': '2', 'max_sleep_interval': '5',
        'sleep_interval_subtitles': '3', 'format': 'bv*+ba/b', 'merge_output_format': 'mkv/mp4',
        'subtitlesformat': 'srt/best', 'username': 'u', 'password': 'p', 'twofactor': '123456',
        'netrc_location': '~/.netrc', 'netrc_cmd': 'gpg -d', 'videopassword': 'vp',
        'ap_username': 'au', 'ap_password': 'ap', 'client_certificate': 'c.pem',
        'client_certificate_key': 'k.pem', 'client_certificate_password': 'cp', 'audioformat': 'mp3',
        'audioquality': '128K', 'remuxvideo': 'mp4>mkv/webm', 'recodevideo': 'mkv',
        'metafromtitle': '%(artist)s - %(title)s', 'ffmpeg_location': '$HOME/bin/ffmpeg',
        'convertsubtitles': 'srt', 'convertthumbnails': 'jpg>png/webp',
        'sponsorblock_chapter_title': '[SB] %(category)s', 'sponsorblock_api': 'https://sb.example',
        'extractor_retries': '1', 'batchfile': None, 'geo_bypass': None, 'ap_mso': None,
    }
    yield [U]
    yield []
    for opt in parser._get_all_options():
        name = (opt._long_opts or opt._short_opts)[0]
        if opt.action in ('store_true', 'store_false', 'store_const'):
            if opt.dest in ('print_help',):
                continue
            yield [name, U]
            if opt._short_opts and opt._long_opts:
                yield [opt._short_opts[0], U]
        elif opt.action == 'store' and opt.choices:
            for c in opt.choices:
                yield [name, c, U]
        elif opt.action == 'store':
            v = samples.get(opt.dest, 'x')
            if v is not None:
                yield [name, v, U]
                yield [f'{name}={v}', U]
        elif opt.action == 'callback' and opt.callback.__name__ == '_deprecated_option_callback':
            yield [name, 'arg', U] if opt.takes_value() else [name, U]
    more = [
        # Short options together, values attached, abbreviations
        ['-xk', '--audio-format', 'aac', U], ['-fbest', U], ['-f', 'b', '-S', 'res,fps', '-S', '+size', U],
        ['--form', 'b', U], ['--forma', 'b', U], ['--format-so', 'res', U], ['--embed-th', U],
        ['--no-pl', U], ['--fo', 'b'], ['-ix', U], ['-Sres', U], ['-P', 'temp:/t', '-P', '/h', U],
        ['-o', '%(id)s.%(ext)s', '-o', 'thumbnail:%(title)s.%(ext)s', '-o', 'infojson:', U],
        ['-o', '', U], ['-o', '-', U], ['--output=%(title)s', U], ['--', '-x', U], ['-', U],
        ['--use-extractors', 'youtube, generic,', '--ies', 'vimeo', U],
        ['--plugin-dirs', 'a,b', '--plugin-dirs', 'c', U], ['--no-plugin-dirs', '--plugin-dirs', 'z', U],
        ['--js-runtimes', 'node:/usr/bin/node', '--js-runtimes', 'Bun', U], ['--no-js-runtimes', U],
        ['--remote-components', 'ejs:github', U],
        ['--color', 'always', U], ['--color', 'stderr:never', U], ['--color', 'stdout,stderr:auto-tty', U],
        ['--color', 'bad', U], ['--color', 'stdin:always', U],
        ['--compat-options', 'filename,no-keep-subs', U], ['--compat-options', 'youtube-dl', U],
        ['--compat-options', 'all,-filename', U], ['--compat-options', 'nonsense', U],
        ['--compat-options', '2023', U], ['--compat-options', 'multistreams', '--video-multistreams', U],
        ['--compat-options', 'abort-on-error', U], ['--compat-options', 'abort-on-error', '-i', U],
        ['--compat-options', 'no-clean-infojson', U], ['--compat-options', 'no-playlist-metafiles', U],
        ['--compat-options', 'format-sort', U], ['--compat-options', 'mtime-by-default', U],
        ['--compat-options', 'mtime-by-default', '--no-mtime', U],
        ['--compat-options', 'no-attach-info-json', U],
        ['--compat-options', 'no-attach-info-json', '--embed-info-json', U],
        ['--compat-options', 'filename', '-o', 'x', U],
        ['--alias', 'get-audio,-X', '-S=aext:{0},abr -x --audio-format {0}', '--get-audio', 'opus', U],
        ['--alias', 'q', '-q', '--q', U], ['--alias', 'b', '{0} {1}', '--b', '-f', 'best', U],
        ['--alias', 'bad', '{', U], ['--alias', 'loop', '--loop', '--loop', U],
        ['-t', 'mp3', U], ['-t', 'aac', U], ['-t', 'mp4', U], ['-t', 'mkv', U], ['-t', 'sleep', U],
        ['--preset-alias', 'nope', U], ['-t', 'mp4', '-f', 'b', U],
        ['--socket-timeout', 'abc', U], ['--playlist-start', 'x', U], ['--playlist-start', '0x10', U],
        ['--playlist-start', '010', U], ['--playlist-start', '-1', U], ['--socket-timeout', 'inf', U],
        ['--socket-timeout', '1e2', U], ['--fixup', 'always', U], ['--concat-playlist', 'sometimes', U],
        ['--no-such-option', U], ['-Z', U], ['-f', ], ['--format'], ['--alias', 'x'],
        ['--version=1', U], ['-x=1', U], ['--write-thumbnail=x', U], ['--no-', U], ['--', U],
        ['--write-thumbnail', '--no-write-thumbnail', U], ['--write-all-thumbnails', U],
        ['--write-all-thumbnails', '--write-thumbnail', U], ['--embed-thumbnail', U],
        ['--embed-thumbnail', '--write-thumbnail', U], ['--embed-subs', U], ['--embed-subs', '--write-subs', U],
        ['--embed-subs', '--write-auto-subs', U], ['--embed-subs', '--compat-options', 'no-keep-subs', U],
        ['--all-subs', U], ['--all-subs', '--embed-subs', U], ['--all-subs', '--write-auto-subs', U],
        ['--sub-langs', 'en.*, ja ,', '--sub-langs', '-live_chat', U],
        ['--print', 'title', '--print', 'after_move:filepath', '-O', 'playlist:%(id)s', U],
        ['--print', 'video:%(id)s', '-O', 'pre_process:id', U], ['--print', 'bad:x', U],
        ['--print', 'pre_process,video:x', U], ['--print', '%(title', U],
        ['--print-to-file', 'title', 'out.txt', U], ['--print-to-file', 'playlist:id', 'pl.txt', U],
        ['--print-to-file', '%(x', 'f', U], ['--print', 'id', '--simulate', U], ['--print', 'id', '--no-simulate', U],
        ['--print', 'after_move:filepath', U], ['--print', 'post_process:filepath', U],
        ['--progress-template', 'download:%(progress._percent_str)s', U],
        ['--progress-template', 'download-title:%(info.id)s', '--progress-template', 'postprocess:x', U],
        ['--progress-template', 'bad:x', U], ['--progress-template', '%(x', U],
        ['--add-headers', 'X-A:1', '--add-headers', 'x-b: two', U], ['--add-headers', 'nocolon', U],
        ['--add-headers', 'A,B:1', U],
        ['--user-agent', 'UA', '--add-headers', 'User-Agent:Other', U],
        ['--add-headers', 'user-agent:Other', '--user-agent', 'UA', U],
        ['--referer', 'https://r', U],
        ['--retry-sleep', '10', U], ['--retry-sleep', 'fragment:exp=1:20', U],
        ['--retry-sleep', 'linear=1::2', U], ['--retry-sleep', 'http,fragment:2:8:3', U],
        ['--retry-sleep', 'exp=2', U], ['--retry-sleep', 'extractor:', U], ['--retry-sleep', 'bad=x', U],
        ['--retry-sleep', 'nope:1', U], ['--retry-sleep', 'file_access:linear=0.5', U],
        ['--retries', 'inf', U], ['--retries', '-1', U], ['--retries', 'x', U], ['--retries', '0', U],
        ['--fragment-retries', 'infinite', U], ['--extractor-retries', 'inf', U],
        ['--file-access-retries', '1.5', U],
        ['--limit-rate', '0', U], ['--limit-rate', 'x', U], ['--limit-rate', '1.5k', U], ['--limit-rate', '10MiB', U],
        ['--buffer-size', '0', U], ['--min-filesize', '0', U], ['--max-filesize', '1g', U],
        ['--http-chunk-size', '1e', U],
        ['--downloader', 'aria2c', U], ['--downloader', 'dash,m3u8:native', '--downloader', 'ffmpeg', U],
        ['--downloader', 'nope', U], ['--downloader', 'http:nope', U], ['--downloader', 'NATIVE', U],
        ['--downloader-args', 'aria2c:-x 4', U], ['--downloader-args', '-x 4', U],
        ['--downloader-args', '-x 4', '--downloader', 'aria2c', U],
        ['--downloader-args', 'ffmpeg_i1:-ss 1 "a b"', U], ['--downloader-args', 'bad:"x', U],
        ['--postprocessor-args', '-ac 1', U], ['--ppa', 'Merger+ffmpeg_i1:-v quiet', '--ppa', 'ffmpeg:-y', U],
        ['--ppa', 'default:-x', '--ppa', '-y', U], ['--ppa', 'a:"unterminated', U],
        ['--extractor-args', 'youtube:player_client=android,web;lang=en', U],
        ['--extractor-args', 'Generic: Impersonate ; key=a\\,b', '--extractor-args', 'vimeo:x=1', U],
        ['--extractor-args', 'nocolon', U],
        ['--parse-metadata', 'title:%(artist)s - %(title)s', U],
        ['--parse-metadata', 'post_process:%(id)s:%(meta_x)s', U],
        ['--parse-metadata', 'nocolon', U], ['--parse-metadata', 'title:(?P<x', U],
        ['--replace-in-metadata', 'title,uploader', '\\s+', ' ', U],
        ['--replace-in-metadata', 'video:title', 'a', 'b', U], ['--replace-in-metadata', 'title', '(', 'x', U],
        ['--metadata-from-title', '%(artist)s - %(title)s', '--parse-metadata', 'id:%(x)s', U],
        ['--exec', 'echo {}', '--exec', 'before_dl:echo x', U], ['--exec', 'echo', '--no-exec', U],
        ['--exec-before-download', 'echo a', U], ['--exec-before-download', 'echo a', '--exec', 'before_dl:echo b', U],
        ['--exec', 'playlist:echo %(title)q', U], ['--exec', 'echo %(x', U],
        ['--remove-chapters', 'Intro', '--remove-chapters', '*1:00-1:30,2:00-inf', U],
        ['--remove-chapters', '*-1:00', U], ['--remove-chapters', '*1:00', U], ['--remove-chapters', '(', U],
        ['--remove-chapters', '*-5--1', U],
        ['--download-sections', '*10:15-inf', '--download-sections', 'intro', U],
        ['--download-sections', '*from-url', U], ['--download-sections', '*-5--1', U],
        ['--download-sections', '*0-1,2-3', U], ['--download-sections', '*-5-', U],
        ['--download-sections', '*inf-', U], ['--download-sections', '*1--inf', U],
        ['--use-postprocessor', 'MyPP:when=after_move;key=val', '--use-postprocessor', 'Other', U],
        ['--sponsorblock-mark', 'all,-preview', '--sponsorblock-remove', 'sponsor', U],
        ['--sponsorblock-mark', 'default', U], ['--sponsorblock-remove', 'default', U],
        ['--sponsorblock-remove', 'poi_highlight', U], ['--sponsorblock-mark', 'nope', U],
        ['--sponsorblock-mark', 'sponsor', '--no-sponsorblock', U],
        ['--sponsorblock-remove', 'all', '--remove-chapters', 'x', '--force-keyframes-at-cuts', U],
        ['--sponsorblock-mark', 'sponsor', '--no-embed-chapters', U],
        ['--embed-metadata', U], ['--embed-metadata', '--no-embed-info-json', U], ['--embed-chapters', U],
        ['--embed-info-json', U], ['-x', U], ['-x', '-k', U], ['-x', '-f', 'b', U],
        ['-x', '--audio-format', 'm4a>aac/opus', U], ['-x', '--audio-format', 'nope', U],
        ['--audio-quality', '0', U], ['--audio-quality', '-1', U], ['--audio-quality', 'x', U],
        ['--audio-quality', '10.5', U], ['--audio-quality', '320k', U],
        ['--remux-video', 'mkv', '--recode-video', 'mp4', U], ['--remux-video', 'nope', U],
        ['--recode-video', 'aac>mp3/nope', U], ['--merge-output-format', 'mp4/nope', U],
        ['--merge-output-format', 'MKV', U], ['--convert-subs', 'none', U], ['--convert-subs', 'txt', U],
        ['--convert-thumbnails', 'none', U], ['--convert-thumbnails', 'bmp', U],
        ['--split-chapters', U], ['--split-chapters', '--force-keyframes-at-cuts', U], ['--xattrs', U],
        ['--concat-playlist', 'always', U], ['--concat-playlist', 'never', U],
        ['--allow-unplayable-formats', '--embed-metadata', '-x', '--xattrs', '--fixup', 'warn', U],
        ['--allow-unplayable-formats', '--remux-video', 'mkv', '--sponsorblock-remove', 'all', U],
        ['--allow-unplayable-formats', '--fixup', 'never', U],
        ['--playlist-reverse', '--playlist-random', U], ['--playlist-reverse', '--lazy-playlist', U],
        ['--playlist-random', '--lazy-playlist', U],
        ['--date', '20200101', '--dateafter', '20190101', U], ['--datebefore', '20200101', '--dateafter', '20190101', U],
        ['--datebefore', '20190101', '--dateafter', '20200101', U], ['--date', 'nope', U],
        ['--date', '20201340', U], ['--dateafter', '2020-01-01', U],
        ['--id', U], ['--id', '-o', 'x', U], ['-f', 'best', U], ['-f', 'mp4', U],
        ['--force-overwrites', U], ['--force-overwrites', '--continue', U],
        ['--write-comments', U], ['--write-comments', '-j', U], ['--write-comments', '-J', U],
        ['--write-comments', '--print-json', U], ['--write-comments', '--no-write-info-json', U],
        ['--write-comments', '--embed-info-json', U],
        ['-u', 'me', '-p', 'pw', U], ['-p', 'pw', U], ['-n', '-u', 'me', '-p', 'x', U], ['-n', '--netrc-cmd', 'x', U],
        ['--ap-password', 'x', U], ['--ap-mso', 'Nope', '--ap-username', 'u', '--ap-password', 'p', U],
        ['--autonumber-size', '0', U], ['--autonumber-start', '-1', U], ['-N', '0', U],
        ['--playlist-start', '0', U], ['--playlist-start', '5', '--playlist-end', '2', U],
        ['--playlist-start', '5', '--playlist-end', '-1', U], ['--sleep-interval', '-1', U],
        ['--max-sleep-interval', '5', U], ['--sleep-interval', '5', '--max-sleep-interval', '2', U],
        ['--sleep-requests', '-0.5', U], ['--sleep-subtitles', '-1', U],
        ['--wait-for-video', '30', U], ['--wait-for-video', '1:00-2:30', U], ['--wait-for-video', '60-30', U],
        ['--wait-for-video', 'x', U], ['--wait-for-video', '10-', U], ['--wait-for-video', '5m', U],
        ['-S', 'res:720', '-S', '+br', U], ['-S', 'bad field!', U], ['-S', 'res~', U], ['--format-sort-reset', '-S', 'x', U],
        ['--playlist-items', '1-3,5', U], ['--playlist-items', 'x', U], ['--playlist-items', '::2', U],
        ['--playlist-items', '3:1:0', U], ['--playlist-items', '-1--3', U],
        ['--xff', 'default', U], ['--xff', 'never', U], ['--xff', 'US', U], ['--xff', '1.2.3.0/24', U],
        ['--xff', 'ZZ', U], ['--xff', 'Never', U],
        ['--cookies-from-browser', 'chrome', U], ['--cookies-from-browser', 'Firefox:/p/profile', U],
        ['--cookies-from-browser', 'chrome+kwallet6', U], ['--cookies-from-browser', 'chromium::c', U],
        ['--cookies-from-browser', 'netscape', U], ['--cookies-from-browser', 'chrome+bad', U],
        ['--cookies-from-browser', ':x', U], ['--cookies-from-browser', 'edge : prof :: cont', U],
        ['--impersonate', 'Safari', U], ['--impersonate', ':windows', U], ['--impersonate', 'a-b-c', U],
        ['--impersonate', '', U],
        ['--match-filters', 'like_count>?100', '--match-filters', '!is_live', U], ['--no-match-filters', U],
        ['--break-match-filters', 'duration<60', U], ['--match-filters', 'a', '--no-match-filters', U],
        ['--download-archive', '$HOME/a.txt', U], ['--ffmpeg-location', '~/ffmpeg', U],
        ['--no-download-archive', U], ['--quiet', '--verbose', U], ['-q', '-j', U], ['-j', U], ['-J', U],
        ['-s', U], ['--no-simulate', '-j', U], ['--get-url', U], ['--get-title', '--get-id', U], ['-g', U], ['-e', U],
        ['--get-duration', U], ['--get-filename', U], ['--get-format', U], ['--get-thumbnail', U],
        ['--get-description', U], ['--dump-single-json', '--flat-playlist', U], ['--flat-playlist', U],
        ['--print', 'playlist:id', U], ['--print-to-file', 'playlist:id', 'f', U],
        ['--write-info-json', U], ['--write-info-json', '--no-clean-info-json', U],
        ['--write-info-json', '--no-write-playlist-metafiles', U], ['--write-info-json', '-o', 'pl_infojson:', U],
        ['--concat-playlist', 'always', '--flat-playlist', U], ['--exec', 'playlist:echo', U],
        ['--no-progress', U], ['-q', '--progress', U], ['--progress', U],
        ['--compat-options', 'allow-unsafe-ext', U], ['--update-to', 'nightly', U], ['-U', U],
        ['--no-update', U], ['--load-info-json', 'x.json'], ['--list-extractors'], ['--rm-cache-dir'],
        ['-a', '-', U], ['--batch-file', '-', '--no-batch-file', U],
        [U, '--', 'https://example.com/2', '-x'], ['a', 'b', '  c  '],
        ['--abort-on-error', U], ['--no-abort-on-error', U], ['-i', U],
        ['--no-colors', '--color', 'stdout:always', U], ['--color', 'always', '--no-colors', U],
        ['-4', '-6', U], ['--source-address', '1.2.3.4', '-4', U],
        ['--no-geo-bypass', '--geo-bypass', U],
        ['--no-wait-for-video', U], ['--use-extractors', '', U],
        ['-h', U], ['--help'], ['--version'],
    ]
    yield from more


def main_():
    out = []
    seen = set()
    for argv in cases():
        key = json.dumps(argv)
        if key in seen:
            continue
        seen.add(key)
        stdin = 'https://example.com/a\n# comment\n  https://example.com/b  \n' if '-a' in argv or '--batch-file' in argv else ''
        out.append({'argv': argv, **run(argv, stdin)})
    base = next(c for c in out if c['argv'] == ['https://example.com/v'])
    for c in out:
        if 'opts' in c and c is not base:
            diff = {k: v for k, v in c['opts'].items() if base['opts'].get(k, '<missing>') != v}
            gone = [k for k in base['opts'] if k not in c['opts']]
            c['opts'] = diff
            if gone:
                c['removed'] = gone
    with open(OUT_FILE, 'w') as f:
        json.dump({'version': yt_dlp.version.__version__, 'home': os.environ.get('HOME'), 'cases': out}, f, indent=0, sort_keys=True)
        f.write('\n')
    print(len(out), 'cases')


if __name__ == '__main__':
    main_()
