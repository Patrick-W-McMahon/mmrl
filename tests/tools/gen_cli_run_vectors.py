"""Generates tests/fixtures/cli_run_vectors.json: what yt-dlp prints and
writes for each set of options when it downloads from the "localsite"
test site (tests/tools/ytdlp_plugins), so tests/cli_run_test.cpp can check
that mmrl does the same with tests/fixtures/cli_site/localsite.lua.

Run with the yt-dlp the vectors should match, from an empty directory:
    python -I gen_cli_run_vectors.py OUT.json
It serves the media files on 127.0.0.1:18765 while it runs.
"""
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

HERE = os.path.dirname(os.path.abspath(__file__))
PLUGINS = os.path.join(HERE, 'ytdlp_plugins')
V = 'http://localhost:18765/site/v/'
# Every media file says it was last changed then; --mtime gives files this time.
LAST_MODIFIED = 'Wed, 15 Mar 2023 10:00:00 GMT'
# File times before this are ones --mtime gave, and are checked; later ones are the time of the run.
OLD = 1600000000 + 100000000
PL = 'http://localhost:18765/site/pl/'
# The members' part of the site, where videos need signing in.
M = 'http://127.0.0.1:18765/members/'
# /login's answer to each form: "code" asks for the two-factor code.
LOGINS = {'username=alice&password=s3cret': 'ok', 'username=tfa&password=s3cret': 'code',
          'username=tfa&password=s3cret&code=123456': 'ok'}


def media(name):
    """The bytes of a media file, as cli_run_test.cpp makes them."""
    s = sum(name.encode())
    size = 2000 + s * 37 % 6000
    if name.startswith('big'):  # Larger than --test's 10241 bytes.
        size += 30000
    return bytes((i * 7 + s) & 255 for i in range(size))


FAILURES = {}  # Requests seen per /flaky/ path, for the case running now.
# The hls video's playlist: the first segment fails twice, the last always.
# The hlsn video's playlist: five segments, the second fails once (for -N).
PLAYLIST_N = '#EXTM3U\n#EXT-X-VERSION:3\n#EXT-X-TARGETDURATION:10\n#EXT-X-MEDIA-SEQUENCE:0\n#EXTINF:10.0,\n/media/n1.ts\n#EXTINF:10.0,\n/flaky/1/n2.ts\n#EXTINF:10.0,\n/media/n3.ts\n#EXTINF:10.0,\n/media/n4.ts\n#EXTINF:10.0,\n/media/n5.ts\n#EXT-X-ENDLIST\n'
# The hlsslow video's playlist: the second segment trickles the first time (for --throttled-rate).
PLAYLIST_DISC = '#EXTM3U\n#EXT-X-VERSION:3\n#EXT-X-TARGETDURATION:10\n#EXT-X-MEDIA-SEQUENCE:0\n#EXTINF:10.0,\n/media/d1.ts\n#EXT-X-DISCONTINUITY\n#EXTINF:10.0,\n/media/d2.ts\n#EXTINF:10.0,\n/media/d3.ts\n#EXT-X-ENDLIST\n'
PLAYLIST_SLOW = '#EXTM3U\n#EXT-X-VERSION:3\n#EXT-X-TARGETDURATION:10\n#EXT-X-MEDIA-SEQUENCE:0\n#EXTINF:10.0,\n/media/s1.ts\n#EXTINF:10.0,\n/slow/bigs2.ts\n#EXT-X-ENDLIST\n'
PLAYLIST = '#EXTM3U\n#EXT-X-VERSION:3\n#EXT-X-TARGETDURATION:10\n#EXT-X-MEDIA-SEQUENCE:0\n#EXTINF:10.0,\n/flaky/2/seg1.ts\n#EXTINF:10.0,\n/media/seg2.ts\n#EXTINF:10.0,\n/flaky/99/seg3.ts\n#EXT-X-ENDLIST\n'


