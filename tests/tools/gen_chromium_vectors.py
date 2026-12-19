"""Writes Chromium cookie stores and what yt-dlp reads from them.

Run it with the yt-dlp under test, on Linux:
    python -I tests/tools/gen_chromium_vectors.py tests/fixtures

It writes tests/fixtures/chromium/ (Cookies databases built here with Python's
sqlite3, encrypted with yt-dlp's own AES and hashlib's PBKDF2, Local State
files, and stand-ins for kwallet-query, dbus-send, security and secret-tool in
chromium/bin) and tests/fixtures/chromium_vectors.json: for each case, the
cookies yt-dlp's extract_cookies_from_browser returns, the messages it logs
and the programs it runs, or the error it raises.

The macOS and Windows cases run yt-dlp's own code with sys.platform set to
darwin or win32. Windows' DPAPI is replaced, here and in the test, by a
stand-in that "decrypts" data starting with FAKEDPAPI: to the rest of it.
For the GNOME keyring yt-dlp's secretstorage module is replaced by a stand-in
holding the same items that the secret-tool stand-in prints for MMRL.
"""
import base64
import hashlib
import json
import os
import shutil
import sqlite3
import sys
import types

from yt_dlp import cookies as ytc
from yt_dlp.aes import aes_cbc_encrypt_bytes, aes_ctr_encrypt, aes_encrypt, ghash, inc, key_expansion
from yt_dlp.utils import DownloadError

OUT = sys.argv[1]
ROOT = os.path.abspath(os.path.join(OUT, 'chromium'))
LOG = os.path.join(ROOT, 'tools.log')

TOOLS = {
    'dbus-send': 'if [ -n "$FAKE_DBUS_EXIT" ]; then exit "$FAKE_DBUS_EXIT"; fi\nprintf \'   %s\\n\' "${FAKE_WALLET:-kdewallet}"\n',
    'kwallet-query': 'if [ -n "$FAKE_KWALLET_EXIT" ]; then exit "$FAKE_KWALLET_EXIT"; fi\nprintf \'%s\\n\' "$FAKE_KWALLET_OUT"\n',
    'security': 'if [ -n "$FAKE_SECURITY_EXIT" ]; then exit "$FAKE_SECURITY_EXIT"; fi\nprintf \'%s\\n\' "$FAKE_SECURITY_OUT"\n',
    'secret-tool': 'if [ "$1" = lookup ]; then printf \'%s\' "$FAKE_SECRET_LOOKUP"; else printf \'%s\' "$FAKE_SECRET_SEARCH"; fi\n',
}
LOGGER = ('if [ -n "$MMRL_FAKE_LOG" ]; then { printf \'%s\' "${0##*/}"; for a in "$@"; do printf \'|%s\' "$a"; done; echo; } >> "$MMRL_FAKE_LOG"; fi\n')

ENV_KEYS = ['PATH', 'XDG_CURRENT_DESKTOP', 'DESKTOP_SESSION', 'KDE_SESSION_VERSION', 'GNOME_DESKTOP_SESSION_ID',
            'KDE_FULL_SESSION', 'XDG_CONFIG_HOME', 'FAKE_DBUS_EXIT', 'FAKE_WALLET', 'FAKE_KWALLET_EXIT', 'FAKE_KWALLET_OUT',
            'FAKE_SECURITY_EXIT', 'FAKE_SECURITY_OUT', 'FAKE_SECRET_SEARCH', 'FAKE_SECRET_LOOKUP', 'FAKE_SECRET_ITEMS']

COOKIES_TABLE = ('CREATE TABLE cookies(creation_utc INTEGER NOT NULL, host_key TEXT NOT NULL, top_frame_site_key TEXT NOT NULL, '
                 'name TEXT NOT NULL, value TEXT NOT NULL, encrypted_value BLOB NOT NULL, path TEXT NOT NULL, '
                 'expires_utc INTEGER NOT NULL, {secure} INTEGER NOT NULL, is_httponly INTEGER NOT NULL, '
                 'last_access_utc INTEGER NOT NULL, has_expires INTEGER NOT NULL, is_persistent INTEGER NOT NULL, '
                 'priority INTEGER NOT NULL, samesite INTEGER NOT NULL, source_scheme INTEGER NOT NULL, '
                 'source_port INTEGER NOT NULL, last_update_utc INTEGER NOT NULL, source_type INTEGER NOT NULL, '
                 'has_cross_site_ancestor INTEGER NOT NULL)')

