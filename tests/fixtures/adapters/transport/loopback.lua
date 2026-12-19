-- Used by the transport test against its loopback HTTP server. The page URL
-- http://127.0.0.1:<port>/t/<path> fetches /<path> and reports what came back
-- in the title.
return {
  name = "loopback",
  hosts = { "127.0.0.1" },
  extract = function(url)
    local base, path = url:match("^(https?://[^/]+)/t(/.*)$")
    if not path then
      return nil
    end
    local options
    if path == "/echo" then
      options = { method = "POST", body = "ping", headers = { ["X-Test"] = "yes", ["Content-Type"] = "text/plain" } }
    elseif path == "/post-303" or path == "/post-307" then
      options = { method = "POST", body = "ping", headers = { ["Content-Type"] = "text/plain" } }
    elseif path == "/cookies/own" then
      options = { headers = { Cookie = "mine=1" } }
    elseif path == "/redirect-file" or path == "/missing" then
      options = { require_ok = true }
    end
    local r = mmrl.fetch(base .. path, options)
    local summary = table.concat({
      tostring(r.status), r.url, r.content_type or "-", r.headers["x-multi"] or "-", r.body,
    }, "|")
    return { title = summary, media = { { kind = "video", url = r.url } } }
  end,
}
