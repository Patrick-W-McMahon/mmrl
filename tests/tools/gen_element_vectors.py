"""Record what yt-dlp's HTML element helpers give, for mmrl's element test.

Each case names a helper and its arguments; yt-dlp's answer is kept with it:
the value, or the text of the error it raised. extract_attributes answers
are kept as sorted "name=value" lines ("name" alone for an attribute with no
value), so a valueless attribute can't be mistaken for a missing one. The
corpus is handwritten cases plus random ones, seeded so the file is the same
on every run. Run with the Python and yt-dlp mmrl is checked against:

    python -I tests/tools/gen_element_vectors.py > tests/fixtures/pages/elements.example.com/vectors.json
"""
import json
import random
import re

from yt_dlp.compat import compat_HTMLParseError
from yt_dlp.utils import (
    extract_attributes,
    get_element_by_attribute,
    get_element_by_class,
    get_element_by_id,
    get_element_html_by_attribute,
    get_element_html_by_class,
    get_element_html_by_id,
    get_element_text_and_html_by_tag,
    get_elements_by_attribute,
    get_elements_by_class,
    get_elements_html_by_attribute,
    get_elements_html_by_class,
    get_elements_text_and_html_by_attribute,
)
from yt_dlp.utils._utils import HTMLBreakOnClosingTagParser

FUNCTIONS = {
    'get_element_by_attribute': get_element_by_attribute,
    'get_element_by_class': get_element_by_class,
    'get_element_by_id': get_element_by_id,
    'get_element_html_by_attribute': get_element_html_by_attribute,
    'get_element_html_by_class': get_element_html_by_class,
    'get_element_html_by_id': get_element_html_by_id,
    'get_elements_by_attribute': get_elements_by_attribute,
    'get_elements_by_class': get_elements_by_class,
    'get_elements_html_by_attribute': get_elements_html_by_attribute,
    'get_elements_html_by_class': get_elements_html_by_class,
}


def plain(value):
    # mmrl turns a lone surrogate from a numeric reference into U+FFFD: UTF-8 can't hold one.
    if isinstance(value, str):
        return re.sub('[\ud800-\udfff]', '\ufffd', value)
    if isinstance(value, (list, tuple)):
        return [plain(v) for v in value]
    return value


def call(fn, args):
    if fn == 'extract_attributes':
        attrs = extract_attributes(args[0])
        return sorted(k if v is None else f'{k}={v}' for k, v in attrs.items())
    if fn == 'get_element_text_and_html_by_tag':
        return list(get_element_text_and_html_by_tag(*args))
    opts = args[-1] if isinstance(args[-1], dict) else None
    pos = args[:-1] if opts is not None else args
    if fn == 'get_elements_text_and_html_by_attribute':
        return [list(pair) for pair in get_elements_text_and_html_by_attribute(*pos, **(opts or {}))]
    return FUNCTIONS[fn](*pos, **(opts or {}))


def record(fn, *args):
    case = {'fn': fn, 'args': list(args)}
    try:
        case['value'] = plain(call(fn, list(args)))
    except compat_HTMLParseError as e:
        case['error'] = str(e)
    except HTMLBreakOnClosingTagParser.HTMLBreakOnClosingTagException:
        # The element closed in its own opening tag, as <div/> does.
        case['error'] = 'the element closed in its opening tag'
    return case


ATTRIBUTE_CASES = [
    '<el a="foo" B="bar" c="&#98;az" d=boz empty= noval entity="&amp;" sq=\'"\' dq="\'">',
    '<div>', '<div', '', 'text only', '<a href="x"', '<a href="x">', '<a href=\'x\' href="y">',
    '<img src=a.png alt="&lt;b&gt;" title=&quot;x&quot;>', '<x a="&amp" b="&ampx" c="&amp=x" d="&notit;">',
    '<x a="&#x41;&#65&#0;&#128;&#x110000;&#xD800;&#xFFFE;">', '<x a=&lang;&rang; b="&LT;">',
    '<X A="1" a="2">', '<x \u0130="1" \u212a="2">', '<x/a=1/b=2/>', '<x a = "1"  b  =  \'2\'>',
    '<x a="1"b="2">', '<!-- <x a=1> --><y b=2>', '</x a=1><y b=2>', '<x a="unterminated>', '<x a=">"b>',
    '<?pi a=1?><x b=2>', '<!doctype html><html lang=en>', '<x a=1 /', '<x\ta=1\nb=2\rc=3\fd=4>',
    '<x data-blob="{&quot;a&quot;: 1}">', '<x a=\u00e9t\u00e9 \u00e9=1>', '<x a="&amp;amp;">',
    '<x a="&#x;" b="&#;" c="&#xg;">', '<x a=`1` b=<2>', '<x =1 a=2>', '<x a==1>', '<1x a=2><y b=3>',
    '<x a="1" / b="2">', '<x a b c>', '<x a=1>' * 2,
]

