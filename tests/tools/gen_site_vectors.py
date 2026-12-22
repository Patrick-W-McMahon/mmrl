"""Runs yt-dlp on each site case in tests/fixtures/sites/*.json, answering
its requests from the case's recorded responses instead of the network, and
writes what yt-dlp printed and asked for to tests/fixtures/site_vectors.json.
tests/site_test.cpp gives mmrl the same responses and expects the same.

    python -I tests/tools/gen_site_vectors.py tests/fixtures/site_vectors.json
"""
import glob
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
SITES = os.path.join(HERE, '..', 'fixtures', 'sites')

# Runs inside yt-dlp's process: YoutubeDL.urlopen answers from the case.
WRAPPER = r'''
import email.message, io, json, re, sys, urllib.request
case = json.loads(sys.stdin.read())
import yt_dlp
from yt_dlp.YoutubeDL import YoutubeDL
from yt_dlp.networking import Request, Response
from yt_dlp.networking.exceptions import HTTPError

requests = []
used = set()

def body_of(r):
    if 'json' in r:
        return json.dumps(r['json']).encode()
    return r.get('body', '').encode()

class SetCookies:
    # What CookieJar.extract_cookies reads of a response.
    def __init__(self, headers):
        self.message = email.message.Message()
        for name, value in headers.items():
            self.message[name] = value

    def info(self):
        return self.message

def urlopen(self, req):
    if isinstance(req, str):
        req = Request(req)
    url = req.url.split('#', 1)[0]
    # Bandcamp's stat URLs carry a random number: recorded as 0.
    url = re.sub(r'([?&])\.rand=\d+', r'\1.rand=0', url)
    # Twitch's usher URLs carry a random number too.
    url = re.sub(r'^(https://usher\.ttvnw\.net/[^?#]*\?(?:[^#]*&)?)p=\d+', r'\1p=0', url)
    method = req.method
    data = req.data
    if isinstance(data, str):
        data = data.encode()
    entry = {'method': method, 'url': url}
    if data:
        entry['body'] = data.decode('utf-8', 'replace')
    requests.append(entry)
    for i, r in enumerate(case['responses']):
        # A response marked "once" answers one request, so that a later one gets the next response.
        if i in used:
            continue
        if r['url'] == url and r.get('method', 'GET') == method and r.get('request_body', entry.get('body')) == entry.get('body'):
            if r.get('once'):
                used.add(i)
            headers = dict(r.get('headers', {}))
            if 'json' in r:
                headers.setdefault('Content-Type', 'application/json')
            resp = Response(io.BytesIO(body_of(r)), url=r.get('final_url', url), headers=headers, status=r.get('status', 200))
            # Cookies the response sets go into the jar, as yt-dlp's request handlers store them.
            self.cookiejar.extract_cookies(SetCookies(headers), urllib.request.Request(req.url))
            if not 200 <= resp.status < 300:
                raise HTTPError(resp)
            return resp
    resp = Response(io.BytesIO(b'not recorded'), url=url, headers={'Content-Type': 'text/plain'}, status=404)
    raise HTTPError(resp)

YoutubeDL.urlopen = urlopen

# A live title gets the current time; site_test.cpp's clock reads 1700000000 in UTC.
import datetime as _dt, types as _types
_ydl_module = sys.modules['yt_dlp.YoutubeDL']
class _FixedNow(_dt.datetime):
    @classmethod
    def now(cls, tz=None):
        return _dt.datetime.fromtimestamp(1700000000, _dt.timezone.utc).replace(tzinfo=None)
_ydl_module.dt = _types.SimpleNamespace(**{k: getattr(_dt, k) for k in dir(_dt) if not k.startswith('__')})
_ydl_module.dt.datetime = _FixedNow
# Audiomack's API addresses carry time.time(); mmrl.time() reads the same clock in site_test.cpp.
import yt_dlp.extractor.audiomack as _audiomack
_audiomack.time = _types.SimpleNamespace(time=lambda: 1700000000.0)
code = 0
try:
    cache = ['--cache-dir', case['__cache_dir']] if '__cache_dir' in case else []
    cookies = ['--cookies', case['__cookie_file']] if '__cookie_file' in case else []
    yt_dlp.main(['--ignore-config', '--no-cache-dir', *cache, *cookies, *case.get('args', ['-j']), case['url']])
except SystemExit as e:
    code = e.code if isinstance(e.code, int) else (0 if e.code is None else 1)
sys.stdout.flush()
sys.stderr.write('\n@@REQUESTS@@' + json.dumps(requests) + '\n@@EXIT@@' + str(code) + '\n')
'''