class Handler(BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'

    def log_message(self, *args):
        pass

    def do_HEAD(self):
        self.do_GET(head=True)

    def do_POST(self):
        form = self.rfile.read(int(self.headers.get('Content-Length') or 0)).decode()
        body = (LOGINS.get(form, 'bad') if self.path == '/login' else '').encode()
        self.send_response(200 if self.path == '/login' else 404)
        if body == b'ok':
            self.send_header('Set-Cookie', f'session={form.split("&")[0][9:]}-token; Path=/')
        self.send_header('Content-Type', 'text/plain')
        self.send_header('Content-Length', str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self, head=False):
        name = self.path.rsplit('/', 1)[-1]
        if self.path in ('/hls/play.m3u8', '/hls/n.m3u8', '/hls/slow.m3u8', '/hls/disc.m3u8'):
            body = {'/hls/play.m3u8': PLAYLIST, '/hls/n.m3u8': PLAYLIST_N, '/hls/slow.m3u8': PLAYLIST_SLOW,
                    '/hls/disc.m3u8': PLAYLIST_DISC}[self.path].encode()
            self.send_response(200)
            self.send_header('Content-Type', 'application/vnd.apple.mpegurl')
            self.send_header('Content-Length', str(len(body)))
            self.end_headers()
            if not head:
                self.wfile.write(body)
            return
        if self.path == '/need':
            # Some of the request's headers, for --add-header, --referer and --user-agent.
            ua = self.headers.get('User-Agent', '-')
            body = '|'.join([self.headers.get('X-Need', '-'), self.headers.get('Referer', '-'),
                             self.headers.get('Accept-Language', '-'),
                             'browser' if ua.startswith('Mozilla/5.0 ') else ua]).encode()
            self.send_response(200)
            self.send_header('Content-Type', 'text/plain')
            self.send_header('Content-Length', str(len(body)))
            self.end_headers()
            if not head:
                self.wfile.write(body)
            return
        if self.path.startswith('/hdrmedia/'):
            # Served only with the format's header: X-Format for hd, the video's X-Video for sd.
            want = ('X-Format', 'f1') if name == 'hd.mp4' else ('X-Video', 'v1')
            if self.headers.get(want[0]) != want[1]:
                self.send_response(403)
                self.send_header('Content-Length', '0')
                self.end_headers()
                return
        if self.path.startswith('/count/'):
            # How many times this path was asked for in the case running now, for --wait-for-video.
            FAILURES[self.path] = FAILURES.get(self.path, 0) + 1
            body = str(FAILURES[self.path]).encode()
            self.send_response(200)
            self.send_header('Content-Type', 'text/plain')
            self.send_header('Content-Length', str(len(body)))
            self.end_headers()
            if not head:
                self.wfile.write(body)
            return
        m = re.match(r'/flaky/(\d+)/', self.path)
        if m:
            FAILURES[self.path] = FAILURES.get(self.path, 0) + 1
            if FAILURES[self.path] <= int(m.group(1)):
                self.send_response(503)
                self.send_header('Content-Length', '0')
                self.end_headers()
                return
        if self.path.startswith('/slow/') and not head:
            FAILURES[self.path] = FAILURES.get(self.path, 0) + 1
            if FAILURES[self.path] == 1:
                # The first request trickles 1 KiB every quarter second, until the client gives up.
                body = media(name)
                self.send_response(200)
                self.send_header('Content-Type', 'video/mp4')
                self.send_header('Content-Length', str(len(body)))
                self.send_header('Last-Modified', LAST_MODIFIED)
                self.end_headers()
                try:
                    for i in range(0, len(body), 1024):
                        self.wfile.write(body[i:i + 1024])
                        time.sleep(0.25)
                except (BrokenPipeError, ConnectionResetError):
                    pass
                self.close_connection = True
                return
        if not self.path.startswith(('/media/', '/subs/', '/img/', '/flaky/', '/slow/', '/hdrmedia/')) or name == 'none.mp4':
            self.send_response(404)
            self.send_header('Content-Length', '0')
            self.end_headers()
            return
        body = media(name)
        start, end = 0, len(body) - 1
        m = re.match(r'bytes=(\d+)-(\d*)', self.headers.get('Range', ''))
        if m:
            start = int(m.group(1))
            if m.group(2):
                end = min(end, int(m.group(2)))
            self.send_response(206)
            self.send_header('Content-Range', f'bytes {start}-{end}/{len(body)}')
        else:
            self.send_response(200)
        self.send_header('Content-Type', 'video/webm' if name.endswith('.webm') else 'video/mp4')
        self.send_header('Content-Length', str(end - start + 1))
        self.send_header('Last-Modified', LAST_MODIFIED)
        self.end_headers()
        if not head:
            self.wfile.write(body[start:end + 1])


# Each case: the options, then files to put in the directory first
# ("@media:NAME" is that media file's bytes, "@file:PATH" the bytes of
# tests/fixtures/PATH, and a name may hold folders).
FIXTURES = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'fixtures')
FF = '@file:browser/ff17/cookies.sqlite'
FF_CONTAINERS = '@file:browser/ff17/containers.json'
COOKIES = ('# Netscape HTTP Cookie File\n'
           'foo\tbar\n'
           '127.0.0.1\tFALSE\t/\tFALSE\t0\tsid\tabc\n'
           '#HttpOnly_.example.com\tTRUE\t/\tTRUE\t2000000000\th\t1\n'
           '.example.com\tTRUE\t/old\tFALSE\t1000\tgone\tx\n')

# Cookies for the members' part of the site: q is quoted in the cookies field, and m is for other paths.
MCOOKIES = ('# Netscape HTTP Cookie File\n'
            '127.0.0.1\tFALSE\t/media\tFALSE\t2000000000\tq\ta b"c\n'
            '127.0.0.1\tFALSE\t/members\tFALSE\t0\tm\t1\n')