TAG_CASES = [
    ('div', '<div>a</div>'), ('div', '<div class="x">a<div>b</div>c</div>d'), ('div', 'no div here'),
    ('div', '<div class="x"'), ('div', '<div>never closed'), ('div', '<divx>a</divx><div>b</div>'),
    ('a', '<a href="x">link</a>'), ('a', '<a/>'), ('div', '<div/>a</div>'), ('p', '<p>a<b>c</p>'),
    ('p', '<p>a</b></p>'), ('p', '<p>a</p></p>'), ('span', '<span>a<!-- </span> --></span>'),
    ('div', '<div><script>"</div>"</script></div>'), ('div', '<div><style></div></style>x</div>'),
    ('div', '<div><textarea></div></textarea></div>'), ('div', '<div><title></div></title></div>'),
    ('div', '<div><plaintext></div></div>'), ('div', '<div><xmp></div></xmp></div>'),
    ('div', '<div a=">">x</div>'), ('div', '<DIV>x</DIV></div>'), ('div', '<div>&amp;</div>'),
    ('div', '<div><![CDATA[</div>]]></div>'), ('div', '<div><?x</div>?></div>'),
    ('div', '<div><!x</div>></div>'), ('div', '<div></ div></div>'), ('div', '<div></></div>'),
    ('div', '<div><br/><img src=a></div>'), ('li', '<ul><li>a<li>b</ul>'), ('td', '<td>&a</td>'),
    ('div', '<div>&#x41</div>'), ('div', '<div>' + '&' * 40 + '</div>'),
    ('div', '<div>' + 'x' * 50 + '&amp' + '</div>'), ('span', '<span>\u00e9\u0130</span>'),
    ('div', '<div><div></div>'), ('div', '<div></span></div>'), ('script', '<script>a</script>'),
    ('script', '<script>if (a<b) {}</script>'), ('div', '<div><script></div>'),
]

ELEMENTS_CASES = [
    ('get_elements_by_class', 'a', '<div class="a">1</div><p class="b a c">2</p><i class="ab">3</i>'),
    ('get_elements_html_by_class', 'a', '<div class="a">1</div><p class=\'a\'>2</p><span class=a>3</span>'),
    ('get_element_by_class', 'tag', '<a class="tag" href="/t/x">\n  rock\n</a><a class="tag">pop</a>'),
    ('get_element_html_by_class', 'x', 'nothing'),
    ('get_element_by_class', 'x', '<div class="x">&quot;quoted&quot;</div>'),
    ('get_element_by_class', 'x', '<div class="x">"quoted"</div>'),
    ('get_element_by_class', 'x', '<div class="x">"a\nb"</div>'),
    ('get_element_by_class', 'x', '<div class="x">never closed'),
    ('get_element_by_class', 'x', '<div class="x"/>'),
    ('get_element_by_class', 'x.y', '<div class="x.y">1</div><div class="xzy">2</div>'),
    ('get_element_by_id', 'main', '<div id="main">m</div>'),
    ('get_element_by_id', 'main', '<div id=main>m</div>'),
    ('get_element_by_id', 'main', '<div data-id="main">no</div><div id="main">yes</div>'),
    ('get_element_html_by_id', 'music-grid', '<ol id="music-grid" data-client-items="[]"><li>a</li></ol>'),
    ('get_element_by_id', 'a b', '<div id="a b">x</div><div id=a b>y</div>'),
    ('get_element_by_id', '', '<div id="">x</div>'),
    ('get_element_by_attribute', 'itemprop', 'name', '<span itemprop="name">N</span>'),
    ('get_element_by_attribute', 'data-x', '1', '<a data-x = "1">a</a>'),
    ('get_element_by_attribute', 'data-x', '1', '<a title=">" data-x="1">a</a>'),
    ('get_element_by_attribute', 'data-x', '1', '<a title=\'"\' data-x="1">a</a>'),
    ('get_elements_by_attribute', 'data-x', '1', '<a data-x="1">a</a><b data-x=\'1\'>b</b><c data-x=1>c</c>'),
    ('get_elements_by_attribute', 'data-x', '1', '<a data-x="1">a<b data-x="1">b</b></a>'),
    ('get_elements_html_by_attribute', 'data-x', '1', '<a data-x="1">a</a><a data-x="12">b</a>'),
    ('get_elements_by_attribute', 'class', 'a', '<div class="a"></div><span class="a">x</span>'),
    ('get_elements_by_attribute', 'class', 'a', '<div class="a">x</div><span class="a">'),
    ('get_elements_by_attribute', 'class', 'a', '<div class="a"><span>x</div></span>'),
    ('get_elements_by_attribute', 'class', 'a', '<div class="a"></span></div>'),
    ('get_elements_by_attribute', 'x', 'y', '<a\nx="y">1</a><a\tx="y">2</a><ax="y">3</a>'),
    ('get_elements_by_attribute', 'x', 'y+', '<a x="y+">1</a><a x="yy">2</a>'),
    ('get_element_by_attribute', 'x', 'y', '<a:b x="y">1</a:b>'),
    ('get_element_by_attribute', 'x', 'y', '<a-b x="y">1</a-b>'),
    ('get_element_by_attribute', 'x', 'y', '<A x="y">1</A>'),
    ('get_element_by_attribute', 'x', 'y', '<a X="y">1</a>'),
    ('get_element_by_attribute', 'x', 'y', '<a x="Y">1</a><a x="y">2</a>'),
    ('get_element_by_attribute', 'x', 'y', '<a x="y">&lt;b&gt; &#233; &eacute;</a>'),
]

