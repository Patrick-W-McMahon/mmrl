-- Takes only app links: exampleapp://video/<id>.
return {
  name = "app",
  schemes = { "exampleapp" },
  urls = { [[exampleapp://video/(?P<id>\d+)]] },
  extract = function(url)
    local id = mmrl.re_match([[exampleapp://video/(?P<id>\d+)]], url).id
    return { id = id, title = "App " .. id, media = { { kind = "video", url = "https://cdn.example.com/a.mp4", ext = "mp4" } } }
  end,
}
