return {
  name = "duplicate-format",
  hosts = { "dup.example.com" },
  extract = function(url)
    return { media = {
      { kind = "video", url = "https://dup.example.com/a.mp4", format_id = "same" },
      { kind = "video", url = "https://dup.example.com/b.mp4", format_id = "same" },
    } }
  end,
}
