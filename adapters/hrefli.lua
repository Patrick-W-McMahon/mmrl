-- href.li links (href.li/?<address>): the address after the question mark, handed on to whatever reads it, as
-- yt-dlp's HrefLiRedirectIE does.

local VALID = { [[https?://href\.li/\?(?P<url>.+)]] }

return {
  name = "href.li",
  key = "HrefLiRedirect",
  hosts = { "href.li" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    return { type = "url", url = m.url }
  end,
}
