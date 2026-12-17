return {
  name = "bad-url",
  hosts = { "bad-url.example.com" },
  extract = function(url)
    return { media = { { kind = "video", url = "javascript:alert(1)" } } }
  end,
}
