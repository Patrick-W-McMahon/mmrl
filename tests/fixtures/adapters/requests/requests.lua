-- Checks mmrl.fetch request options and response fields against the test's
-- echo callback. Any mismatch raises an error.
local function expect(actual, expected, what)
  if actual ~= expected then
    error(what .. ": expected " .. tostring(expected) .. ", got " .. tostring(actual), 2)
  end
end

return {
  name = "requests",
  hosts = { "requests.example.com" },
  extract = function(url)
    local r = mmrl.fetch("https://requests.example.com/echo", {
      method = "POST",
      body = "a=1&b=2",
      headers = { ["X-Two"] = "2", ["X-One"] = "1", ["Content-Type"] = "application/x-www-form-urlencoded" },
    })
    expect(r.status, 200, "status")
    -- The instance's headers (mmrl_set_http_headers; a User-Agent by default) follow the request's own.
    expect((r.body:gsub("User%-Agent: mmrl/[^\n]*\n", "User-Agent: UA\n")),
           "POST\nContent-Type: application/x-www-form-urlencoded\nX-One: 1\nX-Two: 2\nUser-Agent: UA\n\na=1&b=2", "echoed request")
    expect(r.content_type, "text/html", "content_type")
    expect(r.headers["content-type"], "Text/HTML; charset=utf-8", "raw content-type")
    expect(r.headers["x-multi"], "a, b", "repeated headers")
    expect(r.truncated, false, "truncated")

    expect(mmrl.fetch("https://requests.example.com/echo", { body = "x" }).body:sub(1, 4), "POST", "body implies POST")
    expect(mmrl.fetch("https://requests.example.com/echo", { method = "HEAD" }).body:sub(1, 4), "HEAD", "HEAD")
    expect(mmrl.fetch("https://requests.example.com/echo").body:sub(1, 3), "GET", "default GET")

    local short = mmrl.fetch("https://requests.example.com/echo", { max_bytes = 3, truncate = true })
    expect(short.body, "GET", "truncated body")
    expect(short.truncated, true, "truncated flag")
    expect(pcall(mmrl.fetch, "https://requests.example.com/echo", { max_bytes = 3 }), false, "over max_bytes fails")

    local missing = mmrl.fetch("https://requests.example.com/missing")
    expect(missing.status, 404, "404 is returned")
    expect(pcall(mmrl.fetch, "https://requests.example.com/missing", { require_ok = true }), false, "require_ok")

    expect(pcall(mmrl.fetch, url, { method = "PUT" }), false, "bad method")
    expect(pcall(mmrl.fetch, url, { method = "GET", body = "x" }), false, "body needs POST")
    expect(pcall(mmrl.fetch, url, { headers = { Host = "evil.example" } }), false, "Host header")
    expect(pcall(mmrl.fetch, url, { headers = { ["X-A"] = "1\r\nX-B: 2" } }), false, "header injection")
    expect(pcall(mmrl.fetch, url, { headers = { ["Bad Name"] = "1" } }), false, "bad header name")
    expect(pcall(mmrl.fetch, url, { max_bytes = 0 }), false, "max_bytes must be positive")
    expect(pcall(mmrl.fetch, url, { truncate = "yes" }), false, "truncate must be a boolean")

    -- Non-ASCII bytes in the path are percent-encoded before any transport sees them.
    expect(mmrl.fetch("https://requests.example.com/caf\u{e9}").url, "https://requests.example.com/caf%C3%A9", "wire URL")

    return {
      media = {
        { kind = "video", url = "https://requests.example.com/live/master.m3u8" },
        { kind = "video", url = "https://requests.example.com/v.MPD" },
        { kind = "video", url = "https://requests.example.com/v.mp4", protocol = "dash" },
        { kind = "video", url = "https://requests.example.com/play", mime_type = "application/vnd.apple.mpegurl" },
        { kind = "video", url = "https://requests.example.com/v.mp4" },
      },
    }
  end,
}
