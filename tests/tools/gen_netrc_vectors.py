"""Writes tests/fixtures/netrc_vectors.json from Python's own netrc module.

Each case is a .netrc text, read as yt-dlp reads --netrc-cmd output
(netrc_from_content), and what Python made of it: every host's
(login, account, password), the macros, or the NetrcParseError's message.
Besides the hand-written cases, a fixed-seed fuzzer builds texts from the
tokens and characters that matter to the parser.

Run with the reference yt-dlp: python -I gen_netrc_vectors.py OUT.json
"""
import json
import random
import sys

from yt_dlp.utils import netrc_from_content
import netrc

CASES = [
    '',
    'machine example.com login alice password secret\n',
    'machine a login u1 password p1\nmachine b user u2 account acc password p2\ndefault login anon password x\n',
    'machine "quoted host" login "a b" password "p\\"q"\n',
    'machine m login back\\ slash password \\\\x\n',
    '# a comment\nmachine m login u password p\n',
    '#comment-without-space machine m login u password p\n',
    '#\nmachine m login u password p\n',
    '\n# late comment\nmachine m login u password p\n',
    'machine m login u # trailing comment\n password p\n',
    'machine m login u\n#x password nope\npassword p\n',
    'macdef init\ncd /pub\nls\n\nmachine m login u password p\n',
    'macdef init\ncd /pub\n',
    'machine m login u password p\nmacdef up\nput x\n\n',
    'bogus token\n',
    'machine\n',
    'machine m login u\nbogus\n',
    'machine m password\n',
    'machine m login u password "unterminated\n',
    'machine m login u password tail\\',
    '""\n',
    'machine "" login u\n',
    'machine m login u password p\nmachine m login v password q\n',
    'default\nmachine m\n',
    'machine m\tlogin\tu\r\npassword p\r\n',
    'machine m login u password p\n\n\n\nbad\n',
    'machine \u00e9t\u00e9 login \u00fcser password p\u00e4ss\n',
    'machine m login u password p account\n',
    'machine m account\n',
    'macdef\n\n',
]

TOKENS = ['machine', 'default', 'macdef', 'login', 'user', 'account', 'password', 'm', 'h.example', 'u', 'p',
          '#', '#c', '"q t"', '""', 'a\\ b', '\\', '"', 'x"y', 'bogus']
SEPS = [' ', '\n', '\t', '\r\n', '\n\n', '  ']


def fuzz(rng):
    # Most start like a real entry, so that the fuzzer gets past the first token.
    parts = ['machine', ' ', 'h'] if rng.random() < 0.7 else []
    for _ in range(rng.randint(1, 14)):
        parts.append(rng.choice(TOKENS))
        parts.append(rng.choice(SEPS))
    if rng.random() < 0.3:
        parts.pop()
    return ''.join(parts)


def run(text):
    # Text mode reading turns "\r\n" into "\n"; netrc_from_content gets text as a pipe gives it.
    content = text.replace('\r\n', '\n').replace('\r', '\n')
    try:
        n = netrc_from_content(content)
    except netrc.NetrcParseError as e:
        return {'error': str(e)}
    return {
        'hosts': {k: list(v) for k, v in n.hosts.items()},
        'macros': {('' if k is None else k): v for k, v in n.macros.items()},
    }


def main():
    rng = random.Random(20261219)
    texts = list(CASES)
    seen = set(texts)
    while len(texts) < len(CASES) + 400:
        t = fuzz(rng)
        if t not in seen:
            seen.add(t)
            texts.append(t)
    cases = [{'text': t, **run(t)} for t in texts]
    with open(sys.argv[1], 'w', encoding='utf-8') as f:
        json.dump({'cases': cases}, f, indent=1, ensure_ascii=False, sort_keys=True)
        f.write('\n')


if __name__ == '__main__':
    main()