EXPIRES = 13400000000000000  # microseconds since 1601, as Chrome keeps them


def pbkdf2(password, iterations):
    return hashlib.pbkdf2_hmac('sha1', password, b'saltysalt', iterations, 16)


def cbc(plaintext, key):
    return aes_cbc_encrypt_bytes(plaintext, key, b' ' * 16)


def gcm(plaintext, key, nonce):
    """AES-GCM encryption built from yt-dlp's own AES pieces: ciphertext and tag."""
    data, key_l, nonce_l = list(plaintext), list(key), list(nonce)
    h = aes_encrypt([0] * 16, key_expansion(key_l))
    j0 = [*nonce_l, 0, 0, 0, 1]
    ct = aes_ctr_encrypt(data, key_l, inc(j0))
    pad = (16 - len(ct) % 16) % 16
    s = ghash(h, ct + [0] * (pad + 8) + list((len(ct) * 8).to_bytes(8)))
    tag = aes_ctr_encrypt(s, key_l, j0)
    return bytes(ct), bytes(tag)


def prefix(host, value, meta):
    data = value.encode() if isinstance(value, str) else value
    return hashlib.sha256(host.encode()).digest() + data if meta >= 24 else data


def chrome_db(rel, rows, meta=23, secure='is_secure', meta_rows=None, no_meta=False, no_cookies=False):
    path = os.path.join(ROOT, rel)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    con = sqlite3.connect(path)
    if not no_meta:
        con.execute('CREATE TABLE meta(key LONGVARCHAR NOT NULL UNIQUE PRIMARY KEY, value LONGVARCHAR)')
        for k, v in (meta_rows if meta_rows is not None else [('mmap_status', '-1'), ('version', str(meta)), ('last_compatible_version', '18')]):
            con.execute('INSERT INTO meta VALUES (?, ?)', (k, v))
    if not no_cookies:
        con.execute(COOKIES_TABLE.format(secure=secure))
        for host, name, value, enc, cpath, expires, is_secure in rows:
            con.execute(f'INSERT INTO cookies VALUES (0, ?, \'\', ?, ?, ?, ?, ?, ?, 0, 0, 1, 1, 1, 0, 2, 443, 0, 0, 0)',
                        (host, name, value, enc, cpath, expires, is_secure))
    con.commit()
    con.close()


def linux_rows(meta, v11_password=b'kwpass'):
    good = pbkdf2(b'peanuts', 1)
    empty = pbkdf2(b'', 1)
    wrong = pbkdf2(b'not the key', 1)
    v11 = pbkdf2(v11_password, 1)
    return [
        ('127.0.0.1', 'plain', 'p1', b'', '/', EXPIRES, 0),
        ('127.0.0.1', 'sid', '', b'v10' + cbc(prefix('127.0.0.1', 'abc', meta), good), '/', EXPIRES, 1),
        ('.example.com', 'emptykey', '', b'v10' + cbc(prefix('.example.com', 'e k', meta), empty), '/', 0, 0),
        ('.example.com', 'wrong1', '', b'v10' + cbc(prefix('.example.com', '\xe9t\xe9' * 9, meta), wrong), '/', EXPIRES, 0),
        ('.example.com', 'wrong2', '', b'v10' + cbc(prefix('.example.com', 'zz' * 20, meta), wrong), '/', EXPIRES, 0),
        ('example.org', 'unknown', '', b'v12abcdefghijklmnop', '/', EXPIRES, 0),
        ('example.org', 'unknown2', '', b'v9xyz', '/', EXPIRES, 0),
        ('example.org', 'kw', '', b'v11' + cbc(prefix('example.org', 'from the wallet', meta), v11), '/a', EXPIRES, 1),
        ('example.org', 'kw2', '', b'v11' + cbc(prefix('example.org', 'second', meta), v11), '/a', EXPIRES, 0),
        ('example.org', 'none', '', b'', '/', EXPIRES, 0),
        ('127.0.0.1', 'sid', '', b'v10' + cbc(prefix('127.0.0.1', 'later', meta), good), '/', EXPIRES + 1, 1),
        ('', 'nohost', 'v', b'', '', EXPIRES, 0),
    ]


