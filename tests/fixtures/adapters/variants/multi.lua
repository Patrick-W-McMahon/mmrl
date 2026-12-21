-- One file that makes two adapters: the second runs the same code under its own name.
local VARIANT = ...
local NAME = VARIANT or "multi"

return {
  name = NAME,
  key = VARIANT and "MultiTwo" or "Multi",
  hosts = { VARIANT and "two.example.com" or "one.example.com" },
  variants = (not VARIANT) and { "multi:two" } or nil,
  extract = function(url)
    return { id = NAME, title = NAME, media = { { kind = "video", url = "https://cdn.example.com/a.mp4", ext = "mp4" } } }
  end,
}