OPTION_CASES = [
    ('get_elements_by_attribute', 'x', 'y', '<a x="y">1</a><b x="y">2</b>', {'tag': 'b'}),
    ('get_elements_by_attribute', 'x', 'y.', '<a x="y.">1</a><a x="yz">2</a>', {'escape_value': False}),
    ('get_elements_by_attribute', 'x', 'y.', '<a x="y.">1</a><a x="yz">2</a>', {'escape_value': True}),
    ('get_element_by_id', 'm.*', '<div id="main">m</div>', {'escape_value': False}),
    ('get_element_html_by_id', 'main', '<div id="main">m</div><span id="main">s</span>', {'tag': 'span'}),
    ('get_elements_text_and_html_by_attribute', 'x', 'y', '<a x="y">"1"</a><b x=y>&amp;</b>', {}),
    ('get_elements_html_by_attribute', 'x', '[^"]+', '<a x="one">1</a><a x="two">2</a>', {'escape_value': False}),
]

TOKENS = [
    '<div>', '</div>', '<div class="a">', '<div class="a b">', '<div class=a>', '<span>', '</span>',
    '<span id="m">', '<p>', '</p>', '<br/>', '<br>', '<img src="x.png">', '<a href=\'/x\' class="b">',
    '</a>', '<div/>', '<!-- c -->', '<!--', '-->', '<script>', '</script>', '<style>', '</style>',
    '<textarea>', '</textarea>', '<title>', '</title>', '<![CDATA[', ']]>', '<?pi?>', '<!doctype html>',
    '</ div>', '</>', '<', '>', '"', "'", '=', '&amp;', '&lt;', '&a', '&', '&#65', '&#x42;', ';', ' ',
    '\n', 'x', 'yz', 'text', '\u00e9', '\u0130', '\u4e2d', 'class="a"', 'id=m', ' a=1', '/>', '<DIV>',
    '</DIV>', '<li>', '</li>', '<x a="&quot;">', '<p class="a" id="m">', '</div >', '</div\n>',
]


def random_html(rng, n):
    return ''.join(rng.choice(TOKENS) for _ in range(n))


def main():
    cases = []
    for html in ATTRIBUTE_CASES:
        cases.append(record('extract_attributes', html))
    for tag, html in TAG_CASES:
        cases.append(record('get_element_text_and_html_by_tag', tag, html))
    for fn, *args in ELEMENTS_CASES + OPTION_CASES:
        cases.append(record(fn, *args))
    rng = random.Random(20261220)
    for _ in range(300):
        cases.append(record('extract_attributes', random_html(rng, rng.randint(1, 8))))
    for _ in range(400):
        tag = rng.choice(['div', 'span', 'p', 'a', 'script'])
        cases.append(record('get_element_text_and_html_by_tag', tag, random_html(rng, rng.randint(1, 30))))
    for _ in range(400):
        html = random_html(rng, rng.randint(1, 30))
        pick = rng.randrange(4)
        if pick == 0:
            cases.append(record('get_elements_by_class', rng.choice(['a', 'b']), html))
        elif pick == 1:
            cases.append(record('get_elements_html_by_class', rng.choice(['a', 'b']), html))
        elif pick == 2:
            cases.append(record('get_elements_text_and_html_by_attribute', 'id', 'm', html, {}))
        else:
            cases.append(record('get_elements_by_attribute', 'href', '/x', html, {'tag': 'a'}))
    print(json.dumps({'cases': cases}, ensure_ascii=False, indent=0))


if __name__ == '__main__':
    main()