def mac_rows(meta):
    key = pbkdf2(b'macpass', 1003)
    return [
        ('127.0.0.1', 'sid', '', b'v10' + cbc(prefix('127.0.0.1', 'mac value', meta), key), '/', EXPIRES, 1),
        ('127.0.0.1', 'old', '', b'plain old data', '/', EXPIRES, 0),
        ('127.0.0.1', 'peanut', '', b'v10' + cbc(prefix('127.0.0.1', 'linux key', meta), pbkdf2(b'peanuts', 1)), '/', EXPIRES, 0),
        ('127.0.0.1', 'plain', 'p', b'', '/', 0, 0),
    ]


WIN_KEY = bytes(range(32))


def win_v10(host, value, meta, nonce=b'0123456789ab', key=WIN_KEY):
    data = prefix(host, value, meta)
    ct, tag = gcm(data, key, nonce)
    return b'v10' + nonce + ct + tag


def win_rows(meta, other_ok=True):
    bad_tag = bytearray(win_v10('127.0.0.1', 'x', meta))
    bad_tag[-1] ^= 1
    rows = [
        ('127.0.0.1', 'sid', '', win_v10('127.0.0.1', 'win value', meta), '/', EXPIRES, 1),
        ('127.0.0.1', 'tampered', '', bytes(bad_tag), '/', EXPIRES, 0),
        ('127.0.0.1', 'tampered2', '', bytes(bad_tag), '/', EXPIRES, 0),
        ('127.0.0.1', 'short', '', b'v10abc', '/', EXPIRES, 0),
        ('127.0.0.1', 'badutf8', '', win_v10('127.0.0.1', b'\xff\xfe', meta, nonce=b'nonce-twelve'), '/', EXPIRES, 0),
        ('127.0.0.1', 'plain', 'p', b'', '/', 0, 0),
    ]
    if other_ok:
        rows.insert(1, ('.example.com', 'dpapi', '', b'FAKEDPAPI:old dpapi value', '/', EXPIRES, 0))
    else:
        rows.insert(1, ('.example.com', 'dpapi', '', b'not dpapi data', '/', EXPIRES, 0))
    return rows


def local_state(rel, data):
    path = os.path.join(ROOT, rel)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'w', encoding='utf8') as f:
        f.write(data if isinstance(data, str) else json.dumps(data))


def win_state(key=b'DPAPI' + b'FAKEDPAPI:' + WIN_KEY):
    return {'os_crypt': {'audit_enabled': True, 'encrypted_key': base64.b64encode(key).decode()}, 'browser': {}}


def fake_dpapi(ciphertext, logger):
    if ciphertext.startswith(b'FAKEDPAPI:'):
        return ciphertext[len(b'FAKEDPAPI:'):]
    message = 'Failed to decrypt with DPAPI. See  https://github.com/yt-dlp/yt-dlp/issues/10927  for more info'
    logger.error(message)
    raise DownloadError(message)


class FakeSecretStorage:
    """secretstorage, holding the items of FAKE_SECRET_ITEMS."""

    class Item:
        def __init__(self, label, secret):
            self._label, self._secret = label, secret

        def get_label(self):
            return self._label

        def get_secret(self):
            return self._secret.encode()

    class Collection:
        def get_all_items(self):
            return [FakeSecretStorage.Item(a, b) for a, b in json.loads(os.environ.get('FAKE_SECRET_ITEMS', '[]'))]

    class Connection:
        def close(self):
            pass

    @staticmethod
    def dbus_init():
        return FakeSecretStorage.Connection()

    @staticmethod
    def get_default_collection(con):
        return FakeSecretStorage.Collection()


def secret_env(items):
    text = ''
    for i, (label, secret) in enumerate(items):
        text += (f'[/org/freedesktop/secrets/collection/login/{i + 1}]\nlabel = {label}\nsecret = {secret}\n'
                 'created = 2026-01-01 00:00:00\nmodified = 2026-01-01 00:00:00\n'
                 'schema = chrome_libsecret_os_crypt_password_v2\nattribute.application = chrome\n')
    return {'FAKE_SECRET_ITEMS': json.dumps(items), 'FAKE_SECRET_SEARCH': text}


