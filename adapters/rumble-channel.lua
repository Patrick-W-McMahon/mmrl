-- Rumble channels and users (rumble.com/c/<name>, rumble.com/user/<name>), as yt-dlp's
-- RumbleChannelIE lists them: every page of videos, until Rumble answers 404.

local VALID = [[(?P<url>https?://(?:www\.)?rumble\.com/(?:c|user)/(?P<id>[^&?#$/]+))]]

return {
  name = "RumbleChannel",
  hosts = { "rumble.com", "www.rumble.com" },
  urls = { VALID },

  extract = function(url)
    local m = mmrl.re_match(VALID, url)
    if not m then return nil end
    local base, playlist_id = m.url, m.id

    local entries = {}
    local page = 1
    while true do
      mmrl.report(playlist_id .. ": Downloading page " .. page)
      local r = mmrl.fetch(base .. "?page=" .. page, {
        require_ok = true, expected_status = 404, note = "Unable to download webpage", video_id = playlist_id,
      })
      if r.status == 404 then break end
      for _, link in ipairs(mmrl.get_elements_html_by_class("videostream__link", r.body)) do
        local href = mmrl.extract_attributes(link).href
        if type(href) == "string" then
          local video_url = mmrl.urljoin("https://rumble.com", href)
          if video_url then entries[#entries + 1] = { type = "url", url = video_url, ie = "Rumble" } end
        end
      end
      page = page + 1
    end

    return { type = "playlist", id = playlist_id, entries = entries }
  end,
}