CASES = [
    ([V + 'a'], {}),
    # --rm-cache-dir: needs no URL; refused for a folder whose name doesn't look like a cache.
    (['--rm-cache-dir', '--cache-dir', 'my-cache'], {'my-cache/a/b.json': '{}'}),
    (['--rm-cache-dir', '--cache-dir', 'my-cache'], {}),
    (['--rm-cache-dir', '--no-cache-dir'], {}),
    (['-q', '--rm-cache-dir', '--cache-dir', 'tmp-c'], {'tmp-c/x.json': '{}'}),
    (['--rm-cache-dir', '--cache-dir', 'my-cache', '-s', V + 'a'], {'my-cache/x.json': '{}'}),
    # --cookies: read when first needed, written back when the run ends.
    (['--cookies', 'c.txt', '-s', V + 'a'], {'c.txt': COOKIES}),
    (['--cookies', 'new.txt', '-s', V + 'a'], {}),
    (['--cookies', 'c.txt', '-s', V + 'a'], {'c.txt': 'not a cookie file\n'}),
    (['--cookies', 'c.txt', '-s', V + 'a'], {'c.txt': '[{"name": "a"}]\n'}),
    # Signing in.
    (['-u', 'alice', '-p', 's3cret', M + 'm1'], {}),
    (['-u', 'alice', '-p', 's3cret', M + 'm1', M + 'm2'], {}),
    (['-u', 'alice', '-p', 'wrong', M + 'm1', M + 'm2'], {}),
    ([M + 'm1'], {}),
    (['-u', 'alice', '-p', 's3cret', V + 'a'], {}),
    (['-u', 'tfa', '-p', 's3cret', '-2', '123456', M + 'm1'], {}),
    (['-u', 'tfa', '-p', 's3cret', '-2', '000000', M + 'm1'], {}),
    (['-u', 'alice', '-p', 's3cret', M + 'locked'], {}),
    (['-u', 'alice', '-p', 's3cret', '--video-password', 'nope', M + 'locked'], {}),
    (['-u', 'alice', '-p', 's3cret', '--video-password', 'opensesame', M + 'locked'], {}),
    (['--netrc', '--netrc-location', '.', M + 'm1'], {'.netrc': 'machine localmembers login alice password s3cret\n'}),
    (['--netrc', '--netrc-location', 'nf', M + 'm1'], {'nf': 'default login alice password s3cret\n'}),
    (['--netrc', '--netrc-location', 'nf', M + 'm1'], {'nf': 'machine other login bob password x\n'}),
    (['--netrc', '--netrc-location', 'nf', M + 'm1'], {'nf': 'machine\n'}),
    (['--netrc', '--netrc-location', 'nope', M + 'm1'], {}),
    (['--netrc-cmd', 'echo machine {} login alice password s3cret', M + 'm1'], {}),
    (['--netrc-cmd', 'exit 3', M + 'm1'], {}),
    # The sign-in's cookie goes with each format, and back to the --cookies file.
    (['-j', '-u', 'alice', '-p', 's3cret', M + 'm1'], {}),
    (['-j', '--cookies', 'c.txt', '-u', 'tfa', '-p', 's3cret', '-2', '123456', M + 'm1'], {'c.txt': MCOOKIES}),
    (['--cookies', 'c.txt', '-u', 'alice', '-p', 's3cret', '--no-progress', M + 'm1'], {'c.txt': MCOOKIES}),
    (['--cookies', 'c.txt', '-j', V + 'a'], {'c.txt': MCOOKIES}),
    (['--cookies', 'c.txt', '--print', '%(cookies)s', '-s', '-u', 'alice', '-p', 's3cret', M + 'm1'], {'c.txt': COOKIES}),
    # Cookies from the browser (milestone 8e): a Firefox profile folder, its containers, and a --cookies file too.
    (['--cookies-from-browser', 'firefox:./ff', '-s', V + 'a'], {'ff/cookies.sqlite': FF}),
    (['--cookies-from-browser', 'firefox:./ff', '--print', '%(cookies)s', '-s', V + 'a'], {'ff/cookies.sqlite': FF}),
    (['--cookies-from-browser', 'firefox:./ff::Shopping', '--cookies', 'out.txt', '-s', V + 'a'],
     {'ff/cookies.sqlite': FF, 'ff/containers.json': FF_CONTAINERS}),
    (['--cookies-from-browser', 'Firefox:./ff::none', '--print', '%(cookies)s', '-s', V + 'a'], {'ff/cookies.sqlite': FF}),
    (['--cookies-from-browser', 'firefox:./ff::Nope', '-s', V + 'a'], {'ff/cookies.sqlite': FF, 'ff/containers.json': FF_CONTAINERS}),
    (['--cookies-from-browser', 'firefox:./ff::Work', '-s', V + 'a'], {'ff/cookies.sqlite': FF}),
    (['--cookies-from-browser', 'firefox:./nope', '-s', V + 'a'], {}),
    (['--cookies-from-browser', 'firefox:./p', '-s', V + 'a'], {'p/Profiles/abc.default/cookies.sqlite': '@file:browser/ff15/Profiles/abc.default/cookies.sqlite'}),
    (['--cookies-from-browser', 'firefox:./ff', '--cookies', 'c.txt', '--print', '%(cookies)s', '-s', V + 'a'],
     {'ff/cookies.sqlite': FF, 'c.txt': COOKIES}),
    (['--cookies-from-browser', 'firefox:./ff', '-s', V + 'a'], {'ff/cookies.sqlite': 'not a database'}),
    # Request headers (milestone 8d): the video's and a format's own, the defaults, and the options.
    (['-j', V + 'hdr'], {}),
    (['--no-progress', V + 'hdr'], {}),
    (['--no-progress', '-f', 'sd', V + 'hdr'], {}),
    (['--write-info-json', '--skip-download', V + 'hdr'], {}),
    (['--print', 'title', V + 'needhdr'], {}),
    (['--add-header', 'X-Need:yes', '--referer', 'http://localhost:18765/ref', '--print', 'title', V + 'needhdr'], {}),
    (['--user-agent', 'Tester/1.0', '--add-header', 'accept-language: fr', '-j', V + 'needhdr'], {}),
    (['--no-progress', V + 'a'], {}),
    (['--newline', V + 'a'], {}),
    (['-q', V + 'a'], {}),
    (['-s', V + 'a'], {}),
    (['--print', 'title', '--print', 'id', '--print', 'duration_string', V + 'a'], {}),
    (['-O', '%(title)s|%(upload_date)s|%(view_count)d', V + 'a'], {}),
    (['--print', 'id,title', '--print', '{id,title}', '--print', 'title=', V + 'a'], {}),
    (['--get-title', '--get-id', '--get-url', '--get-duration', '--get-filename', '--get-format', V + 'a'], {}),
    (['-o', '%(id)s.%(ext)s', V + 'a'], {}),
    (['-P', 'sub', V + 'a'], {}),
    ([V + 'a'], {'Video a [a].mp4': '@media:a.mp4'}),
    (['--sleep-interval', '0.01', V + 'a'], {}),
    (['-j', V + 'a'], {}),
    (['-J', V + 'a'], {}),
    (['--print', 'after_move:filepath', '--print', 'post_process:%(filepath)s', V + 'a'], {}),
    (['--age-limit', '10', V + 'adult'], {}),
    (['-f', 'hd', V + 'multi'], {}),
    (['-f', 'best[ext=mp4]', V + 'multi'], {}),
    (['-f', 'nothing', V + 'multi'], {}),
    (['-f', 'nothing', '--ignore-no-formats-error', V + 'multi'], {}),
    (['-o', 'fixed.mp4', V + 'a', V + 'b'], {}),
    ([V + 'a', V + 'b'], {}),
    ([V + 'broken'], {}),
    (['--abort-on-error', V + 'broken', V + 'a'], {}),
    ([PL + 'one'], {}),
    (['-I', '2', PL + 'one'], {}),
    (['-I', '::-1', PL + 'one'], {}),
    (['-I', '1,3', PL + 'one'], {}),
    (['-I', '-1:', PL + 'one'], {}),
    (['--playlist-reverse', PL + 'one'], {}),
    (['--playlist-start', '2', '--playlist-end', '3', PL + 'one'], {}),
    (['--playlist-start', '2', '-I', '1', PL + 'one'], {}),
    (['--max-downloads', '2', PL + 'one'], {}),
    (['--max-downloads', '1', '--break-per-input', PL + 'one', V + 'c'], {}),
    (['--match-filters', 'id!=b', PL + 'one'], {}),
    # yt-dlp keeps several match filters in a set, so its message lists them in no fixed order.
    (['--match-filters', 'id=a', '--match-filters', 'id=a', PL + 'one'], {}),
    (['-q', '--print', 'id', '--match-filters', 'id=a', '--match-filters', 'id=c', PL + 'one'], {}),
    (['-f', 'nothing', '--ignore-no-formats-error', '-s', '--print', 'title', V + 'multi'], {}),
    (['--lazy-playlist', '--playlist-reverse', '-s', PL + 'one'], {}),
    (['--break-match-filters', 'id!=b', PL + 'one'], {}),
    (['--match-filters', 'title*=Video', '--match-filters', 'view_count>975', PL + 'one'], {}),
    (['--reject-title', 'Video b', PL + 'one'], {}),
    (['--match-title', 'video [AC]', PL + 'one'], {}),
    (['--datebefore', '20230320', PL + 'one'], {}),
    (['--dateafter', '20230320', PL + 'one'], {}),
    (['--min-views', '980', PL + 'one'], {}),
    (['--max-views', '980', PL + 'one'], {}),
    (['--download-archive', 'arch.txt', PL + 'one'], {'arch.txt': 'localsite b\n'}),
    (['--download-archive', 'arch.txt', '--break-on-existing', PL + 'one'], {'arch.txt': 'localsite b\n'}),
    (['--download-archive', 'arch.txt', '-s', PL + 'one'], {}),
    (['--download-archive', 'arch.txt', '-s', '--force-write-archive', PL + 'one'], {}),
    (['--flat-playlist', PL + 'one'], {}),
    (['--flat-playlist', '--print', 'url', '--print', 'title', PL + 'one'], {}),
    (['--flat-playlist', '-J', PL + 'one'], {}),
    (['--print', 'playlist:%(title)s %(playlist_count)s', '-s', PL + 'one'], {}),
    (['-o', '%(playlist_index)s-%(playlist_autonumber)s-%(n_entries)s-%(title)s.%(ext)s', PL + 'one'], {}),
    (['-o', '%(autonumber)s %(video_autonumber)s.%(ext)s', '--autonumber-start', '5', PL + 'one'], {}),
    (['--print-to-file', '%(title)s', 'out.txt', '-s', PL + 'one'], {}),
    ([PL + 'two'], {}),
    (['-I', '3:', PL + 'two'], {}),
    (['--lazy-playlist', '-s', PL + 'two'], {}),
    ([PL + 'mixed'], {}),
    (['--abort-on-error', PL + 'mixed'], {}),
    (['--skip-playlist-after-errors', '1', PL + 'mixed'], {}),
    (['-s', '--parse-metadata', 'title:(?P<artist>.+)', '--print', 'artist', V + 'a'], {}),
    (['-s', '--replace-in-metadata', 'title', 'Video', 'Clip', '--print', 'title', V + 'a'], {}),
    # Listing (7c).
    (['-F', V + 'multi'], {}),
    (['-F', V + 'rich'], {}),
    (['--list-formats-old', '-F', V + 'rich'], {}),
    (['--compat-options', 'list-formats', '-F', V + 'multi'], {}),
    (['--list-thumbnails', '--list-subs', V + 'rich'], {}),
    (['--list-thumbnails', '--list-subs', V + 'a'], {}),
    (['-F', '--print', 'title', PL + 'one'], {}),
    (['--list-thumbnails', PL + 'one'], {}),
    (['--list-thumbnails', '--no-write-playlist-metafiles', PL + 'one'], {}),
    (['-F', '-s', '--print', 'format_id', V + 'multi'], {}),
    (['-F', '-f', 'nothing', V + 'multi'], {}),
    (['-F', '--match-filters', 'id=b', V + 'a'], {}),
    (['-j', V + 'rich'], {}),
    # Playlist files.
    (['--write-info-json', '--write-description', '--write-thumbnail', '-o', '%(id)s.%(ext)s', PL + 'one'], {}),
    (['--write-info-json', '--no-write-playlist-metafiles', '-o', '%(id)s.%(ext)s', PL + 'one'], {}),
    (['--write-info-json', '-o', '%(id)s.%(ext)s', '-o', 'pl_infojson:pl/%(playlist_id)s-%(n_entries)s', '-I', '2',
      PL + 'one'], {}),
    (['--write-info-json', '--no-clean-info-json', '--flat-playlist', '-o', 'infojson:', PL + 'one'], {}),
    (['--write-info-json', '-s', PL + 'one'], {}),
    (['--write-info-json', '--no-overwrites', '-o', '%(id)s.%(ext)s', '-o', 'infojson:', '--skip-download', PL + 'one'],
     {'PLone.info.json': '{}'}),
    # --concat-playlist. Joining several files needs real media; tests/pp_test.cpp covers that.
    (['--concat-playlist', 'always', '-o', '%(id)s.%(ext)s', '-I', '1', PL + 'one'], {}),
    (['--concat-playlist', 'always', '-o', '%(id)s.%(ext)s', '-o', 'pl_video:joined/%(playlist_id)s-%(playlist_count)s.%(ext)s',
      '-I', '2', PL + 'one'], {}),
    (['--concat-playlist', 'always', '-o', '%(id)s.%(ext)s', '-I', '1', '--exec', 'playlist:echo %(requested_downloads.0.filepath)q',
      PL + 'one'], {}),
    (['--concat-playlist', 'always', '-s', PL + 'one'], {}),
    (['--concat-playlist', 'always', '--skip-download', '-I', '1', PL + 'one'], {}),
    (['--concat-playlist', 'multi_video', '-o', '%(id)s.%(ext)s', '-I', '1', PL + 'one'], {}),
    (['--concat-playlist', 'never', '-o', '%(id)s.%(ext)s', '-I', '1', PL + 'one'], {}),
    (['--concat-playlist', 'always', '-i', '-o', '%(id)s.%(ext)s', PL + 'mixed'], {}),
    (['--concat-playlist', 'always', '-i', '-o', '%(id)s.%(ext)s', '--exec', 'playlist:echo done', PL + 'mixed'], {}),
    (['--concat-playlist', 'always', '-o', '%(id)s.%(ext)s', PL + 'mixed'], {}),
    # --exec. %(...)q stays off values with spaces and off absolute paths, which Windows quotes another way.
    (['--exec', 'echo %(id)q', V + 'a'], {}),
    (['--exec', 'echo %(title)s', V + 'a'], {}),
    (['--exec', 'echo %(nope|a b)q', V + 'a'], {}),
    (['--exec', 'echo %(nope)q', '--output-na-placeholder', 'x y', V + 'a'], {}),
    (['--compat-options', 'allow-unsafe-exec-expansion', '--exec', 'echo %(id)s', V + 'a'], {}),
    (['--exec', 'before_dl:echo', '--exec', 'before_dl:echo [{}]', '-o', '%(id)s.%(ext)s', V + 'a'], {}),
    (['--exec', 'pre_process:echo pre', '--exec', 'after_filter:echo %(id)q', '--exec', 'video:echo %(ext)q',
      '--exec', 'after_video:echo done', V + 'a'], {}),
    (['--exec', 'video:echo %(id)q', '--exec', 'echo moved', '-s', V + 'a'], {}),
    (['--exec', 'playlist:echo %(id)q', '--exec', 'echo %(id)q', PL + 'one'], {}),
    (['--exec', 'exit %(nope|3)d', V + 'a'], {}),
    (['--exec', 'pre_process:exit 3', V + 'a'], {}),
    (['--exec', 'before_dl:exit %(nope|4)d', '--exec', 'echo %(id)q', V + 'a'], {}),
    (['--exec', 'after_video:exit 5', V + 'a', V + 'b'], {}),
    (['--exec', 'pre_process:exit 3', '-i', V + 'a'], {}),
    (['--exec', 'exit %(nope|3)d', '-i', V + 'a', V + 'b'], {}),
    (['--exec', 'post_process:exit %(nope|6)d', '--exec', 'echo %(id)q', V + 'a'], {}),
    (['--exec', 'exit %(nope|3)d', '--abort-on-error', V + 'a', V + 'b'], {}),
    # The remaining downloader options (7d).
    (['--trim-filenames', '5', V + 'a'], {}),
    (['--trim-filenames', '3', '--write-info-json', '-o', '%(title)s.x.%(ext)s', V + 'a'], {}),
    (['--trim-filenames', '2', '-P', 'sub', '--print', 'filename', V + 'a'], {}),
    (['--trim-filenames', '4', '-o', '%(id)s', V + 'a'], {}),
    (['--mtime', V + 'a'], {}),
    (['--mtime', '--print', 'after_move:filetime', '--write-info-json', V + 'a'], {}),
    (['--no-mtime', V + 'a'], {}),
    (['--compat-options', 'mtime-by-default', '-f', 'hd', V + 'multi'], {}),
    (['--mtime', PL + 'one'], {}),
    (['--write-subs', '--sub-langs', 'all', '--sleep-subtitles', '0.01', '--skip-download', V + 'rich'], {}),
    (['--write-subs', '--write-all-thumbnails', '--mtime', '--skip-download', '-o', '%(id)s.%(ext)s', V + 'rich'], {}),
    (['--write-subs', '--sub-langs', 'fr', '--skip-download', V + 'rich'], {'Video rich [rich].fr.vtt.part': '0123456789' * 10}),
    # Retries: the server fails the first requests.
    ([V + 'flaky'], {}),
    (['--retry-sleep', '0.01', V + 'flaky'], {}),
    (['--retry-sleep', 'http:linear=0.01::0.01', '-R', '5', V + 'flaky'], {}),
    # The first request trickles: the download stops after 3 seconds below the limit and the video is found again.
    # --no-continue, so that the second try doesn't resume at a byte that depends on timing.
    (['--throttled-rate', '100K', '--no-continue', V + 'slow'], {}),
    (['--no-progress', '--throttled-rate', '100K', '--no-continue', V + 'slow'], {}),
    # Without --no-continue: yt-dlp would add the second try to the first one's part file (see the roadmap).
    (['--fixup', 'never', '--throttled-rate', '100K', V + 'hlsslow'], {}),
    (['--fixup', 'never', V + 'hlsdisc'], {}),
    (['--simulate', '--print', '%(format_index)s %(format_id)s', V + 'hlsdisc'], {}),
    # An HLS download that stays MPEG-TS needs no fixup; --fixup warn shows whether one is asked for.
    (['--hls-use-mpegts', '--fixup', 'warn', V + 'hlsn'], {}),
    (['--no-hls-use-mpegts', '--fixup', 'warn', V + 'hlsn'], {}),
    # Options that change only how output is written, or nothing visible.
    (['--id', V + 'a'], {}),
    (['--console-title', V + 'a'], {}),
    (['--encoding', 'utf-8', V + 'a'], {}),
    (['--bidi-workaround', '-s', V + 'a'], {}),
    (['--buffer-size', '16K', '--no-resize-buffer', V + 'a'], {}),
    # Colors: the standard streams here aren't terminals, so only always and no_color show anything.
    (['--no-colors', V + 'a'], {}),
    (['--color', 'always', V + 'a'], {}),
    (['--color', 'always', '--newline', V + 'hlsn', '--fixup', 'never'], {}),
    (['--color', 'stderr:always', '-f', 'nothing', V + 'multi'], {}),
    (['--color', 'always', '-f', 'nothing', '--ignore-no-formats-error', V + 'multi'], {}),
    (['--color', 'stdout:always', '-C', '-s', PL + 'one'], {}),
    (['--color', 'always', '--download-archive', 'arch.txt', PL + 'one'], {'arch.txt': 'localsite b\n'}),
    (['--color', 'no_color', '-F', V + 'multi'], {}),
    (['--color', 'always', '-F', V + 'multi'], {}),
    (['--color', 'always', '-F', '--list-thumbnails', '--list-subs', V + 'rich'], {}),
    (['--color', 'always', '--list-formats-old', '-F', '--list-thumbnails', V + 'rich'], {}),
    (['--color', 'always', '--encoding', 'ascii', '-F', V + 'multi'], {}),
    (['--color', 'always', '-q', '--print', 'id', '-f', 'nothing', V + 'multi'], {}),
    (['--color', 'always', '--playlist-reverse', '--lazy-playlist', '-s', PL + 'one'], {}),
    (['--color', 'always', '--no-warnings', '--playlist-reverse', '--lazy-playlist', '-s', PL + 'one'], {}),
    (['--id', '-o', '%(title)s.%(ext)s', '-s', V + 'a'], {}),
    # --encoding: what the encoding can't write is left out.
    # --wait-for-video: soon and past are upcoming the first time they are extracted.
    (['--wait-for-video', '1', '--no-progress', V + 'soon'], {}),
    (['--wait-for-video', '1', V + 'soon'], {}),
    (['--wait-for-video', '1', '--no-progress', V + 'past'], {}),
    (['--wait-for-video', '1', V + 'a'], {}),
    (['--wait-for-video', '1', '--no-progress', '--color', 'always', V + 'soon'], {}),
    (['--ignore-no-formats-error', V + 'soon'], {}),
    (['--ignore-no-formats-error', '-s', '--print', 'title', V + 'soon'], {}),
    (['--encoding', 'ascii', '-F', V + 'multi'], {}),
    (['--encoding', 'latin-1', '-F', V + 'multi'], {}),
    (['--encoding', 'US-ASCII', '-s', '--print', 'caf\u00e9 \u2248 %(id)s', V + 'a'], {}),
    (['--retry-sleep', 'exp=0.01:0.02', '-R', '2', V + 'down'], {}),
    (['-R', '0', V + 'down'], {}),
    (['-R', '1', '--retry-sleep', 'fragment:0.01', V + 'down'], {}),
    (['--fixup', 'never', '--fragment-retries', '2', '--retry-sleep', 'fragment:0.01', V + 'hls'], {}),
    (['--fixup', 'never', '--fragment-retries', '1', '--abort-on-unavailable-fragments', V + 'hls'], {}),
    (['--fixup', 'never', '--keep-fragments', '-R', '0', V + 'hls'], {}),
    (['--fixup', 'never', '--keep-fragments', '--no-part', '-R', '3', V + 'hls'], {}),
    # Fragments fetched at once.
    (['--fixup', 'never', '-N', '3', V + 'hlsn'], {}),
    (['--fixup', 'never', '-N', '2', '--keep-fragments', '--retry-sleep', '0.01', V + 'hlsn'], {}),
    (['--fixup', 'never', '-N', '4', V + 'hlsn'], {'Video hlsn [hlsn].mp4.part': '0123456789' * 10,
     'Video hlsn [hlsn].mp4.ytdl': '{"downloader": {"current_fragment": {"index": 2}, "extra_state": {}}}'}),
    (['--fixup', 'never', '-N', '3', '--mtime', '-o', '%(id)s.%(ext)s', V + 'hlsn'], {}),
    # --test: the start of each file, or its first fragment.
    (['--test', V + 'a'], {}),
    (['--test', V + 'big'], {}),
    (['--test', V + 'big'], {'Video big [big].mp4.part': '0123456789' * 10}),
    (['--test', '--max-filesize', '9k', V + 'big'], {}),
    (['--test', '--fixup', 'never', V + 'hlsn'], {}),
    (['--test', '-f', 'sd+hd', '--fixup', 'never', '-k', V + 'multi'], {}),
    # --check-formats: test downloads while choosing (the half video's better format is missing).
    (['--check-formats', V + 'half'], {}),
    (['--check-all-formats', V + 'half'], {}),
    (['--check-formats', '-f', 'all', V + 'half'], {}),
    (['--check-formats', '-f', 'hd', V + 'half'], {}),
    (['--check-formats', '-f', 'hd/sd', '--print', 'format_id', V + 'half'], {}),
    (['--check-formats', '-f', 'mergeall', '--video-multistreams', '--audio-multistreams', V + 'half'], {}),
    (['--check-formats', '-f', 'bv*+ba/b', '-s', V + 'multi'], {}),
    (['--check-formats', V + 'down'], {}),
    (['--check-formats', '-i', V + 'down'], {}),
    (['--check-formats', '--fixup', 'never', V + 'hls'], {}),
    (['--check-formats', '-J', V + 'half'], {}),
    (['--no-check-formats', V + 'half'], {}),
    (['--check-all-formats', '-F', V + 'half'], {}),
    (['--check-all-formats', '--list-thumbnails', V + 'half'], {}),
    (['--check-all-formats', '-J', V + 'half'], {}),
    (['--check-all-formats', '-s', V + 'rich'], {}),
    (['--check-all-formats', '-s', '--print', 'thumbnail', V + 'rich'], {}),
    (['--check-all-formats', '-P', 'temp:tt', V + 'half'], {}),
    (['--check-all-formats', '-P', 'hh', V + 'half'], {}),
    (['--check-all-formats', '--match-filter', 'id=nope', V + 'rich'], {}),
    # A folder the program can't write in ("@readonly"): yt-dlp runs as an unprivileged user.
    (['--file-access-retries', '2', V + 'plain'], {'@readonly': ''}),
    (['--file-access-retries', '0', V + 'plain'], {'@readonly': ''}),
    (['--no-part', V + 'plain'], {'@readonly': ''}),
    (['-q', V + 'plain'], {'@readonly': ''}),
    (['--retry-sleep', 'file_access:linear=0.01::0.01', V + 'plain'], {'@readonly': ''}),
    ([V + 'hls'], {'@readonly': ''}),
    (['-o', 'out/%(id)s.%(ext)s', V + 'plain'], {'@readonly': ''}),
]


