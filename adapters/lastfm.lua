-- Last.fm tracks (last.fm/music/<artist>/<album>/<track>): the YouTube video the track page plays, as yt-dlp's
-- LastFMIE reads it.

local VALID = { [[https?://(?:www\.)?last\.fm/music(?:/[^/]+){2}/(?P<id>[^/#?]+)]] }

return {
  name = "LastFM",
  hosts = { "last.fm", "www.last.fm" },
  urls = VALID,

  extract = function(url)
    local m = mmrl.re_match(VALID[1], url)
    if not m then return nil end
    local video_id = m.id
    mmrl.report(video_id .. ": Downloading webpage")
    local webpage = mmrl.fetch(url, { require_ok = true, note = "Unable to download webpage", video_id = video_id }).body
    local player_url = mmrl.search_regex([[(?s)class="header-new-playlink"\s+href="([^"]+)"]], webpage, "player_url", { video_id = video_id })
    return { type = "url", url = player_url, ie = "Youtube" }
  end,
}
