-- Names a variant, then gives another name when run as it.
local VARIANT = ...
return {
  name = VARIANT and "something-else" or "wrong",
  hosts = { "wrong.example.com" },
  variants = (not VARIANT) and { "wrong:two" } or nil,
  extract = function(url) return nil end,
}
