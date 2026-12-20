-- Checks the mmrl.* helper functions. Any mismatch raises an error.
local function expect(actual, expected, what)
  if actual ~= expected then
    error(what .. ": expected " .. tostring(expected) .. ", got " .. tostring(actual), 2)
  end
end

return {
  name = "helpers",
  hosts = { "helpers.example.com" },
  extract = function(url)
    local base = "https://a.example.com/b/c/d?q=1#f"
    expect(mmrl.resolve_url(base, "e"), "https://a.example.com/b/c/e", "relative path")
    expect(mmrl.resolve_url(base, "../e"), "https://a.example.com/b/e", "dot-dot")
    expect(mmrl.resolve_url(base, "../../../../e"), "https://a.example.com/e", "dot-dot above root")
    expect(mmrl.resolve_url(base, "./"), "https://a.example.com/b/c/", "dot")
    expect(mmrl.resolve_url(base, "/x/./y/../z"), "https://a.example.com/x/z", "absolute path")
    expect(mmrl.resolve_url(base, "?r=2"), "https://a.example.com/b/c/d?r=2", "query only")
    expect(mmrl.resolve_url(base, "#g"), "https://a.example.com/b/c/d?q=1#g", "fragment only")
    expect(mmrl.resolve_url(base, ""), "https://a.example.com/b/c/d?q=1", "empty")
    expect(mmrl.resolve_url(base, "//cdn.example.com/v.mp4"), "https://cdn.example.com/v.mp4", "scheme-relative")
    expect(mmrl.resolve_url(base, "  HTTP://X.Example.COM:8080  "), "http://x.example.com:8080/", "absolute")
    expect(mmrl.resolve_url(base, "javascript:alert(1)"), nil, "non-http scheme")
    expect(mmrl.resolve_url(base, "data:video/mp4;base64,AAAA"), nil, "data URL")
    expect(mmrl.resolve_url("not a url", "x"), nil, "bad base")

    expect(mmrl.html_unescape("&#x41;&#66;&amp;&lt;&gt;&quot;&apos;&bogus;&#0;&#X41;&#65z;"), "AB&<>\"'&bogus;\0&#X41;A", "entities")

    local v = mmrl.json_decode('{"s":"Caf\\u00e9 \\ud83c\\udf05","n":-12,"f":1.5e2,"big":12345678901234567890,' ..
                               '"t":true,"z":null,"a":[1,[2,{}]],"lone":"\\ud800"}')
    expect(v.s, "Caf\u{e9} \u{1F305}", "unicode escapes")
    expect(math.type(v.n), "integer", "integer type")
    expect(v.n, -12, "integer")
    expect(v.f, 150.0, "float")
    expect(math.type(v.big), "float", "big integer becomes float")
    expect(v.t, true, "true")
    expect(v.z, mmrl.null, "null")
    expect(v.a[2][1], 2, "nested array")
    expect(v.lone, "\u{FFFD}", "lone surrogate")
    for _, bad in ipairs({ "", "{", "[1,]", "01", "1.", "\"\\x\"", "{\"a\" 1}", "tru", "\"a\nb\"", "1 2" }) do
      expect(pcall(mmrl.json_decode, bad), false, "rejects " .. bad)
    end
    local deep = string.rep("[", 600) .. string.rep("]", 600)
    expect(pcall(mmrl.json_decode, deep), false, "rejects deep nesting")

    expect(pcall(mmrl.fetch, "file:///etc/passwd"), false, "fetch rejects file URLs")
    return { media = { { kind = "image", url = "https://helpers.example.com/ok.png" } } }
  end,
}
