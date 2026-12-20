-- SoundCloud's embedded player (w.soundcloud.com/player/?url=...), as yt-dlp's
-- SoundcloudEmbedIE: the track or playlist the player's url parameter names.

local VALID = [=[https?://(?:w|player|p)\.soundcloud\.com/player/?.*?\burl=(?P<id>.+)]=]

return {
  name = "SoundcloudEmbed",
  key = "SoundcloudEmbed",
  hosts = { "w.soundcloud.com", "player.soundcloud.com", "p.soundcloud.com" },
  urls = { VALID },
  extract = function(url)
    if not mmrl.re_match(VALID, url) then return nil end
    local query = mmrl.parse_qs(url)
    local api_url = query.url[1]
    local secret_token = query.secret_token
    if secret_token and secret_token[1] then
      api_url = mmrl.update_url_query(api_url, { { "secret_token", secret_token[1] } })
    end
    return { type = "url", url = api_url, ie = false }
  end,
}
