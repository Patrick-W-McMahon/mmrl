-- Checks mmrl.re_*: Python's re for adapters. Any mismatch raises an error.
local function expect(actual, expected, what)
  if actual ~= expected then
    error(what .. ": expected " .. tostring(expected) .. ", got " .. tostring(actual), 2)
  end
end

return {
  name = "regex",
  hosts = { "regex.example.com" },
  extract = function(url)
    local page = '<meta property="og:title" content="Caf\u{e9} &amp; more">\n' ..
                 '<script>window.__DATA__ = {"id": 42};</script>'

    -- search: match table, then where the match starts and ends, as string.find gives them
    local m, s, e = mmrl.re_search([[property=(["'])og:title\1\s+content=(["'])(?P<content>.*?)\2]], page)
    expect(m.content, "Caf\u{e9} &amp; more", "named group")
    expect(m[3], m.content, "numbered group")
    expect(m[1], '"', "group 1")
    expect(s, 7, "start")
    expect(e, page:find(">", 1, true) - 1, "end")
    expect(m[0], page:sub(s, e), "whole match")
    expect(mmrl.re_search("nope", page), nil, "no match")

    -- groups that took no part are left out
    m = mmrl.re_search("(a)|(b)", "b")
    expect(m[1], nil, "unmatched group")
    expect(m[2], "b", "matched group")

    -- lookbehind, flags, init
    expect(mmrl.re_search([[(?<=\+)\d+]], "x+05")[0], "05", "lookbehind")
    expect(mmrl.re_search("CAF\u{c9}", page, "i")[0], "Caf\u{e9}", "ignorecase beyond ASCII")
    expect(mmrl.re_search("^<script", page), nil, "^ without m")
    expect(mmrl.re_search("^<script", page, "m")[0], "<script", "^ with m")
    local _, s2 = mmrl.re_search("<", page, nil, 2)
    expect(s2, page:find("<", 2, true), "init")
    expect(mmrl.re_search("e", "abc", nil, 10), nil, "init past the end")
    -- positions count bytes: e acute is two
    local _, s3, e3 = mmrl.re_search("\u{e9}", "caf\u{e9}!")
    expect(s3, 4, "byte start")
    expect(e3, 5, "byte end")
    expect(mmrl.re_search(".", "\u{e9}")[0], "\u{e9}", "dot is a code point")

    -- match and fullmatch are anchored
    expect(mmrl.re_match("b", "ab"), nil, "match anchors")
    expect(mmrl.re_match("a", "ab")[0], "a", "match")
    expect(mmrl.re_fullmatch("a", "ab"), nil, "fullmatch")
    expect(mmrl.re_fullmatch("a.", "ab")[0], "ab", "fullmatch whole")

    -- findall as Python returns it
    local all = mmrl.re_findall([[\d+]], "a1b22c333")
    expect(#all, 3, "findall count")
    expect(all[3], "333", "findall item")
    all = mmrl.re_findall("(a)(x)?", "aa")
    expect(all[1][1], "a", "findall tuple")
    expect(all[1][2], "", "findall unmatched group")
    expect(#mmrl.re_findall("", "abc"), 4, "empty matches")

    -- gmatch walks matches as re.finditer does
    local seen = {}
    for g in mmrl.re_gmatch("(?P<k>\\w+)=(?P<v>\\w*)", "a=1&b=&c=3") do seen[#seen + 1] = g.k .. ":" .. g.v end
    expect(table.concat(seen, ","), "a:1,b:,c:3", "gmatch")

    -- sub with a template, a count and a function
    expect(mmrl.re_sub("(\\w+)@(\\w+)", "\\2 at \\g<1>", "me@here"), "here at me", "sub template")
    local out, n = mmrl.re_sub("a", "o", "banana", 2)
    expect(out, "bonona", "sub count")
    expect(n, 2, "sub made")
    expect(mmrl.re_sub("x*", "-", "abc"), "-a-b-c-", "sub empty matches")
    expect(mmrl.re_sub("\\d+", function(g) return tostring(tonumber(g[0]) * 2) end, "a1b22"), "a2b44", "sub function")
    expect(mmrl.re_sub("(?<=\\d)(?=(?:\\d{3})+(?!\\d))", ",", "1234567"), "1,234,567", "sub lookaround")

    -- split, with groups and mmrl.null for groups that took no part
    local parts = mmrl.re_split("(,)|;", "a,b;c")
    expect(#parts, 5, "split pieces")
    expect(parts[2], ",", "split group")
    expect(parts[4], mmrl.null, "split unmatched group")
    expect(parts[5], "c", "split last")
    expect(#mmrl.re_split(",", "a,b,c", 1), 2, "maxsplit")

    expect(mmrl.re_escape("a.b*c"), "a\\.b\\*c", "escape")

    -- what Python refuses, mmrl refuses with Python's reason
    local ok, err = pcall(mmrl.re_search, "a**", "a")
    expect(ok, false, "bad pattern")
    expect(err:find("multiple repeat at position 2", 1, true) ~= nil, true, "Python's reason: " .. tostring(err))
    ok, err = pcall(mmrl.re_search, "(?<=a+)b", "b")
    expect(err:find("look-behind requires fixed-width pattern", 1, true) ~= nil, true, "lookbehind width")
    ok = pcall(mmrl.re_search, "a", "a", "q")
    expect(ok, false, "bad flag")
    ok = pcall(mmrl.re_sub, "a", "\\9", "a")
    expect(ok, false, "bad group in template")
    ok = pcall(mmrl.re_sub, "a", function() return 1 end, "a")
    expect(ok, false, "function must return a string")

    return { media = { { kind = "image", url = "https://regex.example.com/ok.png" } } }
  end,
}
