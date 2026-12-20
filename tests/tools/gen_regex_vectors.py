"""Record what Python's re does, for mmrl's regex test.

Each case is a pattern, flags and a text. For each, Python's answer is
kept: the error re.compile raises, or the spans of every match finditer
finds (all groups), and, where a replacement is given, what re.sub makes
of it. The corpus is handwritten cases plus random small patterns, seeded
so the file is the same on every run.

    python -I tests/tools/gen_regex_vectors.py > tests/fixtures/regex_vectors.json
"""
import json
import random
import re
import sys

FLAGS = {"i": re.I, "m": re.M, "s": re.S, "x": re.X, "a": re.A}

CASES = [
    # literals, classes, anchors
    ("abc", "", "xxabcxxabc", None),
    ("a.c", "", "abc a\nc", None),
    ("a.c", "s", "abc a\nc", None),
    ("^ab", "", "ab\nab", None),
    ("^ab", "m", "ab\nab", None),
    ("ab$", "", "ab\nab\n", None),
    ("ab$", "m", "ab\nab\n", None),
    (r"\Aab", "m", "ab\nab", None),
    (r"ab\Z", "", "ab\nab\n", None),
    ("$", "", "a\n", None),
    ("$", "m", "a\nb\n", None),
    ("^", "m", "a\nb\n", None),
    (r"\bfoo\b", "", "foo food foo.", None),
    (r"\Bo\B", "", "foo boot", None),
    (r"\b", "", "", None),
    (r"\B", "", "", None),
    (r"\B", "", "ab", None),
    ("[abc]+", "", "xabcbay", None),
    ("[^abc]+", "", "xabcbay", None),
    ("[a-z0-9_-]+", "", "Hello-World_42!", None),
    ("[]a]", "", "]a[", None),
    ("[^]a]", "", "]a[", None),
    (r"[\]]", "", "a]b", None),
    ("[a-]", "", "x-a", None),
    (r"[\d\s]+", "", "a1 2\tb", None),
    (r"[\w.]+@[\w.]+", "", "mail me@example.com now", None),
    (r"\d+", "", "a 12 b ٣٤ c", None),
    (r"\d+", "a", "a 12 b ٣٤ c", None),
    (r"\w+", "", "héllo wörld_1", None),
    (r"\w+", "a", "héllo wörld_1", None),
    (r"\s+", "", "a \u00a0\u2003b\x1cc", None),
    (r"\S+", "", "a \u00a0\u2003b", None),
    (r"\W+", "", "a, b; c", None),
    (r"\D+", "", "a1b22c", None),
    # case folding
    ("abc", "i", "ABC aBc", None),
    ("[a-z]+", "i", "Hello WORLD", None),
    ("straße", "i", "STRASSE straße STRAßE", None),
    ("ſ", "i", "s S ſ", None),
    ("k", "i", "K \u212a k", None),
    ("k", "ia", "K \u212a k", None),
    ("[k]", "i", "K \u212a k", None),
    ("σ", "i", "Σ ς σ", None),
    ("[^a]", "i", "aAb", None),
    # quantifiers
    ("a*", "", "baaa", None),
    ("a+?", "", "aaa", None),
    ("a*?b", "", "aaab", None),
    ("a{2}", "", "aaaaa", None),
    ("a{2,}", "", "aaaaa a", None),
    ("a{,2}", "", "aaaaa", None),
    ("a{2,3}?", "", "aaaaa", None),
    ("a{3,2}", "", "", None),
    ("a{", "", "a{", None),
    ("a{1", "", "a{1", None),
    ("a{x}", "", "a{x}", None),
    ("a{,}", "", "a{,}", None),
    ("x{0}y", "", "xy y", None),
    ("a++", "", "aaa", None),
    ("a*+a", "", "aaa", None),
    ("a?+", "", "aa", None),
    ("a{1,2}+", "", "aaa", None),
    ("*a", "", "", None),
    ("a**", "", "", None),
    ("a*{2}", "", "", None),
    ("(?:)*", "", "ab", None),
    ("(a*)*", "", "aab", None),
    ("(a*)+", "", "aab", None),
    ("(a|b*)*", "", "abba", None),
    ("(a*?)*?b", "", "aab", None),
    ("(?:a?)*?y", "", "ay", None),
    ("(a?)*", "", "aa", None),
    ("(?:ab|a)*c", "", "ababac", None),
    ("(a{0,2})*b", "", "aaab", None),
    # groups
    ("(a)(b)?", "", "ab a", None),
    ("(?P<x>a)(?P<y>b)", "", "ab", None),
    ("(?P<x>a)(?P=x)", "", "aa ab", None),
    (r"(a)\1", "", "aa ab", None),
    (r"(a)|\1", "", "ab", None),
    (r"(a)|b\1", "", "ab", None),
    (r"(?i)(a)\1", "", "aA", None),
    ("(?:ab)+", "", "ababx", None),
    ("(a|ab)(c|bcd)(d*)", "", "abcd", None),
    ("((a)|b)+", "", "ab", None),
    ("(a)|(b)", "", "ab", None),
    ("(?P<n>", "", "", None),
    ("(?P<1>a)", "", "", None),
    ("(?P<x>a)(?P<x>b)", "", "", None),
    ("(?P=y)", "", "", None),
    (r"\2(a)(b)", "", "", None),
    (r"(a)\2", "", "", None),
    ("(a", "", "", None),
    ("a)", "", "", None),
    ("()", "", "ab", None),
    ("(?#comment)a", "", "a", None),
    ("(?#unterminated", "", "", None),
    # lookaround
    ("a(?=b)", "", "ab ac", None),
    ("a(?!b)", "", "ab ac", None),
    ("(?<=a)b", "", "ab cb", None),
    ("(?<!a)b", "", "ab cb", None),
    ("(?<=ab|cd)e", "", "abe cde xe", None),
    ("(?<=a|bc)d", "", "", None),
    ("(?<=a*)b", "", "", None),
    ("(?<=(a))b", "", "ab", None),
    (r"(?<=(a)\1)b", "", "", None),
    ("(?<=^)a", "", "aa", None),
    ("(?=(a+))a*b", "", "aaab", None),
    ("(?!(a))b", "", "ab", None),
    (r"(?<=[+-])\d+", "", "+05:00 -3", None),
    # atomic, conditional
    ("(?>a+)b", "", "aaab", None),
    ("(?>a+)a", "", "aaa", None),
    ("(?>a|ab)c", "", "abc", None),
    ("(<)?a(?(1)>)", "", "<a> a <a", None),
    ("(?P<q>')?b(?(q)')", "", "'b' b 'b", None),
    ("(a)?(?(1)b|c)", "", "ab c ac", None),
    ("(?(1)a)", "", "", None),
    ("(?(x)a)", "", "", None),
    ("(a)(?(1)b|c|d)", "", "", None),
    # flags
    ("(?i)abc", "", "ABC", None),
    ("a(?i)bc", "", "aBC", None),
    ("(?i:a)b", "", "Ab AB", None),
    ("(?-i:a)b", "i", "aB AB", None),
    ("(?s:.)", "", "\n", None),
    ("(?m)^a", "", "b\na", None),
    ("(?x) a b # comment\n c", "", "abc", None),
    ("a b", "x", "ab a b", None),
    (r"a\ b", "x", "ab a b", None),
    ("[ a]", "x", " a", None),
    ("(?a)\\w+", "", "héllo", None),
    ("(?u)\\w+", "", "héllo", None),
    ("(?au)a", "", "", None),
    ("(?L)a", "", "", None),
    ("(?z)a", "", "", None),
    ("(?i", "", "", None),
    ("(?-)a", "", "", None),
    ("(?i-i:a)", "", "", None),
    # escapes
    (r"\x41\u0042\U00000043", "", "ABC", None),
    (r"\101\0\07", "", "A\x00\x07", None),
    (r"\n\t\r\f\v\a", "", "\n\t\r\f\v\x07", None),
    (r"\.\*\+\?", "", ".*+?", None),
    (r"\q", "", "", None),
    (r"\x4", "", "", None),
    (r"\u12", "", "", None),
    (r"\U0011ffff", "", "", None),
    ("\\", "", "", None),
    (r"[\b]", "", "\x08", None),
    (r"[\z]", "", "", None),
    (r"[a-\d]", "", "", None),
    ("[z-a]", "", "", None),
    ("[abc", "", "", None),
    (r"\777", "", "", None),
    (r"\08", "", "\x008", None),
    (r"(a)\10", "", "a\x08", None),
    # alternation
    ("a|b|", "", "abc", None),
    ("|a", "", "ab", None),
    ("ab|a", "", "ab", None),
    ("x(?:ab|a)y", "", "xay xaby", None),
    # sub and templates
    ("a", "", "banana", "o"),
    ("(a)(n)", "", "banana", r"\2\1"),
    ("(?P<v>a)", "", "banana", r"[\g<v>]"),
    ("(a)", "", "banana", r"\g<1>0"),
    ("(a)", "", "banana", r"\g<0>!"),
    ("x*", "", "abc", "-"),
    ("", "", "abc", "-"),
    ("a|", "", "abc", "-"),
    ("(a)|b", "", "ab", r"[\1]"),
    ("a", "", "abc", r"\n\t\\"),
    ("a", "", "abc", r"\q"),
    ("a", "", "abc", r"\2"),
    ("a", "", "abc", r"\g<x>"),
    ("a", "", "abc", r"\g<"),
    ("(a)", "", "abc", r"\g<01>"),
    ("a", "", "abc", "\\"),
    ("a", "", "abc", r"\x41"),
    # site-shaped
    (r'<meta[^>]+property=(["\'])og:title\1[^>]+content=(["\'])(?P<content>.*?)\2', "", '<meta property="og:title" content="A &amp; B"/>', None),
    (r'(?s)<script[^>]*>\s*window\.__DATA__\s*=\s*({.+?})\s*;?\s*</script>', "", '<script>window.__DATA__ = {"a": 1};</script>', None),
    (r"(?:https?://)?(?:www\.)?streamable\.com/(?:[es]/)?(?P<id>\w+)", "", "https://streamable.com/e/dnd1", None),
    (r"(?P<y>\d{4})-(?P<m>\d\d)-(?P<d>\d\d)(?:[T ](?P<t>\d\d:\d\d(?::\d\d)?))?", "", "2024-05-01T12:30:15Z 1999-12-31", None),
    (r"(?:Z$| ?(?P<sign>\+|-)(?P<hours>[0-9]{2}):?(?P<minutes>[0-9]{2})$)", "", "2024-05-01T12:30:15+0530", None),
    (r"(?<=\d)(?=(?:\d{3})+(?!\d))", "", "1234567", ","),
]


