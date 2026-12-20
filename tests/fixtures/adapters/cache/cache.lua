-- Keeps a counter and a table in the cache, for discover_test.c's cache checks.
return {
  name = "cache",
  hosts = { "cache.example" },

  extract = function(url)
    local what = url:match("^https://cache%.example/(%w+)$")
    if not what then return nil end
    local title
    if what == "count" then
      local n = mmrl.cache_load("counter", "runs", 0)
      mmrl.cache_store("counter", "runs", n + 1)
      title = tostring(n)
    elseif what == "table" then
      mmrl.cache_store("things", "a key/with ünicode", { list = { 1, "two", mmrl.null }, flag = true })
      local t = mmrl.cache_load("things", "a key/with ünicode")
      title = mmrl.json_encode(t)
    elseif what == "old" then
      local v = mmrl.cache_load("counter", "runs", "default", { min_ver = "999.1" })
      title = tostring(v)
    elseif what == "missing" then
      title = tostring(mmrl.cache_load("counter", "nothing", "default"))
    elseif what == "badsection" then
      mmrl.cache_load("bad/section", "x")
    end
    return { id = what, title = title, media = { { kind = "video", url = "https://cache.example/v.mp4", ext = "mp4" } } }
  end,
}