def normalize(text, d):
    text = text.replace(os.path.realpath(d), '{DIR}').replace(d, '{DIR}')
    # Progress lines that redraw in place clear the line first (ESC[K).
    text = text.replace('\033[K', '')
    # A message printed while a progress line is open lands on that line: give it its own.
    # After the spaces that pad a progress line shorter than the one before it, too.
    text = re.sub(r'(?<=\S) *\[download\] ', '\n[download] ', text)
    out = []
    for line in text.split('\n'):
        if '\r' in line:
            parts = [p for p in line.split('\r') if p.strip()]
            line = parts[-1] if parts else ''
        line = line.rstrip()
        # Progress lines along the way depend on timing; keep the last one only.
        # (Colored progress lines are matched without their colors.)
        if re.match(r'^\[download\] +(\d+\.\d+%|  N/A%|[\d.]+[KMGTPEZY]?i?B at|N/A at) ', re.sub(r'\033\[[^m]+m', '', line)):
            continue
        line = re.sub(r' in (\033\[[0-9;]+m)?\d\d:\d\d:\d\d(\033\[0m)?( at .*)?$', r' in \1T\2', line)
        line = re.sub(r'"epoch": \d+', '"epoch": 0', line)
        line = re.sub(r'"_version": \{[^{}]*\}', '"_version": {}', line)
        line = re.sub(r'"User-Agent": "[^"]*"', '"User-Agent": "UA"', line)
        line = re.sub(r'\[download\] Sleeping \d+\.\d+ seconds', '[download] Sleeping N seconds', line)
        out.append(line)
    while out and out[-1] == '':
        out.pop()
    return out