# yt-dlp's --verbose header describes the Python program and this machine; mmrl prints none.
VERBOSE_HEADER = re.compile(r'\[debug\] (?:Override config|Command-line config|Encodings|yt-dlp version|Python |'
                            r'exe versions|Optional libraries|JS runtimes|Proxy map|Request Handlers|'
                            r'Plugin directories|Loaded \d+ extractors)')


def normalize(text):
    out = []
    for line in text.split('\n'):
        line = line.rstrip()
        if VERBOSE_HEADER.match(line):
            continue
        line = re.sub(r'"epoch": \d+', '"epoch": 0', line)
        line = re.sub(r'"_version": \{[^{}]*\}', '"_version": {}', line)
        line = re.sub(r'"User-Agent": "[^"]*"', '"User-Agent": "UA"', line)
        # yt-dlp asks for reports on its tracker, mmrl on its own.
        line = re.sub(r'([;,]) please report this issue on .*$', r'\1 please report this issue', line)
        out.append(line)
    while out and out[-1] == '':
        out.pop()
    return out


# A case's "cache" seeds a cache folder: "<section>/<key>.json" to {"data": ...} (written as the
# program's own cache file) or {"text": "..."} (written as is). "cache_after" is what the folder
# then holds, read the same way; the folder's name is printed as <cache>.
def seed_cache(directory, cache, version_key, version):
    for name, spec in cache.items():
        path = os.path.join(directory, *name.split('/'))
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, 'w', encoding='utf-8') as f:
            if 'text' in spec:
                f.write(spec['text'])
            else:
                json.dump({version_key: version, 'data': spec['data']}, f, ensure_ascii=False)


def read_cache(directory, version_key):
    out = {}
    for root, _, files in os.walk(directory):
        for fn in files:
            path = os.path.join(root, fn)
            name = os.path.relpath(path, directory).replace(os.sep, '/')
            with open(path, encoding='utf-8') as f:
                text = f.read()
            try:
                data = json.loads(text)
                out[name] = {'data': data['data']} if isinstance(data, dict) and version_key in data and 'data' in data else {'text': text}
            except ValueError:
                out[name] = {'text': text}
    return dict(sorted(out.items()))


# A case's "cookies" is the text of a Netscape cookie file, passed with --cookies.
def run_case(site, case):
    run = dict(case)
    directory = None
    cookie_file = None
    if 'cookies' in case:
        fd, cookie_file = tempfile.mkstemp(prefix='mmrl-site-cookies-', suffix='.txt')
        with os.fdopen(fd, 'w', encoding='utf-8') as f:
            f.write(case['cookies'])
        run['__cookie_file'] = cookie_file
    if 'cache' in case:
        directory = tempfile.mkdtemp(prefix='mmrl-site-cache-')
        import yt_dlp.version
        seed_cache(directory, case['cache'], 'yt-dlp_version', yt_dlp.version.__version__)
        run['__cache_dir'] = directory
    try:
        p = subprocess.run([sys.executable, '-I', '-c', WRAPPER], input=json.dumps(run).encode(),
                           capture_output=True, timeout=120)
        cache_after = read_cache(directory, 'yt-dlp_version') if directory else None
    finally:
        if directory:
            shutil.rmtree(directory)
        if cookie_file:
            os.remove(cookie_file)
    out, err = p.stdout.decode(), p.stderr.decode()
    if directory:
        out, err = out.replace(directory, '<cache>'), err.replace(directory, '<cache>')
    if cookie_file:
        out, err = out.replace(cookie_file, '<cookies>'), err.replace(cookie_file, '<cookies>')
    err, _, tail = err.rpartition('\n@@REQUESTS@@')
    requests_text, _, exit_text = tail.partition('\n@@EXIT@@')
    result = {
        'site': site,
        **case,
        'exit': int(exit_text.strip()),
        'requests': json.loads(requests_text),
        'stdout': normalize(out),
        'stderr': normalize(err),
    }
    if directory:
        result['cache_after'] = cache_after
    return result


def main():
    cases = []
    for path in sorted(glob.glob(os.path.join(SITES, '*.json'))):
        site = os.path.splitext(os.path.basename(path))[0]
        with open(path, encoding='utf-8') as f:
            for case in json.load(f)['cases']:
                cases.append(run_case(site, case))
    import yt_dlp.version
    with open(sys.argv[1], 'w', encoding='utf-8') as f:
        json.dump({'yt_dlp_version': yt_dlp.version.__version__, 'cases': cases}, f, indent=1, ensure_ascii=False)
        f.write('\n')


if __name__ == '__main__':
    main()