class Log:
    def __init__(self):
        self.lines = []
        self.once = set()

    def debug(self, message):
        self.lines.append(['debug', message])

    def info(self, message):
        self.lines.append(['info', message])

    def warning(self, message, only_once=False):
        if only_once:
            if message in self.once:
                return
            self.once.add(message)
        self.lines.append(['warning', message])

    def error(self, message):
        self.lines.append(['error', message])

    def progress_bar(self):
        return None


def jar_cookies(jar):
    out = []
    for c in jar:
        value = c.value.decode() if isinstance(c.value, bytes) else c.value
        out.append({'domain': c.domain, 'name': c.name, 'value': value, 'path': c.path,
                    'expires': c.expires, 'secure': bool(c.secure), 'initial_dot': c.domain_initial_dot,
                    'domain_specified': c.domain_specified, 'path_specified': c.path_specified})
    return out


cases = []


def case(name, browser, profile, platform='linux', keyring=None, env=None, tools=False):
    """profile: a path under ROOT (ends with / for a folder), a bare name, or None."""
    env = dict(env or {})
    if tools:
        env.setdefault('PATH', os.path.join(ROOT, 'bin'))
    elif 'PATH' not in env:
        env['PATH'] = os.path.join(ROOT, 'nobin')
    saved = {k: os.environ.get(k) for k in ENV_KEYS}
    for k in ENV_KEYS:
        os.environ.pop(k, None)
    for k, v in env.items():
        os.environ[k] = v.replace('{ROOT}', ROOT)
    if os.path.exists(LOG):
        os.remove(LOG)
    os.environ['MMRL_FAKE_LOG'] = LOG
    real_sys, real_dpapi, real_ss = ytc.sys, ytc._decrypt_windows_dpapi, ytc.secretstorage
    ytc.sys = types.SimpleNamespace(platform=platform)
    ytc._decrypt_windows_dpapi = fake_dpapi
    ytc.secretstorage = FakeSecretStorage
    log = Log()
    arg = profile if profile is None or '/' not in profile else os.path.join(ROOT, profile)
    try:
        jar = ytc.extract_cookies_from_browser(browser, arg, log, keyring=keyring)
        result = {'cookies': jar_cookies(jar), 'log': log.lines}
    except Exception as e:
        result = {'error': str(e), 'log': log.lines}
    finally:
        ytc.sys, ytc._decrypt_windows_dpapi, ytc.secretstorage = real_sys, real_dpapi, real_ss
        for k, v in saved.items():
            if v is None:
                os.environ.pop(k, None)
            else:
                os.environ[k] = v
        os.environ.pop('MMRL_FAKE_LOG', None)
    calls = []
    if os.path.exists(LOG):
        with open(LOG, encoding='utf8') as f:
            calls = f.read().splitlines()
        os.remove(LOG)
    text = json.dumps(result).replace(json.dumps(ROOT)[1:-1], '{ROOT}')
    cases.append({'name': name, 'browser': browser, 'profile': profile, 'platform': platform, 'keyring': keyring,
                  'env': env and {k: v.replace(ROOT, '{ROOT}') for k, v in env.items()}, 'tools': tools,
                  'calls': calls, **json.loads(text)})