def same_agent(v):
    """Every User-Agent in http_headers, as the output's lines have it."""
    if isinstance(v, dict):
        h = v.get('http_headers')
        if isinstance(h, dict) and 'User-Agent' in h:
            h['User-Agent'] = 'UA'
        for x in v.values():
            same_agent(x)
    elif isinstance(v, list):
        for x in v:
            same_agent(x)


def run_case(args, setup):
    d = tempfile.mkdtemp(prefix='mmrl-vec-')
    FAILURES.clear()
    try:
        for name, content in setup.items():
            if name == '@readonly':
                continue
            path = os.path.join(d, *name.split('/'))
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, 'wb') as f:
                if content.startswith('@media:'):
                    f.write(media(content[7:]))
                elif content.startswith('@file:'):
                    with open(os.path.join(FIXTURES, *content[6:].split('/')), 'rb') as src:
                        f.write(src.read())
                else:
                    f.write(content.encode())
        cmd = [sys.executable, '-I', '-m', 'yt_dlp', '--ignore-config', '--no-cache-dir', '--plugin-dirs', PLUGINS, *args]
        env = None
        if '@readonly' in setup:
            # The folder stays the generator's (run it as root); yt-dlp runs as nobody, who can't write there.
            os.chmod(d, 0o755)
            cmd = ['setpriv', '--reuid=nobody', '--regid=nogroup', '--clear-groups', *cmd]
            env = {**os.environ, 'HOME': tempfile.gettempdir()}
        p = subprocess.run(cmd, cwd=d, capture_output=True, input=b'', timeout=120, env=env)
        files = {}
        mtimes = {}
        for root, _, names in os.walk(d):
            for n in names:
                path = os.path.join(root, n)
                rel = os.path.relpath(path, d).replace(os.sep, '/')
                with open(path, 'rb') as f:
                    data = f.read()
                mtime = round(os.stat(path).st_mtime)
                if mtime < OLD:
                    mtimes[rel] = mtime
                if rel.endswith('.txt'):
                    # A cookie file names the program that wrote it.
                    files[rel] = data.decode().replace('generated by yt-dlp.', 'generated by {PROGRAM}.')
                elif rel.endswith('.json'):
                    # Info JSON by content, less what differs by run and program.
                    obj = json.loads(data)
                    if isinstance(obj, dict):
                        obj.pop('epoch', None)
                        obj.pop('_version', None)
                        # yt-dlp's User-Agent is random per run.
                        same_agent(obj)
                        # yt-dlp's geo bypass key in unclean entries; mmrl does no geo bypass.
                        for e in obj.get('entries') or []:
                            if isinstance(e, dict):
                                e.pop('__x_forwarded_for_ip', None)
                    text = json.dumps(obj, sort_keys=True)
                    files[rel] = text.replace(os.path.realpath(d), '{DIR}').replace(d, '{DIR}')
                else:
                    files[rel] = len(data)
        return {
            'args': args,
            'setup': setup,
            'exit': p.returncode,
            'stdout': normalize(p.stdout.decode(), d),
            'stderr': normalize(p.stderr.decode(), d),
            'files': dict(sorted(files.items())),
            **({'mtimes': dict(sorted(mtimes.items()))} if mtimes else {}),
        }
    finally:
        shutil.rmtree(d)


def main():
    server = ThreadingHTTPServer(('127.0.0.1', 18765), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    try:
        cases = [run_case(a, s) for a, s in CASES]
    finally:
        server.shutdown()
    import yt_dlp.version
    with open(sys.argv[1], 'w', encoding='utf-8') as f:
        json.dump({'yt_dlp_version': yt_dlp.version.__version__, 'cases': cases}, f, indent=1, ensure_ascii=False)
        f.write('\n')


if __name__ == '__main__':
    main()