def flag_value(spec):
    v = 0
    for ch in spec:
        v |= FLAGS[ch]
    return v


def record(pattern, flags, text, repl):
    case = {"p": pattern, "f": flags, "t": text}
    try:
        rx = re.compile(pattern, flag_value(flags))
    except re.error as e:
        case["error"] = str(e)
        return case
    spans = []
    for m in rx.finditer(text):
        spans.append([x for g in range(rx.groups + 1) for x in m.span(g)])
    case["iter"] = spans
    fm = rx.fullmatch(text)
    case["full"] = None if fm is None else list(fm.span())
    mm = rx.match(text)
    case["match"] = None if mm is None else list(mm.span())
    if repl is not None:
        case["r"] = repl
        try:
            case["sub"] = rx.sub(repl, text)
        except (re.error, IndexError) as e:
            case["suberr"] = str(e)
    return case


def fuzz(rng, n):
    atoms = ["a", "b", ".", "[ab]", "[^a]", "\\b", "^", "$", "\\w", "\\s", "(?:a|b)", "a|b", ""]
    def gen(depth):
        out = ""
        for _ in range(rng.randint(1, 3)):
            r = rng.random()
            if depth < 3 and r < 0.2:
                kind = rng.choice(["(", "(?:", "(?=", "(?!", "(?<=", "(?<!", "(?>"])
                inner = gen(depth + 1)
                if rng.random() < 0.3:
                    inner += "|" + gen(depth + 1)
                out += kind + inner + ")"
            else:
                out += rng.choice(atoms)
            if rng.random() < 0.35:
                out += rng.choice(["*", "+", "?", "*?", "+?", "??", "{0,2}", "{1,2}?", "*+", "{2}"])
        return out
    found = []
    while len(found) < n:
        p = gen(0)
        if rng.random() < 0.15:
            p = "(a)" + p + "\\1"
        flags = rng.choice(["", "", "i", "m", "s"])
        text = "".join(rng.choice("ab \nAB") for _ in range(rng.randint(0, 8)))
        repl = rng.choice([None, None, "-", r"[\g<0>]"])
        found.append(record(p, flags, text, repl))
    return found