def main():
    shutil.rmtree(ROOT, ignore_errors=True)
    for d, names in (('bin', TOOLS), ('bin_kq', ['kwallet-query']), ('nobin', [])):
        os.makedirs(os.path.join(ROOT, d), exist_ok=True)
        for n in names:
            p = os.path.join(ROOT, d, n)
            with open(p, 'w') as f:
                f.write('#!/bin/sh\n' + LOGGER + TOOLS[n])
            os.chmod(p, 0o755)
        with open(os.path.join(ROOT, d, '.keep'), 'w'):
            pass

    chrome_db('linux/Default/Cookies', linux_rows(23))
    chrome_db('linux24/Default/Cookies', linux_rows(24))
    chrome_db('config/google-chrome/Profile 1/Cookies', linux_rows(23))
    chrome_db('config/opera/Cookies', linux_rows(23))
    chrome_db('multi/Default/Cookies', linux_rows(23)[:2])
    chrome_db('multi/Profile 2/Cookies', linux_rows(23)[2:4])
    chrome_db('multi/Profile 2/Sub/Other', linux_rows(23)[:1])
    chrome_db('oldsecure/Cookies', linux_rows(23)[:3], secure='secure')
    chrome_db('nometa/Cookies', [], no_meta=True)
    chrome_db('badmeta/Cookies', [], meta_rows=[('version', 'abc')])
    chrome_db('novers/Cookies', [], meta_rows=[('mmap_status', '-1')])
    chrome_db('spacemeta/Cookies', linux_rows(23)[:2], meta_rows=[('version', ' 2_4 ')])
    chrome_db('nocookies/Cookies', [], no_cookies=True)
    os.makedirs(os.path.join(ROOT, 'notdb'), exist_ok=True)
    with open(os.path.join(ROOT, 'notdb', 'Cookies'), 'wb') as f:
        f.write(b'not a database at all, just some text that is long enough' * 3)
    os.makedirs(os.path.join(ROOT, 'empty', 'Default'), exist_ok=True)
    chrome_db('mac/Default/Cookies', mac_rows(23))
    chrome_db('mac24/Default/Cookies', mac_rows(24))
    chrome_db('win/User Data/Default/Cookies', win_rows(23))
    local_state('win/User Data/Local State', win_state())
    chrome_db('win24/User Data/Default/Cookies', win_rows(24))
    local_state('win24/User Data/Local State', win_state())
    chrome_db('winnostate/User Data/Default/Cookies', win_rows(23))
    chrome_db('winnokey/User Data/Default/Cookies', win_rows(23))
    local_state('winnokey/User Data/Local State', {'os_crypt': {'audit_enabled': True}})
    chrome_db('winnocrypt/User Data/Default/Cookies', win_rows(23))
    local_state('winnocrypt/User Data/Local State', {'browser': {}})
    chrome_db('winbadprefix/User Data/Default/Cookies', win_rows(23))
    local_state('winbadprefix/User Data/Local State', win_state(b'XXXXX' + WIN_KEY))
    chrome_db('winbaddpapi/User Data/Default/Cookies', win_rows(23))
    local_state('winbaddpapi/User Data/Local State', win_state(b'DPAPI' + WIN_KEY))
    chrome_db('winbadb64/User Data/Default/Cookies', win_rows(23))
    local_state('winbadb64/User Data/Local State', {'os_crypt': {'encrypted_key': 'RFBBUEk'}})
    chrome_db('winbadother/User Data/Default/Cookies', win_rows(23, other_ok=False))
    local_state('winbadother/User Data/Local State', win_state())
    chrome_db('winlist/User Data/Default/Cookies', win_rows(23))
    local_state('winlist/User Data/Local State', {'os_crypt': ['x']})
    chrome_db('winkeyint/User Data/Default/Cookies', win_rows(23))
    local_state('winkeyint/User Data/Local State', {'os_crypt': {'encrypted_key': 5}})

    # Fixed times, so that the newest of several Cookies files is the same wherever the test runs.
    mtimes = {}
    for dirpath, _, files in os.walk(ROOT):
        for f in files:
            if f in ('Cookies', 'Local State', 'Other'):
                rel = os.path.relpath(os.path.join(dirpath, f), ROOT)
                t = 1700000000 + (100 if rel.startswith('multi/Profile 2') else 0)
                os.utime(os.path.join(dirpath, f), (t, t))
                mtimes[rel] = t

    kw = {'FAKE_KWALLET_OUT': 'kwpass'}
    # Linux: the fixed v10 key, the keyrings, and how the keyring is picked.
    case('linux basictext', 'chrome', 'linux/Default/', keyring='BASICTEXT')
    case('linux meta 24', 'chrome', 'linux24/Default/', keyring='BASICTEXT')
    case('linux meta 24 kwallet6', 'chrome', 'linux24/Default/', keyring='KWALLET6', env={**kw, 'FAKE_WALLET': 'mywallet'}, tools=True)
    case('linux kwallet', 'chrome', 'linux/Default/', keyring='KWALLET', env=kw, tools=True)
    case('linux kwallet5 brave', 'brave', 'linux/Default/', keyring='KWALLET5', env=kw, tools=True)
    case('linux kwallet vivaldi', 'vivaldi', 'linux/Default/', keyring='KWALLET', env=kw, tools=True)
    case('linux kwallet edge', 'edge', 'linux/Default/', keyring='KWALLET', env=kw, tools=True)
    case('linux kwallet no wallet', 'chrome', 'linux/Default/', keyring='KWALLET5', env={**kw, 'FAKE_DBUS_EXIT': '1'}, tools=True)
    case('linux kwallet-query fails', 'chrome', 'linux/Default/', keyring='KWALLET5', env={'FAKE_KWALLET_EXIT': '3'}, tools=True)
    case('linux kwallet failed to read', 'chrome', 'linux/Default/', keyring='KWALLET6', env={'FAKE_KWALLET_OUT': 'Failed to read entry'}, tools=True)
    case('linux kwallet empty password', 'chrome', 'linux/Default/', keyring='KWALLET6', env={'FAKE_KWALLET_OUT': ''}, tools=True)
    case('linux no kwallet-query', 'chrome', 'linux/Default/', keyring='KWALLET', tools=True, env={'PATH': '{ROOT}/nobin'})
    case('linux no dbus-send', 'chrome', 'linux/Default/', keyring='KWALLET', env={**kw, 'PATH': '{ROOT}/bin_kq'}, tools=True)
    case('linux gnome keyring', 'chrome', 'linux/Default/', keyring='GNOMEKEYRING',
         env=secret_env([['Chromium Safe Storage', 'nope'], ['Chrome Safe Storage', 'kwpass']]), tools=True)
    case('linux gnome keyring no item', 'chrome', 'linux/Default/', keyring='GNOMEKEYRING',
         env=secret_env([['Brave Safe Storage', 'kwpass']]), tools=True)
    for name, env in [
        ('kde5', {'XDG_CURRENT_DESKTOP': 'KDE', 'KDE_SESSION_VERSION': '5'}),
        ('kde6', {'XDG_CURRENT_DESKTOP': 'foo:KDE', 'KDE_SESSION_VERSION': '6'}),
        ('kde unknown', {'XDG_CURRENT_DESKTOP': 'KDE'}),
        ('kde 3', {'XDG_CURRENT_DESKTOP': 'KDE', 'KDE_SESSION_VERSION': '3'}),
        ('unity', {'XDG_CURRENT_DESKTOP': 'Unity'}),
        ('unity fallback', {'XDG_CURRENT_DESKTOP': 'Unity', 'DESKTOP_SESSION': 'gnome-fallback'}),
        ('cinnamon', {'XDG_CURRENT_DESKTOP': ' X-Cinnamon '}),
        ('lxqt', {'XDG_CURRENT_DESKTOP': 'LXQt'}),
        ('xfce', {'XDG_CURRENT_DESKTOP': 'XFCE'}),
        ('unknown desktop', {'XDG_CURRENT_DESKTOP': 'Sway', 'DESKTOP_SESSION': 'sway'}),
        ('session gnome', {'DESKTOP_SESSION': 'gnome'}),
        ('session kde', {'DESKTOP_SESSION': 'kde'}),
        ('session kde4', {'DESKTOP_SESSION': 'kde', 'KDE_SESSION_VERSION': '4'}),
        ('session xubuntu', {'DESKTOP_SESSION': 'xubuntu'}),
        ('gnome session id', {'GNOME_DESKTOP_SESSION_ID': 'this-is-deprecated'}),
        ('kde full session', {'KDE_FULL_SESSION': 'true'}),
        ('kde full session 4', {'KDE_FULL_SESSION': 'true', 'KDE_SESSION_VERSION': '4'}),
        ('nothing set', {}),
    ]:
        env = {**kw, **secret_env([['Chrome Safe Storage', 'kwpass']]), **env}
        case('linux auto ' + name, 'chrome', 'linux/Default/', env=env, tools=True)

    # Finding the database.
    case('profile name', 'chrome', 'Profile 1', keyring='BASICTEXT', env={'XDG_CONFIG_HOME': '{ROOT}/config'})
    case('profile name missing', 'chrome', 'Profile 9', keyring='BASICTEXT', env={'XDG_CONFIG_HOME': '{ROOT}/config'})
    case('default folder', 'chrome', None, keyring='BASICTEXT', env={'XDG_CONFIG_HOME': '{ROOT}/config'})
    case('opera default folder', 'opera', None, keyring='BASICTEXT', env={'XDG_CONFIG_HOME': '{ROOT}/config'})
    case('opera profile name', 'opera', 'Default', keyring='BASICTEXT', env={'XDG_CONFIG_HOME': '{ROOT}/config'})
    case('opera profile path', 'opera', 'config/opera/', keyring='BASICTEXT')
    case('newest of several', 'chrome', 'multi/', keyring='BASICTEXT')
    case('no database', 'chrome', 'empty/', keyring='BASICTEXT')
    case('no such folder', 'chromium', 'nowhere/', keyring='BASICTEXT')
    case('secure column', 'whale', 'oldsecure/', keyring='BASICTEXT')
    case('no meta table', 'chrome', 'nometa/', keyring='BASICTEXT')
    case('bad meta version', 'chrome', 'badmeta/', keyring='BASICTEXT')
    case('no meta version', 'chrome', 'novers/', keyring='BASICTEXT')
    case('meta version with space', 'chrome', 'spacemeta/', keyring='BASICTEXT')
    case('no cookies table', 'chrome', 'nocookies/', keyring='BASICTEXT')
    case('not a database', 'chrome', 'notdb/', keyring='BASICTEXT')

    # macOS: the Keychain password through security.
    mk = {'FAKE_SECURITY_OUT': 'macpass'}
    case('mac', 'chrome', 'mac/Default/', platform='darwin', env=mk, tools=True)
    case('mac meta 24', 'chrome', 'mac24/Default/', platform='darwin', env=mk, tools=True)
    case('mac edge', 'edge', 'mac/Default/', platform='darwin', env=mk, tools=True)
    case('mac opera', 'opera', 'mac/Default/', platform='darwin', env=mk, tools=True)
    case('mac security fails', 'chrome', 'mac/Default/', platform='darwin', env={'FAKE_SECURITY_EXIT': '44'}, tools=True)
    case('mac no security', 'chrome', 'mac/Default/', platform='darwin', env={'PATH': '{ROOT}/nobin'}, tools=True)

    # Windows: the key in Local State, AES-GCM, and DPAPI (the stand-in).
    case('windows', 'chrome', 'win/User Data/Default', platform='win32')
    case('windows meta 24', 'edge', 'win24/User Data/Default', platform='win32')
    # A profile folder given with a final slash: its dirname is the folder itself, so no Local State is found.
    case('windows profile with final slash', 'chrome', 'win/User Data/Default/', platform='win32')
    case('windows opera', 'opera', 'win/User Data/', platform='win32')
    case('windows no local state', 'chrome', 'winnostate/User Data/Default', platform='win32')
    case('windows no encrypted key', 'chrome', 'winnokey/User Data/Default', platform='win32')
    case('windows no os_crypt', 'chrome', 'winnocrypt/User Data/Default', platform='win32')
    case('windows key without DPAPI', 'chrome', 'winbadprefix/User Data/Default', platform='win32')
    case('windows key DPAPI fails', 'chrome', 'winbaddpapi/User Data/Default', platform='win32')
    case('windows key bad base64', 'chrome', 'winbadb64/User Data/Default', platform='win32')
    case('windows cookie DPAPI fails', 'chrome', 'winbadother/User Data/Default', platform='win32')
    case('windows os_crypt list', 'chrome', 'winlist/User Data/Default', platform='win32')
    case('windows key not text', 'chrome', 'winkeyint/User Data/Default', platform='win32')

    with open(os.path.join(OUT, 'chromium_vectors.json'), 'w', encoding='utf-8') as f:
        json.dump({'env_keys': ENV_KEYS, 'mtimes': mtimes, 'cases': cases}, f, indent=1, ensure_ascii=False)
        f.write('\n')


if __name__ == '__main__':
    main()
