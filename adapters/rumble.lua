-- Rumble video pages (rumble.com/v<id>-<title>.html), as yt-dlp's RumbleIE reads them: the
-- page's embedded player, handed to the RumbleEmbed adapter, with the page's counts,
-- description and start time added.

local VALID = [[https?://(?:www\.)?rumble\.com/(?P<id>v(?!ideos)[\w.-]+)[^/]*$]]
local EMBED_VALID = [[https?://(?:www\.)?rumble\.com/embed/(?:[0-9a-z]+\.)?(?P<id>[0-9a-z]+)]]
local EMBED = [=[(?:<(?:script|iframe)[^>]+\bsrc=|["\']embedUrl["\']\s*:\s*)["\'](?P<url>https?://(?:www\.)?rumble\.com/embed/(?:[0-9a-z]+\.)?(?P<id>[0-9a-z]+))]=]
local PLAY = [=[<script>[^<]*\bRumble\(\s*"play"\s*,\s*{[^}]*[\'"]?video[\'"]?\s*:\s*[\'"](?P<id>[0-9a-z]+)[\'"]]=]

-- RumbleEmbedIE._extract_embed_urls: the first embed link on the page.
local function embed_url(url, webpage)
  for m in mmrl.re_gmatch(EMBED, webpage) do
    local found = mmrl.urljoin(url, mmrl.html_unescape(m.url))
    if found and mmrl.re_match(EMBED_VALID, found) then return found end
  end
  for m in mmrl.re_gmatch(PLAY, webpage) do
    return "https://rumble.com/embed/" .. m.id
  end
  return nil
end

local function search(pattern, webpage)
  local m = mmrl.re_search(pattern, webpage)
  return m and m[1] or nil
end

return {
  name = "Rumble",
  hosts = { "rumble.com", "www.rumble.com" },
  urls = { VALID },

  extract = function(url)
    local m = mmrl.re_match(VALID, url)
    if not m then return nil end
    local page_id = m.id

    mmrl.report(page_id .. ": Downloading webpage")
    local webpage = mmrl.fetch(url, { require_ok = true, note = "Unable to download webpage", video_id = page_id }).body
    local found = embed_url(url, webpage)
    if not found then mmrl.unsupported(url) end

    return {
      type = "url",
      transparent = true,
      ie = "RumbleEmbed",
      url = found,
      release_timestamp = mmrl.parse_iso8601(search([[(?:Livestream begins|Streamed on):\s+<time datetime="([^"]+)]], webpage)),
      view_count = mmrl.int_or_none(search([["userInteractionCount"\s*:\s*(\d+)]], webpage)),
      like_count = mmrl.parse_count(search([[<span data-js="rumbles_up_votes">\s*([\d,.KM]+)]], webpage)),
      dislike_count = mmrl.parse_count(search([[<span data-js="rumbles_down_votes">\s*([\d,.KM]+)]], webpage)),
      description = mmrl.clean_html(mmrl.get_element_by_class("media-description", webpage)),
    }
  end,
}