def fuzz_wide(rng, n):
    """Wider atoms and texts: classes, escapes, backrefs, conditionals, non-ASCII."""
    atoms = ["a", "B", "é", "ß", "1", "-", r"\d", r"\D", r"\W", r"\S", r"\B", r"\A", r"\Z", "[a-cé]",
             r"[^\s1]", r"[\w-]", "(?i:a)", "(?-i:a)", "(?P<n>a|b)", "(?P=n)", r"\2", "(?(1)a|b)", "(?(n)é)",
             r"\x61", r"\u00e9", r"\.", "(?s:.)", "(?#c)", "{", "}", "]", "a{1,}", "(?:)"]

    def gen(depth):
        out = ""
        for _ in range(rng.randint(1, 4)):
            if depth < 2 and rng.random() < 0.25:
                kind = rng.choice(["(", "(?:", "(?=", "(?<=", "(?<!", "(?>", "(?P<n>"])
                inner = gen(depth + 1)
                if rng.random() < 0.3:
                    inner += "|" + gen(depth + 1)
                out += kind + inner + ")"
            else:
                out += rng.choice(atoms)
            if rng.random() < 0.3:
                out += rng.choice(["*", "+", "?", "*?", "??", "{0,3}", "{2,}", "?+", "{1}"])
        return out

    found = []
    while len(found) < n:
        p = gen(0)
        flags = rng.choice(["", "i", "m", "s", "x", "a", "im"])
        text = "".join(rng.choice("abAB1-éÉßẞK \n") for _ in range(rng.randint(0, 10)))
        repl = rng.choice([None, None, r"<\g<0>>", r"\1", r"\g<n>"])
        found.append(record(p, flags, text, repl))
    return found


def main():
    cases = [record(p, f, t, r) for p, f, t, r in CASES]
    rng = random.Random(20261220)
    cases += fuzz(rng, 3000)
    cases += fuzz_wide(rng, 3000)
    json.dump({"python": sys.version.split()[0], "cases": cases}, sys.stdout, ensure_ascii=False, indent=0)
    sys.stdout.write("\n")


if __name__ == "__main__":
    main()
